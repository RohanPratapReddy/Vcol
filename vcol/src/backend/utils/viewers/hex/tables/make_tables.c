/* make_tables.c: makes characters.vtab, and the same bytes as tables_data.h for the program itself, from the index files of the WHATWG Encoding Standard. The format: ../viewer/exotic/text/tables.h
 *
 *     cc -O2 -o make_tables make_tables.c
 *     ./make_tables FOLDER [WHERE]
 *
 * FOLDER holds index-jis0208.txt, index-euc-kr.txt, index-gb18030.txt, index-gb18030-ranges.txt and index-big5.txt from https://encoding.spec.whatwg.org/ . Both files are written into WHERE, or here.
 * A program of its own: not a part of vcol.c and not of a build. It runs once, when the tables change; what it writes belongs into git. Needs nothing but a C compiler. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void stop(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); fputc('\n', stderr); exit(1); }
static void *room(size_t n) { void *p = calloc(n ? n : 1, 1); if (!p) stop("out of memory"); return p; }

/* ================================================================ checksums */

static uint32_t crc(const uint8_t *p, size_t n) { uint32_t c = ~0u; for (size_t k = 0; k < n; k++) { c ^= p[k]; for (int b = 0; b < 8; b++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); } return ~c; }
static uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }
static void sha256(const uint8_t *p, size_t n, char out[65]) {        /* FIPS 180-4 */
    static const uint32_t k[64] = {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const size_t all = (n + 9 + 63) / 64 * 64; uint8_t *t = room(all);
    memcpy(t, p, n); t[n] = 0x80; for (int i = 0; i < 8; i++) t[all - 1 - (size_t)i] = (uint8_t)((uint64_t)n * 8 >> 8 * i);
    for (size_t at = 0; at < all; at += 64) {
        uint32_t w[64], s[8]; memcpy(s, h, sizeof s);
        for (int i = 0; i < 16; i++) { const uint8_t *q = t + at + 4 * i; w[i] = (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | q[3]; }
        for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
        for (int i = 0; i < 64; i++) {
            const uint32_t a = s[7] + (ror(s[4], 6) ^ ror(s[4], 11) ^ ror(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i], b = (ror(s[0], 2) ^ ror(s[0], 13) ^ ror(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            memmove(s + 1, s, 7 * sizeof *s); s[4] += a; s[0] = a + b;
        }
        for (int i = 0; i < 8; i++) h[i] += s[i];
    }
    for (int i = 0; i < 8; i++) sprintf(out + 8 * i, "%08x", h[i]);
    free(t);
}

/* ================================================================ the index files: lines of place, 0xCHARACTER */

typedef struct { uint32_t a, b; } Pair;
typedef struct { Pair *p; uint32_t n; } Index;
static struct { const char *name; char date[24], sum[65]; } used[5];
static int nused;
static Index index_of(const char *folder, const char *name) {
    char path[4096]; Index x = {NULL, 0}; size_t have = 0, cap = 1 << 22; uint32_t lines = 1;
    if (snprintf(path, sizeof path, "%s/%s", folder, name) >= (int)sizeof path) stop("the name of the folder is too long");
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(1); }
    char *t = room(cap + 1); have = fread(t, 1, cap, f);
    if (ferror(f) || have == cap) stop("%s: it cannot be read, or is larger than 4 MB", path);
    fclose(f);
    if (memchr(t, 0, have)) stop("%s: a zero byte in it", path);
    used[nused].name = name; sha256((const uint8_t *)t, have, used[nused].sum);
    for (size_t k = 0; k < have; k++) lines += t[k] == '\n';
    x.p = room(lines * sizeof *x.p);
    for (char *l = t; *l;) {
        char *end = l + strcspn(l, "\n"), *q = l; const char next = *end; *end = 0;
        if (!strncmp(l, "# Date:", 7)) { for (q = l + 7; *q == ' ';) q++; snprintf(used[nused].date, sizeof used[nused].date, "%.*s", (int)strcspn(q, " \r"), q); }
        else if (*l != '#' && l[strspn(l, " \t\r")]) {
            const unsigned long a = strtoul(l, &q, 10); char *z = q; const unsigned long b = strtoul(q, &z, 16);
            if (q == l || z == q || !b || b > 0x10FFFF || a > 0xFFFFF) stop("%s: this line is not understood: %s", path, l);
            x.p[x.n].a = (uint32_t)a; x.p[x.n++].b = (uint32_t)b;
        }
        if (!next) break;
        l = end + 1;
    }
    free(t); if (!x.n) stop("%s: nothing in it", path);
    nused++; return x;
}

/* ================================================================ one table */

typedef struct {
    const char *name; uint8_t l0, l1, t0, t1; uint32_t chars;
    uint16_t *code_to; uint32_t *to_code;                             /* by bytes: the character; by character: the bytes. 0: none */
    Pair *back; uint32_t nback;                                       /* character, bytes: in the order in which they came */
    Pair *more; uint32_t nmore;                                       /* the list */
    Pair *slot; uint32_t slots, mult, most;                           /* the hash map */
} Table;
static Table table(const char *name, int l0, int l1, int t0, int t1) {
    Table t; memset(&t, 0, sizeof t); t.name = name; t.l0 = (uint8_t)l0; t.l1 = (uint8_t)l1; t.t0 = (uint8_t)t0; t.t1 = (uint8_t)t1;
    t.code_to = room(65536 * sizeof *t.code_to); t.to_code = room(65536 * sizeof *t.to_code); t.back = room(65536 * sizeof *t.back); t.more = room(65536 * sizeof *t.more); return t;
}
/* reverse 1: this place counts, if it is the first one. 2: the last one counts */
static void put(Table *t, uint32_t code, uint32_t c, int reverse) {
    const uint32_t a = code >> 8, b = code & 255;
    if (a < t->l0 || a > t->l1 || b < t->t0 || b > t->t1 || !c || c > 0xFFFF || t->code_to[code]) stop("%s: %04X does not fit", t->name, code);
    t->code_to[code] = (uint16_t)c; t->chars++;
    if (!reverse || (t->to_code[c] && reverse == 1)) return;
    if (!t->to_code[c]) t->back[t->nback++].a = c;
    t->to_code[c] = code;
}
static Table shift_jis(const char *folder) {
    const Index x = index_of(folder, "index-jis0208.txt"); Table t = table("shift-jis", 0x81, 0xFC, 0x40, 0xFC);
    for (uint32_t k = 0; k < x.n + 1880; k++) {                       /* behind them the 1,880 private characters from E000 on */
        const uint32_t p = k < x.n ? x.p[k].a : 8836 + k - x.n, c = k < x.n ? x.p[k].b : 0xE000 + k - x.n, lead = p / 188, trail = p % 188;
        put(&t, (lead + (lead < 0x1F ? 0x81 : 0xC1)) << 8 | (trail + (trail < 0x3F ? 0x40 : 0x41)), c, !(p >= 8272 && p <= 8835));      /* those are there twice; the first place counts */
    }
    free(x.p); return t;
}
static Table euc_kr(const char *folder) {
    const Index x = index_of(folder, "index-euc-kr.txt"); Table t = table("euc-kr", 0x81, 0xFE, 0x41, 0xFE);
    for (uint32_t k = 0; k < x.n; k++) put(&t, (x.p[k].a / 190 + 0x81) << 8 | (x.p[k].a % 190 + 0x41), x.p[k].b, 1);
    free(x.p); return t;
}
static Table gb18030(const char *folder) {
    const Index x = index_of(folder, "index-gb18030.txt"), r = index_of(folder, "index-gb18030-ranges.txt"); Table t = table("gb18030", 0x81, 0xFE, 0x40, 0xFE);
    for (uint32_t k = 0; k < x.n; k++) { const uint32_t s = x.p[k].a % 190; put(&t, (x.p[k].a / 190 + 0x81) << 8 | (s + (s < 0x3F ? 0x40 : 0x41)), x.p[k].b, 1); }
    for (uint32_t k = 0; k < r.n; k++) { if (k > 65535 || (k && (r.p[k].a <= r.p[k - 1].a || r.p[k].b <= r.p[k - 1].b))) stop("gb18030: the stretches are not in order"); t.more[t.nmore++] = r.p[k]; }
    free(x.p); free(r.p); return t;
}
static int by_code(const void *a, const void *b) { const Pair *x = a, *y = b; return (x->a > y->a) - (x->a < y->a); }
static Table big5(const char *folder) {
    static const Pair two[] = {{0x8862, 0xCAu << 21 | 0x304}, {0x8864, 0xCAu << 21 | 0x30C}, {0x88A3, 0xEAu << 21 | 0x304}, {0x88A5, 0xEAu << 21 | 0x30C}};      /* two characters each */
    const Index x = index_of(folder, "index-big5.txt"); Table t = table("big5", 0x81, 0xFE, 0x40, 0xFE);
    for (uint32_t k = 0; k < x.n; k++) {
        const uint32_t p = x.p[k].a, c = x.p[k].b, s = p % 157, code = (p / 157 + 0x81) << 8 | (s + (s < 0x3F ? 0x40 : 0x62)); const int last = c == 0x2550 || c == 0x255E || c == 0x2561 || c == 0x256A || c == 0x5341 || c == 0x5345;
        if (c <= 0xFFFF) { put(&t, code, c, p < (0xA1 - 0x81) * 157 ? 0 : last ? 2 : 1); continue; }
        if (t.nmore > 65000) stop("big5: too many characters above FFFF");
        t.more[t.nmore].a = code; t.more[t.nmore++].b = c;
    }
    for (int k = 0; k < 4; k++) t.more[t.nmore++] = two[k];
    qsort(t.more, t.nmore, sizeof *t.more, by_code);
    for (uint32_t k = 0; k < t.nmore; k++) if (t.more[k].a > 0xFFFF || t.code_to[t.more[k].a] || (k && t.more[k].a == t.more[k - 1].a)) stop("big5: %04X is there twice", t.more[k].a);
    free(x.p); return t;
}
/* Open addressing: the place is (c * mult mod 2^32) * slots >> 32, then one after the other. Entries far from their place go first (Robin Hood) */
static void hashed(Table *t) {
    static const double fill[] = {0.80, 0.75, 0.70, 0.65, 0.60, 0.50}; static const uint32_t mult[] = {0x9E3779B1, 0x85EBCA77, 0xC2B2AE3D, 0x27D4EB2F, 0x2545F491, 0xD6E8FEB9, 0xA24BAED5, 0x9FB21C65};
    for (size_t f = 0; f < sizeof fill / sizeof *fill && (!t->slot || t->most >= 8); f++) for (size_t m = 0; m < sizeof mult / sizeof *mult; m++) {
        const uint32_t slots = (uint32_t)(t->nback / fill[f]) + 1; Pair *s = room(slots * sizeof *s); uint32_t *dist = room(slots * sizeof *dist), most = 0;
        for (uint32_t k = 0; k < t->nback; k++) {
            Pair e = {t->back[k].a, t->to_code[t->back[k].a]}; uint32_t at = (uint32_t)((uint64_t)(uint32_t)(e.a * mult[m]) * slots >> 32), far = 0;
            for (;; far++, at = at + 1 == slots ? 0 : at + 1) {       /* at: where it is tried now, `far` behind its place */
                if (!s[at].b) { s[at] = e; dist[at] = far; if (far > most) most = far; break; }
                if (dist[at] < far) { const Pair o = s[at]; const uint32_t d = dist[at]; s[at] = e; dist[at] = far; if (far > most) most = far; e = o; far = d; }
            }
        }
        free(dist);
        if (!t->slot || most < t->most) { free(t->slot); t->slot = s; t->slots = slots; t->mult = mult[m]; t->most = most; } else free(s);
    }
}

/* ================================================================ the image, little endian on every computer */

static uint8_t *image; static size_t size, cap;
static void grow(size_t n) { if (size + n > cap) { cap = 2 * (size + n); image = realloc(image, cap); if (!image) stop("out of memory"); } memset(image + size, 0, n); size += n; }
static void set(size_t at, uint32_t v, int bytes) { for (int k = 0; k < bytes; k++) image[at + (size_t)k] = (uint8_t)(v >> 8 * k); }
static uint32_t get(size_t at, int bytes) { uint32_t v = 0; for (int k = 0; k < bytes; k++) v |= (uint32_t)image[at + (size_t)k] << 8 * k; return v; }
static size_t part(size_t bytes) { const size_t at = size; grow((bytes + 63) / 64 * 64); return at; }
static void add(const Table *t, int k) {
    const size_t head = 64 + 64 * (size_t)k; const uint32_t wide = (uint32_t)(t->t1 - t->t0 + 1), n = (uint32_t)(t->l1 - t->l0 + 1) * wide;
    const size_t array = part(2 * (size_t)n), map = part(4 * (size_t)t->slots), list = part(8 * (size_t)t->nmore);
    for (uint32_t i = 0; i < n; i++) set(array + 2 * (size_t)i, t->code_to[(t->l0 + i / wide) << 8 | (t->t0 + i % wide)], 2);
    for (uint32_t i = 0; i < t->slots; i++) { set(map + 4 * (size_t)i, t->slot[i].a, 2); set(map + 4 * (size_t)i + 2, t->slot[i].b, 2); }
    for (uint32_t i = 0; i < t->nmore; i++) { set(list + 8 * (size_t)i, t->more[i].a, 4); set(list + 8 * (size_t)i + 4, t->more[i].b, 4); }
    const uint32_t v[] = {t->chars, (uint32_t)array, n, (uint32_t)map, t->slots, t->mult, t->most, (uint32_t)list, t->nmore};
    memcpy(image + head, t->name, strlen(t->name)); image[head + 16] = t->l0; image[head + 17] = t->l1; image[head + 18] = t->t0; image[head + 19] = t->t1;
    for (int i = 0; i < 9; i++) set(head + 20 + 4 * (size_t)i, v[i], 4);
    printf("%-10s %6u characters, array %6u, map %6u slots, longest search %u, list %u\n", t->name, t->chars, n, t->slots, t->most + 1, t->nmore);
}
static void check(const Table *t, int k) {                            /* every character there and back, from the bytes that are written */
    const size_t head = 64 + 64 * (size_t)k; const uint32_t wide = (uint32_t)(t->t1 - t->t0 + 1), array = get(head + 24, 4), map = get(head + 32, 4), slots = get(head + 36, 4), mult = get(head + 40, 4), most = get(head + 44, 4); uint32_t n = 0;
    for (uint32_t code = 0; code < 65536; code++) if (t->code_to[code]) { n++; if (get(array + 2 * (size_t)(((code >> 8) - t->l0) * wide + (code & 255) - t->t0), 2) != t->code_to[code]) stop("%s: %04X is another character", t->name, code); }
    if (n != t->chars) stop("%s: %u characters instead of %u", t->name, n, t->chars);
    for (uint32_t i = 0; i < t->nback; i++) {
        const uint32_t c = t->back[i].a; uint32_t at = (uint32_t)((uint64_t)(uint32_t)(c * mult) * slots >> 32), far = 0;
        while (far <= most && !(get(map + 4 * (size_t)at + 2, 2) && get(map + 4 * (size_t)at, 2) == c)) { far++; at = at + 1 == slots ? 0 : at + 1; }
        if (far > most) stop("%s: character %04X is not found", t->name, c);
        const uint32_t code = get(map + 4 * (size_t)at + 2, 2); if (code != t->to_code[c] || t->code_to[code] != c) stop("%s: character %04X has other bytes", t->name, c);
    }
}

/* ================================================================ writing */

static const char licence[] =
    " * Copyright (c) WHATWG (Apple, Google, Mozilla, Microsoft).\n *\n"
    " * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:\n"
    " * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.\n"
    " * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.\n"
    " * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote products derived from this software without specific prior written permission.\n *\n"
    " * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \"AS IS\" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A\n"
    " * PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED\n"
    " * TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING\n"
    " * NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE. */\n";
static FILE *begin(const char *where, const char *name, char path[4096]) {
    if (snprintf(path, 4096, "%s/%s", where, name) >= 4096) stop("the name of the folder is too long");
    FILE *f = fopen(path, "wb"); if (!f) { perror(path); exit(1); }
    return f;
}
static void end(FILE *f, const char *path) { const int bad = ferror(f); if (fclose(f) || bad) stop("%s: it could not be written", path); }

int main(int n, char **arg) {
    if (n != 2 && n != 3) { fprintf(stderr, "usage: make_tables FOLDER [WHERE]\n"); return 2; }
    const char *where = n > 2 ? arg[2] : "."; char path[4096]; FILE *f;
    Table t[4]; t[0] = shift_jis(arg[1]); t[1] = euc_kr(arg[1]); t[2] = gb18030(arg[1]); t[3] = big5(arg[1]);
    grow(64 + 64 * 4);
    for (int k = 0; k < 4; k++) { hashed(&t[k]); add(&t[k], k); }
    memcpy(image, "VTAB", 4); set(4, 1, 4); set(8, 4, 4); set(16, (uint32_t)size, 4); set(24, crc(image + 64, size - 64), 4);
    for (int k = 0; k < 4; k++) check(&t[k], k);

    f = begin(where, "characters.vtab", path); fwrite(image, 1, size, f); end(f, path);
    f = begin(where, "tables_data.h", path);
    fputs("/* tables_data.h: made by make_tables.c, not by hand. One VTAB image (see ../viewer/exotic/text/tables.h), the same bytes as characters.vtab, as numbers of 16 bits. The character tables are taken from the index files of the WHATWG Encoding Standard,\n * https://encoding.spec.whatwg.org/ :\n", f);
    for (int k = 0; k < nused; k++) fprintf(f, " *   %-26s %s  sha256 %s\n", used[k].name, used[k].date, used[k].sum);
    fprintf(f, " *\n%s#define HXT_BYTES %luu\nstatic const uint16_t hxt_data[HXT_BYTES / 2] __attribute__((aligned(64))) = {\n", licence, (unsigned long)size);
    for (size_t k = 0; k < size; k += 2) fprintf(f, "%u,%s", (unsigned)get(k, 2), k % 64 == 62 || k + 2 == size ? "\n" : "");
    fputs("};\n", f); end(f, path);
    printf("%lu bytes\n", (unsigned long)size);
    return 0;                                                         /* the memory goes with the program */
}
