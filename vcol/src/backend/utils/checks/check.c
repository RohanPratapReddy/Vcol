/* vcol_check: an independent checking reader of files of version 5 and 6. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#define ZSTD_STATIC_LINKING_ONLY
#include <stddef.h>
#include <stdint.h>
#include <setjmp.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <zstd.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#undef FAR
#define FAR
#undef NEAR
#define NEAR
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
static int v5c_open_ro(const char *path) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (fd < 0) CloseHandle(h);
    return fd;
}
static int v5c_fsize_reg(int fd, uint64_t *size) {
    struct _stat64 st;
    if (_fstat64(fd, &st) || ((st.st_mode & _S_IFMT) != _S_IFREG)) return -1;
    *size = (uint64_t)st.st_size;
    return 0;
}
static int64_t v5c_pread(int fd, void *buf, size_t n, uint64_t off) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    OVERLAPPED ov; memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)(off & 0xFFFFFFFFu); ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0, want = n > 0x40000000u ? 0x40000000u : (DWORD)n;
    if (!ReadFile(h, buf, want, &got, &ov)) return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
    return (int64_t)got;
}
static void v5c_close_fd(int fd) { _close(fd); }
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
static int v5c_open_ro(const char *path) { return open(path, O_RDONLY | O_CLOEXEC); }
static int v5c_fsize_reg(int fd, uint64_t *size) {
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) return -1;
    *size = (uint64_t)st.st_size;
    return 0;
}
static int64_t v5c_pread(int fd, void *buf, size_t n, uint64_t off) { return (int64_t)pread(fd, buf, n, (off_t)off); }
static void v5c_close_fd(int fd) { close(fd); }
#endif

#include "check.h"

/* Independent of vcol.c: the prefix of 256 bytes (SPEC.md 19.2):
 *   0..33 "volumetric columnar storage format" | 34..49 vDDDD.DDDD.DDDDD | 50 kind | 51 state | 52 permissions | 53..55 zero | 56..87 types | 88 size | 96 rows | 104 columns
 *   112..143 digest of prefix and header | 144..175 of the metadata | 176..207 of the data | 208 start and size of the repair bytes of header, metadata and data
 * With an identity (byte 51, bit 5) 128 bytes more stand behind it: a uid (64, never zeros), in a partition file and a version its id (32), and zeros. Without one, a partition file and a version have 64: a salt (32) and the id (32). Then the header of the image begins, at B. */
#define V5C_PREFIX 256
#define V5C_HEAD_READ 400
static int v5c_hdr_prefix_ok(const uint8_t *p) {
    static const uint8_t magic[34] = {
        0x76, 0x6F, 0x6C, 0x75, 0x6D, 0x65, 0x74, 0x72, 0x69, 0x63, 0x20,
        0x63, 0x6F, 0x6C, 0x75, 0x6D, 0x6E, 0x61, 0x72, 0x20,
        0x73, 0x74, 0x6F, 0x72, 0x61, 0x67, 0x65, 0x20,
        0x66, 0x6F, 0x72, 0x6D, 0x61, 0x74
    };
    if (memcmp(p, magic, 34) != 0) return 0;
    if (memcmp(p + 34, "v0000.0000.00000", 16) != 0) return 0;
    const int enc = p[50] & 3, part = p[50] >> 2 & 1, arch = p[50] >> 3 & 1, db = p[50] >> 5 & 1, log = p[50] >> 6 & 1, ver = p[51] >> 2 & 1, diff = p[51] >> 3 & 1;
    if (!(p[51] & 1) || p[51] > 63 || p[53] || p[54] || p[55] || enc == 2) return 0;
    const int fs = p[50] >> 4 & 1;                                   /* a file system is a database, too, and no archive */
    return !(arch && !db) && !(fs && (!db || arch)) && !(diff && !ver) && !(part && ver) && !(log && (db || part));
}
static uint32_t v5c_hdr_at(const uint8_t *p) { return V5C_PREFIX + (p[51] & 32 ? 128u : (p[50] & 4) || (p[51] & 4) ? 64u : 0u); }
int v5c_zero(const uint8_t *p, uint64_t n);
/* 1: no identity, or one that can be right */
static int v5c_placed(const uint8_t *p) { return (p[50] & 4) || (p[51] & 4); }      /* a partition file or a version */
static int v5c_ident_ok(const uint8_t *p) { const int id = v5c_placed(p) ? 32 : 0; return !(p[51] & 32) || (!v5c_zero(p + 256, 64) && v5c_zero(p + 320 + id, 64 - (uint64_t)id)); }
/* the id of a partition file or a version: what it holds (1 an image, 2 a database), the form, and its checksum */
static int v5c_id_ok(const uint8_t *p, int holds);
static int v5c_grows(const uint8_t *p) { return p[51] >> 1 & 1; }
/* what the digest, a signature and a seal see as zero: size, digest, places of the repair bytes, salt. n: how much of it there is */
static void v5c_hdr_blank(uint8_t *p, uint64_t n) {
    static const uint16_t range[4][2] = {{88, 96}, {112, 144}, {208, 256}, {256, 288}};
    const int k = v5c_hdr_at(p) == V5C_PREFIX + 64 ? 4 : 3;
    for (int r = 0; r < k; r++) for (uint64_t z = range[r][0]; z < range[r][1] && z < n; z++) p[z] = 0;
}

/* Internals of the checking reader (utils/checks/check.c). Nothing here is shared with src/backend/vcol.c.
 * A failed rule ends the call with longjmp; everything the call allocated is in an arena that is then freed. */

#if defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION) || defined(V5C_SUMS_OFF)
#define V5C_NOSUMS 1                  /* fuzz builds only, like the main reader: digests and CRCs are not compared */
#else
#define V5C_NOSUMS 0
#endif

#define V5C_MB (1ull << 20)
#define V5C_NONE 0xFFFFFFFFu
#define V5C_REG_MAX (64ull << 20)      /* one register (the Python reader has no such limit; zstd output there is at most 64 MiB) */
#define V5C_WORK_MAX (256ull << 20)    /* all registers of one chunk */

typedef struct { void *p; void (*fn)(void *); } V5cEnt;
typedef struct { V5cEnt *e; size_t n, cap; } V5cArena;
typedef struct { jmp_buf jb; char msg[256]; V5cArena *tmp; uint64_t work; } V5cCtx;
typedef struct { const uint8_t *p; uint64_t n; } V5cBuf;

#if defined(_MSC_VER)
#define V5C_NORET __declspec(noreturn)
#elif defined(__GNUC__) || defined(__clang__)
#define V5C_NORET __attribute__((noreturn))
#else
#define V5C_NORET
#endif
V5C_NORET void v5c_fail(V5cCtx *c, const char *what);
#define NEED(c, ok, what) do { if (!(ok)) v5c_fail((c), (what)); } while (0)

void *v5c_alloc(V5cCtx *c, uint64_t n);                    /* in the call's arena; never NULL */
void *v5c_zalloc(V5cCtx *c, uint64_t n);
void v5c_own(V5cCtx *c, void *p, void (*fn)(void *));       /* p is freed with the arena; p NULL: out of memory */
size_t v5c_mark(V5cCtx *c);
void v5c_release(V5cArena *a, size_t mark);                 /* frees what came after mark */
void v5c_move(V5cCtx *c, size_t mark, V5cArena *to);        /* what came after mark now lives as long as `to` */

static inline uint64_t v5c_le(const uint8_t *p, unsigned n) { uint64_t v = 0; for (unsigned k = 0; k < n; k++) v |= (uint64_t)p[k] << (8 * k); return v; }
static inline uint64_t v5c_up(uint64_t n, uint64_t a) { return (n + a - 1) / a * a; }
uint64_t v5c_num(V5cCtx *c, V5cBuf b, uint64_t at, unsigned n);       /* "truncated structure" past the end */
int v5c_zero(const uint8_t *p, uint64_t n);

uint32_t v5c_crc32(uint32_t crc, const uint8_t *p, uint64_t n);       /* as zlib.crc32(p, crc) */
uint32_t v5c_crc32c(const uint8_t *p, uint64_t n);
void v5c_sha256(const uint8_t *p, uint64_t n, uint8_t out[32]);
static void sha_after(uint8_t kind, const uint8_t *p, uint64_t n, uint8_t out[32]);

/* zstd, as the Python reader calls the zstandard module. dict_type 0: none, 1: auto (a trained dictionary or raw bytes), 2: raw bytes.
 * size -1: the frame must say its size. Gives the bytes in the call's arena. */
struct ZSTD_DCtx_s;
V5cBuf v5c_unzstd(V5cCtx *c, struct ZSTD_DCtx_s *d, V5cBuf src, V5cBuf dict, int dict_type, int64_t size);

/* weights -> frequencies that sum to 2^bits (19.6) */
typedef struct { uint32_t m, bits, base; uint32_t *f, *start, *slot; } V5cFreq;     /* slot: 2^bits entries, base + symbol */
void v5c_shares(V5cCtx *c, const uint8_t *code, uint64_t m, unsigned bits, uint32_t base, V5cFreq *out);

/* models */
typedef struct { uint32_t n, k, cb; uint8_t bits[128]; uint32_t first[129]; V5cFreq *classes, *rows; uint64_t *off; uint32_t *len; const uint8_t *b; } V5cWords;
typedef struct { uint32_t form, width, near, far, many; const uint8_t *map; V5cFreq rows[64]; } V5cSizes;
typedef struct { uint32_t terms, iw, n; uint64_t size; float *table; } V5cAtoms;
typedef struct { uint32_t mode, n, elem, ch, h, w, color, per; uint64_t blocks, bytes; int64_t *steps, *basis; uint32_t *scan; } V5cWave;

void v5c_words_open(V5cCtx *c, V5cBuf b, V5cWords *t);
uint16_t *v5c_symbols(V5cCtx *c, V5cBuf b, uint64_t n, const V5cWords *t);
void v5c_sizes_open(V5cCtx *c, V5cBuf b, V5cSizes *t);
V5cBuf v5c_differences(V5cCtx *c, V5cBuf b, uint64_t n, const V5cSizes *t);
V5cBuf v5c_rans(V5cCtx *c, V5cBuf b, uint64_t n, const uint8_t *table, int markov, const uint16_t *one);
V5cBuf v5c_huffman(V5cCtx *c, V5cBuf b, uint64_t n);
V5cBuf v5c_ranged(V5cCtx *c, V5cBuf b, uint64_t n, uint64_t back);
V5cBuf v5c_filtered(V5cCtx *c, V5cBuf d, V5cBuf coefs, int have_coefs, uint32_t arg);
V5cBuf v5c_motion(V5cCtx *c, V5cBuf b, V5cBuf v, uint32_t arg);
V5cBuf v5c_predict(V5cCtx *c, V5cBuf d, unsigned w, unsigned mode, uint64_t near, uint64_t far);
void v5c_atoms_open(V5cCtx *c, V5cBuf b, V5cAtoms *a);
void v5c_wave_open(V5cCtx *c, V5cBuf b, V5cWave *t);
V5cBuf v5c_wave_run(V5cCtx *c, const V5cWave *t, V5cBuf b);

/* GS-RVQ tensor archives (instruction 0x11), v5c_gs.c */
typedef struct V5cArchive V5cArchive;
V5cArchive *v5c_archive(V5cCtx *c, V5cBuf b);                 /* everything in the call's arena */
uint32_t v5c_archive_dtype(const V5cArchive *a);
uint64_t v5c_archive_blocks(const V5cArchive *a);
int v5c_archive_shape(const V5cArchive *a, uint64_t *prod);   /* prod: elements, 0 when it does not fit 64 bits */
V5cBuf v5c_archive_step(V5cCtx *c, V5cArchive *a);
V5cBuf v5c_archive_payload(V5cCtx *c, V5cArchive *a, V5cBuf b);

/* The checking reader of version 5 files: see v5check.h. A port of vcol/v5py.py (Core) and vcol/gsrvqpy.py, which were written from SPEC.md section 19;
 * no code is shared with native/vcol9v5.c or its helpers. Every rule the Python reader checks is checked here, in the same way: where it differs (resource
 * limits, see V5C_REG_MAX in v5c_int.h) it says so.
 *
 * Build (the lead adds Makefile targets; these are the commands used):
 *   Z=<a zstd install with headers and static lib> (as the Makefile's ZSTD_CFLAGS / ZSTD_LIBS; the system's -lzstd works too where zstd.h is installed)
 *   CHK="native/check/v5check.c native/check/v5c_base.c native/check/v5c_gs.c"
 *   MAIN="native/vcol9v5.c native/v5ops.c native/v5words.c native/v5text.c native/vcol9_read.c native/codecs/gs_rvq_t.c"
 *   gcc   -O2 -g -std=gnu11 -Wall -Wextra -ffp-contract=off -I$Z/include tests/v5_cross.c $CHK $MAIN -o v5_cross $Z/lib/libzstd.a -lz -lm -lpthread -ldl
 *   clang -O1 -g -std=gnu11 -Wall -Wextra -ffp-contract=off -fsanitize=address,undefined -fno-sanitize-recover=undefined -I$Z/include \
 *         tests/v5_cross.c $CHK $MAIN -o v5_cross_asan $Z/lib/libzstd.a -lz -lm -lpthread -ldl
 *   clang -O1 -g -std=gnu11 -ffp-contract=off -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION \
 *         -I$Z/include fuzz/fuzz_v5cross.c $CHK $MAIN -o fuzz/fuzz_v5cross $Z/lib/libzstd.a -lz -lm -lpthread -ldl
 * The checker itself needs only libzstd and libm (-ffp-contract=off: the tensor sums must not be fused). */

#define NONE V5C_NONE
#define MB V5C_MB

/* element widths of the dtype codes (18.2) */
static unsigned WIDTH(uint32_t e) {
    switch (e) {
    case 0x30: case 0x40: case 0x50: case 0x70: return 1;
    case 0x41: case 0x51: case 0x61: case 0x71: return 2;
    case 0x42: case 0x52: case 0x62: case 0x72: return 4;
    case 0x43: case 0x53: case 0x63: return 8;
    }
    return 0;
}
static uint32_t STAGE(unsigned op) {
    switch (op) {
    case 0x1A: return 0x80; case 0x01: return 0x20; case 0x0B: return 0x20; case 0x0C: return 0x08; case 0x0D: return 0x80; case 0x0E: return 0x10; case 0x0F: return 0x10; case 0x20: return 0x30; case 0x21: return 0x10;
    case 0x1B: return 0x10; case 0x11: return 0x02; case 0x12: return 0x04; case 0x13: return 0x40;
    }
    return 0;
}
static int LEVEL(unsigned op) {
    switch (op) {
    case 0: case 2: case 6: case 7: case 0x17: case 0xFF: return 0;
    case 0x0C: case 0x0D: case 0x0E: case 0x0F: case 0x11: case 0x12: case 0x14: case 0x1A: case 0x1B: case 0x20: case 0x21: return 2;
    }
    return 1;
}
/* LZMA (SPEC.md 19.5): the decoder of the checker, apart from the library */
#define LZ_STATES 12
#define LZ_MIN 2
#define LZ_MAX 273
#define LZ_OPTS 4096
/* places of the chances in one array */
enum { LZ_ISMATCH = 0, LZ_ISREP = 192, LZ_G0 = 204, LZ_G1 = 216, LZ_G2 = 228, LZ_REP0LONG = 240, LZ_SLOT = 432, LZ_SPEC = 688, LZ_ALIGN = 802,
       LZ_LEN = 818, LZ_REPLEN = 1332, LZ_LIT = 1846 };
enum { LZ_CHOICE = 0, LZ_CHOICE2 = 1, LZ_LOW = 2, LZ_MID = 130, LZ_HIGH = 258 };

static inline uint32_t lz_nprobs(unsigned lc, unsigned lp) { return LZ_LIT + (0x300u << (lc + lp)); }
static inline unsigned lz_after_lit(unsigned s) { return s < 4 ? 0 : s < 10 ? s - 3 : s - 6; }
static inline unsigned lz_after_match(unsigned s) { return s < 7 ? 7 : 10; }
static inline unsigned lz_after_rep(unsigned s) { return s < 7 ? 8 : 11; }
static inline unsigned lz_after_short(unsigned s) { return s < 7 ? 9 : 11; }

/* ---------------------------------------------------------------- decoder */
typedef struct { const uint8_t *p; uint64_t n, at; uint32_t range, code; int bad; } LzDec;
static inline void lzd_norm(LzDec *d) {
    if (d->range < 1u << 24) { d->range <<= 8; d->code = d->code << 8 | (d->at < d->n ? d->p[d->at] : 0); if (d->at++ >= d->n) d->bad = 1; }
}
static inline unsigned lzd_bit(LzDec *d, uint16_t *pr) {
    uint32_t bound = (d->range >> 11) * *pr; unsigned b;
    if (d->code < bound) { d->range = bound; *pr += (2048 - *pr) >> 5; b = 0; }
    else { d->range -= bound; d->code -= bound; *pr -= *pr >> 5; b = 1; }
    lzd_norm(d);
    return b;
}
static inline unsigned lzd_tree(LzDec *d, uint16_t *pr, unsigned bits) {
    unsigned m = 1;
    for (unsigned i = 0; i < bits; i++) m = m << 1 | lzd_bit(d, pr + m);
    return m - (1u << bits);
}
static inline unsigned lzd_rtree(LzDec *d, uint16_t *pr, unsigned bits) {
    unsigned m = 1, s = 0;
    for (unsigned i = 0; i < bits; i++) { unsigned b = lzd_bit(d, pr + m); m = m << 1 | b; s |= b << i; }
    return s;
}
static inline unsigned lzd_len(LzDec *d, uint16_t *pr, unsigned ps) {
    if (!lzd_bit(d, pr + LZ_CHOICE)) return lzd_tree(d, pr + LZ_LOW + ps * 8, 3);
    if (!lzd_bit(d, pr + LZ_CHOICE2)) return 8 + lzd_tree(d, pr + LZ_MID + ps * 8, 3);
    return 16 + lzd_tree(d, pr + LZ_HIGH, 8);
}
/* ---- the text model (SPEC.md 19.5), written from the description and not from the encoder */
typedef struct { uint32_t p22; uint32_t seen; } CmCell;              /* chance of a 1 in 1/2^22, how often it was used */
typedef struct {
    CmCell *cell[7], match[64][2];
    int32_t wa[3][256][17], wb[256][17];
    uint16_t corr[256][256][33];
    int sq[4096], st[4096];
    uint32_t last[1 << 18];
} Cm;
static int cm_toward0(int64_t v, int bits) { int64_t d = (int64_t)1 << bits; return (int)(v / d); }
static void cm_teach(CmCell *k, int bit, uint32_t most) {
    int64_t rate = 655360 / (10 * (int64_t)(k->seen < 255 ? k->seen : 255) + 16), goal = bit ? 4194304 : 0;
    int64_t v = (int64_t)k->p22 + (goal - (int64_t)k->p22) * rate / 65536;
    k->p22 = v > 4194303 ? 4194303u : (uint32_t)v;
    if (k->seen < most) k->seen++;
}
static int cm_decode(const uint8_t *p, uint64_t len, uint32_t log, uint8_t *out, uint64_t n) {
    static const int curve[33] = {1, 2, 3, 6, 10, 16, 27, 45, 73, 120, 194, 310, 488, 747, 1101, 1546, 2047, 2549, 2994, 3348, 3607, 3785, 3901, 3975, 4022, 4050, 4068, 4079, 4085, 4089, 4092, 4093, 4094};
    if (len < 4) return -1;
    uint64_t cells = 1ull << log, used = 4, from = 0, mlen = 0;
    Cm *m = (Cm *)calloc(1, sizeof *m);
    CmCell *all = m ? (CmCell *)malloc((size_t)(7 * cells) * sizeof *all) : NULL;
    if (!all) { free(m); return -1; }
    for (uint64_t k = 0; k < 7 * cells; k++) { all[k].p22 = 1u << 21; all[k].seen = 0; }
    for (int k = 0; k < 7; k++) m->cell[k] = all + (uint64_t)k * cells;
    for (int x = -2048; x < 2048; x++) { int at = (x + 2048) / 128, w = (x + 2048) % 128; m->sq[x + 2048] = (curve[at] * (128 - w) + curve[at < 32 ? at + 1 : 32] * w + 64) / 128; }
#define CM_SQ(x) ((x) > 2047 ? 4095 : (x) < -2047 ? 0 : m->sq[(x) + 2048])
    for (int v = 0, x = -2047; v < 4096; v++) { while (x < 2047 && CM_SQ(x) < v) x++; m->st[v] = x; }      /* the first x that reaches v */
    for (int k = 0; k < 17; k++) { int w = k < 14 && k % 2 == 0 ? 14000 : 4000; for (int c = 0; c < 256; c++) m->wa[0][c][k] = m->wa[1][c][k] = m->wa[2][c][k] = m->wb[c][k] = w; }
    for (uint32_t l = 0; l < 64; l++) { uint32_t v = 4096 / (l / 2 + 3); m->match[l][0].p22 = v << 10; m->match[l][1].p22 = (4095 - v) << 10; }
    for (int a = 0; a < 256; a++) for (int b = 0; b < 256; b++) for (int k = 0; k < 33; k++) m->corr[a][b][k] = (uint16_t)(16 * CM_SQ(128 * (k - 16)));
    uint32_t low = 0, high = ~0u, code = 0, word = 0;
    for (int k = 0; k < 4; k++) code = code << 8 | p[k];
    int bad = 0;
    for (uint64_t i = 0; i < n && !bad; i++) {
        uint32_t c4 = 0, c6 = 0, ctx[7];
        for (unsigned k = 1; k <= 6 && k <= i; k++) { if (k <= 4) c4 += (uint32_t)out[i - k] << (8 * k - 8); else c6 += (uint32_t)out[i - k] << (8 * k - 40); }
        ctx[0] = 0;
        ctx[1] = (c4 & 0xFFu) * 2654435761u + 1; ctx[2] = (c4 & 0xFFFFu) * 2654435761u + 2; ctx[3] = (c4 & 0xFFFFFFu) * 2654435761u + 3; ctx[4] = c4 * 2654435761u + 4;
        ctx[5] = ((c4 * 2654435761u) ^ (c6 * 2246822519u)) * 3266489917u + 5; ctx[6] = (word + (c4 & 0xFFu)) * 2654435761u + 6;
        unsigned part = 1, prev = i ? out[i - 1] : 0;
        for (int bitno = 7; bitno >= 0; bitno--) {
            int32_t in[17] = {0};
            CmCell *hit[7], *mc = NULL;
            for (int k = 0; k < 7; k++) {
                uint32_t h = ctx[k] + part * 739982445u;
                h ^= h >> 15; h *= 695872825u; h ^= h >> 15;
                CmCell *z = hit[k] = &m->cell[k][h & (cells - 1)];
                int q = (int)(z->p22 >> 10), s = z->seen > 30 ? 30 : (int)z->seen;
                if (s) { in[2 * k] = m->st[q]; in[2 * k + 1] = (q - 2048) * s / 32; }
            }
            if (mlen) {
                unsigned whole = 256u + out[from];
                if (whole >> (bitno + 1) != part) mlen = 0;
                else { mc = &m->match[mlen < 63 ? mlen : 63][whole >> bitno & 1]; int q = (int)(mc->p22 >> 10); in[14] = m->st[q]; in[15] = (q - 2048) / 2; }
            }
            in[16] = 256;
            int32_t *wa = m->wa[!mlen ? 0 : mlen < 16 ? 1 : 2][part], *wb = m->wb[prev];
            int64_t sa = 0, sb = 0;
            for (int k = 0; k < 17; k++) { sa += (int64_t)in[k] * wa[k]; sb += (int64_t)in[k] * wb[k]; }
            sa /= 65536; sb /= 65536;
            int xa = sa > 2047 ? 2047 : sa < -2047 ? -2047 : (int)sa, xb = sb > 2047 ? 2047 : sb < -2047 ? -2047 : (int)sb;
            int ea = (- CM_SQ(xa)) , eb = (- CM_SQ(xb)), mid = (xa + xb + 4096) / 2, at = mid / 128, w = mid % 128;
            uint16_t *cr = m->corr[prev][part];
            int pr = (m->sq[mid] + 3 * ((cr[at] * (128 - w) + cr[at + 1] * w) / 2048) + 2) / 4;
            pr = pr < 1 ? 1 : pr > 4094 ? 4094 : pr;
            uint32_t split = low + (high - low) / 4096 * (uint32_t)pr;
            int bit = code <= split;
            if (bit) { high = split; ea += 4096; eb += 4096; } else low = split + 1;
            while (low >> 24 == high >> 24) { low <<= 8; high = high << 8 | 255; code = code << 8 | (used < len ? p[used] : 0u); used++; }
            for (int k = 0; k < 17; k++) {
                int64_t da = (int64_t)in[k] * ea * 12, db = (int64_t)in[k] * eb * 12;
                wa[k] += cm_toward0(da + (da < 0 ? -8192 : 8192), 14); wb[k] += cm_toward0(db + (db < 0 ? -8192 : 8192), 14);
            }
            for (int k = 0; k < 7; k++) cm_teach(hit[k], bit, 60);
            if (mc) cm_teach(mc, bit, 1023);
            cr += at + (w >= 64);
            *cr = (uint16_t)(bit ? *cr + (65535 - *cr) / 64 : *cr - *cr / 64);
            part = 2 * part + (unsigned)bit;
        }
        out[i] = (uint8_t)part;
        uint8_t small = out[i] | 32;
        word = (small >= 'a' && small <= 'z') || out[i] >= 128 || (out[i] >= '0' && out[i] <= '9') ? (word + small + 1) * 789269575u : 0;
        if (mlen) { mlen++; from++; }
        if (i >= 5) {
            uint32_t h = 0;
            for (int k = 0; k < 6; k++) h = h * 789269575u + out[i - (unsigned)k] + 1;
            h = (h ^ (h >> 15)) % (1u << 18);
            if (!mlen && m->last[h]) {
                from = m->last[h];
                while (mlen < 400 && mlen < from && out[from - 1 - mlen] == out[i - mlen]) mlen++;
                if (mlen < 6) mlen = 0;
            }
            m->last[h] = (uint32_t)(i + 1);
        }
        bad = used > len + 4;
    }
    free(all); free(m);
    return !bad && used == len ? 0 : -1;
}
/* arg: log2 of the dictionary | lc << 8 | lp << 12 | pb << 16. 0: exactly n bytes out and every byte of p used; -1: a bad stream */
static int lz_decode(const uint8_t *p, uint64_t len, uint32_t arg, uint8_t *out, uint64_t n) {
    unsigned lc = arg >> 8 & 15, lp = arg >> 12 & 15, pb = arg >> 16;
    uint64_t dict = 1ull << (arg & 255);
    if (len < 5 || p[0]) return -1;
    uint32_t np = lz_nprobs(lc, lp);
    uint16_t *pr = (uint16_t *)malloc(np * sizeof *pr);
    if (!pr) return -1;
    for (uint32_t k = 0; k < np; k++) pr[k] = 1024;
    LzDec d = {p, len, 5, 0xFFFFFFFFu, (uint32_t)p[1] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 8 | p[4], 0};
    unsigned state = 0, pbm = (1u << pb) - 1, lpm = (1u << lp) - 1;
    uint32_t r0 = 0, r1 = 0, r2 = 0, r3 = 0;
    uint64_t at = 0;
    while (at < n && !d.bad) {
        unsigned ps = (unsigned)at & pbm;
        if (!lzd_bit(&d, pr + LZ_ISMATCH + state * 16 + ps)) {
            unsigned prev = at ? out[at - 1] : 0;
            uint16_t *lit = pr + LZ_LIT + 0x300 * (((unsigned)at & lpm) << lc | prev >> (8 - lc));
            unsigned s = 1;
            if (state >= 7) {
                unsigned mb = out[at - r0 - 1];
                do {
                    unsigned mbit = mb >> 7 & 1;
                    mb <<= 1;
                    unsigned b = lzd_bit(&d, lit + ((1 + mbit) << 8) + s);
                    s = s << 1 | b;
                    if (b != mbit) break;
                } while (s < 0x100);
            }
            while (s < 0x100) s = s << 1 | lzd_bit(&d, lit + s);
            out[at++] = (uint8_t)s;
            state = lz_after_lit(state);
            continue;
        }
        unsigned l;
        if (lzd_bit(&d, pr + LZ_ISREP + state)) {
            if (!at) return free(pr), -1;
            if (!lzd_bit(&d, pr + LZ_G0 + state)) {
                if (!lzd_bit(&d, pr + LZ_REP0LONG + state * 16 + ps)) {
                    state = lz_after_short(state);
                    if ((uint64_t)r0 >= at || (uint64_t)r0 >= dict) return free(pr), -1;
                    out[at] = out[at - r0 - 1]; at++;
                    continue;
                }
            } else {
                uint32_t t;
                if (!lzd_bit(&d, pr + LZ_G1 + state)) t = r1;
                else { if (!lzd_bit(&d, pr + LZ_G2 + state)) t = r2; else { t = r3; r3 = r2; } r2 = r1; }
                r1 = r0; r0 = t;
            }
            l = lzd_len(&d, pr + LZ_REPLEN, ps);
            state = lz_after_rep(state);
        } else {
            r3 = r2; r2 = r1; r1 = r0;
            l = lzd_len(&d, pr + LZ_LEN, ps);
            state = lz_after_match(state);
            unsigned ls = l < 3 ? l : 3, slot = lzd_tree(&d, pr + LZ_SLOT + ls * 64, 6);
            uint32_t dist = slot;
            if (slot >= 4) {
                unsigned fb = (slot >> 1) - 1;
                dist = (2 | (slot & 1)) << fb;
                if (slot < 14) dist += lzd_rtree(&d, pr + LZ_SPEC + dist - slot - 1, fb);
                else {
                    uint32_t x = 0;
                    for (unsigned k = 0; k < fb - 4; k++) {
                        d.range >>= 1; d.code -= d.range;
                        uint32_t t = 0 - (d.code >> 31);
                        d.code += d.range & t; x = x << 1 | (t + 1);
                        lzd_norm(&d);
                    }
                    dist += x << 4;
                    dist += lzd_rtree(&d, pr + LZ_ALIGN, 4);
                }
            }
            r0 = dist;
        }
        l += LZ_MIN;
        if ((uint64_t)r0 >= at || (uint64_t)r0 >= dict || l > n - at) return free(pr), -1;     /* before the start, beyond the dictionary, or past the end */
        for (unsigned k = 0; k < l; k++, at++) out[at] = out[at - r0 - 1];
    }
    free(pr);
    return d.bad || at != n || d.at != len || d.code ? -1 : 0;
}


enum { MOTION = 0x18, TOKENS = 0x19, SYMBOLS = 0x1A, SIZES = 0x1B, FILTER = 0x1C, GREEN = 0x1D, TIMES = 0x1E, FIRST = 0x1F, RADIX = 0x22 };

typedef struct { uint8_t op, out, a, x; uint32_t arg; } Ins;
typedef struct { Ins *ins; uint32_t n, ns, ng, lw; uint8_t groups[256]; } Prog;
typedef struct {
    V5cCol c;
    uint32_t *plist; uint64_t end;                    /* end: rows covered by its partitions so far, while the table is read */
    int has; uint64_t cs, ce, ccap; uint8_t *cd;      /* the chunk decoded last: rows [cs, ce) */
} Col;
typedef struct {
    uint32_t *cols, ncols;
    uint64_t first, rows, off, len, blobs, table_end;
    uint32_t chunk, grain, levels, chunks, ow, su, flags, group, nprog, plist, rowmap, table, entry;
    const uint8_t *sha; Prog *progs;
    int loaded; const uint8_t *t; uint64_t *firsts, *start; uint8_t *prog;
} Part;
typedef struct {
    uint64_t off, stored, raw; uint32_t kind, packing, earlier, depth; const uint8_t *sha;
    int loaded; V5cBuf bytes;
    uint32_t vw, vn; const uint8_t *vals;              /* kind 1 */
    const uint8_t *ctx;                                 /* kind 4: 256 x 256 u16 */
    V5cArchive *arc; V5cAtoms atoms; V5cWave wave; V5cWords words; V5cSizes sizes;
} Model;

typedef struct { uint64_t id, space, cols, rows; const uint8_t *name; uint64_t name_len; } V5cTable;
struct V5cFile {
    int fd; const uint8_t *mem; uint8_t *owned; uint64_t base, size;
    V5cArena keep, tmp;
    int profile, knows;
    uint64_t rows, dstart; uint32_t content, nc, ns, np, nm, cluster, order;
    uint8_t data_sha[32]; int ver; uint64_t area[2];      /* version of the footer; where the programs lie, and their length */
    Col *cols; uint64_t (*spaces)[3];
    V5cTable *tables; uint32_t ntables;                  /* of a file with a table list (19.2.3), else 0 */
    V5cBuf part[7]; int have[7];
    Part *parts; Model *models;
    ZSTD_DCtx *dctx;
};

/* ------------------------------------------------------------------ bytes of the file */

static V5cBuf at(V5cCtx *c, V5cFile *f, uint64_t off, uint64_t n) {
    NEED(c, off <= f->size && n <= f->size - off, "truncated file");
    if (f->mem) return (V5cBuf){f->mem + off, n};
    uint8_t *p = (uint8_t *)v5c_alloc(c, n);
    for (uint64_t got = 0; got < n;) {
        int64_t r = v5c_pread(f->fd, p + got, n - got > (1u << 30) ? (1u << 30) : (size_t)(n - got), f->base + off + got);
        NEED(c, r > 0, "truncated file");
        got += (uint64_t)r;
    }
    return (V5cBuf){p, n};
}
static V5cBuf sub(V5cBuf b, uint64_t from, uint64_t to) {      /* b[from:to] as Python slices it */
    if (to > b.n) to = b.n;
    if (from > to) from = to;
    return (V5cBuf){b.p + from, to - from};
}
static int digest_is(const uint8_t *p, uint64_t n, const uint8_t *want) {
    if (V5C_NOSUMS) return 1;
    uint8_t d[32];
    v5c_sha256(p, n, d);
    return !memcmp(d, want, 32);
}
static uint32_t widen(uint64_t v, unsigned w) {
    if (w == 1 || (v >= 0xC0004000u && v <= 0xC0004012u)) return (uint32_t)v;
    unsigned low = 8 * w - 4;
    if (w < 8 && !(v & ((1ull << low) - 16))) return (uint32_t)((v >> low) << 4 | (v & 15));
    return 0;
}
static uint64_t mul_sat(uint64_t a, uint64_t b) { unsigned __int128 r = (unsigned __int128)a * b; return r >> 64 ? UINT64_MAX : (uint64_t)r; }

/* ------------------------------------------------------------------ metadata parts 5 and 6 */

static int has_table(const V5cFile *f, uint64_t id) { for (uint32_t t = 0; t < f->ntables; t++) if (f->tables[t].id == id) return 1; return 0; }
/* the table list, and the blocks of names and row spaces that belong to it -> bytes of the names in front of those of the columns */
static uint64_t check_tables(V5cCtx *c, V5cFile *f, V5cBuf list, uint64_t idw, V5cBuf names) {
    const uint64_t n = v5c_le(list.p + 4, 4), next = v5c_le(list.p + 8, 4);
    uint64_t pos = 4, cols = 0, rows = 0, s = 0;
    f->tables = (V5cTable *)v5c_zalloc(c, n * sizeof *f->tables);
    NEED(c, names.n >= 4 && !memcmp(names.p, "TNM5", 4), "bad table names");
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t *x = list.p + 12 + (idw + 20) * i;
        V5cTable *t = &f->tables[i];
        t->id = v5c_le(x, (unsigned)idw); t->name_len = v5c_le(x + idw, 2); t->space = v5c_le(x + idw + 4, 4); t->cols = v5c_le(x + idw + 8, 4); t->rows = v5c_le(x + idw + 12, 8);
        NEED(c, x[idw + 2] <= 3 && !x[idw + 3] && t->id < next && t->id < 0xFFFFFF && (!i || t->id > f->tables[i - 1].id), "bad table list");
        NEED(c, t->cols && t->cols <= f->nc && t->rows <= 1ull << 48, "bad table list");
        for (; s < f->ns && f->spaces[s][0] != NONE; s++) {}
        NEED(c, s < f->ns && t->space == s && f->spaces[s][1] == t->rows, "a table without its row space");
        s++; cols += t->cols; rows += t->rows;
        V5cBuf nm = sub(names, pos + idw, pos + idw + t->name_len);
        NEED(c, nm.n == t->name_len && nm.n && nm.n <= 1000 && v5c_num(c, names, pos, (unsigned)idw) == t->id, "bad table names");
        for (uint64_t k = 0; k < nm.n; k++) NEED(c, nm.p[k] >= 32 && nm.p[k] != 127, "bad table names");
        for (uint64_t k = 0; k < i; k++) NEED(c, f->tables[k].name_len != nm.n || memcmp(f->tables[k].name, nm.p, nm.n), "two tables have the same name");
        t->name = nm.p; pos += idw + nm.n;
    }
    for (; s < f->ns; s++) NEED(c, f->spaces[s][0] != NONE, "a row space without a table");
    NEED(c, cols == f->nc && rows == f->rows && rows <= 1ull << 48, "the table list does not have every column and row");
    NEED(c, pos + 4 <= names.n && !memcmp(names.p + pos, "tnm5", 4), "bad table names");
    f->ntables = (uint32_t)n;
    return pos + 4;
}
/* the number in the list of the table at whose space the chain of parents of this one ends */
static uint32_t table_at(const V5cFile *f, uint64_t space) {
    while (f->spaces[space][0] != NONE) space = f->spaces[space][0];
    uint32_t t = 0;
    while (f->tables[t].space != space) t++;
    return t;
}
static void check_tree(V5cCtx *c, V5cFile *f, V5cBuf b) {
    NEED(c, b.n >= 16 && !memcmp(b.p, "PTH5", 4), "bad path tree");
    uint64_t n = v5c_le(b.p + 4, 4), e = v5c_le(b.p + 8, 4), heap = v5c_le(b.p + 12, 4);
    NEED(c, b.n == 16 + 16 * n + 32 * e + heap, "bad path tree");
    uint8_t *kind = (uint8_t *)v5c_alloc(c, n ? n : 1), *seen = (uint8_t *)v5c_zalloc(c, f->nc);
    uint32_t *root = (uint32_t *)v5c_alloc(c, 4 * (n ? n : 1));
    uint64_t pos = 0, paths = 0, wanted = 0;
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t *x = b.p + 16 + 16 * i;
        uint32_t up_ = (uint32_t)v5c_le(x, 4), col = (uint32_t)v5c_le(x + 4, 4), off = (uint32_t)v5c_le(x + 8, 4), ln = (uint32_t)v5c_le(x + 12, 2), k = x[14], z = x[15];
        NEED(c, k <= 2 && !z && off == pos && (k == 1) == (ln > 0), "bad path tree");
        NEED(c, k == 0 ? up_ == NONE : up_ < i && kind[up_] != 2, "bad path tree");
        NEED(c, k == 1 ? col == NONE : col < f->nc && !seen[col], "bad path tree");
        uint32_t r = k ? root[up_] : col;
        if (k == 0) NEED(c, f->cols[col].c.dtype == 0xEA || f->cols[col].c.dtype == 0xEB, "bad path tree");
        else if (k == 2) NEED(c, f->cols[col].c.role == 6 && f->cols[col].c.parent == r, "bad path tree");
        if (k != 1) seen[col] = 1;
        if (k == 2) paths++;
        kind[i] = (uint8_t)k; root[i] = r;
        pos += ln;
    }
    for (uint32_t i = 0; i < f->nc; i++) wanted += f->cols[i].c.role == 6;
    NEED(c, paths == wanted, "bad path tree");
    uint64_t last = 1;
    for (uint64_t i = 0; i < e; i++) {
        const uint8_t *x = b.p + 16 + 16 * n + 32 * i;
        uint64_t no = v5c_le(x, 4), k = x[4], off = v5c_le(x + 24, 4), ln = v5c_le(x + 28, 4);
        NEED(c, no >= last && k >= 1 && k <= 3 && (f->ntables ? has_table(f, v5c_le(x + 5, 3)) : !v5c_le(x + 5, 3)) && off == pos && ln, "bad path tree");
        last = no; pos += ln;
    }
    NEED(c, pos == heap, "bad path tree");
}

static void check_records(V5cCtx *c, V5cFile *f, V5cBuf b) {
    NEED(c, b.n >= 16 && !memcmp(b.p, "XTN5", 4), "bad extension records");
    uint64_t n = v5c_le(b.p + 4, 4), heap = v5c_le(b.p + 8, 4), z = v5c_le(b.p + 12, 4), pos = 0;
    NEED(c, n && !z && b.n == 16 + 24 * n + heap, "bad extension records");
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t *x = b.p + 16 + 24 * i;
        uint64_t col = v5c_le(x, 4), flags = v5c_le(x + 4, 4), no = v5c_le(x + 8, 4), nl = v5c_le(x + 12, 4), dof = v5c_le(x + 16, 4), dl = v5c_le(x + 20, 4);
        const int whole = f->ntables && (flags & 4);                  /* of a table, not of a column */
        NEED(c, whole ? has_table(f, col) : col == NONE ? !f->ntables : col < f->nc && f->cols[col].c.parent == NONE && !f->cols[col].c.role, "bad extension records");
        NEED(c, (whole ? flags - 4 : flags) <= 3 && nl >= 1 && nl <= 255 && no == pos && dof == pos + nl && pos + nl + dl <= heap, "bad extension records");
        NEED(c, !(flags & 1) || f->knows, "the file needs an extension this reader does not know");
        pos += nl + dl;
    }
    NEED(c, pos == heap, "bad extension records");
}

/* ------------------------------------------------------------------ programs */

static uint64_t nodes_n(uint64_t chunks, unsigned k) { uint64_t d = 1; for (unsigned i = 0; i < k; i++) d *= 256; return v5c_up(chunks, d) / d; }

static int is_w(uint64_t v) { return v == 1 || v == 2 || v == 4 || v == 8; }
static int is_124(uint64_t v) { return v == 1 || v == 2 || v == 4; }

static void program(V5cCtx *c, V5cFile *f, Part *p, V5cBuf b, Prog *g) {
    NEED(c, b.n >= 16, "bad program");
    uint32_t n = b.p[0], ns = b.p[1], ng = b.p[2], lw = b.p[3];
    uint64_t head = v5c_up(4 + ng, 8);
    int ok = n && ng >= 1 && ng <= p->ncols && is_124(lw) && b.n == head + 8ull * n && v5c_zero(b.p + 4 + ng, head - 4 - ng);
    for (uint32_t k = 0; ok && k < ng; k++) ok = k ? b.p[4 + k] > b.p[3 + k] : 1;
    ok = ok && b.p[4] == 0 && b.p[4 + ng - 1] < (ns > 1 ? ns : 1);
    NEED(c, ok, "bad program header");
    g->n = n; g->ns = ns; g->ng = ng; g->lw = lw;
    memcpy(g->groups, b.p + 4, ng);
    g->ins = (Ins *)v5c_alloc(c, sizeof *g->ins * n);
    uint8_t done[257] = {0};
    uint32_t loads = 0, given = 0;
    uint32_t *gl = (uint32_t *)v5c_alloc(c, 4 * n);
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *q = b.p + head + 8 * i;
        Ins x = {q[0], q[1], q[2], q[3], (uint32_t)v5c_le(q + 4, 4)};
        g->ins[i] = x;
        unsigned op = x.op, a = x.a, xx = x.x; uint64_t arg = x.arg;
        int kind = 0; uint64_t marg = arg;
        unsigned reads[4]; unsigned nr = 1; reads[0] = a;
        unsigned lo = 0, hi = 0;                       /* a range of registers that is read */
        switch (op) {
        case 0: ok = !(a || xx || arg); nr = 0; loads++; break;
        case 1: ok = !xx; if (arg) { kind = 3; marg = arg - 1; } break;
        case 2: ok = xx >= 2 && xx <= 8 && !arg; nr = 0; lo = a; hi = a + xx; break;
        case 3: ok = is_w(arg); reads[1] = xx; nr = 2; break;
        case 4: ok = is_w(arg & 255) && is_w(arg >> 8 & 255) && (arg >> 8 & 255) <= (arg & 255) && arg < (1u << 17); reads[1] = xx; nr = 2; break;
        case 5: ok = is_124(xx); kind = 1; break;
        case 6: ok = !(a || xx) && arg < 256; nr = 0; break;
        case 7: ok = !(xx || arg); break;
        case 8: ok = is_w(arg & 255) && is_124(arg >> 8); reads[1] = xx; nr = 2; break;
        case 9: ok = is_w(arg) && xx > 0 && xx <= 8 * arg; break;
        case 0x0C: case 0x0D: ok = !(xx || arg); break;
        case 0x11: ok = !xx; if (arg) { kind = 7; marg = arg - 1; } break;
        case 0x0A: ok = is_w(arg & 255) && is_124(arg >> 8); reads[1] = xx; nr = 2; break;
        case 0x0B: ok = !xx && arg < (1u << 24) && is_124(arg & 255) && is_124(arg >> 8 & 255) && is_124(arg >> 16 & 255); nr = 0; lo = a; hi = a + 4; break;
        case 0x0F: ok = !xx && arg < 256; break;
        case 0x21: ok = !xx && arg >= 12 && arg <= 21; break;
        case 0x20: ok = !xx && (arg & 255) >= 12 && (arg & 255) <= 26 && (arg >> 8 & 15) + (arg >> 12 & 15) <= 4 && (arg >> 16) <= 4; break;
        case 0x12: ok = 1; kind = 8; reads[1] = xx; nr = 2; break;
        case 0x13: ok = is_w(arg & 255) && is_w(arg >> 8 & 255) && (arg >> 8 & 255) <= (arg & 255) && (arg >> 16); reads[1] = xx; nr = 2; break;
        case 0x14: ok = !xx; kind = 9; break;
        case 0x15: ok = is_w(arg); reads[1] = xx; reads[2] = xx + 1; nr = 3; break;
        case 0x17: ok = !arg; reads[1] = xx; nr = 2; break;
        case MOTION: ok = !(arg >> 30) && (arg & 8191) && (arg >> 13 & 8191); reads[1] = xx; nr = 2; break;
        case TOKENS: ok = xx == 1 || xx == 2; kind = 10; break;
        case SYMBOLS: ok = !xx; kind = 10; break;
        case SIZES: ok = !xx; kind = 11; break;
        case FILTER: ok = 1; reads[1] = xx; nr = 2; break;
        case TIMES: ok = is_w(arg & 255) && is_w(arg >> 8) && (arg >> 8) <= (arg & 255); reads[1] = xx; nr = 2; break;
        case RADIX: ok = !xx && is_w(arg); break;
        case FIRST: ok = is_w(arg); reads[1] = xx; nr = 2; break;
        case GREEN: ok = !xx && ((arg & 255) == 1 || (arg & 255) == 2) && (arg >> 8 == 3 || arg >> 8 == 4); break;
        case 0x0E: ok = !xx; kind = 4; break;
        case 0x10: ok = (xx & 15) >= 1 && (xx & 15) <= 4 && (xx >> 4) && is_w(arg & 255) && (arg >> 8); break;
        case 0x16: ok = xx <= 18 && (arg == 4 || arg == 8); break;
        case 0xFF: {
            int in = 0, twice = 0;
            for (uint32_t k = 0; k < p->ncols; k++) in |= p->cols[k] == arg;
            for (uint32_t k = 0; k < given; k++) twice |= gl[k] == arg;
            ok = !(x.out || xx) && in && !twice;
            gl[given++] = (uint32_t)arg;
            break;
        }
        default: v5c_fail(c, "unknown decoder instruction");
        }
        for (unsigned k = 0; k < nr; k++) ok = ok && reads[k] < 256 && done[reads[k]];
        for (unsigned k = lo; k < hi; k++) ok = ok && k < 256 && done[k];
        ok = ok && (!kind || (marg < f->nm && f->models[marg].kind == (uint32_t)kind));
        NEED(c, ok, "bad decoder instruction");
        NEED(c, LEVEL(op) <= f->profile, "the file uses decoders above this profile");
        for (uint32_t k = 0; k < p->ncols; k++) NEED(c, !(STAGE(op) & ~(uint32_t)f->cols[p->cols[k]].c.stages), "a program uses a stage that its column does not name");
        if (op != 0xFF) { NEED(c, !done[x.out], "a register is written twice"); done[x.out] = 1; }
    }
    NEED(c, loads == ns && given == p->ncols, "a program does not use its streams or does not give every column");
}

/* ------------------------------------------------------------------ open */

/* the number of the bit in bytes 56..87 for a type of 19.3, -1: it has none. set: the column has settings */
static int v5c_type_bit(uint32_t d, int set) {
    static const int8_t special[18] = {13, 14, 15, 17, 18, 19, 16, 11, 12, 23, 24, 27, 21, 20, 22, 28, 6, 7}, family[16] = {-1, -1, -1, 3, 1, 0, 2, 4, 8, 10, 5, 9, -1, -1, -1, -1};
    if (d >= 0xC0004000u) return d <= 0xC0004012u ? 26 : -1;
    if (d >= 0xE1 && d <= 0xF2) return special[d - 0xE1];
    if (d == 0xF3) return 32;
    if (d == 0x99) return 8;
    if (d == 0x43 && set) return 25;
    return d < 0x100 ? family[d >> 4] : -1;
}
static void open_file(V5cCtx *c, V5cFile *f) {
    uint64_t size = f->size;
    NEED(c, size >= 72, "truncated file");
    V5cBuf ft = at(c, f, size - 72, 72);
    NEED(c, !memcmp(ft.p + 64, "FLCVFCLV", 8) && !memcmp(ft.p, "VCLF", 4) && (V5C_NOSUMS || v5c_crc32(0, ft.p, 60) == v5c_le(ft.p + 60, 4)), "bad footer");
    uint64_t ver = v5c_le(ft.p + 4, 2), z = v5c_le(ft.p + 6, 2), total = v5c_le(ft.p + 8, 8), hlen = v5c_le(ft.p + 16, 8), dstart = v5c_le(ft.p + 24, 8), dend = v5c_le(ft.p + 32, 8);
    uint64_t moff = v5c_le(ft.p + 40, 8), mlen = v5c_le(ft.p + 48, 8), mcrc = v5c_le(ft.p + 56, 4);
    NEED(c, (ver == 5 || ver == 6) && !z, "not a version 5 or 6 file");
    f->ver = (int)ver;
    NEED(c, total == size && !(hlen % 8) && hlen >= V5C_PREFIX + 224 && hlen <= 64 * MB && hlen + 72 <= dstart && dstart <= dend && dend == moff && !(dstart % 64) && !(moff % 8) && moff <= size - 72 &&
         mlen == size - 72 - moff && mlen >= 40 && !(mlen % 8), "bad extents");
    const uint64_t whole = hlen;
    V5cBuf h = at(c, f, 0, hlen), lft = at(c, f, hlen, 72), m = at(c, f, moff, mlen);
    const uint8_t *pre = h.p;
    NEED(c, !memcmp(lft.p, ft.p, 72), "leading footer mismatch");
    NEED(c, v5c_hdr_prefix_ok(pre), "bad header");
    NEED(c, !(pre[50] & 3), "the file is encrypted");
    NEED(c, !(pre[50] & (32 | 64)), "bad header: a database file or a log has no image at its start");
    const uint32_t B = v5c_hdr_at(pre);
    NEED(c, B == V5C_PREFIX || (!f->base && hlen >= B + 224), "bad header");
    NEED(c, v5c_ident_ok(pre), "bad header: a uid of zeros, or something behind it");
    NEED(c, v5c_id_ok(pre, 1), "damaged partition id");
    NEED(c, v5c_le(pre + B, 8) == whole && v5c_le(pre + B + 8, 8) == size, "bad header");
    {
        uint8_t *own = (uint8_t *)v5c_alloc(c, hlen);
        memcpy(own, pre, hlen);
        v5c_hdr_blank(own, hlen);
        NEED(c, digest_is(own, hlen, pre + 112), "header digest mismatch");
    }
    h.p += B - 144; h.n -= B - 144; hlen -= B - 144;                 /* below, the fixed body stands at 192 and the tables at 344 */
    NEED(c, digest_is(m.p, mlen, h.p + 312) && (V5C_NOSUMS || v5c_crc32(0, m.p, mlen) == mcrc), "master digest mismatch");
    f->dstart = dstart;
    memcpy(f->data_sha, pre + B + 16, 32);
    uint64_t nc = v5c_le(h.p + 192, 8); unsigned magic = h.p[208], pm = h.p[209], most = h.p[211];
    f->rows = v5c_le(h.p + 200, 8); f->content = h.p[210];
    if (v5c_grows(pre)) NEED(c, v5c_zero(pre + 88, 24) && v5c_zero(pre + 144, 112), "bad header: a file that grows gives no size");
    else NEED(c, v5c_le(pre + 96, 8) == f->rows && !memcmp(pre + 144, h.p + 280, 32) && !memcmp(pre + 176, pre + B + 16, 32), "bad header: prefix and image differ");
    uint64_t cb = v5c_le(h.p + 212, 4), pb = v5c_le(h.p + 216, 4), np_ = v5c_le(h.p + 220, 4);
    unsigned iw = 1u << (magic >> 2 & 3), nw = 1u << (magic >> 4 & 3), dw = 1u << (magic >> 6 & 3), pw = 1u << (pm & 3);
    NEED(c, nc && nc <= MB && (magic & 3) == 2 && pm < 4 && f->content < 4 && most >= 1 && most <= 9 && h.p[224] == 0 && h.p[225] == 0x5C && h.p[261] <= 1 && h.p[262] <= 2 && !h.p[263] && (h.p[261] || !h.p[262]), "bad header");
    NEED(c, v5c_le(h.p + 264, 8) == whole && v5c_le(h.p + 272, 8) == dstart - whole - 72, "bad header");
    V5cBuf many = {0};                                               /* the table list, in front of the column table */
    const uint64_t idw = h.p[261] ? 1u << h.p[262] : 0;
    if (idw) {
        NEED(c, h.n >= 356 && !memcmp(h.p + 344, "TTB5", 4) && !f->content, "bad table list");
        const uint64_t tn = v5c_le(h.p + 348, 4);
        NEED(c, tn && tn <= nc, "bad table list");
        many = sub(h, 344, 344 + 16 + tn * (idw + 20));
        NEED(c, many.n == 16 + tn * (idw + 20) && !memcmp(many.p + many.n - 4, "ttb5", 4), "bad table list");
        h.p += many.n; h.n -= many.n; hlen -= many.n;                /* what follows stands as in a file without one, but h below 344 does not */
    }
    uint64_t e = idw + iw + nw + dw;
    V5cBuf ct = sub(h, 344, 344 + cb), stages = sub(h, 344 + cb, 344 + cb + nc), pt = sub(h, 344 + cb + nc, 344 + cb + nc + pb);
    NEED(c, cb == nc * e + 8 && pt.n == pb && pb >= 8 && ct.n >= 8 && !memcmp(ct.p, "CTB5", 4) && !memcmp(ct.p + ct.n - 4, "ctb5", 4) && !memcmp(pt.p, "PTB5", 4) &&
         !memcmp(pt.p + pb - 4, "ptb5", 4), "bad table markers");
    NEED(c, hlen + many.n == v5c_up(many.n + 344 + cb + nc + pb, 8) && v5c_zero(h.p + 344 + cb + nc + pb, hlen - (344 + cb + nc + pb)), "bad header length");
    h.p -= many.n; h.n += many.n;

    V5cBuf md = at(c, f, whole + 72, dstart - whole - 72);
    NEED(c, digest_is(md.p, md.n, h.p + 280), "metadata digest mismatch");
    NEED(c, md.n >= 16 && !memcmp(md.p, "META", 4) && v5c_le(md.p + 4, 2) == 2 && !v5c_le(md.p + 12, 4), "bad metadata");
    uint64_t k = v5c_le(md.p + 6, 2), pos = 16 + 32 * k, last = 0;
    NEED(c, k >= 3 && k <= 6 && (V5C_NOSUMS || (pos <= md.n && v5c_crc32(v5c_crc32(0, md.p, 8), md.p + 16, pos - 16) == v5c_le(md.p + 8, 4))), "metadata CRC mismatch");
    NEED(c, pos <= md.n, "truncated structure");
    for (uint64_t j = 0; j < k; j++) {
        const uint8_t *d = md.p + 16 + 32 * j;
        uint64_t ident = v5c_le(d, 4), o = v5c_le(d + 8, 8), n = v5c_le(d + 16, 8);
        NEED(c, last < ident && ident <= 6 && !v5c_le(d + 4, 4) && !v5c_le(d + 28, 4) && o == pos && n <= md.n - o && (V5C_NOSUMS || v5c_crc32(0, md.p + o, n) == v5c_le(d + 24, 4)),
             "bad metadata directory");
        f->part[ident] = (V5cBuf){md.p + o, n}; f->have[ident] = 1; last = ident; pos = v5c_up(o + n, 8);
        NEED(c, v5c_zero(md.p + o + n, (pos < md.n ? pos : md.n) - (o + n)), "bad metadata padding");
    }
    NEED(c, f->have[1] && f->have[2] && f->have[3] && (pos > md.n || md.n - pos < 64) && (pos > md.n || v5c_zero(md.p + pos, md.n - pos)), "missing or unknown metadata part");
    V5cBuf names = f->part[1], cm = f->part[2], sp = f->part[3];
    NEED(c, sp.n && sp.n % 24 == 0, "bad row spaces");
    f->ns = (uint32_t)(sp.n / 24 > 0xFFFFFFFFu ? 0xFFFFFFFFu : sp.n / 24);
    f->spaces = (uint64_t(*)[3])v5c_alloc(c, 24 * (sp.n / 24));
    for (uint64_t s = 0; s < sp.n / 24; s++) {
        const uint8_t *x = sp.p + 24 * s;
        uint64_t i = v5c_le(x, 4), parent = v5c_le(x + 4, 4), rows = v5c_le(x + 8, 8), ends = v5c_le(x + 16, 4), zz = v5c_le(x + 20, 4);
        NEED(c, i == s && !zz && (parent == NONE ? ends == NONE && (idw || (!s && rows == f->rows)) : parent < s) && (ends == NONE || ends < nc), "bad row space");
        f->spaces[s][0] = parent; f->spaces[s][1] = rows; f->spaces[s][2] = ends;
    }
    f->nc = (uint32_t)nc;
    if (idw) names = sub(names, check_tables(c, f, many, idw, names), names.n);
    NEED(c, names.n >= 4 && !memcmp(names.p, "CNM5", 4) && !memcmp(names.p + names.n - 4, "cnm5", 4), "bad names");
    f->cols = (Col *)v5c_zalloc(c, sizeof *f->cols * nc);
    uint64_t pos2 = 4, table_no = 0, table_has = 0; uint8_t any = 0;
    for (uint64_t i = 0; i < nc; i++) {
        uint64_t o = 4 + i * e + idw, ln = v5c_num(c, ct, o + iw, nw);
        uint32_t dtype = widen(v5c_num(c, ct, o + iw + nw, dw), dw);
        NEED(c, v5c_num(c, ct, o, iw) == i && v5c_num(c, names, pos2, iw) == i && ln > 0 && ln < 65536, "bad column entry");
        NEED(c, WIDTH(dtype) || dtype == 0x80 || dtype == 0x90 || dtype == 0x99 || (dtype >= 0xE1 && dtype <= 0xF3) || (dtype >= 0xA1 && dtype <= 0xA3) || (dtype >= 0xA8 && dtype <= 0xB3) || (dtype >= 0xC0004000u && dtype <= 0xC0004012u), "bad column entry");
        V5cBuf name = sub(names, pos2 + iw, pos2 + iw + ln);
        pos2 += iw + ln;
        NEED(c, 40 * i + 40 <= cm.n, "truncated structure");
        const uint8_t *x = cm.p + 40 * i;
        uint64_t ident = v5c_le(x, 4), parent = v5c_le(x + 4, 4), space = v5c_le(x + 8, 4), elem = v5c_le(x + 12, 4), nulls = v5c_le(x + 24, 8), xo = v5c_le(x + 32, 4), xl = v5c_le(x + 36, 4);
        unsigned role = x[16], rank = x[17], quality = x[18], order = x[19];
        NEED(c, (dtype != 0x90 && dtype != 0x99 && dtype != 0xF1 && dtype != 0xF3 && dtype != 0xEA && dtype != 0xEB) || !elem, "a text column with numbers of its own");
        NEED(c, ident == i && (parent == NONE || parent < i) && space < sp.n / 24 && (!elem || WIDTH((uint32_t)elem)) && (role <= 33 || role == 37 || (role >= 47 && role <= 80)) && rank <= 8 && quality <= 5 && order <= 2 &&
             xo + xl <= cm.n && (!xl || xo >= 40 * nc) && xl >= 4ull * rank, "bad column metadata");
        V5cCol *q = &f->cols[i].c;
        uint64_t width = WIDTH((uint32_t)elem), rows = f->spaces[space][1];
        for (unsigned d = 0; d < rank; d++) { width = mul_sat(width, v5c_le(cm.p + xo + 4 * d, 4)); NEED(c, width <= 1ull << 40, "a row is too large"); }
        NEED(c, nulls <= rows, "bad null count");
        q->name = name.p; q->name_len = (uint32_t)name.n; q->extra = cm.p + xo; q->extra_len = (uint32_t)xl; q->rows = rows; q->width = width; q->nulls = nulls;
        q->dtype = dtype; q->elem = (uint32_t)elem; q->parent = (uint32_t)parent; q->space = (uint32_t)space; q->role = (uint8_t)role; q->rank = (uint8_t)rank;
        q->quality = (uint8_t)quality; q->order = (uint8_t)order; q->stages = stages.p[i]; memcpy(&q->target, x + 20, 4);
        any |= stages.p[i];
        if (idw) {                                                   /* the columns of a table lie together, and all of them hang on its row space */
            if (table_has == f->tables[table_no].cols) { table_no++; table_has = 0; }
            table_has++;
            NEED(c, v5c_num(c, ct, o - idw, (unsigned)idw) == f->tables[table_no].id && table_at(f, space) == table_no && (parent == NONE || table_at(f, f->cols[parent].c.space) == table_no), "a column of another table");
        }
    }
    NEED(c, pos2 == names.n - 4, "bad names");
    NEED(c, any == h.p[260], "bad stage flags");
    {                                                                /* the types that the prefix names: all that are there */
        uint64_t top = 0; int named = 1;
        for (uint64_t i = 0; i < nc; i++) {
            const V5cCol *q = &f->cols[i].c;
            const int t = q->role == 0 || q->role == 6 ? v5c_type_bit(q->dtype, q->extra_len > 4u * q->rank) : -1;
            named = named && (t < 0 || (pre[56 + t / 8] >> (t % 8) & 1));
            top += q->parent == NONE && !q->role;
        }
        NEED(c, named, "a type is in the file that its header does not name");
        NEED(c, v5c_grows(pre) || v5c_le(pre + 104, 8) == top, "bad header: the number of columns");
    }
    f->cluster = f->order = NONE;
    for (uint32_t s = 0; idw && s < f->ns; s++) NEED(c, f->spaces[s][2] == NONE || table_at(f, f->cols[f->spaces[s][2]].c.space) == table_at(f, s), "bad row space");
    if (f->have[4] && idw) {
        NEED(c, f->part[4].n && !(f->part[4].n % 8), "bad row metadata");
        for (uint64_t i = 0, last_t = 0; i < f->part[4].n; i += 8) {
            const uint64_t by = v5c_le(f->part[4].p + i, 4), o = v5c_le(f->part[4].p + i + 4, 4);
            NEED(c, by < nc && o < nc && f->cols[o].c.role == 9 && f->cols[o].c.width == 8 && f->cols[o].c.space == f->cols[by].c.space && f->spaces[f->cols[o].c.space][0] == NONE, "bad row metadata");
            const uint64_t t = table_at(f, f->cols[o].c.space);
            NEED(c, t >= last_t, "bad row metadata");
            last_t = t + 1;
        }
    } else if (f->have[4]) {
        NEED(c, f->part[4].n == 8, "bad row metadata");
        f->cluster = (uint32_t)v5c_le(f->part[4].p, 4); f->order = (uint32_t)v5c_le(f->part[4].p + 4, 4);
        NEED(c, f->cluster < nc && f->order < nc && f->cols[f->order].c.role == 9 && f->cols[f->order].c.width == 8 && !f->cols[f->order].c.space, "bad row metadata");
    }
    if (f->have[5]) check_tree(c, f, f->part[5]);
    if (f->have[6]) check_records(c, f, f->part[6]);

    uint64_t mp = v5c_le(m.p + 4, 4), nm = v5c_le(m.p + 8, 4), pcrc = v5c_le(m.p + 12, 4), pa = v5c_le(m.p + 16, 8), pl = v5c_le(m.p + 24, 8), tail = 32 + 80 * np_ + 64 * nm;
    int ok = !memcmp(m.p, "MST5", 4) && mp == np_ && mlen == v5c_up(36 + 80 * np_ + 64 * nm, 8);
    ok = ok && !memcmp(m.p + tail, "mst5", 4) && v5c_zero(m.p + tail + 4, mlen - tail - 4);
    NEED(c, ok, "bad master table");
    f->area[0] = pa; f->area[1] = pl;
    f->np = (uint32_t)np_; f->nm = (uint32_t)nm;
    f->parts = (Part *)v5c_zalloc(c, sizeof *f->parts * (np_ ? np_ : 1));
    f->models = (Model *)v5c_zalloc(c, sizeof *f->models * (nm ? nm : 1));
    uint64_t o = 4, deepest = 1; pos = dstart;
    for (uint64_t i = 0; i < np_; i++) {
        Part *p = &f->parts[i];
        NEED(c, v5c_num(c, pt, o, pw) == i, "bad partition entry");
        NEED(c, o + pw + 19 <= pt.n, "truncated structure");
        const uint8_t *x = pt.p + o + pw;
        p->first = v5c_le(x, 8); p->rows = v5c_le(x + 8, 8); p->chunk = x[16]; p->grain = x[17]; p->levels = x[18];
        o += pw + 19;
        uint64_t n = v5c_num(c, pt, o, iw);
        o += iw;
        if (n) {
            NEED(c, n <= (pt.n - o) / iw, "truncated structure");
            p->cols = (uint32_t *)v5c_alloc(c, 4 * n); p->ncols = (uint32_t)n;
            int good = 1;
            for (uint64_t j = 0; j < n; j++) {
                uint64_t id = v5c_le(pt.p + o + iw * j, iw);
                good = good && (!j || id > p->cols[j - 1]) && id < nc;
                p->cols[j] = (uint32_t)(id < nc ? id : 0);
            }
            o += iw * n;
            for (uint64_t j = 1; good && j < n; j++) good = f->cols[p->cols[j]].c.space == f->cols[p->cols[0]].c.space;
            NEED(c, good, "bad partition entry");
        } else {
            n = v5c_num(c, pt, o, pw);
            o += pw;
            NEED(c, n < i, "bad partition entry");
            p->cols = f->parts[n].cols; p->ncols = f->parts[n].ncols;
        }
        const uint8_t *r = m.p + 32 + 80 * i;
        p->off = v5c_le(r, 8); p->len = v5c_le(r + 8, 8); p->chunks = (uint32_t)v5c_le(r + 16, 4); p->ow = r[20] & 15; p->su = r[20] >> 4; p->flags = r[21];
        if (f->ver == 6) {                                              /* the upper bits: chunks in a leaf, no more than hold them all */
            p->group = p->flags >> 3; p->flags &= 7;
            NEED(c, !p->group || p->chunks > 1ull << (p->group - 1), "bad partition record");
        }
        p->nprog = (uint32_t)v5c_le(r + 22, 2); p->plist = (uint32_t)v5c_le(r + 24, 4); p->rowmap = (uint32_t)v5c_le(r + 32, 4); p->table = (uint32_t)v5c_le(r + 36, 4);
        p->blobs = v5c_le(r + 40, 8); p->sha = r + 48;
        uint64_t lv = v5c_le(r + 28, 4);
        int grain_ok = !p->grain || (p->grain >= 8 && p->grain <= 16 && !p->chunk);
        uint64_t grains = grain_ok && p->grain ? v5c_up(p->rows, 1ull << p->grain) >> p->grain : 0;
        NEED(c, p->rows > 0 && p->rows < (1ull << 32) && p->chunk < 32 && grain_ok && p->off == pos && !(p->len % 64) && pos <= dend && p->len <= dend - pos && p->ow >= 1 && p->ow <= 4 &&
             (p->su == 0 || p->su == 6) && p->flags < 8 && p->nprog >= 1 && p->nprog <= 256 && (p->nprog > 1) == !!(p->flags & 1) && !!p->grain == !!(p->flags & 2) &&
             (p->grain ? p->chunks >= 1 && p->chunks <= grains : p->chunks == ((p->rows - 1) >> p->chunk) + 1), "bad partition record");
        unsigned want = 2;
        while ((uint64_t)p->chunks > (1ull << (8 * (want - 1)))) want++;
        NEED(c, p->levels == want, "bad number of levels");
        if (want > deepest) deepest = want;
        uint64_t sect = 0;
        if (p->flags & 4) { sect = 8 + v5c_up(4ull * p->ncols, 8); for (unsigned q = 0; q + 1 < p->levels; q++) sect += 16ull * p->ncols * nodes_n(p->chunks, q); }
        uint64_t rm = p->grain ? v5c_up(v5c_up(grains, 256) / 256 * 260, 8) : 0;
        p->entry = p->ow + (p->flags & 1);
        p->table_end = p->table + v5c_up(p->chunks, 256) / 256 * 8 + (uint64_t)p->chunks * p->entry;
        NEED(c, lv == 0 && p->rowmap == sect && p->table == sect + rm && p->blobs == v5c_up(p->table_end, 64) && p->blobs <= p->len, "bad partition record");
        pos += p->len;
        for (uint32_t j = 0; j < p->ncols; j++) {
            Col *q = &f->cols[p->cols[j]];
            NEED(c, q->c.width && p->first == q->end, "the partitions of a column overlap or leave a gap");
            q->end = p->first + p->rows; q->c.parts++;
        }
    }
    NEED(c, o == pt.n - 4 && deepest == most, "bad partition table");
    for (uint32_t i = 0; i < nc; i++) {
        Col *q = &f->cols[i];
        NEED(c, !q->c.parts || q->end == q->c.rows, "the partitions of a column do not cover its rows");
        q->plist = (uint32_t *)v5c_alloc(c, 4ull * (q->c.parts ? q->c.parts : 1)); q->c.parts = 0;
    }
    for (uint32_t i = 0; i < np_; i++) for (uint32_t j = 0; j < f->parts[i].ncols; j++) { Col *q = &f->cols[f->parts[i].cols[j]]; q->plist[q->c.parts++] = i; }
    for (uint64_t i = 0; i < nm; i++) {
        const uint8_t *r = m.p + 32 + 80 * np_ + 64 * i;
        Model *q = &f->models[i];
        q->off = v5c_le(r, 8); q->stored = v5c_le(r + 8, 8); q->raw = v5c_le(r + 16, 8); q->kind = r[24]; q->packing = r[25]; q->earlier = (uint32_t)v5c_le(r + 28, 4); q->sha = r + 32;
        uint32_t kd = q->kind;
        NEED(c, q->off == pos && q->off <= dend && q->stored <= dend - q->off && q->raw > 0 && q->raw <= 64 * MB &&
             (kd == 1 || kd == 3 || kd == 4 || kd == 7 || kd == 8 || kd == 9 || kd == 10 || kd == 11) && q->packing < 3 && (q->packing != 2 || (kd == 1 && !q->earlier)) && (q->packing || q->raw == q->stored) && !v5c_le(r + 26, 2) &&
             q->earlier <= i && (q->packing || !q->earlier), "bad model record");
        q->depth = q->earlier ? f->models[q->earlier - 1].depth + 1 : 0;
        NEED(c, q->depth <= 4, "bad model record");
        NEED(c, !q->packing || f->profile, "the file uses decoders above this profile");
        pos += v5c_up(q->stored, 8);
    }
    NEED(c, pa == pos && pa <= dend && pl == dend - pa, "bad program area");
    V5cBuf area = at(c, f, pa, pl);
    NEED(c, V5C_NOSUMS || v5c_crc32(0, area.p, area.n) == pcrc, "program CRC mismatch");
    uint64_t used = 0;
    for (uint32_t i = 0; i < np_; i++) {
        Part *p = &f->parts[i];
        NEED(c, p->plist % 8 == 0 && p->plist <= used, "bad program list");
        uint64_t a = p->plist + v5c_up(2ull * p->nprog, 8);
        NEED(c, a <= pl && v5c_zero(area.p + p->plist + 2ull * p->nprog, a - p->plist - 2ull * p->nprog), "bad program list");
        p->progs = (Prog *)v5c_alloc(c, sizeof *p->progs * p->nprog);
        for (uint32_t j = 0; j < p->nprog; j++) {
            uint64_t n = v5c_le(area.p + p->plist + 2 * j, 2);
            NEED(c, n % 8 == 0 && a + n <= pl, "bad program list");
            program(c, f, p, (V5cBuf){area.p + a, n}, &p->progs[j]);
            a += n;
        }
        NEED(c, p->plist == used || a <= used, "bad program list");
        if (a > used) used = a;
    }
    NEED(c, used == pl, "bad program area");
}

static V5cFile *finish_open(V5cFile *f, int profile, char *err, size_t errlen) {
    f->knows = profile > 0 && (profile & V5C_KNOWS);
    f->profile = f->knows ? profile - V5C_KNOWS : profile;
    V5cCtx c; c.tmp = &f->tmp; c.work = 0;
    if (setjmp(c.jb)) {
        if (err && errlen) snprintf(err, errlen, "%s", c.msg);
        v5c_close(f);
        return NULL;
    }
    NEED(&c, f->profile >= 0 && f->profile <= 2, "profile must be 0, 1 or 2");
    f->dctx = ZSTD_createDCtx();
    NEED(&c, f->dctx != NULL, "out of memory");
    open_file(&c, f);
    v5c_move(&c, 0, &f->keep);
    return f;
}

static uint64_t v5c_fec_end_fd(int fd, uint64_t size) {
    if (size < 72) return size;
    uint8_t ftr[72];
    if (v5c_pread(fd, ftr, 72, size - 72) != 72) return size;
    if (memcmp(ftr, "FEC5", 4) || memcmp(ftr + 64, "CEFVCEFV", 8)) return size;
    uint16_t ver, flags; uint64_t fs, de, fl;
    memcpy(&ver, ftr + 4, 2); memcpy(&flags, ftr + 6, 2);
    memcpy(&fs, ftr + 8, 8); memcpy(&de, ftr + 16, 8); memcpy(&fl, ftr + 24, 8);
    if (ver != 1 || flags != 0 || fs % 8 || de > fs || fs > size || fl != size - fs || fl < 104) return size;
    return de;
}
static int v5c_same(const uint8_t *p, uint64_t n, const uint8_t *hash) { uint8_t h[32]; v5c_sha256(p, n, h); return V5C_NOSUMS || !memcmp(h, hash, 32); }
static int v5c_id_ok(const uint8_t *p, int holds) {
    if (!v5c_placed(p)) return 1;
    const uint8_t *id = p + (p[51] & 32 ? 320 : 288);
    return id[24] == holds && id[25] == 1 && (V5C_NOSUMS || v5c_crc32(0, id, 28) == v5c_le(id + 28, 4));
}
/* a file with one image and everything behind it: its prefix gives the size, and where the repair bytes of header, metadata and data start and how many they are. Parts of one stripe: the later part has the
   parity. The first part begins with the correction block, the last ends with the file. Without repair bytes only the last pair is there: (size, 0). A file that grows: all zero.
   size: of everything, end: without the correction block (size: there is none) */
static int v5c_places(int fd, uint64_t size, uint64_t end) {
    uint8_t f[72], b[176], h[V5C_HEAD_READ], t[72];
    uint64_t got[6], want[6] = {0, 0, 0, 0, size, 0};
    if (size < V5C_HEAD_READ || v5c_pread(fd, h, sizeof h, 0) != (int64_t)sizeof h || !v5c_hdr_prefix_ok(h)) return 0;
    for (int k = 0; k < 6; k++) got[k] = v5c_le(h + 208 + 8 * k, 8);
    if (v5c_grows(h)) return v5c_zero(h + 88, 8) && v5c_zero(h + 208, 48);
    if (v5c_le(h + 88, 8) != size) return 0;
    if (end != size) {
        const uint64_t H = v5c_le(h + v5c_hdr_at(h), 8);
        if (H > end || end - H < 72 || v5c_pread(fd, f, 72, size - 72) != 72 || v5c_pread(fd, t, 72, H) != 72) return 0;
        const uint64_t start = v5c_le(f + 8, 8);
        if (start > size - 176 || v5c_pread(fd, b, 176, start) != 176 || memcmp(b, "FEC5", 4)) return 0;
        const uint64_t data = v5c_le(b + 6, 2), par = v5c_le(b + 8, 2), shard = v5c_le(b + 12, 4), stripes = v5c_le(b + 24, 4);
        uint64_t left = end, dir = 0, count = 0, first[2];
        if (!data || !par || data + par > 255 || !shard || v5c_le(b + 16, 8) != end || stripes > (size - start) / 32) return 0;
        while (left) {                                               /* one stripe after the other: its entry in the directory is 8 bytes and a digest per shard */
            const uint64_t take = left < data * shard ? left : data * shard;
            dir += 8 + 32 * ((take + shard - 1) / shard + par);
            left -= take;
            if (++count > stripes) return 0;
        }
        if (count != stripes) return 0;
        const uint64_t parity = start + 176 + dir;
        first[0] = (H + 72) / (data * shard); first[1] = v5c_le(t + 24, 8) / (data * shard);
        for (int k = 0; k < 2; k++) if (first[k] >= stripes) first[k] = stripes - 1;
        want[0] = start; want[2] = parity + first[0] * par * shard; want[4] = parity + first[1] * par * shard;
        if (want[4] > size || want[2] > want[4]) return 0;
        want[1] = want[2] - want[0]; want[3] = want[4] - want[2]; want[5] = size - want[4];
    }
    return !memcmp(got, want, sizeof got);
}
/* a file with more than one image: the prefix has a digest of its own and says that the file grows */
static int v5c_many_ok(int fd) {
    uint8_t h[V5C_HEAD_READ], *b = NULL;
    if (v5c_pread(fd, h, sizeof h, 0) != (int64_t)sizeof h || !v5c_hdr_prefix_ok(h) || !(h[50] & 32) || (h[50] & 3) || !v5c_grows(h) || !v5c_zero(h + 88, 24) || !v5c_zero(h + 144, 112)) return 0;
    const uint32_t B = v5c_hdr_at(h);
    if (!v5c_ident_ok(h)) return 0;
    if (!v5c_id_ok(h, 2)) return 0;
    if (!(b = (uint8_t *)malloc(B))) return 0;
    memcpy(b, h, B);
    v5c_hdr_blank(b, B);
    const int ok = v5c_same(b, B, h + 112);
    free(b);
    return ok;
}

/* ------------------------------------------------------------------ a seal behind the content: SPEC-SAFE.md section 9, read without seal.c */

#define V5C_PIECE (1u << 20)
typedef struct { int fd, level; uint64_t from, to, last, at, seen[6], tail_off, tail_len; uint8_t tail_hash[32]; uint8_t *piece; const char *bad; } V5cSeal;
static int v5c_seal_no(V5cSeal *s, const char *what) { if (!s->bad) s->bad = what; return -1; }
/* one page of the index and everything below it. more: what its parent says about it, NULL: the root. The pages that name pieces are all on one level */
static int v5c_seal_page(V5cSeal *s, const uint8_t *p, uint64_t n, int level, const uint64_t *more, int hidden) {
    const uint64_t count = n >= 72 ? v5c_le(p + 6, 2) : 0;
    if (!count || count > 64 || n != 8 + 64 * count || memcmp(p, "SPG5\1\0", 6)) return v5c_seal_no(s, "form of an index page");
    if (more && *more != v5c_le(p + (v5c_le(p + 8 + 16, 4) ? 8 : 8 + 24), 8)) return v5c_seal_no(s, "an index page in the place of another");
    for (uint64_t k = 0; k < count; k++) {
        const uint8_t *e = p + 8 + 64 * k;
        const uint64_t off = v5c_le(e, 8), len = v5c_le(e + 8, 8), kind = v5c_le(e + 16, 4), next = v5c_le(e + 24, 8);
        if (v5c_le(e + 20, 4) || !len || (s->seen[level] && off < s->seen[level]) || off == UINT64_MAX) return v5c_seal_no(s, "order of the index");
        s->seen[level] = off + 1;
        if (kind == 0) {
            uint8_t b[8 + 64 * 64];
            if (level == 5 || (s->level >= 0 && level >= s->level) || (k && !v5c_le(e - 64 + 16, 4) != !kind)) return v5c_seal_no(s, "levels of the index");
            if (off < s->from || off > s->to || len > s->to - off || len > sizeof b || v5c_pread(s->fd, b, (size_t)len, off) != (int64_t)len) return v5c_seal_no(s, "place of an index page");
            if (!v5c_same(b, len, e + 32)) return v5c_seal_no(s, "digest of an index page");
            if (v5c_seal_page(s, b, len, level + 1, &next, hidden)) return -1;
            continue;
        }
        if (s->level < 0) s->level = level;
        if (s->level != level || next || s->tail_len) return v5c_seal_no(s, "levels of the index");
        if (kind == 4) {                                             /* the list of what is hidden: the last one of all */
            if (!hidden || off < s->from || off > s->to || len > s->to - off) return v5c_seal_no(s, "place of the hidden list");
            s->tail_off = off; s->tail_len = len; memcpy(s->tail_hash, e + 32, 32);
            continue;
        }
        if (kind != 2 || off != s->at || s->at >= s->last || len != (s->last - off < V5C_PIECE ? s->last - off : V5C_PIECE)) return v5c_seal_no(s, "pieces of the index");
        if (v5c_pread(s->fd, s->piece, (size_t)len, off) != (int64_t)len) return v5c_seal_no(s, "reading");
        if (!off && len >= 56 && v5c_hdr_prefix_ok(s->piece)) v5c_hdr_blank(s->piece, len);      /* what changes without a new seal counts as zeros */
        if (!v5c_same(s->piece, len, e + 32)) return v5c_seal_no(s, "digest of a piece of the content");
        s->at += len;
    }
    return 0;
}
/* the list of hidden regions: they rise, and each lies in one piece. Behind it stands the prefix as it was, encrypted: 256 bytes and a tag; in form 2 with the identity, 384 bytes */
static int v5c_seal_hidden(V5cSeal *s) {
    const uint64_t n = s->tail_len;
    if (n < 56 + 32 + 272 || n > (1u << 30)) return v5c_seal_no(s, "length of the hidden list");
    uint8_t *b = (uint8_t *)malloc((size_t)n);
    int rc = 0; uint64_t own = V5C_PREFIX;
    if (!b || v5c_pread(s->fd, b, (size_t)n, s->tail_off) != (int64_t)n) rc = v5c_seal_no(s, "reading");
    else if (!v5c_same(b, n, s->tail_hash)) rc = v5c_seal_no(s, "digest of the hidden list");
    else if ((own = b[4] == 2 ? 384 : 256), (memcmp(b, "HID5\1\0\0\0", 8) && memcmp(b, "HID5\2\0\0\0", 8)) || v5c_le(b + 12, 4) || v5c_le(b + 16, 8) || n != 56 + 32 * v5c_le(b + 8, 4) + own + 16) rc = v5c_seal_no(s, "form of the hidden list");
    for (uint64_t k = 56, at = own; !rc && k < n - own - 16; k += 32) {
        const uint64_t off = v5c_le(b + k, 8), len = v5c_le(b + k + 8, 8);
        if (off < at || off >= s->last || !len || len > s->last - off || off / V5C_PIECE != (off + len - 1) / V5C_PIECE) rc = v5c_seal_no(s, "hidden regions");
        at = off + len;
    }
    free(b);
    return rc;
}
/* the key slots or the proofs: that their records fill the part exactly */
static int v5c_seal_list(const uint8_t *p, uint64_t n, unsigned count, int proofs) {
    uint64_t at = 0;
    for (unsigned k = 0; k < count; k++) {
        if (n - at < 40) return 0;
        const uint64_t kind = v5c_le(p + at, 2), len = v5c_le(p + at + 4, 4);
        uint64_t full;
        if (proofs) {
            const uint64_t want = kind == 1 ? 32 : kind == 2 ? 3309 : kind == 3 ? 4627 : len;
            if (v5c_le(p + at + 2, 2) || !len || len != want || len > n - at - 40) return 0;
            full = 40 + v5c_up(len, 8);
            if (full > v5c_up(n, 8) - at || !v5c_zero(p + at + 40 + len, full - 40 - len)) return 0;
        } else full = kind == 1 ? 88 : kind == 2 ? 1176 : kind == 3 ? 1656 : 0;
        if (!full || full > v5c_up(n, 8) - at) return 0;
        at += full;
        if (at > n) at = n;                                          /* the last padding may stand behind the part */
    }
    return at == n;
}
/* fd up to end (no correction block): everything of 9.1 to 9.6 that needs no key. -> 0; *last: where the content ends, without a signature; end when there is no seal. what: its kind and flags */
static int v5c_seal_check(int fd, uint64_t end, uint64_t *last, uint8_t what[2], const char **bad) {
    uint8_t t[24], *b = NULL, *g = NULL;
    static const uint8_t none[32] = {0};
    V5cSeal s; memset(&s, 0, sizeof s);
    s.fd = fd; s.level = -1;
    *last = end; what[0] = what[1] = 0;
    if (end < 24 || v5c_pread(fd, t, 24, end - 24) != 24 || memcmp(t + 16, "5LES5LES", 8)) return 0;
    const uint64_t area = v5c_le(t, 8), len = v5c_le(t + 12, 4);
    if (area % 8 || len % 8 || len < 280 + 24 || len > (256u << 10) || len > area || area >= end) { *bad = "seal: length"; return -1; }
    const uint64_t content = end - area;
    int rc = -1;
    if (!(b = (uint8_t *)malloc((size_t)len)) || !(s.piece = (uint8_t *)malloc(V5C_PIECE))) { s.bad = "out of memory"; goto out; }
    if (v5c_pread(fd, b, (size_t)len, end - len) != (int64_t)len) { s.bad = "reading"; goto out; }
    if (!V5C_NOSUMS && v5c_crc32(0, b, len - 16) != v5c_le(b + len - 16, 4)) { s.bad = "checksum"; goto out; }
    const uint8_t *st = b + 8, *part[4];
    uint64_t size[4], at = 280;
    if (memcmp(b, "SEL5\1\0", 6) || b[6] > 8 || b[7] > 8 || memcmp(st, "vcol-seal-v1\0\0\0\0", 16)) { s.bad = "head"; goto out; }
    if (st[16] < 1 || st[16] > 3 || st[17] > 3 || !v5c_zero(st + 18, 6) || !v5c_le(st + 24, 8) || v5c_le(st + 40, 8) != content) { s.bad = "statement"; goto out; }
    for (int k = 0; k < 4; k++) {
        size[k] = v5c_le(b + 264 + 4 * k, 4); part[k] = b + at;
        if (size[k] > (k ? 65536u : 4096u) || v5c_up(size[k], 8) > len - 24 - at || !v5c_zero(b + at + size[k], v5c_up(size[k], 8) - size[k])) { s.bad = "parts"; goto out; }
        at += v5c_up(size[k], 8);
    }
    if (at != len - 24 || (size[0] && part[0][size[0] - 1] != '\n')) { s.bad = "parts"; goto out; }
    if (!v5c_seal_list(part[1], size[1], b[7], 0)) { s.bad = "key slots"; goto out; }
    if (!v5c_seal_list(part[2], size[2], b[6], 1) || (!b[6] && !(st[17] & 2))) { s.bad = "proofs"; goto out; }
    if ((st[17] & 1) && !(st[17] & 2) && !b[7]) { s.bad = "hidden, and nobody can open it"; goto out; }
    if (size[1] ? !v5c_same(part[1], size[1], st + 160) : memcmp(st + 160, none, 32) != 0) { s.bad = "digest of the key slots"; goto out; }
    if (!v5c_same(part[0], size[0], st + 192)) { s.bad = "digest of the attributes"; goto out; }
    if (!v5c_same(part[3], size[3], st + 96)) { s.bad = "digest of the index"; goto out; }
    s.last = content;                                                /* a signature that stands behind the content */
    if (content >= 24 && v5c_pread(fd, t, 24, content - 24) == 24 && !memcmp(t + 16, "5GIS5GIS", 8)) {
        const uint64_t n = v5c_le(t, 8);
        if (n < 152 || n > 24 + 4096 + 832 + 24 || n >= content) { s.bad = "length of the signature"; goto out; }
        if (!(g = (uint8_t *)malloc((size_t)n)) || v5c_pread(fd, g, (size_t)n, content - n) != (int64_t)n) { s.bad = "reading"; goto out; }
        if (!v5c_same(g, n, st + 128)) { s.bad = "digest of the signature"; goto out; }
        s.last = content - n;
    } else if (memcmp(st + 128, none, 32)) { s.bad = "a signature that is gone"; goto out; }
    uint8_t foot[72];
    if (s.last < 72 || v5c_pread(fd, foot, 72, s.last - 72) != 72 || !v5c_same(foot, 72, st + 64)) { s.bad = "digest of the end"; goto out; }
    s.from = content; s.to = end - len;
    if (v5c_seal_page(&s, part[3], size[3], 0, NULL, st[17] & 1)) goto out;
    if (s.at != s.last || !s.tail_len != !(st[17] & 1)) { s.bad = "the index does not name everything"; goto out; }
    if (s.tail_len && v5c_seal_hidden(&s)) goto out;
    *last = s.last; memcpy(what, st + 16, 2);
    rc = 0;
out:
    if (rc) *bad = s.bad;
    free(b); free(g); free(s.piece);
    return rc;
}
int64_t v5c_sealed(const char *path, uint8_t what[2], char *err, size_t errlen) {
    uint64_t end = 0, last = 0; const char *bad = "";
    uint8_t own[2];
    const int fd = v5c_open_ro(path);
    int rc = fd < 0 || v5c_fsize_reg(fd, &end) ? -1 : 0;
    if (rc) { if (err && errlen) snprintf(err, errlen, "cannot read %s", path); }
    else if ((rc = v5c_seal_check(fd, v5c_fec_end_fd(fd, end), &last, what ? what : own, &bad)) != 0 && err && errlen) snprintf(err, errlen, "seal: %s", bad);
    if (fd >= 0) v5c_close_fd(fd);
    return rc ? -1 : (int64_t)last;
}
/* what stands behind the content is checked and taken off. hidden: the correction block is not pointed to, and without a key nobody can go on */
static int v5c_behind(int fd, uint64_t *end, int fields, char *err, size_t errlen) {
    const uint64_t whole = *end, data = v5c_fec_end_fd(fd, whole);
    uint8_t what[2]; const char *bad = "";
    if (v5c_seal_check(fd, data, end, what, &bad)) { if (err && errlen) snprintf(err, errlen, "seal: %s", bad); return -1; }
    if (what[1] & 1) { if (err && errlen) snprintf(err, errlen, "the seal is well formed, but the structure is hidden: only who has the key can check the rest"); return -1; }
    if (fields ? !V5C_NOSUMS && !v5c_places(fd, whole, data) : !v5c_many_ok(fd)) { if (err && errlen) snprintf(err, errlen, fields ? "the header gives another size, or does not point to the correction block" : "bad header of a database file"); return -1; }
    return 0;
}
V5cFile *v5c_open(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen) {
    V5cFile *f = (V5cFile *)calloc(1, sizeof *f);
    uint64_t end = 0;
    if (!f) { if (err && errlen) snprintf(err, errlen, "out of memory"); return NULL; }
    f->fd = v5c_open_ro(path);
    if (f->fd < 0 || v5c_fsize_reg(f->fd, &end)) { if (err && errlen) snprintf(err, errlen, "cannot read %s", path); v5c_close(f); return NULL; }
    if (off == 0 && len == 0) {
        if (v5c_behind(f->fd, &end, 1, err, errlen)) { v5c_close(f); return NULL; }
    }
    if (off > end || len > end - off) { if (err && errlen) snprintf(err, errlen, "segment outside the file"); v5c_close(f); return NULL; }
    f->base = off; f->size = len ? len : end - off;
    return finish_open(f, profile, err, errlen);
}
V5cFile *v5c_open_buf(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen) {
    V5cFile *f = (V5cFile *)calloc(1, sizeof *f);
    if (!f || !(f->owned = (uint8_t *)malloc(len ? len : 1))) { free(f); if (err && errlen) snprintf(err, errlen, "out of memory"); return NULL; }
    if (len) memcpy(f->owned, buf, len);
    f->mem = f->owned; f->size = len; f->fd = -1;
    return finish_open(f, profile, err, errlen);
}
void v5c_close(V5cFile *f) {
    if (!f) return;
    for (uint32_t i = 0; f->cols && i < f->nc; i++) free(f->cols[i].cd);
    v5c_release(&f->tmp, 0); v5c_release(&f->keep, 0);
    free(f->tmp.e); free(f->keep.e);
    if (f->dctx) ZSTD_freeDCtx(f->dctx);
    if (f->fd >= 0) v5c_close_fd(f->fd);
    free(f->owned); free(f);
}

void v5c_info(const V5cFile *f, uint64_t o[8]) { o[0] = f->rows; o[1] = f->nc; o[2] = f->np; o[3] = f->ns; o[4] = f->nm; o[5] = f->content; o[6] = f->cluster; o[7] = f->order; }
uint32_t v5c_model_kind(const V5cFile *f, uint32_t i) { return i < f->nm ? f->models[i].kind : 0; }
int v5c_col(const V5cFile *f, uint32_t i, V5cCol *out) { if (i >= f->nc) return -1; *out = f->cols[i].c; return 0; }
int v5c_space(const V5cFile *f, uint32_t i, uint64_t o[3]) { if (i >= f->ns) return -1; memcpy(o, f->spaces[i], 24); return 0; }
const uint8_t *v5c_extra(const V5cFile *f, uint32_t k, uint64_t *len) {
    if (k < 5 || k > 6 || !f->have[k]) { *len = 0; return NULL; }
    *len = f->part[k].n;
    return f->part[k].p;
}

/* ------------------------------------------------------------------ models */

static uint8_t *reg_alloc(V5cCtx *c, uint64_t n);
static void put(uint8_t *p, uint64_t i, unsigned w, uint64_t v);
/* numbers as digits of words in a base: base, how many, how many in a word; each word as wide as the largest */
static V5cBuf in_base(V5cCtx *c, V5cBuf v, unsigned w) {
    NEED(c, v.n >= 9, "bad digits");
    uint64_t base = v5c_le(v.p, 4), n = v5c_le(v.p + 4, 4), each = v.p[8], most = 1, bits = 0;
    NEED(c, base >= 2 && base <= 1ull << 31 && each >= 2 && each <= 63 && (w == 8 || (base - 1) >> (8 * w) == 0), "bad digits");
    for (uint64_t k = 0; k < each; k++) { NEED(c, most <= (1ull << 63) / base, "bad digits"); most *= base; }
    while (bits < 64 && (most - 1) >> bits) bits++;
    uint64_t words = n / each + (n % each != 0);
    NEED(c, bits < 64 && v.n == 9 + (words * bits + 7) / 8 && mul_sat(n, w) <= V5C_REG_MAX, "bad digits");
    uint8_t *o = reg_alloc(c, n * w);
    uint64_t at = 0, bit = 0;
    for (uint64_t j = 0; j < words; j++) {
        uint64_t x = 0;
        for (uint64_t z = 0; z < bits; z++, bit++) x |= (uint64_t)(v.p[9 + bit / 8] >> (bit % 8) & 1) << z;
        NEED(c, x < most, "bad digits");
        for (uint64_t k = 0; k < each && at < n; k++, at++) { put(o, at, w, x % base); x /= base; }
        NEED(c, x == 0, "bad digits");
    }
    for (; bit % 8; bit++) NEED(c, !(v.p[9 + bit / 8] >> (bit % 8) & 1), "bad digits");
    V5cBuf r = {o, n * w};
    return r;
}
static Model *model(V5cCtx *c, V5cFile *f, uint32_t i) {
    Model *m = &f->models[i];
    if (m->loaded) return m;
    size_t mark = v5c_mark(c);
    V5cBuf b = at(c, f, m->off, m->stored);
    if (f->ver == 6) { uint8_t d[32]; sha_after(0, b.p, b.n, d); NEED(c, V5C_NOSUMS || !memcmp(d, m->sha, 32), "model digest mismatch"); }
    else NEED(c, digest_is(b.p, b.n, m->sha), "model digest mismatch");
    if (m->packing == 2) {
        uint64_t w = b.n > 8 ? v5c_le(b.p, 4) : 0;
        NEED(c, is_w((uint32_t)w) && w < 9 && m->raw > 8, "bad compressed model");
        V5cBuf in = {b.p + 8, b.n - 8}, v = in_base(c, in, (unsigned)w);
        NEED(c, v.n + 8 == m->raw, "bad compressed model");
        uint8_t *o = reg_alloc(c, v.n + 8);
        memcpy(o, b.p, 8); memcpy(o + 8, v.p, v.n);
        b.p = o; b.n = v.n + 8;
    } else if (m->packing) {
        V5cBuf old = {NULL, 0};
        if (m->earlier) old = model(c, f, m->earlier - 1)->bytes;
        b = v5c_unzstd(c, f->dctx, b, old, m->earlier ? 2 : 0, (int64_t)m->raw);
    }
    NEED(c, b.n == m->raw, "bad model");
    if (m->kind == 1) {
        uint64_t w = b.n >= 8 ? v5c_le(b.p, 4) : 0, n = b.n >= 8 ? v5c_le(b.p + 4, 4) : 0;
        NEED(c, w && n && w * n == b.n - 8, "bad value table");
        m->vw = (uint32_t)w; m->vn = (uint32_t)n; m->vals = b.p + 8;
    } else if (m->kind == 3) {
        /* a zstd dictionary: it is used as it is when a ZSTD instruction names it */
    } else if (m->kind == 7) {
        m->arc = v5c_archive(c, b);
        NEED(c, v5c_archive_blocks(m->arc) <= (1u << 20), "bad shared codebook");
    } else if (m->kind == 8) v5c_atoms_open(c, b, &m->atoms);
    else if (m->kind == 9) v5c_wave_open(c, b, &m->wave);
    else if (m->kind == 10) v5c_words_open(c, b, &m->words);
    else if (m->kind == 11) v5c_sizes_open(c, b, &m->sizes);
    else {
        NEED(c, b.n == 131072, "bad context table");
        for (int r = 0; r < 256; r++) {
            uint64_t s = 0;
            for (int k = 0; k < 256; k++) s += v5c_le(b.p + 512 * r + 2 * k, 2);
            NEED(c, s == 0 || s == 4096, "bad context table");
        }
        m->ctx = b.p;
    }
    m->bytes = b;
    m->loaded = 1;
    v5c_move(c, mark, &f->keep);
    return m;
}

/* ------------------------------------------------------------------ chunk tables */

static Part *tables(V5cCtx *c, V5cFile *f, uint32_t k) {
    Part *p = &f->parts[k];
    if (p->loaded) return p;
    size_t mark = v5c_mark(c);
    V5cBuf t = at(c, f, p->off, p->blobs);
    uint64_t *start = (uint64_t *)v5c_alloc(c, 8 * (p->chunks + 1ull)), *first = (uint64_t *)v5c_alloc(c, 8 * (p->chunks + 1ull));
    uint8_t *prog = (uint8_t *)v5c_zalloc(c, p->chunks);
    uint64_t ns = 1; start[0] = 0;
    for (uint64_t q = 0; q < p->chunks; q += 256) {
        uint64_t a = p->table + (q >> 8) * (8 + 256ull * p->entry), n = p->chunks - q < 256 ? p->chunks - q : 256;
        uint64_t base = v5c_num(c, t, a, 8);
        NEED(c, base == start[ns - 1], "bad chunk table");
        for (uint64_t j = 0; j < n; j++) start[ns++] = base + (v5c_num(c, t, a + 8 + p->ow * j, p->ow) << p->su);
        if (p->flags & 1) for (uint64_t j = 0; j < n; j++) prog[q + j] = (uint8_t)v5c_num(c, t, a + 8 + n * p->ow + j, 1);
    }
    int ok = 1; uint8_t most = 0;
    for (uint64_t q = 0; q < p->chunks; q++) { ok = ok && start[q] < start[q + 1]; if (prog[q] > most) most = prog[q]; }
    NEED(c, ok && start[p->chunks] <= UINT64_MAX - 63 && v5c_up(start[p->chunks], 64) == p->len - p->blobs && most < p->nprog, "bad chunk table");
    if (p->flags & 2) {
        uint64_t g = v5c_up(p->rows, 1ull << p->grain) >> p->grain, nodes = v5c_up(g, 256) / 256;
        NEED(c, p->rowmap + nodes * 260 <= t.n, "bad row map");
        const uint8_t *m = t.p + p->rowmap;
        for (uint64_t i = 0; i < nodes; i++) NEED(c, !m[260 * i + 4], "bad row map");
        for (uint64_t i = g; i < nodes * 256; i++) NEED(c, !m[260 * (i >> 8) + 4 + (i & 255)], "bad row map");
        uint64_t prev = 0, nf = 0;
        for (uint64_t i = 0; i < g; i++) {
            uint64_t of = v5c_le(m + 260 * (i >> 8), 4) + m[260 * (i >> 8) + 4 + (i & 255)];
            if (!i) NEED(c, of == 0, "bad row map");
            else { NEED(c, of == prev || of == prev + 1, "bad row map"); }
            if (!i || of == prev + 1) { NEED(c, nf < p->chunks, "bad row map"); first[nf++] = i << p->grain; }
            prev = of;
        }
        NEED(c, prev == p->chunks - 1ull, "bad row map");
        first[nf] = p->rows;
    } else {
        for (uint64_t q = 0; q < p->chunks; q++) first[q] = q << p->chunk;
        first[p->chunks] = p->rows;
    }
    p->t = t.p; p->start = start; p->firsts = first; p->prog = prog; p->loaded = 1;
    v5c_move(c, mark, &f->keep);
    return p;
}

/* ------------------------------------------------------------------ decoding a chunk */

typedef struct { const uint8_t *p; uint64_t n; int rep, set; } Reg;

static uint8_t *reg_alloc(V5cCtx *c, uint64_t n) {
    NEED(c, n <= V5C_REG_MAX && c->work + n <= V5C_WORK_MAX, "a register is larger than the size limit of this reader");
    c->work += n;
    return (uint8_t *)v5c_alloc(c, n);
}
static const Reg *full(V5cCtx *c, const Reg *r) { NEED(c, !r->rep, "a decoder instruction needs a full register"); return r; }
static uint64_t arr(V5cCtx *c, const Reg *r, unsigned w) { NEED(c, r->n % w == 0, "bad register length"); return r->n / w; }
static uint64_t wmask(unsigned w) { return w == 8 ? UINT64_MAX : (1ull << (8 * w)) - 1; }
static void put(uint8_t *p, uint64_t i, unsigned w, uint64_t v) { for (unsigned k = 0; k < w; k++) p[i * w + k] = (uint8_t)(v >> (8 * k)); }
static uint64_t get(const uint8_t *p, uint64_t i, unsigned w) { return v5c_le(p + i * w, w); }
static int64_t sx(uint64_t v, unsigned w) { return w == 8 ? (int64_t)v : (int64_t)(v << (64 - 8 * w)) >> (64 - 8 * w); }

static V5cBuf copies(V5cCtx *c, V5cBuf lits, const Reg *r, const unsigned w[3]) {
    uint64_t m = r[0].n / w[0], sr = 0, sm = 0;
    NEED(c, m == r[1].n / w[1] && m == r[2].n / w[2], "bad copies");
    for (uint64_t j = 0; j < m; j++) { sr += get(r[0].p, j, w[0]); sm += get(r[1].p, j, w[1]); }
    NEED(c, sr <= lits.n && lits.n + sm <= 32 * MB, "bad copies");
    uint8_t *out = reg_alloc(c, lits.n + sm);
    uint64_t o = 0, a = 0, last[3] = {1, 4, 8};
    for (uint64_t j = 0; j < m; j++) {
        uint64_t run = get(r[0].p, j, w[0]), len = get(r[1].p, j, w[1]), code = get(r[2].p, j, w[2]), d;
        memcpy(out + o, lits.p + a, run); o += run; a += run;
        if (code < 3) { d = last[code]; for (uint64_t k = code; k > 0; k--) last[k] = last[k - 1]; last[0] = d; }
        else { d = code - 2; last[2] = last[1]; last[1] = last[0]; last[0] = d; }
        NEED(c, d <= o, "bad copies");
        for (uint64_t k = 0; k < len; k++, o++) out[o] = out[o - d];
    }
    memcpy(out + o, lits.p + a, lits.n - a);
    return (V5cBuf){out, lits.n + sm};
}

static V5cBuf decode(V5cCtx *c, V5cFile *f, uint32_t k, uint64_t q, uint32_t col) {
    Part *p = tables(c, f, k);
    uint64_t rows = p->firsts[q + 1] - p->firsts[q], width = f->cols[col].c.width;
    NEED(c, mul_sat(rows, width) <= 16 * MB, "a chunk is larger than the size limit");
    V5cBuf b = at(c, f, p->off + p->blobs + p->start[q], p->start[q + 1] - p->start[q]);
    const Prog *g = &p->progs[p->prog[q]];
    uint64_t pos = 4ull * g->ng;
    if (p->flags & 2) { NEED(c, v5c_num(c, b, pos, 4) == p->firsts[q], "a chunk starts at the wrong row"); pos += 4; }
    uint64_t *ends = (uint64_t *)v5c_alloc(c, 8 * (g->ns + 1ull));
    uint64_t lens = pos;
    for (uint32_t j = 0; j < g->ns; j++) ends[j + 1] = v5c_num(c, b, pos + g->lw * j, g->lw);
    pos += (uint64_t)g->lw * g->ns;
    ends[0] = pos;
    for (uint32_t j = 0; j < g->ns; j++) ends[j + 1] += ends[j];
    NEED(c, pos <= b.n && ends[g->ns] <= b.n && b.n - ends[g->ns] < 64 && v5c_zero(b.p + ends[g->ns], b.n - ends[g->ns]), "bad chunk length");
    uint8_t wanted[256] = {0}, stream[256] = {0};
    uint32_t left = g->ns;
    for (int i = (int)g->n - 1; i >= 0; i--) {
        const Ins *x = &g->ins[i];
        if (x->op == 0) left--;
        if (x->op == 0xFF ? x->arg == col : wanted[x->out]) {
            switch (x->op) {
            case 2: for (unsigned j = 0; j < x->x && x->a + j < 256; j++) wanted[x->a + j] = 1; break;
            case 0x0B: for (unsigned j = 0; j < 4 && x->a + j < 256; j++) wanted[x->a + j] = 1; break;
            case 0x15: wanted[x->a] = wanted[x->x] = 1; if (x->x < 255) wanted[x->x + 1] = 1; break;
            case 3: case 4: case 8: case 0x0A: case 0x12: case 0x13: case 0x17: case MOTION: case FILTER: case TIMES: case FIRST: wanted[x->a] = wanted[x->x] = 1; break;
            case 0: case 6: break;
            default: wanted[x->a] = 1;
            }
            if (x->op == 0) stream[left] = 1;
        }
    }
    for (uint32_t gi = 0; gi < g->ng; gi++) {
        uint32_t lo = g->groups[gi], hi = gi + 1 < g->ng ? g->groups[gi + 1] : g->ns, any = 0;
        for (uint32_t s = lo; s < hi; s++) any |= stream[s];
        if (any && !V5C_NOSUMS) {
            uint32_t crc = v5c_crc32(v5c_crc32(0, b.p + 4ull * g->ng, lens + (uint64_t)g->lw * g->ns - 4ull * g->ng), b.p + ends[lo], ends[hi] - ends[lo]);
            NEED(c, crc == v5c_num(c, b, 4ull * gi, 4), "chunk CRC mismatch");
        }
    }
    Reg *r = (Reg *)v5c_zalloc(c, sizeof *r * 256);
    uint32_t loaded = 0;
    c->work = 0;
    for (uint32_t i = 0; i < g->n; i++) {
        const Ins *x = &g->ins[i];
        uint32_t s = loaded, arg = x->arg;
        unsigned a = x->a, xx = x->x;
        if (x->op == 0) loaded++;
        if (x->op == 0xFF) {
            if (arg != col) continue;
            const Reg *v = &r[a];
            if (v->rep) {
                NEED(c, v->n && width % v->n == 0, "a repeated value does not fit its column");
                uint8_t *o = reg_alloc(c, rows * width);
                for (uint64_t j = 0; j < rows * width; j += v->n) memcpy(o + j, v->p, v->n);
                return (V5cBuf){o, rows * width};
            }
            NEED(c, v->n == rows * width, "a chunk has the wrong number of rows");
            return (V5cBuf){v->p, v->n};
        }
        if (!wanted[x->out]) continue;
        Reg out = {NULL, 0, 0, 1};
        uint8_t *o;
        switch (x->op) {
        case 0: out.p = b.p + ends[s]; out.n = ends[s + 1] - ends[s]; break;
        case 1: {
            V5cBuf d = {NULL, 0};
            if (arg) d = model(c, f, arg - 1)->bytes;
            const Reg *v = full(c, &r[a]);
            V5cBuf u = v5c_unzstd(c, f->dctx, (V5cBuf){v->p, v->n}, d, arg ? 1 : 0, -1);
            c->work += u.n;
            out.p = u.p; out.n = u.n; break;
        }
        case 2: {
            uint64_t size = 0; int some = 0, same = 1, ones = 1;
            for (unsigned j = 0; j < xx; j++) {
                const Reg *v = &r[a + j];
                if (v->rep) ones = ones && v->n == 1;
                else if (!some) { some = 1; size = v->n; } else same = same && v->n == size;
            }
            NEED(c, same && ones, "digit planes of different lengths");
            uint64_t n = some ? size : 1;
            o = reg_alloc(c, n * xx);
            for (unsigned j = 0; j < xx; j++) { const Reg *v = &r[a + j]; for (uint64_t i2 = 0; i2 < n; i2++) o[i2 * xx + j] = v->rep ? v->p[0] : v->p[i2]; }
            out.p = o; out.n = n * xx; out.rep = !some; break;
        }
        case 3: {
            NEED(c, r[xx].n == arg, "bad addition");
            uint64_t n = arr(c, &r[a], arg), add = get(r[xx].p, 0, arg), mk = wmask(arg);
            o = reg_alloc(c, n * arg);
            for (uint64_t j = 0; j < n; j++) put(o, j, arg, (get(r[a].p, j, arg) + add) & mk);
            out.p = o; out.n = n * arg; out.rep = r[a].rep; break;
        }
        case 4: {
            unsigned w = arg & 255, dw = arg >> 8 & 255; int zig = arg >> 16 & 1;
            const Reg *d = full(c, &r[xx]);
            uint64_t n = arr(c, d, dw), mk = wmask(w);
            const Reg *f0 = full(c, &r[a]);
            NEED(c, f0->n == w, "bad differences");
            o = reg_alloc(c, (n + 1) * w);
            uint64_t v = get(f0->p, 0, w);
            put(o, 0, w, v);
            for (uint64_t j = 0; j < n; j++) {
                uint64_t e = get(d->p, j, dw);
                if (zig) e = (e >> 1 ^ (0 - (e & 1))) & mk;
                v = (v + e) & mk;
                put(o, j + 1, w, v);
            }
            out.p = o; out.n = (n + 1) * w; break;
        }
        case 5: {
            Model *m = model(c, f, arg);
            uint64_t n = arr(c, &r[a], xx);
            for (uint64_t j = 0; j < n; j++) NEED(c, get(r[a].p, j, xx) < m->vn, "a table index is out of range");
            NEED(c, mul_sat(n, m->vw) <= V5C_REG_MAX, "a register is larger than the size limit of this reader");
            o = reg_alloc(c, n * m->vw);
            for (uint64_t j = 0; j < n; j++) memcpy(o + j * m->vw, m->vals + get(r[a].p, j, xx) * m->vw, m->vw);
            out.p = o; out.n = n * m->vw; out.rep = r[a].rep; break;
        }
        case 6: o = reg_alloc(c, 1); o[0] = (uint8_t)arg; out.p = o; out.n = 1; out.rep = 1; break;
        case 7: { const Reg *v = full(c, &r[a]); out.p = v->p; out.n = v->n; out.rep = 1; break; }
        case 8: {
            unsigned w = arg & 255, lw = arg >> 8;
            const Reg *v = full(c, &r[a]), *l = full(c, &r[xx]);
            uint64_t n = arr(c, v, w), nl = arr(c, l, lw), total = 0;
            NEED(c, n == nl, "bad runs");
            for (uint64_t j = 0; j < nl; j++) total += get(l->p, j, lw);
            NEED(c, total <= 32 * MB, "bad runs");
            o = reg_alloc(c, total * w);
            uint64_t at2 = 0;
            for (uint64_t j = 0; j < n; j++) for (uint64_t z = get(l->p, j, lw); z; z--) { memcpy(o + at2 * w, v->p + j * w, w); at2++; }
            out.p = o; out.n = total * w; break;
        }
        case 9: {
            const Reg *v = full(c, &r[a]);
            int64_t bits = v->n ? 8 * ((int64_t)v->n - 1) - v->p[0] : -1;
            NEED(c, bits >= 0 && v->p[0] < 8 && bits % xx == 0, "bad packed numbers");
            uint64_t n = (uint64_t)bits / xx;
            NEED(c, mul_sat(n, arg) <= V5C_REG_MAX, "a register is larger than the size limit of this reader");
            o = reg_alloc(c, n * arg);
            memset(o, 0, n * arg);
            for (uint64_t j = 0; j < n; j++)
                for (unsigned z = 0; z < xx; z++) {
                    uint64_t bit = j * xx + z;
                    if (v->p[1 + (bit >> 3)] >> (bit & 7) & 1) o[j * arg + (z >> 3)] |= (uint8_t)(1u << (z & 7));
                }
            out.p = o; out.n = n * arg; break;
        }
        case 0x0D: {
            const Reg *v = full(c, &r[a]);
            NEED(c, v->n >= 36 && v5c_le(v->p, 4) <= 32 * MB, "bad ANS stream");
            uint16_t one[256] = {0}; uint64_t on = 0;
            for (int s2 = 0; s2 < 256; s2++) on += v->p[4 + s2 / 8] >> (s2 & 7) & 1;
            NEED(c, v->n >= 36 + 2 * on, "bad ANS stream");
            uint64_t j = 0;
            for (int s2 = 0; s2 < 256; s2++) if (v->p[4 + s2 / 8] >> (s2 & 7) & 1) { one[s2] = (uint16_t)v5c_le(v->p + 36 + 2 * j, 2); NEED(c, one[s2] > 0, "bad ANS table"); j++; }
            V5cBuf u = v5c_rans(c, (V5cBuf){v->p + 36 + 2 * on, v->n - 36 - 2 * on}, v5c_le(v->p, 4), NULL, 0, one);
            out.p = u.p; out.n = u.n; break;
        }
        case 0x0E: {
            const Reg *v = full(c, &r[a]);
            uint64_t n = v5c_num(c, (V5cBuf){v->p, v->n}, 0, 4);
            NEED(c, n <= 32 * MB, "bad Markov stream");
            Model *m = model(c, f, arg);
            V5cBuf u = v5c_rans(c, (V5cBuf){v->p + 4, v->n - 4}, n, m->ctx, 1, NULL);
            out.p = u.p; out.n = u.n; break;
        }
        case 0x0A: {
            unsigned w = arg & 255, lw = arg >> 8;
            const Reg *v = full(c, &r[a]), *l = full(c, &r[xx]);
            uint64_t n = arr(c, v, w), nl = arr(c, l, lw), total = 0;
            for (uint64_t j = 0; j < nl; j++) total += get(l->p, j, lw);
            NEED(c, nl == n + 1 && total + n <= 32 * MB, "bad sparse values");
            o = reg_alloc(c, (total + n) * w);
            memset(o, 0, (total + n) * w);
            uint64_t p2 = 0;
            for (uint64_t j = 0; j < n; j++) { p2 += get(l->p, j, lw); memcpy(o + (p2 + j) * w, v->p + j * w, w); }
            out.p = o; out.n = (total + n) * w; break;
        }
        case 0x0B: {
            const Reg *lit = full(c, &r[a]);
            Reg three[3]; unsigned w[3];
            for (int z = 0; z < 3; z++) { w[z] = arg >> (8 * z) & 255; three[z] = *full(c, &r[a + 1 + z]); arr(c, &three[z], w[z]); }
            V5cBuf u = copies(c, (V5cBuf){lit->p, lit->n}, three, w);
            out.p = u.p; out.n = u.n; break;
        }
        case 0x0C: case 0x0F: {
            const Reg *v = full(c, &r[a]);
            NEED(c, v->n >= 5 && v5c_le(v->p, 4) <= 32 * MB, "bad entropy coded stream");
            V5cBuf in = {v->p + 4, v->n - 4};
            V5cBuf u = x->op == 0x0C ? v5c_huffman(c, in, v5c_le(v->p, 4)) : v5c_ranged(c, in, v5c_le(v->p, 4), arg);
            out.p = u.p; out.n = u.n; break;
        }
        case 0x21: {                                  /* the text model */
            const Reg *v = full(c, &r[a]);
            NEED(c, v->n >= 8 && v5c_le(v->p, 4) <= 32 * MB, "bad text stream");
            uint64_t n = v5c_le(v->p, 4);
            o = reg_alloc(c, n);
            NEED(c, !cm_decode(v->p + 4, v->n - 4, arg, o, n), "bad text stream");
            out.p = o; out.n = n; break;
        }
        case 0x20: {                                  /* raw LZMA2 with the options of the argument */
            const Reg *v = full(c, &r[a]);
            NEED(c, v->n >= 5 && v5c_le(v->p, 4) <= 32 * MB, "bad LZMA stream");
            uint64_t n = v5c_le(v->p, 4);
            o = reg_alloc(c, n);
            NEED(c, !lz_decode(v->p + 4, v->n - 4, arg, o, n), "bad LZMA stream");
            out.p = o; out.n = n; break;
        }
        case 0x12: {
            Model *m = model(c, f, arg);
            const Reg *ids = full(c, &r[a]), *wt = full(c, &r[xx]);
            uint64_t n = arr(c, ids, m->atoms.iw);
            NEED(c, wt->n % 4 == 0, "bad register length");
            int ok = n == wt->n / 4 && n % m->atoms.terms == 0;
            for (uint64_t j = 0; ok && j < n; j++) ok = get(ids->p, j, m->atoms.iw) < m->atoms.n;
            NEED(c, ok, "bad atoms");
            uint64_t rws = n / m->atoms.terms, D = m->atoms.size;
            NEED(c, mul_sat(mul_sat(rws, D), 4) <= 32 * MB, "bad atoms");
            o = reg_alloc(c, rws * D * 4);
            double *acc = (double *)v5c_alloc(c, 8 * (D ? D : 1));
            for (uint64_t i2 = 0; i2 < rws; i2++) {
                for (uint64_t j = 0; j < D; j++) acc[j] = 0.0;
                for (uint64_t t = 0; t < m->atoms.terms; t++) {
                    uint64_t id = get(ids->p, i2 * m->atoms.terms + t, m->atoms.iw); uint32_t wu = (uint32_t)get(wt->p, i2 * m->atoms.terms + t, 4); float wf; memcpy(&wf, &wu, 4);
                    double wd = (double)wf; const float *row = m->atoms.table + id * D;
                    for (uint64_t j = 0; j < D; j++) acc[j] += wd * (double)row[j];
                }
                for (uint64_t j = 0; j < D; j++) {
                    float v = (float)acc[j]; uint32_t u;
                    memcpy(&u, &v, 4);
                    if (v != v) u = 0x7FC00000u;
                    put(o, i2 * D + j, 4, u);
                }
            }
            out.p = o; out.n = rws * D * 4; break;
        }
        case RADIX: {
            const Reg *v = full(c, &r[a]);
            V5cBuf in = {v->p, v->n}, z = in_base(c, in, arg);
            out.p = z.p; out.n = z.n; break;
        }
        case FIRST: {
            const Reg *seen = full(c, &r[a]), *from = full(c, &r[xx]);
            uint64_t n = arr(c, seen, arg), mk = wmask(arg), ones = 0, last = 0;
            NEED(c, from->n >= arg, "bad new numbers");
            uint64_t next = get(from->p, 0, arg), bits = (from->n - arg) * 8, at = 0;
            for (uint64_t j = 0; j < bits; j++) if (from->p[arg + j / 8] >> (j % 8) & 1) { ones++; last = j; }
            NEED(c, !bits || (ones && last < n + ones && last / 8 == from->n - arg - 1), "bad new numbers");
            uint64_t rows_ = n + ones;
            o = reg_alloc(c, rows_ * arg);
            for (uint64_t j = 0; j < rows_; j++) {
                int fresh = bits ? j < bits && (from->p[arg + j / 8] >> (j % 8) & 1) : get(seen->p, j, arg) == 0;
                if (fresh) { put(o, j, arg, next); next = (next + 1) & mk; if (!bits) at++; }
                else { put(o, j, arg, (get(seen->p, at, arg) - (bits ? 0 : 1)) & mk); at++; }
            }
            out.p = o; out.n = rows_ * arg; break;
        }
        case 0x13: case TIMES: {
            unsigned w = arg & 255, dw = x->op == TIMES ? arg >> 8 : arg >> 8 & 255;
            const Reg *mm = full(c, &r[a]), *d = full(c, &r[xx]);
            uint64_t n = arr(c, mm, w), nd = arr(c, d, dw), mk = wmask(w), step = x->op == TIMES ? 0 : (arg >> 16) & mk;
            NEED(c, n == nd, x->op == TIMES ? "bad product" : "bad patch");
            o = reg_alloc(c, n * w);
            for (uint64_t j = 0; j < n; j++) {
                uint64_t dv = (uint64_t)sx(get(d->p, j, dw), dw) & mk, mv = get(mm->p, j, w);
                put(o, j, w, x->op == TIMES ? (mv * dv) & mk : (mv + dv * step) & mk);
            }
            out.p = o; out.n = n * w; break;
        }
        case 0x14: {
            const Reg *v = full(c, &r[a]);
            NEED(c, v->n <= 32 * MB, "bad spectrum");
            Model *m = model(c, f, arg);
            V5cBuf u = v5c_wave_run(c, &m->wave, (V5cBuf){v->p, v->n});
            out.p = u.p; out.n = u.n; break;
        }
        case 0x15: {
            const Reg *mm = full(c, &r[a]), *pp = full(c, &r[xx]), *y = full(c, &r[xx + 1]);
            uint64_t n = arr(c, mm, arg), np2 = arr(c, pp, 4), ny = arr(c, y, arg);
            int ok = np2 == ny;
            for (uint64_t j = 1; ok && j < np2; j++) ok = get(pp->p, j, 4) > get(pp->p, j - 1, 4);
            NEED(c, ok && (!np2 || get(pp->p, np2 - 1, 4) < n), "bad exact values");
            o = reg_alloc(c, n * arg);
            memcpy(o, mm->p, n * arg);
            for (uint64_t j = 0; j < np2; j++) memcpy(o + get(pp->p, j, 4) * arg, y->p + j * arg, arg);
            out.p = o; out.n = n * arg; break;
        }
        case 0x16: {
            uint64_t n = arr(c, &r[a], 8);
            double div = pow(10.0, (double)xx);
            o = reg_alloc(c, n * arg);
            for (uint64_t j = 0; j < n; j++) {
                double v = (double)(int64_t)get(r[a].p, j, 8) / div;
                if (arg == 4) { float fv = (float)v; uint32_t u; memcpy(&u, &fv, 4); put(o, j, 4, u); }
                else { uint64_t u; memcpy(&u, &v, 8); put(o, j, 8, u); }
            }
            out.p = o; out.n = n * arg; out.rep = r[a].rep; break;
        }
        case 0x17: {
            const Reg *u = full(c, &r[a]), *v = full(c, &r[xx]);
            o = reg_alloc(c, u->n + v->n);
            memcpy(o, u->p, u->n); memcpy(o + u->n, v->p, v->n);
            out.p = o; out.n = u->n + v->n; break;
        }
        case TOKENS: {
            Model *m = model(c, f, arg);
            const Reg *v = full(c, &r[a]);
            uint64_t n = arr(c, v, xx), total = 0;
            for (uint64_t j = 0; j < n; j++) NEED(c, get(v->p, j, xx) < m->words.n, "bad tokens");
            for (uint64_t j = 0; j < n; j++) total += m->words.len[get(v->p, j, xx)];
            NEED(c, total <= 32 * MB, "bad tokens");
            o = reg_alloc(c, total);
            uint64_t z = 0;
            for (uint64_t j = 0; j < n; j++) { uint64_t id = get(v->p, j, xx); memcpy(o + z, m->words.b + m->words.off[id], m->words.len[id]); z += m->words.len[id]; }
            out.p = o; out.n = total; break;
        }
        case SYMBOLS: {
            const Reg *v = full(c, &r[a]);
            NEED(c, v->n >= 36 && v5c_le(v->p, 4) <= 16 * MB, "bad symbol stream");
            Model *m = model(c, f, arg);
            uint64_t n = v5c_le(v->p, 4);
            uint16_t *s2 = v5c_symbols(c, (V5cBuf){v->p + 4, v->n - 4}, n, &m->words);
            o = reg_alloc(c, 2 * n);
            for (uint64_t j = 0; j < n; j++) put(o, j, 2, s2[j]);
            out.p = o; out.n = 2 * n; break;
        }
        case SIZES: {
            const Reg *v = full(c, &r[a]);
            Model *m = model(c, f, arg);
            NEED(c, v->n >= 20 && v5c_le(v->p, 4) * m->sizes.width <= 32 * MB, "bad stream of differences");
            V5cBuf u = v5c_differences(c, (V5cBuf){v->p + 4, v->n - 4}, v5c_le(v->p, 4), &m->sizes);
            out.p = u.p; out.n = u.n; break;
        }
        case FILTER: {
            const Reg *d = full(c, &r[a]);
            arr(c, d, 2);
            const Reg *k2 = full(c, &r[xx]);
            V5cBuf u = v5c_filtered(c, (V5cBuf){d->p, d->n}, (V5cBuf){k2->p, k2->n}, k2->n % 2 == 0, arg);
            out.p = u.p; out.n = u.n; break;
        }
        case GREEN: {
            unsigned w = arg & 255, ch = arg >> 8;
            const Reg *v = full(c, &r[a]);
            uint64_t n = arr(c, v, w), mk = wmask(w), half = 1ull << (8 * w - 1);
            NEED(c, n % ch == 0, "bad colours");
            o = reg_alloc(c, n * w);
            memcpy(o, v->p, n * w);
            for (uint64_t j = 0; j < n; j += ch) {
                uint64_t g1 = get(o, j + 1, w);
                put(o, j, w, (get(o, j, w) + g1 - half) & mk);
                put(o, j + 2, w, (get(o, j + 2, w) + g1 - half) & mk);
            }
            out.p = o; out.n = n * w; break;
        }
        case MOTION: {
            const Reg *v = full(c, &r[a]), *vec = full(c, &r[xx]);
            V5cBuf u = v5c_motion(c, (V5cBuf){v->p, v->n}, (V5cBuf){vec->p, vec->n}, arg);
            out.p = u.p; out.n = u.n; break;
        }
        case 0x10: {
            const Reg *v = full(c, &r[a]);
            V5cBuf u = v5c_predict(c, (V5cBuf){v->p, v->n}, arg & 255, xx & 15, xx >> 4, arg >> 8);
            out.p = u.p; out.n = u.n; break;
        }
        case 0x11: {
            V5cArchive *t;
            if (arg) t = model(c, f, arg - 1)->arc;
            else { const Reg *v = full(c, &r[a]); t = v5c_archive(c, (V5cBuf){v->p, v->n}); }
            static const uint32_t code[12] = {0x61, 0, 0x62, 0x63, 0x40, 0x41, 0x42, 0x43, 0x50, 0x51, 0x52, 0x53};
            uint32_t cd = code[v5c_archive_dtype(t)]; uint64_t prod;
            v5c_archive_shape(t, &prod);
            NEED(c, cd == f->cols[col].c.elem && mul_sat(prod, WIDTH(cd)) == rows * width && (WIDTH(cd) == 1 || prod < UINT64_MAX / 8), "bad tensor archive");
            V5cBuf u;
            if (arg) { const Reg *v = full(c, &r[a]); u = v5c_archive_payload(c, t, (V5cBuf){v->p, v->n}); }
            else u = v5c_archive_step(c, t);
            out.p = u.p; out.n = u.n; break;
        }
        default: v5c_fail(c, "unknown decoder instruction");
        }
        NEED(c, out.n <= V5C_REG_MAX, "a register is larger than the size limit of this reader");
        r[x->out] = out;
    }
    v5c_fail(c, "a chunk does not give its column");
}

/* ------------------------------------------------------------------ the interface */

#define CALL(f, err, errlen)                                                                   \
    V5cCtx c; c.tmp = &(f)->tmp; c.work = 0;                                                   \
    if (setjmp(c.jb)) {                                                                        \
        if ((err) && (errlen)) snprintf((err), (errlen), "%s", c.msg);                         \
        v5c_release(&(f)->tmp, 0);                                                             \
        return -1;                                                                             \
    }

/* SPEC 19.19: a column whose values stand in "parts". For every row asked for: the last run that begins at or before it */
static void run_column(V5cCtx *c, V5cFile *f, uint32_t i, const uint64_t *start, const uint64_t *count, uint64_t n, uint8_t *out, uint64_t out_len);
static uint32_t child_of(const V5cFile *f, uint32_t i, uint32_t role) { for (uint32_t j = 0; j < f->nc; j++) if (f->cols[j].c.parent == i && f->cols[j].c.role == role) return j; return NONE; }
static void read_rows(V5cCtx *c, V5cFile *f, uint32_t i, const uint64_t *start, const uint64_t *count, uint64_t n, uint8_t *out, uint64_t out_len) {
    NEED(c, i < f->nc, "no such column");
    Col *q = &f->cols[i];
    uint64_t w = q->c.width;
    if (w && !q->c.parts && q->c.rows && child_of(f, i, 37) != NONE) { run_column(c, f, i, start, count, n, out, out_len); return; }
    NEED(c, w && (q->c.parts || !q->c.rows), "the column has no rows of its own");
    for (uint64_t k = 0; k < n; k++) {
        uint64_t s = start[k], m = count[k];
        NEED(c, s <= q->c.rows && m <= q->c.rows - s, "rows out of range");
        NEED(c, mul_sat(m, w) <= out_len, "the output is too small");
        out_len -= m * w;
        while (m) {
            if (!q->has || s < q->cs || s >= q->ce) {
                uint32_t kk = 0;
                while (f->parts[q->plist[kk]].first + f->parts[q->plist[kk]].rows <= s) kk++;
                Part *p = tables(c, f, q->plist[kk]);
                uint64_t lo = 0, hi = p->chunks, x = s - p->first;       /* the last chunk whose first row is <= x */
                while (hi - lo > 1) { uint64_t mid = (lo + hi) / 2; if (p->firsts[mid] <= x) lo = mid; else hi = mid; }
                size_t mark = v5c_mark(c);
                q->has = 0;
                V5cBuf d = decode(c, f, q->plist[kk], lo, i);
                if (q->ccap < d.n || !q->cd) {
                    uint8_t *nd = (uint8_t *)realloc(q->cd, d.n ? d.n : 1);
                    NEED(c, nd != NULL, "out of memory");
                    q->cd = nd; q->ccap = d.n;
                }
                memcpy(q->cd, d.p, d.n);
                q->cs = p->first + p->firsts[lo]; q->ce = p->first + p->firsts[lo + 1]; q->has = 1;
                v5c_release(c->tmp, mark);
            }
            uint64_t take = q->ce - s < m ? q->ce - s : m;
            memcpy(out, q->cd + (s - q->cs) * w, take * w);
            out += take * w; s += take; m -= take;
        }
    }
    NEED(c, !out_len, "the output is too large");
}

static void run_column(V5cCtx *c, V5cFile *f, uint32_t i, const uint64_t *start, const uint64_t *count, uint64_t n, uint8_t *out, uint64_t out_len) {
    const uint32_t kid[3] = {child_of(f, i, 32), child_of(f, i, 37), child_of(f, i, 33)};
    NEED(c, kid[0] != NONE && kid[1] != NONE && kid[2] != NONE, "runs: a part is missing");
    const V5cCol *q = &f->cols[i].c, *p = &f->cols[kid[0]].c, *a = &f->cols[kid[1]].c, *b = &f->cols[kid[2]].c;
    const uint64_t w = q->width, zero = 0, nr = a->rows;
    NEED(c, p->width == w && nr && b->rows == nr && (a->elem == 0x52 || a->elem == 0x53) && (b->elem == 0x52 || b->elem == 0x53) && !a->rank && !b->rank && nr < 1ull << 36, "runs: their columns");
    const size_t mark = v5c_mark(c);
    uint8_t *ab = (uint8_t *)v5c_alloc(c, nr * a->width), *bb = (uint8_t *)v5c_alloc(c, nr * b->width);
    read_rows(c, f, kid[1], &zero, &nr, 1, ab, nr * a->width);
    read_rows(c, f, kid[2], &zero, &nr, 1, bb, nr * b->width);
#define AT(k) ((k) < nr ? v5c_le(ab + (k) * a->width, (unsigned)a->width) : q->rows)
    NEED(c, !AT(0), "runs: the first does not begin at row 0");
    for (uint64_t k = 0; k < nr; k++) {
        const uint64_t s = AT(k), e = AT(k + 1), r = v5c_le(bb + k * b->width, (unsigned)b->width);
        NEED(c, e > s && r <= p->rows && e - s <= p->rows - r, "runs: out of order or outside of the parts");
    }
    for (uint64_t z = 0; z < n; z++) {
        uint64_t s = start[z], m = count[z], k = 0, hi = nr;
        NEED(c, s <= q->rows && m <= q->rows - s, "rows out of range");
        NEED(c, mul_sat(m, w) <= out_len, "the output is too small");
        out_len -= m * w;
        while (hi - k > 1) { const uint64_t mid = (k + hi) / 2; if (AT(mid) <= s) k = mid; else hi = mid; }
        for (; m; k++) {
            const uint64_t e = AT(k + 1), take = e - s < m ? e - s : m, from = v5c_le(bb + k * b->width, (unsigned)b->width) + (s - AT(k));
            read_rows(c, f, kid[0], &from, &take, 1, out, take * w);
            out += take * w; s += take; m -= take;
        }
    }
#undef AT
    v5c_release(c->tmp, mark);
    NEED(c, !out_len, "the output is too large");
}

int v5c_read(V5cFile *f, uint32_t col, const uint64_t *start, const uint64_t *count, uint64_t n, uint8_t *out, uint64_t out_len, char *err, size_t errlen) {
    CALL(f, err, errlen);
    read_rows(&c, f, col, start, count, n, out, out_len);
    v5c_release(&f->tmp, 0);
    return 0;
}

int v5c_part(V5cFile *f, uint32_t col, uint32_t k, V5cPart *o, char *err, size_t errlen) {
    CALL(f, err, errlen);
    NEED(&c, col < f->nc && k < f->cols[col].c.parts, "no such partition");
    Part *p = tables(&c, f, f->cols[col].plist[k]);
    o->first = p->first; o->rows = p->rows; o->chunks = p->chunks; o->levels = p->levels; o->flags = p->flags; o->grain = p->grain; o->chunk = p->chunk; o->ncols = p->ncols;
    o->tables = p->t; o->tables_len = p->blobs;
    v5c_release(&f->tmp, 0);
    return 0;
}

/* a value of a level table, or of a column, as a number that compares like numpy does it: kind 'i', 'u' or 'f' */
typedef struct { int kind; int64_t i; uint64_t u; double d; } Num;
static int le_num(Num a, Num b) { return a.kind == 'i' ? a.i <= b.i : a.kind == 'u' ? a.u <= b.u : a.d <= b.d; }
static Num bound(int kind, const uint8_t *p) {
    Num n = {kind, 0, 0, 0}; uint64_t v = v5c_le(p, 8);
    if (kind == 'i') n.i = (int64_t)v; else if (kind == 'u') n.u = v; else memcpy(&n.d, &v, 8);
    return n;
}
static double half_value(uint32_t h) {
    uint32_t e = h >> 10 & 31, m = h & 1023; double s = h & 0x8000 ? -1.0 : 1.0;
    if (e == 0) return s * ldexp((double)m, -24);
    if (e == 31) return m ? NAN : s * INFINITY;
    return s * ldexp((double)(m | 1024), (int)e - 25);
}

/* leaves of a partition: its tables, then 2^group chunks each */
static uint64_t leaves(const Part *p) { return 1 + v5c_up(p->chunks, 1ull << p->group) / (1ull << p->group); }
static void leaf(const Part *p, uint64_t j, uint64_t *from, uint64_t *to) {
    const uint64_t size = 1ull << p->group;
    *from = j ? p->blobs + p->start[(j - 1) * size] : 0;
    *to = !j ? p->blobs : j * size < p->chunks ? p->blobs + p->start[j * size] : p->len;
}

static void verify(V5cCtx *c, V5cFile *f) {
    for (uint32_t k = 0; k < f->np; k++) {
        Part *p = &f->parts[k];
        size_t mark = v5c_mark(c);
        V5cBuf b = at(c, f, p->off, p->len);
        if (f->ver == 5) NEED(c, digest_is(b.p, b.n, p->sha), "partition digest mismatch");
        tables(c, f, k);
        if (f->ver == 6 && !V5C_NOSUMS) {
            uint8_t d[32];
            uint64_t n = leaves(p);
            uint8_t *all = (uint8_t *)v5c_alloc(c, 32 * n);
            for (uint64_t j = 0; j < n; j++) { uint64_t from, to; leaf(p, j, &from, &to); sha_after(0, b.p + from, to - from, all + 32 * j); }
            sha_after(1, all, 32 * n, d);
            NEED(c, !memcmp(d, p->sha, 32), "partition digest mismatch");
        }
        const uint8_t *t = p->t;
        NEED(c, v5c_zero(t + p->table_end, p->blobs - p->table_end) && v5c_zero(b.p + p->blobs + p->start[p->chunks], p->len - p->blobs - p->start[p->chunks]), "non-zero padding");
        if (p->flags & 2) {
            uint64_t e = p->rowmap + v5c_up(v5c_up(p->rows, 1ull << p->grain) >> p->grain, 256) / 256 * 260;
            NEED(c, e >= p->table || v5c_zero(t + e, p->table - e), "non-zero padding");
        }
        if (p->flags & 4) {
            int ok = t[0] == p->ncols && v5c_zero(t + 1, 7);
            for (uint32_t j = 0; ok && j < p->ncols; j++) ok = v5c_le(t + 8 + 4 * j, 4) == p->cols[j];
            NEED(c, ok, "bad level table");
        }
        for (uint32_t j = 0; j < p->ncols; j++) {
            uint32_t col = p->cols[j], elem = f->cols[col].c.elem;
            int kind = elem >> 4 == 4 ? 'i' : elem >> 4 == 6 ? 'f' : 'u';
            uint64_t pos = 8 + v5c_up(4ull * p->ncols, 8), nb = 0, bat[8], bn[8];
            if (p->flags & 4) {
                for (int lv = (int)p->levels - 2; lv >= 0; lv--) {
                    uint64_t n = nodes_n(p->chunks, (unsigned)lv);
                    bat[nb] = pos + 16 * n * j; bn[nb++] = n;
                    pos += 16 * n * p->ncols;
                }
                for (uint64_t z = 0; z + 1 < nb; z++)
                    for (uint64_t i = 0; i < bn[z + 1]; i++) {
                        const uint8_t *a = t + bat[z] + 16 * (i >> 8), *bb = t + bat[z + 1] + 16 * i;
                        NEED(c, le_num(bound(kind, a), bound(kind, bb)) && le_num(bound(kind, bb + 8), bound(kind, a + 8)), "a level table does not cover the level below");
                    }
            }
            for (uint64_t q = 0; q < p->chunks; q++) {
                size_t m2 = v5c_mark(c);
                V5cBuf d = decode(c, f, k, q, col);
                if (nb) {
                    unsigned w = WIDTH(elem); uint64_t n = d.n / w; int any = 0; Num lo = {kind, 0, 0, 0}, hi = lo;
                    for (uint64_t i = 0; i < n; i++) {
                        uint64_t v = v5c_le(d.p + i * w, w); Num x = {kind, 0, 0, 0};
                        if (kind == 'i') x.i = sx(v, w);
                        else if (kind == 'u') x.u = v;
                        else {
                            if (w == 2) x.d = half_value((uint32_t)v);
                            else if (w == 4) { float fl; uint32_t u = (uint32_t)v; memcpy(&fl, &u, 4); x.d = fl; }
                            else memcpy(&x.d, &v, 8);
                            if (x.d != x.d) continue;
                        }
                        if (!any) { lo = hi = x; any = 1; }
                        else { if (!le_num(lo, x)) lo = x; if (!le_num(x, hi)) hi = x; }
                    }
                    const uint8_t *nd = t + bat[nb - 1] + 16 * q;
                    NEED(c, !any || (le_num(bound(kind, nd), lo) && le_num(hi, bound(kind, nd + 8))), "a value is outside its level table");
                }
                v5c_release(c->tmp, m2);
            }
        }
        v5c_release(c->tmp, mark);
    }
    for (uint32_t i = 0; i < f->nm; i++) {
        Model *m = model(c, f, i);
        uint64_t e = m->off + m->stored;
        V5cBuf pad = at(c, f, e, v5c_up(e, 8) - e);
        NEED(c, v5c_zero(pad.p, pad.n), "non-zero padding");
    }
}

int v5c_verify(V5cFile *f, char *err, size_t errlen) {
    CALL(f, err, errlen);
    if (!V5C_NOSUMS && f->ver == 6) {
        uint8_t two[64], d[32];
        const uint32_t B = v5c_hdr_at(at(&c, f, 0, V5C_PREFIX).p);
        V5cBuf h = at(&c, f, B + 168, 32), prog = at(&c, f, f->area[0], f->area[1]);
        sha_after(0, prog.p, prog.n, two); memcpy(two + 32, h.p, 32);
        sha_after(2, two, 64, d);
        NEED(&c, !memcmp(d, f->data_sha, 32), "data digest mismatch");
    } else if (!V5C_NOSUMS) {
        V5cBuf db = at(&c, f, f->dstart, f->size - 72 - f->dstart);
        NEED(&c, digest_is(db.p, db.n, f->data_sha), "data digest mismatch");
    }
    verify(&c, f);
    v5c_release(&f->tmp, 0);
    return 0;
}

/* ---------------------------------------------------------------- the safe class: SPEC-SAFE 2 and 3 */

/* all rows of a column in one piece */
static const uint8_t *safe_all(V5cCtx *c, V5cFile *f, uint32_t col) {
    const V5cCol *q = &f->cols[col].c;
    uint64_t zero = 0, rows = q->rows, n = mul_sat(rows, q->width);
    NEED(c, n < 1ull << 40, "safe: limit");
    uint8_t *b = (uint8_t *)v5c_alloc(c, n ? n : 1);
    if (rows) read_rows(c, f, col, &zero, &rows, 1, b, n);
    return b;
}
static int safe_utf8(const uint8_t *p, uint64_t n) {
    for (uint64_t i = 0; i < n;) {
        unsigned b = p[i], more = b < 0x80 ? 0 : b >= 0xC2 && b < 0xE0 ? 1 : b >= 0xE0 && b < 0xF0 ? 2 : b >= 0xF0 && b < 0xF5 ? 3 : 9;
        if (more == 9 || more > n - 1 - i) return 0;
        uint32_t v = more ? b & (0x3Fu >> more) : b;
        for (unsigned k = 1; k <= more; k++) { if (p[i + k] >> 6 != 2) return 0; v = v << 6 | (p[i + k] & 63); }
        if ((more == 2 && (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF))) || (more == 3 && (v < 0x10000 || v > 0x10FFFF))) return 0;
        i += 1 + more;
    }
    return 1;
}
static int safe_array(uint32_t dtype, unsigned rank) {
    static const unsigned char most[] = {3, 4, 2, 1, 2, 8}, least[] = {2, 4, 1, 1, 2, 1};
    return dtype >= 0xE1 && dtype <= 0xE6 && rank >= least[dtype - 0xE1] && rank <= most[dtype - 0xE1];
}
/* structs, complex numbers and fractions: made of columns of their own (19.24) */
static int fielded(uint32_t d) { return d == 0xF1 || (d >= 0xA1 && d <= 0xA3) || (d >= 0xA8 && d <= 0xB3); }
static uint32_t complex_of(uint32_t d) { return d >= 0xA1 && d <= 0xA3 ? d - 0xA1 + 0x61 : d >= 0xA8 && d <= 0xAB ? d - 0xA8 + 0x40 : d >= 0xAC && d <= 0xAF ? d - 0xAC + 0x50 : 0; }
/* the list of an enum -> how many names; 0: bad. "ENM5", 1 with numbers, bytes of a length, 0 0, how many; each: withdrawn or not, its number, its length, itself; "enm5" */
static int text_order(const void *a, const void *b) { const V5cBuf *x = (const V5cBuf *)a, *y = (const V5cBuf *)b; const int c = memcmp(x->p, y->p, x->n < y->n ? x->n : y->n); return c ? c : (x->n > y->n) - (x->n < y->n); }
static uint32_t enum_list(V5cCtx *c, const uint8_t *b, uint64_t n) {
    if (n < 16 || memcmp(b, "ENM5", 4) || memcmp(b + n - 4, "enm5", 4) || b[4] > 1 || (b[5] != 1 && b[5] != 2) || b[6] || b[7]) return 0;
    const uint64_t m = v5c_le(b + 8, 4), least = 1 + (b[4] ? 8 : 0) + (uint64_t)b[5];
    if (!m || m > (n - 16) / (least + 1)) return 0;
    const size_t mark = v5c_mark(c);
    V5cBuf *name = (V5cBuf *)v5c_alloc(c, m * sizeof *name), *num = (V5cBuf *)v5c_alloc(c, m * sizeof *num);
    uint64_t o = 12, j = 0;
    for (; j < m && o + least <= n - 4; j++) {
        const uint64_t len = v5c_le(b + o + least - b[5], b[5]);
        if (b[o] > 1) break;
        num[j].p = b + o + 1; num[j].n = 8;
        o += least;
        if (!len || len > n - 4 - o || !safe_utf8(b + o, len)) break;
        name[j].p = b + o; name[j].n = len; o += len;
    }
    int good = j == m && o == n - 4;
    for (int k = 0; k < 1 + b[4] && good; k++) {
        V5cBuf *x = k ? num : name;
        qsort(x, m, sizeof *x, text_order);
        for (uint64_t q = 1; q < m && good; q++) good = text_order(&x[q - 1], &x[q]) != 0;
    }
    v5c_release(c->tmp, mark);
    return good ? (uint32_t)m : 0;
}
/* what stands behind the last zero of a hidden name */
static V5cBuf own_name(const V5cCol *q) { V5cBuf o; uint64_t s = q->name_len; while (s && q->name[s - 1]) s--; o.p = q->name + s; o.n = q->name_len - s; return o; }
/* a struct, a complex number, a fraction, an enum or bytes: its form, and the values that the form does not say. The other half of table/structs.c, written apart from it */
static void form_column(V5cCtx *c, V5cFile *f, uint32_t i) {
    const V5cCol *q = &f->cols[i].c;
    const uint32_t d = q->dtype;
    const uint8_t *t = q->extra + 4 * q->rank;
    const uint64_t tl = q->extra_len - 4ull * q->rank;
    const size_t mark = v5c_mark(c);
    uint32_t n = 0, index = NONE, unique = NONE, valid = NONE;
    for (uint32_t j = i + 1; j < f->nc; j++) {
        const V5cCol *k = &f->cols[j].c;
        if (k->parent != i) continue;
        if (!k->role) { NEED(c, fielded(d) && k->space == q->space, "struct: a field in another place"); n++; }
        else if (k->role == 1) { NEED(c, valid == NONE, "struct: two parts of one kind"); valid = j; }
        else if (k->role == 4) { NEED(c, index == NONE, "struct: two parts of one kind"); index = j; }
        else if (k->role == 5) { NEED(c, unique == NONE, "struct: two parts of one kind"); unique = j; }
        else NEED(c, !fielded(d), "struct: a part that it cannot have");
    }
    NEED(c, (index == NONE) == (unique == NONE), "struct: an index without values");
    if (d == 0x80) {
        const V5cCol *u = unique == NONE ? q : &f->cols[unique].c;
        NEED(c, q->elem == 0x50 && q->rank <= 1 && q->width && q->width <= 1u << 24 && u->dtype == 0x80 && u->elem == 0x50 && u->rank == q->rank && u->width == q->width, "bytes: a bad column");
        NEED(c, unique == NONE ? q->parts || !q->rows : !q->parts && f->spaces[u->space][0] == q->space, "bytes: a bad column");
        return;
    }
    if (d == 0x99) { NEED(c, !q->elem && !q->rank && !q->parts, "bytes: a bad column"); return; }
    if (d == 0xF2) {
        const uint32_t m = q->elem >= 0x50 && q->elem <= 0x52 && !q->rank && index == NONE ? enum_list(c, t, tl) : 0;
        NEED(c, m, "enum: a bad list of names");
        const unsigned w = WIDTH(q->elem);
        const uint64_t step = MB / w;
        uint8_t *x = (uint8_t *)v5c_alloc(c, MB), *v = valid == NONE ? NULL : (uint8_t *)v5c_alloc(c, step);
        for (uint64_t r = 0; r < q->rows; r += step) {
            const uint64_t k = q->rows - r < step ? q->rows - r : step;
            read_rows(c, f, i, &r, &k, 1, x, k * w);
            if (v) read_rows(c, f, valid, &r, &k, 1, v, k);
            for (uint64_t z = 0; z < k; z++) NEED(c, (v && !v[z]) || v5c_le(x + z * w, w) < m, "enum: a place that is not in its list");
        }
        v5c_release(c->tmp, mark);
        return;
    }
    NEED(c, !q->elem && !q->rank && !q->parts && !q->quality, "struct: values of its own");
    int deep = 0;
    for (uint32_t p = i; p != NONE && deep <= 64; p = f->cols[p].c.parent) deep += fielded(f->cols[p].c.dtype) && f->cols[p].c.role != 5;
    NEED(c, deep <= 64, "struct: nested too deep");
    uint32_t *kid = (uint32_t *)v5c_alloc(c, (n + 1ull) * 4);
    V5cBuf *name = (V5cBuf *)v5c_alloc(c, (n + 1ull) * sizeof *name);
    n = 0;
    for (uint32_t j = i + 1; j < f->nc; j++) if (f->cols[j].c.parent == i && !f->cols[j].c.role) { name[n] = own_name(&f->cols[j].c); kid[n++] = j; }
#define NAMED(k, s) (name[k].n == sizeof s - 1 && !memcmp(name[k].p, s, sizeof s - 1))
    if (d == 0xF1) {
        const int plain = tl == 13 && !memcmp(t, "{\"struct\": 1}", 13);
        NEED(c, plain || (tl > 25 && !memcmp(t, "{\"struct\": 1, \"name\": \"", 23) && !memcmp(t + tl - 2, "\"}", 2) && safe_utf8(t, tl)), "struct: a description that is not known");
        if (index != NONE) {
            const V5cCol *u = &f->cols[unique].c;
            NEED(c, !n && q->role != 5 && u->dtype == 0xF1 && f->spaces[u->space][0] == q->space && u->extra_len == q->extra_len && !memcmp(u->extra, q->extra, q->extra_len), "struct: a bad index");
        } else NEED(c, n && n <= 65535, "struct: no fields");
        for (uint32_t k = 0; k < n; k++) NEED(c, name[k].n && safe_utf8(name[k].p, name[k].n), "struct: the name of a field");
        qsort(name, n, sizeof *name, text_order);
        for (uint32_t k = 1; k < n; k++) NEED(c, text_order(&name[k - 1], &name[k]), "struct: a field that is there twice");
    } else {
        const uint32_t e = complex_of(d);
        NEED(c, !tl && index == NONE && n == (e ? 2u : 3u), "a number without its parts");
        for (uint32_t j = i + 1; j < f->nc; j++) NEED(c, f->cols[j].c.role != 1 || f->cols[j].c.parent == NONE || f->cols[j].c.parent == i || f->cols[f->cols[j].c.parent].c.parent != i || f->cols[f->cols[j].c.parent].c.role, "a part of a number with nulls of its own");
        if (e) {
            const V5cCol *x = &f->cols[kid[0]].c, *y = &f->cols[kid[1]].c;
            NEED(c, NAMED(0, "re") && NAMED(1, "im") && x->elem == e && y->elem == e && x->dtype == y->dtype && x->rank == y->rank && x->width == y->width && (x->dtype == e ? !x->rank : x->dtype >= 0xE4 && x->dtype <= 0xE6), "complex: other parts");
        } else {
            const uint32_t w = d - 0xB0 + 0x50;
            NEED(c, NAMED(0, "neg") && NAMED(1, "num") && NAMED(2, "den") && f->cols[kid[0]].c.dtype == 0x30 && f->cols[kid[1]].c.dtype == w && f->cols[kid[2]].c.dtype == w, "fraction: other parts");
            for (int k = 0; k < 3; k++) NEED(c, !f->cols[kid[k]].c.rank, "fraction: other parts");
            const unsigned b = WIDTH(w);
            const uint64_t step = 65536;
            uint8_t *s = (uint8_t *)v5c_alloc(c, 3 * step), *x = (uint8_t *)v5c_alloc(c, 16 * step), *has = s + step;
            uint32_t from[66], nf = 0;                                 /* where nulls are said: here, and by the structs around it */
            if (valid != NONE) from[nf++] = valid;
            for (uint32_t p = i; f->cols[p].c.role != 5 && nf < 66;) {
                p = f->cols[p].c.parent;
                if (p == NONE || !fielded(f->cols[p].c.dtype)) break;
                const uint32_t v = child_of(f, p, 1);
                if (v != NONE) from[nf++] = v;
            }
            for (uint64_t r = 0; r < q->rows; r += step) {
                const uint64_t k = q->rows - r < step ? q->rows - r : step;
                read_rows(c, f, kid[0], &r, &k, 1, s, k);
                read_rows(c, f, kid[1], &r, &k, 1, x, k * b); read_rows(c, f, kid[2], &r, &k, 1, x + 8 * step, k * b);
                memset(has, 1, k);
                for (uint32_t a = 0; a < nf; a++) { read_rows(c, f, from[a], &r, &k, 1, has + step, k); for (uint64_t z = 0; z < k; z++) has[z] &= has[step + z]; }
                for (uint64_t z = 0; z < k; z++) {
                    uint64_t g = v5c_le(x + z * b, b), h = v5c_le(x + 8 * step + z * b, b);
                    if (!has[z]) { NEED(c, !h && !g && !s[z], "fraction: a value under a null"); continue; }
                    NEED(c, h && s[z] < 2 && (g || !s[z]), "fraction: 0 below the line, or -0");
                    while (h) { const uint64_t o = g % h; g = h; h = o; }
                    NEED(c, g == 1, "fraction: not in lowest terms");
                }
            }
        }
    }
#undef NAMED
    v5c_release(c->tmp, mark);
}
/* S8: the extension records of a safe file. vcol.hashes first, if at all; then what a partition file says about itself, each once: "vcol.part" (version 1, table, columns, tiles, the
 * column ids and zeros to 8, per tile 72 bytes or 136) and "vcol.part.table" (version 1, how it is cut, two lengths, two texts) */
static void safe_records(V5cCtx *c, V5cFile *f) {
    const uint8_t *p = f->part[6].p;
    const uint64_t n = v5c_le(p + 4, 4);
    int part = 0, table = 0, ids = 0;
    NEED(c, n <= 4, "safe S8");
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t *x = p + 16 + 24 * i, *name = p + 16 + 24 * n + v5c_le(x + 8, 4), *d = p + 16 + 24 * n + v5c_le(x + 16, 4);
        const uint64_t flags = v5c_le(x + 4, 4), nl = v5c_le(x + 12, 4), len = v5c_le(x + 20, 4);
        NEED(c, v5c_le(x, 4) == NONE, "safe S8");
        if (nl == 11 && !memcmp(name, "vcol.hashes", 11)) { NEED(c, !i && flags == 2, "safe S8"); continue; }
        if (nl == 15 && !memcmp(name, "vcol.rowids.raw", 15)) {      /* the next id, then runs of ids: a first one and how many */
            uint64_t rows = 0;
            NEED(c, !ids++ && flags == 2 && len >= 24 && len % 16 == 8, "safe S8");
            for (uint64_t q = 8; q < len; q += 16) { const uint64_t a = v5c_le(d + q, 8), m = v5c_le(d + q + 8, 8); NEED(c, m && m <= f->rows - rows && a <= v5c_le(d, 8) && m <= v5c_le(d, 8) - a, "safe S8"); rows += m; }
            NEED(c, rows == f->rows, "safe S8");
            continue;
        }
        NEED(c, !flags && len >= 16 && v5c_le(d, 4) == 1, "safe S8");
        const uint64_t a = v5c_le(d + 8, 4), b = v5c_le(d + 12, 4);
        if (nl == 9 && !memcmp(name, "vcol.part", 9)) {
            const uint64_t head = 16 + v5c_up(4 * a, 8);
            NEED(c, !part++ && len >= head && (len == head + 72 * b || len == head + 136 * b) && v5c_zero(d + 16 + 4 * a, head - 16 - 4 * a), "safe S8");
        } else NEED(c, nl == 15 && !memcmp(name, "vcol.part.table", 15) && !table++ && len == 16 + a + b, "safe S8");
    }
}
/* vcol.hashes: section 4.1 */
static void safe_hashes(V5cCtx *c, V5cFile *f) {
    const uint8_t *x = f->part[6].p;
    uint64_t have = v5c_le(x + 36, 4), at_hash = 48 + 16ull * f->np, used = 0;
    uint8_t d[32];
    if (v5c_le(x + 28, 4) != 11) return;                               /* S8: it is the first record, or not there */
    x += 16 + 24 * v5c_le(x + 4, 4) + 11;
    NEED(c, have >= at_hash && !memcmp(x, "HSH5", 4) && x[4] == f->ver - 4 && x[5] == 1 && v5c_zero(x + 6, 2) && v5c_le(x + 8, 4) == f->np && v5c_zero(x + 12, 4), "safe 4.1: head");
    uint64_t foot = f->size - 72, master = v5c_le(at(c, f, foot, 72).p + 40, 8);
    V5cBuf m = at(c, f, master, 32);
    V5cBuf prog = at(c, f, v5c_le(m.p + 16, 8), v5c_le(m.p + 24, 8));
    if (f->ver == 6) sha_after(0, prog.p, prog.n, d); else v5c_sha256(prog.p, prog.n, d);
    NEED(c, V5C_NOSUMS || !memcmp(d, x + 16, 32), "safe 4.1: programs");
    for (uint32_t i = 0; i < f->np; i++) {
        const uint8_t *r = x + 48 + 16ull * i;
        NEED(c, r[12] <= 16 && v5c_zero(r + 13, 3), "safe 4.1: group size");
        const Part *p = tables(c, f, i);
        NEED(c, f->ver == 5 || r[12] == p->group, "safe 4.1: group size");
        uint64_t size = 1ull << r[12], n = 1 + p->chunks / size + (p->chunks % size != 0);
        NEED(c, v5c_le(r, 8) == used && v5c_le(r + 8, 4) == n && have >= at_hash + 32 * (used + n), "safe 4.1: number of hashes");
        for (uint64_t k = 0; k < n; k++, used++) {                     /* 0: before the chunks */
            uint64_t from = k ? p->blobs + p->start[(k - 1) * size] : 0, to = !k ? p->blobs : k + 1 < n ? p->blobs + p->start[k * size] : p->len;
            size_t mark = v5c_mark(c);
            V5cBuf b = at(c, f, p->off + from, to - from);
            if (f->ver == 6) sha_after(0, b.p, b.n, d); else v5c_sha256(b.p, b.n, d);
            NEED(c, V5C_NOSUMS || !memcmp(d, x + at_hash + 32 * used, 32), "safe 4.1: a hash");
            v5c_release(c->tmp, mark);
        }
    }
    NEED(c, have == at_hash + 32 * used, "safe 4.1: length");
}
/* ---------------------------------------------------------------- trees: SPEC 19.16 */

static uint64_t tree_at(const uint8_t *p, const V5cCol *q, uint64_t i) { unsigned w = (unsigned)WIDTH(q->elem); return v5c_le(p + i * w, w); }
/* no key twice: every pair of a small tree, a table of hashes for a large one */
static void tree_keys(V5cCtx *c, const uint8_t *v, const uint8_t *b, const uint64_t *from, const uint64_t *len, uint64_t n) {
    uint64_t room = 16;
    while (room < 2 * n) room *= 2;
    uint64_t *slot = (uint64_t *)v5c_zalloc(c, 8 * room);
    for (uint64_t i = 0; i < n; i++) {
        if (v && !v[i]) continue;
        uint64_t h = 1469598103934665603ull;
        for (uint64_t k = 0; k < len[i]; k++) h = (h ^ b[from[i] + k]) * 1099511628211ull;
        for (h = (h ^ h >> 29) & (room - 1); slot[h]; h = (h + 1) & (room - 1)) {
            uint64_t j = slot[h] - 1;
            NEED(c, len[j] != len[i] || memcmp(b + from[j], b + from[i], len[i]), "tree: a key twice");
        }
        slot[h] = i + 1;
    }
}
typedef struct { const uint8_t *valid, *bytes; uint64_t *from, *len; } Keys;      /* from NULL: there are none */
static Keys keys_of(V5cCtx *c, V5cFile *f, uint32_t col, uint64_t total) {
    Keys o = {NULL, NULL, NULL, NULL};
    uint32_t part[96];                                                 /* roles end at 80 */
    if (col == NONE) return o;
    memset(part, 0xFF, sizeof part);
    for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].c.parent == col) part[f->cols[i].c.role] = i;
    const V5cCol *k = &f->cols[col].c;
    o.from = (uint64_t *)v5c_alloc(c, 8 * total + 8); o.len = (uint64_t *)v5c_alloc(c, 8 * total + 8);
    if (part[1] != NONE) o.valid = safe_all(c, f, part[1]);
    if (k->elem || part[4] != NONE) {                                  /* numbers; or numbers of texts, which are all different */
        const uint32_t from = k->elem ? col : part[4];
        const unsigned w = (unsigned)WIDTH(f->cols[from].c.elem);
        o.bytes = safe_all(c, f, from);
        for (uint64_t i = 0; i < total; i++) { o.from[i] = i * w; o.len[i] = w; }
        return o;
    }
    NEED(c, part[2] != NONE && part[3] != NONE, "tree: keys");
    const uint8_t *e = safe_all(c, f, part[2]);
    uint64_t was = 0;
    o.bytes = safe_all(c, f, part[3]);
    for (uint64_t i = 0; i < total; i++) { uint64_t z = v5c_le(e + 8 * i, 8); NEED(c, z >= was && z <= f->cols[part[3]].c.rows, "tree: keys"); o.from[i] = was; o.len[i] = z - was; was = z; }
    return o;
}
/* one child of a tree or of the nodes or edges of a graph. own: it stands in the space of its parent */
static void tree_part(V5cCtx *c, V5cFile *f, uint32_t t, uint32_t i, uint64_t space, uint32_t most) {
    const V5cCol *q = &f->cols[t].c, *k = &f->cols[i].c;
    int own = k->role == 1 || k->role == 2;
    uint64_t tail = k->extra_len - 4ull * k->rank;
    NEED(c, k->space == (own ? q->space : space), "tree: a part in the wrong space");
    if (!k->role) {
        uint32_t a = k->name_len, b;
        while (a && k->name[a - 1]) a--;
        NEED(c, a && a < k->name_len && safe_utf8(k->name + a, k->name_len - a), "tree: name of a field");
        for (uint32_t j = 0; j < i; j++) {
            const V5cCol *o = &f->cols[j].c;
            if (o->parent != t || o->role) continue;
            for (b = o->name_len; b && o->name[b - 1];) b--;
            NEED(c, o->name_len - b != k->name_len - a || memcmp(o->name + b, k->name + a, k->name_len - a), "tree: a field twice");
        }
    } else if (k->role == 17) NEED(c, (k->dtype == 0xE8 || k->dtype == 0xE9) && !k->nulls, "tree: kinds");
    else if (k->role == 19) NEED(c, (k->dtype == 0x90 || ((k->dtype == 0x43 || k->dtype == 0x53) && k->elem == k->dtype)) && !k->rank && !tail, "tree: keys");
    else if (k->role == 56) NEED(c, 1, "machine: values");               /* of any type */
    else if (k->role == 62) NEED(c, k->dtype == 0xEA, "machine: documents");
    else {
        NEED(c, k->dtype == k->elem && k->elem >= 0x50 && k->elem <= most && !k->rank && !tail && !k->nulls, "tree: a part");
        NEED(c, own ? k->elem == (k->role == 1 ? 0x50u : 0x53u) : 1, "tree: a part");
        for (uint32_t j = i + 1; j < f->nc; j++) NEED(c, f->cols[j].c.parent != i || (!own && (f->cols[j].c.role == 32 || f->cols[j].c.role == 33 || f->cols[j].c.role == 37)), "tree: a part with children");
    }
}
static void ids_index(V5cCtx *c, V5cFile *f, uint32_t t, uint32_t i, uint32_t keys, const uint8_t *ends, uint32_t nodes);      /* SPEC 19.20, below */
static void tree_column(V5cCtx *c, V5cFile *f, uint32_t t) {
    const V5cCol *q = &f->cols[t].c;
    uint32_t kid[64];
    uint64_t space = NONE;
    memset(kid, 0xFF, sizeof kid);
    NEED(c, !q->elem && !q->rank, "tree: the column");
    int bfs = -1, many = 0;
    for (int k = 0; k < 4; k++) {
        char s[96];
        int n = snprintf(s, sizeof s, "{\"tree\": 1, \"order\": \"%s\", \"roots\": \"%s\"}", k & 1 ? "bfs" : "dfs", k & 2 ? "many" : "one");
        if (q->extra_len == (uint32_t)n && !memcmp(q->extra, s, (size_t)n)) { bfs = k & 1; many = k >> 1; }
    }
    NEED(c, bfs >= 0, "tree: settings");
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5cCol *k = &f->cols[i].c;
        if (k->parent != t) continue;
        NEED(c, k->role <= 2 || k->role == 9 || k->role == 10 || (k->role >= 15 && k->role <= 19) || k->role == 31, "tree: a part it does not have");
        NEED(c, !k->role || kid[k->role] == NONE, "tree: a part twice");
        if (k->role) kid[k->role] = i;
    }
    NEED(c, kid[2] != NONE, "tree: no ends");
    for (uint32_t s = 0; s < f->ns; s++) if (f->spaces[s][2] == kid[2]) { NEED(c, space == NONE, "tree: ends"); space = s; }
    NEED(c, space != NONE && f->spaces[space][0] == q->space, "tree: space");
    NEED(c, (kid[15] == NONE) != (kid[31] == NONE) && (kid[16] == NONE || kid[15] != NONE) && (kid[31] == NONE || !bfs), "tree: link or depth");
    for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].c.parent == t && f->cols[i].c.role != 10) tree_part(c, f, t, i, space, f->cols[i].c.role == 31 ? 0x52 : 0x53);
    const uint64_t rows = q->rows, total = f->spaces[space][1];
    const uint8_t *valid = kid[1] == NONE ? NULL : safe_all(c, f, kid[1]), *ends = safe_all(c, f, kid[2]), *all[32] = {0};
    for (int r = 0; r < 32; r++) if (r == 9 || (r >= 15 && r != 17 && r != 19)) if (kid[r] != NONE) all[r] = safe_all(c, f, kid[r]);
    Keys key = keys_of(c, f, kid[19], total);
    uint64_t from = 0, nulls = 0;
    for (uint64_t r = 0; r < rows; r++) {
        const uint64_t to = v5c_le(ends + 8 * r, 8), n = to - from;
        NEED(c, to >= from && to <= total && n < 1ull << 40 && (!valid || valid[r] < 2) && (!valid || valid[r] || !n), "tree: ends");
        size_t mark = v5c_mark(c);
        /* the parent of every node (NONE64: a root), its depth, the end of its subtree, its last child */
        const uint64_t root = UINT64_MAX;
        uint64_t *par = (uint64_t *)v5c_alloc(c, 8 * n + 8), *stack = (uint64_t *)v5c_alloc(c, 8 * n + 8), *size = (uint64_t *)v5c_alloc(c, 8 * n + 8), *last = (uint64_t *)v5c_alloc(c, 8 * n + 8), high = 0;
        for (uint64_t i = 0; i < n; i++) {
            if (all[31]) {                                             /* the stack holds the way from the root to the node before */
                uint64_t d = tree_at(all[31], &f->cols[kid[31]].c, from + i);
                NEED(c, d <= high && (i || !d), "tree: depth");
                par[i] = d ? stack[d - 1] : root;
                stack[d] = i; high = d + 1;
            } else {
                uint64_t l = tree_at(all[15], &f->cols[kid[15]].c, from + i);
                NEED(c, l <= i, "tree: link");
                par[i] = l ? i - l : root;
                if (!bfs) {
                    while (high && par[i] != root && stack[high - 1] != par[i]) high--;
                    if (par[i] == root) high = 0;
                    NEED(c, high || par[i] == root, "tree: not depth first");
                    stack[high++] = i;
                } else if (i) NEED(c, par[i] == root ? par[i - 1] == root : par[i - 1] == root || par[i] >= par[i - 1], "tree: not breadth first");
            }
            NEED(c, many || !i || par[i] != root, "tree: a second root");
        }
        if (all[18]) {
            uint64_t top = root;
            for (uint64_t i = 0; i < n; i++) last[i] = root;
            for (uint64_t i = 0; i < n; i++) {
                uint64_t *x = par[i] == root ? &top : &last[par[i]], s = tree_at(all[18], &f->cols[kid[18]].c, from + i);
                NEED(c, s != root && (*x == root || s > *x), "tree: slots");
                *x = s;
            }
        }
        if (all[9]) {
            uint8_t *seen = (uint8_t *)v5c_zalloc(c, n + 1);
            for (uint64_t i = 0; i < n; i++) { uint64_t o = tree_at(all[9], &f->cols[kid[9]].c, from + i); NEED(c, o < n && !seen[o], "tree: old numbers"); seen[o] = 1; }
        }
        if (all[16]) {
            uint64_t roots = 0;
            for (uint64_t i = 0; i < n; i++) { size[i] = !bfs; roots += par[i] == root; }
            for (uint64_t i = n; i--;) if (par[i] != root) size[par[i]] += bfs ? 1 : size[i];
            for (uint64_t i = 0; i < n; i++) { roots += size[i]; NEED(c, tree_at(all[16], &f->cols[kid[16]].c, from + i) == (bfs ? roots : size[i]), "tree: reach"); }
        }
        nulls += valid && !valid[r];
        if (key.from) tree_keys(c, key.valid ? key.valid + from : NULL, key.bytes, key.from + from, key.len + from, n);
        v5c_release(c->tmp, mark);
        from = to;
    }
    NEED(c, from == total, "tree: nodes in no tree");
    NEED(c, nulls == q->nulls, "tree: null count");
    if (kid[10] != NONE) ids_index(c, f, t, kid[10], kid[19], ends, space);
}
/* ---------------------------------------------------------------- the index of ids: SPEC 19.20 */

static uint64_t b2_rot(uint64_t x, int n) { return x >> n | x << (64 - n); }
static uint64_t b2_keyed(const uint8_t key[16], const uint8_t *p, uint64_t n) {      /* BLAKE2b with a key of 16 bytes and 8 bytes out (RFC 7693) */
    static const uint64_t iv[8] = {0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull, 0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};
    static const char *const order[10] = {"0123456789abcdef", "ea489fd61c02b753", "b8c052fdae367194", "7931dcbe265a40f8", "905724afe1bc683d", "2c6a0b834d75fe19", "c51fed4a0763928b", "db7ec13950f4862a", "6fe9b308c2d714a5", "a2847615fb9e3cd0"};
    uint64_t h[8], done = 0;
    for (int k = 0; k < 8; k++) h[k] = iv[k];
    h[0] ^= 0x01010000ull ^ 16ull << 8 ^ 8;
    for (uint64_t at = 0, block = 0, last = 0; !last; block++) {
        uint8_t b[128] = {0};
        uint64_t m[16], v[16];
        if (!block) { memcpy(b, key, 16); done = 128; last = !n; }
        else { const uint64_t take = n - at < 128 ? n - at : 128; memcpy(b, p + at, take); at += take; done += take; last = at == n; }
        for (int k = 0; k < 16; k++) m[k] = v5c_le(b + 8 * k, 8);
        for (int k = 0; k < 8; k++) { v[k] = h[k]; v[k + 8] = iv[k]; }
        v[12] ^= done; if (last) v[14] = ~v[14];
        for (int r = 0; r < 12; r++) for (int g = 0; g < 8; g++) {
            const char *s = order[r % 10];
#define B2(i) m[s[i] <= '9' ? s[i] - '0' : s[i] - 'a' + 10]
            const int a = g & 3, x = 4 + (g < 4 ? a : (a + 1) & 3), y = 8 + (g < 4 ? a : (a + 2) & 3), z = 12 + (g < 4 ? a : (a + 3) & 3);
            v[a] += v[x] + B2(2 * g); v[z] = b2_rot(v[z] ^ v[a], 32); v[y] += v[z]; v[x] = b2_rot(v[x] ^ v[y], 24);
            v[a] += v[x] + B2(2 * g + 1); v[z] = b2_rot(v[z] ^ v[a], 16); v[y] += v[z]; v[x] = b2_rot(v[x] ^ v[y], 63);
#undef B2
        }
        for (int k = 0; k < 8; k++) h[k] ^= v[k] ^ v[k + 8];
    }
    return h[0];
}
/* column i, the index of the keys of table t, whose nodes of row r end at ends[r]: every key is there once, in the bucket and with the byte of its hash */
static void ids_index(V5cCtx *c, V5cFile *f, uint32_t t, uint32_t i, uint32_t keys, const uint8_t *ends, uint32_t nodes) {
    const V5cCol *k = &f->cols[i].c;
    uint32_t e = NONE, m = NONE, w = NONE, in = NONE, many = 0;
    NEED(c, keys != NONE, "ids: an index without ids");
    NEED(c, k->space == f->cols[t].c.space && k->dtype == 0x53 && !k->elem && !k->rank && !k->nulls && !k->parts && k->extra_len == 18 && k->extra[16] < 48 && k->extra[17] < 2, "ids: the index");
    for (uint32_t j = 0; j < f->nc; j++) {
        const V5cCol *q = &f->cols[j].c;
        if (q->parent != i) continue;
        many++;
        NEED(c, q->dtype == q->elem && !q->rank && !q->nulls && !q->extra_len, "ids: a part of the index");
        for (uint32_t z = 0; z < f->nc; z++) NEED(c, f->cols[z].c.parent != j, "ids: a part of the index with children");
        if (q->role == 2) e = j;
        else if (q->role == 3 && q->name_len >= 5 && !memcmp(q->name + q->name_len - 5, "\0mark", 5)) m = j;
        else if (q->role == 3 && q->name_len >= 4 && !memcmp(q->name + q->name_len - 4, "\0row", 4)) w = j;
    }
    NEED(c, many == 3 && e != NONE && m != NONE && w != NONE, "ids: the parts of the index");
    for (uint32_t s = 0; s < f->ns; s++) if (f->spaces[s][2] == e) { NEED(c, in == NONE, "ids: ends"); in = s; }
    const uint32_t bs = f->cols[e].c.space;
    const uint64_t nb = 1ull << k->extra[16];
    NEED(c, in != NONE && f->spaces[in][0] == bs && f->spaces[bs][0] == k->space && f->spaces[bs][1] == nb && f->cols[m].c.space == in && f->cols[w].c.space == in, "ids: spaces of the index");
    NEED(c, f->cols[e].c.elem == 0x53 && f->cols[m].c.elem == 0x50 && (f->cols[w].c.elem == 0x52 || f->cols[w].c.elem == 0x53), "ids: types of the index");
    const uint64_t total = f->spaces[nodes][1], n = f->spaces[in][1], trees = f->cols[t].c.rows;
    NEED(c, n <= total, "ids: more entries than nodes");
    /* the keys as bytes: texts, also those with numbers, and whole numbers */
    const V5cCol *y = &f->cols[keys].c;
    const uint32_t v = child_of(f, keys, 1), x = child_of(f, keys, 4), u = x == NONE ? keys : child_of(f, keys, 5);
    const uint8_t *valid = v == NONE ? NULL : safe_all(c, f, v), *num = NULL, *id = NULL, *text = NULL, *to = NULL;
    uint64_t texts = 0, bytes = 0;
    if (y->elem) num = safe_all(c, f, keys);
    else {
        NEED(c, u != NONE && child_of(f, u, 2) != NONE && child_of(f, u, 3) != NONE, "ids: texts");
        if (x != NONE) id = safe_all(c, f, x);
        to = safe_all(c, f, child_of(f, u, 2)); text = safe_all(c, f, child_of(f, u, 3)); texts = f->cols[u].c.rows; bytes = f->cols[child_of(f, u, 3)].c.rows;
    }
    const uint8_t *b = safe_all(c, f, e), *mark = safe_all(c, f, m), *row = safe_all(c, f, w);
    uint8_t *seen = (uint8_t *)v5c_zalloc(c, total + 1), *buf = (uint8_t *)v5c_alloc(c, bytes + 32);
    uint64_t have = 0, from = 0, q = 0;
    for (uint64_t z = 0; z < total; z++) have += !valid || valid[z];
    NEED(c, have == n, "ids: not every id is in the index");
    for (uint64_t z = 0; z < nb; z++) {
        const uint64_t end = v5c_le(b + 8 * z, 8);
        NEED(c, end >= from && end <= n, "ids: buckets");
        for (from = end; q < end; q++) {
            const uint64_t node = tree_at(row, &f->cols[w].c, q);
            NEED(c, node < total && !seen[node] && (!valid || valid[node]), "ids: an entry for no node");
            seen[node] = 1;
            uint64_t lo = 0, hi = trees, len = 0;
            while (lo < hi) { const uint64_t mid = lo + (hi - lo) / 2; if (v5c_le(ends + 8 * mid, 8) > node) hi = mid; else lo = mid + 1; }
            if (!k->extra[17]) { buf[len++] = 'r'; for (int s = 0; s < 8; s++) buf[len++] = (uint8_t)(lo >> (8 * s)); }
            if (num) { buf[len++] = 'i'; memcpy(buf + len, num + 8 * node, 8); memset(buf + len + 8, y->elem == 0x43 && num[8 * node + 7] >> 7 ? 0xFF : 0, 8); len += 16; }
            else {
                const uint64_t o = id ? tree_at(id, &f->cols[x].c, node) : node;
                NEED(c, o < texts, "ids: texts");
                const uint64_t s0 = o ? v5c_le(to + 8 * o - 8, 8) : 0, s1 = v5c_le(to + 8 * o, 8);
                NEED(c, s0 <= s1 && s1 <= bytes, "ids: texts");
                buf[len++] = 's'; memcpy(buf + len, text + s0, s1 - s0); len += s1 - s0;
            }
            const uint64_t h = b2_keyed(k->extra, buf, len);
            NEED(c, (k->extra[16] ? h >> (64 - k->extra[16]) : 0) == z && mark[q] == (uint8_t)h, "ids: an entry in the wrong place");
        }
    }
    NEED(c, q == n, "ids: entries in no bucket");
}
/* ---------------------------------------------------------------- graphs: SPEC 19.17 */

/* SPEC 19.21: edges with any number of nodes. mt: the table of the members, in the space of the edges; form 0 list, 2 in */
static void wide_graphs(V5cCtx *c, V5cFile *f, uint32_t t, const uint32_t *top, uint32_t kid[2][64], const uint64_t *space, int form, int way) {
    const V5cCol *q = &f->cols[t].c;
    const uint32_t mt = kid[1][28];
    uint32_t mk[64];
    uint64_t ms = NONE;
    memset(mk, 0xFF, sizeof mk);
    NEED(c, mt != NONE && (form == 0 || form == 2) && (kid[0][25] != NONE) == (form == 2) && (kid[1][27] != NONE) == (way == 2), "graph: the parts of its form");
    const V5cCol *m = &f->cols[mt].c;
    NEED(c, m->space == space[1] && m->dtype == 0xEC && !m->elem && !m->rank && !m->extra_len && !m->nulls, "graph: members");
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5cCol *k = &f->cols[i].c;
        if (k->parent != mt) continue;
        const unsigned r = k->role;
        NEED(c, r == 0 || r == 2 || r == 29 || (r == 30 && way != 1) || (r == 26 && form == 2), "graph: a part that members do not have");
        NEED(c, !r || mk[r] == NONE, "graph: a part twice");
        if (r) mk[r] = i;
    }
    NEED(c, mk[2] != NONE && mk[29] != NONE && (mk[30] != NONE) == (way != 1) && (mk[26] != NONE) == (form == 2), "graph: the parts of members");
    for (uint32_t s = 0; s < f->ns; s++) if (f->spaces[s][2] == mk[2]) { NEED(c, ms == NONE, "graph: ends of members"); ms = s; }
    NEED(c, ms != NONE && f->spaces[ms][0] == space[1], "graph: space of members");
    for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].c.parent == mt) tree_part(c, f, mt, i, ms, f->cols[i].c.role == 30 ? 0x50 : 0x53);
    const uint64_t N = f->spaces[space[0]][1], E = f->spaces[space[1]][1], T = f->spaces[ms][1];
    const uint8_t *valid = top[1] == NONE ? NULL : safe_all(c, f, top[1]), *ne = safe_all(c, f, kid[0][2]), *ee = safe_all(c, f, kid[1][2]), *me = safe_all(c, f, mk[2]), *node = safe_all(c, f, mk[29]);
    const uint8_t *side = mk[30] == NONE ? NULL : safe_all(c, f, mk[30]), *back = mk[26] == NONE ? NULL : safe_all(c, f, mk[26]), *in = form == 2 ? safe_all(c, f, kid[0][25]) : NULL, *dir = way == 2 ? safe_all(c, f, kid[1][27]) : NULL;
    const Keys nk = keys_of(c, f, kid[0][19], N), ek = keys_of(c, f, kid[1][19], E);
    uint64_t a = 0, e = 0, x = 0, nulls = 0;
    for (uint64_t g = 0; g < q->rows; g++) {
        const uint64_t a1 = v5c_le(ne + 8 * g, 8), e1 = v5c_le(ee + 8 * g, 8), x0 = x, e0 = e;
        NEED(c, !valid || valid[g] < 2, "graph: validity");
        nulls += valid && !valid[g];
        NEED(c, a1 >= a && a1 <= N && e1 >= e && e1 <= E && a1 - a < 1ull << 40 && e1 - e < 1ull << 40 && (!valid || valid[g] || (a1 == a && e1 == e)), "graph: ends");
        size_t mark = v5c_mark(c);
        for (; e < e1; e++) {
            const uint64_t end = v5c_le(me + 8 * e, 8), d = way == 2 ? tree_at(dir, &f->cols[kid[1][27]].c, e) : way == 0;
            NEED(c, end >= x && end <= T && end - x < 1ull << 40 && d < 2, "graph: ends of members, or a direction");
            for (; x < end; x++) NEED(c, tree_at(node, &f->cols[mk[29]].c, x) < a1 - a && (!side || side[x] <= (d ? 2 : 0)), "graph: a member");
        }
        if (form == 2) {                                               /* count, add up, and go through the members once more */
            uint64_t *want = (uint64_t *)v5c_zalloc(c, 8 * (a1 - a) + 8);
            for (uint64_t k = x0; k < x; k++) want[tree_at(node, &f->cols[mk[29]].c, k) + 1]++;
            for (uint64_t v = 0; v < a1 - a; v++) { want[v + 1] += want[v]; NEED(c, tree_at(in, &f->cols[kid[0][25]].c, a + v) == want[v + 1], "graph: in"); }
            for (uint64_t k = x0; k < x; k++) NEED(c, tree_at(back, &f->cols[mk[26]].c, x0 + want[tree_at(node, &f->cols[mk[29]].c, k)]++) == k - x0, "graph: back");
        }
        if (nk.from) tree_keys(c, nk.valid ? nk.valid + a : NULL, nk.bytes, nk.from + a, nk.len + a, a1 - a);
        if (ek.from) tree_keys(c, ek.valid ? ek.valid + e0 : NULL, ek.bytes, ek.from + e0, ek.len + e0, e1 - e0);
        v5c_release(c->tmp, mark);
        a = a1;
    }
    NEED(c, a == N && e == E && x == T, "graph: nodes, edges or members in no graph");
    for (int z = 0; z < 2; z++) if (kid[z][10] != NONE) ids_index(c, f, top[20 + z], kid[z][10], kid[z][19], z ? ee : ne, (uint32_t)space[z]);
    NEED(c, nulls == q->nulls, "graph: null count");
}
static void graph_column(V5cCtx *c, V5cFile *f, uint32_t t) {
    static const char *const forms[] = {"list", "out", "in", "both"}, *const ways[] = {"true", "false", "\"mixed\""};
    const V5cCol *q = &f->cols[t].c;
    uint32_t top[64], kid[2][64], part[2];
    uint64_t space[2];
    int form = -1, way = 0, wide = 0;
    memset(top, 0xFF, sizeof top); memset(kid, 0xFF, sizeof kid);
    NEED(c, !q->elem && !q->rank, "graph: the column");
    for (int k = 0; k < 24; k++) {
        char s[96];
        int n = snprintf(s, sizeof s, "{\"graph\": 2, \"form\": \"%s\", \"directed\": %s%s}", forms[k / 3 % 4], ways[k % 3], k < 12 ? "" : ", \"hyper\": true");
        if (q->extra_len == (uint32_t)n && !memcmp(q->extra, s, (size_t)n)) { form = k / 3 % 4; way = k % 3; wide = k >= 12; }
    }
    NEED(c, form >= 0 && (!wide || form == 0 || form == 2), "graph: settings");
    const int fo = form == 1 || form == 3, fi = form >= 2;
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5cCol *k = &f->cols[i].c;
        if (k->parent != t) continue;
        NEED(c, (k->role == 1 || k->role == 20 || k->role == 21) && top[k->role] == NONE, "graph: a part it does not have");
        top[k->role] = i;
        if (k->role == 1) tree_part(c, f, t, i, 0, 0x50);
        else NEED(c, k->space == q->space && k->dtype == 0xEC && !k->elem && !k->rank && !k->extra_len && !k->nulls, "graph: nodes or edges");
    }
    part[0] = top[20]; part[1] = top[21];
    NEED(c, part[0] != NONE && part[1] != NONE, "graph: nodes and edges");
    for (int z = 0; z < 2; z++) {
        space[z] = NONE;
        for (uint32_t i = 0; i < f->nc; i++) {
            const V5cCol *k = &f->cols[i].c;
            if (k->parent != part[z]) continue;
            const unsigned r = k->role;
            NEED(c, r == 0 || r == 2 || r == 10 || r == 17 || r == 19 || (z && wide ? (r == 28 || (r == 27 && way == 2)) : z ? (r == 9 || (r == 22 && !fo) || (r == 23 && form != 2) || (r == 26 && form == 3) || (r == 27 && way == 2)) : ((r == 24 && fo) || (r == 25 && fi))), "graph: a part it does not have");
            NEED(c, !r || kid[z][r] == NONE, "graph: a part twice");
            if (r) kid[z][r] = i;
        }
        NEED(c, kid[z][2] != NONE, "graph: no ends");
        for (uint32_t s = 0; s < f->ns; s++) if (f->spaces[s][2] == kid[z][2]) { NEED(c, space[z] == NONE, "graph: ends"); space[z] = s; }
        NEED(c, space[z] != NONE && f->spaces[space[z]][0] == q->space, "graph: space");
        for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].c.parent == part[z] && f->cols[i].c.role != 10 && f->cols[i].c.role != 28) tree_part(c, f, part[z], i, space[z], f->cols[i].c.role == 27 ? 0x50 : 0x53);
    }
    if (wide) { wide_graphs(c, f, t, top, kid, space, form, way); return; }
    NEED(c, (kid[0][24] != NONE) == fo && (kid[0][25] != NONE) == fi && (kid[1][22] != NONE) == !fo && (kid[1][23] != NONE) == (form != 2) && (kid[1][26] != NONE) == (form == 3) && (kid[1][27] != NONE) == (way == 2), "graph: the parts of its form");
    const uint8_t *valid = top[1] == NONE ? NULL : safe_all(c, f, top[1]), *ends[2], *all[2][32];
    Keys key[2];
    memset(all, 0, sizeof all);
    for (int z = 0; z < 2; z++) {
        ends[z] = safe_all(c, f, kid[z][2]);
        for (int r = 0; r < 32; r++) if (r == 9 || (r >= 22 && r <= 27)) if (kid[z][r] != NONE) all[z][r] = safe_all(c, f, kid[z][r]);
        key[z] = keys_of(c, f, kid[z][19], f->spaces[space[z]][1]);
    }
#define AT(z, r, i) tree_at(all[z][r], &f->cols[kid[z][r]].c, i)
    uint64_t from[2] = {0, 0}, nulls = 0;
    for (uint64_t g = 0; g < q->rows; g++) {
        uint64_t to[2], n[2];
        NEED(c, !valid || valid[g] < 2, "graph: validity");
        nulls += valid && !valid[g];
        for (int z = 0; z < 2; z++) {
            to[z] = v5c_le(ends[z] + 8 * g, 8); n[z] = to[z] - from[z];
            NEED(c, to[z] >= from[z] && to[z] <= f->spaces[space[z]][1] && n[z] < 1ull << 40 && (!valid || valid[g] || !n[z]), "graph: ends");
        }
        size_t mark = v5c_mark(c);
        const uint64_t N = n[0], M = n[1];
        uint64_t *s = (uint64_t *)v5c_alloc(c, 8 * M + 8), *d = (uint64_t *)v5c_alloc(c, 8 * M + 8);
        for (uint64_t e = 0; e < M; e++) {
            s[e] = fo ? N : AT(1, 22, from[1] + e); d[e] = form == 2 ? N : AT(1, 23, from[1] + e);
        }
        /* the sorted end of the edges from the ends per node; every edge must get one */
        if (fo || form == 2) {
            uint64_t e = 0, *x = fo ? s : d;
            for (uint64_t v = 0; v < N; v++) { const uint64_t z = AT(0, fo ? 24 : 25, from[0] + v); NEED(c, z >= e && z <= M, "graph: ends of a node"); while (e < z) x[e++] = v; }
            NEED(c, e == M, "graph: edges of no node");
        }
        for (uint64_t e = 0; e < M; e++) {
            NEED(c, s[e] < N && d[e] < N, "graph: no such node");
            const uint64_t dir = way == 2 ? AT(1, 27, from[1] + e) : 0;
            NEED(c, dir < 2, "graph: direction");
            if (way == 1 || (way == 2 && !dir)) NEED(c, s[e] <= d[e], "graph: ends of an undirected edge");
            if (e && fo) NEED(c, s[e] > s[e - 1] || d[e] >= d[e - 1], "graph: order");
            if (e && form == 2) NEED(c, d[e] > d[e - 1] || s[e] >= s[e - 1], "graph: order");
        }
        if (form == 3) {                                               /* what in and back must be, made from the edges */
            uint64_t *want = (uint64_t *)v5c_zalloc(c, 8 * N + 8);
            for (uint64_t e = 0; e < M; e++) want[d[e] + 1]++;
            for (uint64_t v = 0; v < N; v++) { want[v + 1] += want[v]; NEED(c, AT(0, 25, from[0] + v) == want[v + 1], "graph: in"); }
            for (uint64_t e = 0; e < M; e++) NEED(c, AT(1, 26, from[1] + want[d[e]]++) == e, "graph: back");
        }
        if (all[1][9]) {
            uint8_t *seen = (uint8_t *)v5c_zalloc(c, M + 1);
            for (uint64_t e = 0; e < M; e++) { const uint64_t o = AT(1, 9, from[1] + e); NEED(c, o < M && !seen[o], "graph: old numbers"); seen[o] = 1; }
        }
        for (int z = 0; z < 2; z++) if (key[z].from) tree_keys(c, key[z].valid ? key[z].valid + from[z] : NULL, key[z].bytes, key[z].from + from[z], key[z].len + from[z], n[z]);
        v5c_release(c->tmp, mark);
        from[0] = to[0]; from[1] = to[1];
    }
#undef AT
    NEED(c, from[0] == f->spaces[space[0]][1] && from[1] == f->spaces[space[1]][1], "graph: nodes or edges in no graph");
    NEED(c, nulls == q->nulls, "graph: null count");
    for (int z = 0; z < 2; z++) if (kid[z][10] != NONE) ids_index(c, f, part[z], kid[z][10], kid[z][19], ends[z], space[z]);
}
/* ---------------------------------------------------------------- state machines: SPEC 19.18 */

static void machine_column(V5cCtx *c, V5cFile *f, uint32_t t) {
    enum { S, T, E, F, V, NP };                                        /* states, transitions, events, functions, variables */
    static const char *const policy[] = {"ignore", "error", "fault"};
    static const uint8_t table[NP] = {20, 21, 47, 48, 49};
    /* the roles each table must have, and may have */
    static const uint8_t must[NP][5] = {{2, 19, 24, 50}, {2, 23, 54}, {2, 19, 61}, {2, 19, 63}, {2, 19}}, may[NP][9] = {{51, 52, 53}, {9, 55, 56, 57, 58, 59, 60}, {62}, {0}, {62}};
    const V5cCol *q = &f->cols[t].c;
    uint32_t top[64], kid[NP][64];
    uint64_t space[NP], total[NP] = {0};
    int unfit = -1, failed = -1;
    memset(top, 0xFF, sizeof top); memset(kid, 0xFF, sizeof kid);
    NEED(c, !q->elem && !q->rank, "machine: the column");
    for (int k = 0; k < 9; k++) {
        char s[96];
        int n = snprintf(s, sizeof s, "{\"machine\": 1, \"unfit\": \"%s\", \"failed\": \"%s\"}", policy[k / 3], policy[k % 3]);
        if (q->extra_len == (uint32_t)n && !memcmp(q->extra, s, (size_t)n)) { unfit = k / 3; failed = k % 3; }
    }
    NEED(c, unfit >= 0, "machine: settings");
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5cCol *k = &f->cols[i].c;
        if (k->parent != t) continue;
        NEED(c, (k->role == 1 || k->role == 20 || k->role == 21 || (k->role >= 47 && k->role <= 49)) && top[k->role] == NONE, "machine: a part it does not have");
        top[k->role] = i;
        if (k->role == 1) tree_part(c, f, t, i, 0, 0x50);
        else NEED(c, k->space == q->space && k->dtype == 0xEC && !k->elem && !k->rank && !k->extra_len && !k->nulls, "machine: a table");
    }
    NEED(c, top[20] != NONE && top[21] != NONE, "machine: states and transitions");
    for (int p = 0; p < NP; p++) {
        const uint32_t own = top[table[p]];
        if (own == NONE) continue;
        for (uint32_t i = 0; i < f->nc; i++) {
            const V5cCol *k = &f->cols[i].c;
            if (k->parent != own) continue;
            int known = !k->role && p <= T;                            /* fields: of states and transitions */
            for (int z = 0; z < 5; z++) known |= must[p][z] && must[p][z] == k->role;
            for (int z = 0; z < 9; z++) known |= may[p][z] && may[p][z] == k->role;
            NEED(c, known && (!k->role || kid[p][k->role] == NONE), "machine: a part it does not have");
            if (k->role) kid[p][k->role] = i;
        }
        for (int z = 0; z < 5; z++) NEED(c, !must[p][z] || kid[p][must[p][z]] != NONE, "machine: a part is missing");
        space[p] = NONE;
        for (uint32_t s = 0; s < f->ns; s++) if (f->spaces[s][2] == kid[p][2]) { NEED(c, space[p] == NONE, "machine: ends"); space[p] = s; }
        NEED(c, space[p] != NONE && f->spaces[space[p]][0] == q->space, "machine: space");
        total[p] = f->spaces[space[p]][1];
        for (uint32_t i = 0; i < f->nc; i++) {
            const V5cCol *k = &f->cols[i].c;
            if (k->parent == own) tree_part(c, f, own, i, space[p], k->role == 50 || k->role == 54 || k->role == 61 || k->role == 63 ? 0x50 : 0x53);
            if (kid[p][19] != NONE && k->parent == kid[p][19]) NEED(c, k->role != 1, "machine: a name that may be null");
        }
        if (kid[p][19] != NONE) NEED(c, f->cols[kid[p][19]].c.dtype == 0x90 && !f->cols[kid[p][19]].c.nulls, "machine: names");
    }
    const uint8_t *valid = top[1] == NONE ? NULL : safe_all(c, f, top[1]), *has = NULL, *ends[NP] = {0}, *all[NP][64];
    Keys key[NP];
    memset(all, 0, sizeof all); memset(key, 0, sizeof key);
    for (int p = 0; p < NP; p++) {
        if (top[table[p]] == NONE) continue;
        ends[p] = safe_all(c, f, kid[p][2]);
        for (int r = 9; r < 64; r++) if (r != 19 && r != 56 && r != 62 && kid[p][r] != NONE) all[p][r] = safe_all(c, f, kid[p][r]);
        key[p] = keys_of(c, f, kid[p][19], total[p]);
    }
    if (kid[T][56] != NONE) {                                          /* which transitions have a value */
        for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].c.parent == kid[T][56] && f->cols[i].c.role == 1) has = safe_all(c, f, i);
        NEED(c, has || !f->cols[kid[T][56]].c.nulls, "machine: values");
    }
#define AT(p, r, i) (all[p][r] ? tree_at(all[p][r], &f->cols[kid[p][r]].c, from[p] + (i)) : 0)
#define CALLS(x, use) NEED(c, (x) <= n[F] && (!(x) || AT(F, 63, (x) - 1) == (uint64_t)(use)), "machine: a function")
    uint64_t from[NP] = {0}, nulls = 0;
    for (uint64_t g = 0; g < q->rows; g++) {
        uint64_t to[NP] = {0}, n[NP] = {0}, e = 0, starts = 0, faults = 0;
        const int here = !valid || valid[g];
        NEED(c, !valid || valid[g] < 2, "machine: validity");
        nulls += !here;
        for (int p = 0; p < NP; p++) {
            if (!ends[p]) continue;
            to[p] = v5c_le(ends[p] + 8 * g, 8); n[p] = to[p] - from[p];
            NEED(c, to[p] >= from[p] && to[p] <= total[p] && n[p] < 1ull << 40 && (here || !n[p]), "machine: ends");
        }
        if (!here) continue;
        size_t mark = v5c_mark(c);
        uint64_t *src = (uint64_t *)v5c_alloc(c, 8 * n[T] + 8);        /* n[S]: any state */
        for (uint64_t k = 0; k < n[F]; k++) NEED(c, AT(F, 63, k) <= 4, "machine: what a function is for");
        for (uint64_t k = 0; k < n[E]; k++) NEED(c, AT(E, 61, k) <= 1, "machine: internal");
        for (uint64_t k = 0; k < n[S]; k++) {
            const uint64_t is = AT(S, 50, k), z = AT(S, 24, k);
            NEED(c, is < 8 && z >= e && z <= n[T], "machine: states");
            NEED(c, !(is & 2) || z == e, "machine: a way out of an end state");
            starts += is & 1; faults += is >> 2;
            while (e < z) src[e++] = k;
            for (int h = 0; h < 3; h++) { const uint64_t x = AT(S, 51 + h, k); CALLS(x, 2 + h); }
        }
        while (e < n[T]) src[e++] = n[S];
        NEED(c, starts == 1 && faults <= 1 && (faults || (unfit != 2 && failed != 2)), "machine: start and fault");
        for (uint64_t k = 0; k < n[T]; k++) {
            const uint64_t rule = AT(T, 54, k), goes = rule & 3, on = rule >> 2 & 3, d = AT(T, 23, k), ev = AT(T, 55, k), g0 = AT(T, 58, k), a0 = AT(T, 59, k);
            NEED(c, rule < 32 && goes < 3 && (goes < 2 || on == 0), "machine: rule");
            NEED(c, d <= n[S] && !d == (goes != 0), "machine: target");
            NEED(c, ev <= n[E] && !ev == (on != 0), "machine: event");
            NEED(c, !AT(T, 57, k) == (on != 2), "machine: time");
            NEED(c, (kid[T][56] != NONE && (!has || has[from[T] + k])) == (on == 1), "machine: value");
            CALLS(g0, 0); CALLS(a0, 1);
            if (k && src[k] == src[k - 1]) NEED(c, AT(T, 60, k) >= AT(T, 60, k - 1), "machine: priorities");
        }
        if (all[T][9]) {
            uint8_t *seen = (uint8_t *)v5c_zalloc(c, n[T] + 1);
            for (uint64_t k = 0; k < n[T]; k++) { const uint64_t o = AT(T, 9, k); NEED(c, o < n[T] && !seen[o], "machine: old numbers"); seen[o] = 1; }
        }
        for (int p = 0; p < NP; p++) if (key[p].from) tree_keys(c, NULL, key[p].bytes, key[p].from + from[p], key[p].len + from[p], n[p]);
        v5c_release(c->tmp, mark);
        memcpy(from, to, sizeof from);
    }
#undef AT
#undef CALLS
    for (int p = 0; p < NP; p++) NEED(c, from[p] == total[p], "machine: parts of no machine");
    NEED(c, nulls == q->nulls, "machine: null count");
}
/* ---------------------------------------------------------------- code: SPEC 19.23. Its words are looked at here with a table and a verifier of their own; nothing runs them */

typedef struct { uint8_t op, kind; uint8_t t0, tn, l0, ln; char num, flow; } CodeWord;      /* takes t0 + tn * number, leaves l0 + ln * number */
/* num: 0 zero, n a name, k a constant, * any, j a distance, d 1 .. 1000, m to 65536, 1 2 3 at most that, s 2 or 3, h to 15, r 24 bits, c 1 .. 3, p one bit of 1 .. 16, b to 255. flow: . goes on, ? goes on or away, > goes away, x ends */
static const CodeWord CODE_WORD[] = {
    {0x01, 0, 0, 0, 0, 0, '0', '.'}, {0x02, 0, 0, 0, 1, 0, 'k', '.'}, {0x03, 0, 0, 0, 1, 0, '*', '.'},
    {0x04, 0, 0, 0, 1, 0, '0', '.'}, {0x04, 1, 0, 0, 1, 0, '0', '.'}, {0x04, 2, 0, 0, 1, 0, '0', '.'}, {0x04, 3, 0, 0, 1, 0, '0', '.'}, {0x04, 4, 0, 0, 1, 0, '0', '.'}, {0x04, 5, 0, 0, 1, 0, '0', '.'}, {0x04, 6, 0, 0, 1, 0, '0', '.'},
    {0x10, 0, 0, 0, 1, 0, 'n', '.'}, {0x10, 1, 0, 0, 1, 0, 'n', '.'}, {0x10, 2, 0, 0, 1, 0, 'n', '.'}, {0x10, 3, 0, 0, 1, 0, 'n', '.'}, {0x10, 4, 1, 0, 1, 0, 'n', '.'}, {0x10, 5, 1, 0, 2, 0, 'n', '.'}, {0x10, 6, 2, 0, 1, 0, '0', '.'},
    {0x10, 7, 3, 0, 1, 0, '0', '.'}, {0x10, 8, 3, 0, 1, 0, 'n', '.'}, {0x10, 9, 3, 0, 2, 0, 'n', '.'}, {0x10, 10, 1, 0, 2, 0, '3', '.'}, {0x10, 11, 0, 0, 1, 0, '0', '.'}, {0x10, 12, 1, 0, 1, 0, 'n', '.'}, {0x10, 13, 1, 0, 1, 0, 'n', '.'},
    {0x11, 0, 1, 0, 0, 0, 'n', '.'}, {0x11, 1, 1, 0, 0, 0, 'n', '.'}, {0x11, 2, 1, 0, 0, 0, 'n', '.'}, {0x11, 3, 1, 0, 0, 0, 'n', '.'}, {0x11, 4, 2, 0, 0, 0, 'n', '.'}, {0x11, 6, 3, 0, 0, 0, '0', '.'}, {0x11, 7, 4, 0, 0, 0, '0', '.'},
    {0x12, 0, 0, 0, 0, 0, 'n', '.'}, {0x12, 1, 0, 0, 0, 0, 'n', '.'}, {0x12, 2, 0, 0, 0, 0, 'n', '.'}, {0x12, 3, 0, 0, 0, 0, 'n', '.'}, {0x12, 4, 1, 0, 0, 0, 'n', '.'}, {0x12, 6, 2, 0, 0, 0, '0', '.'}, {0x13, 0, 0, 0, 1, 0, 'n', '.'},
    {0x18, 0, 1, 0, 0, 0, '0', '.'}, {0x18, 1, 1, 0, 0, 0, '0', '.'}, {0x18, 2, 1, 0, 0, 0, '0', '.'}, {0x19, 0, 0, 1, 1, 1, 'd', '.'}, {0x1A, 0, 0, 1, 0, 1, 'd', '.'},
    {0x21, 0, 1, 0, 1, 0, '0', '.'}, {0x21, 1, 1, 0, 1, 0, '0', '.'}, {0x21, 2, 1, 0, 1, 0, '0', '.'}, {0x21, 3, 1, 0, 1, 0, '0', '.'},
    {0x28, 0, 0, 1, 1, 0, 'm', '.'}, {0x28, 1, 0, 1, 1, 0, 'm', '.'}, {0x28, 2, 0, 1, 1, 0, 'm', '.'}, {0x28, 3, 0, 2, 1, 0, 'm', '.'}, {0x28, 4, 0, 1, 1, 0, 'm', '.'}, {0x28, 5, 0, 1, 1, 0, 's', '.'}, {0x28, 6, 2, 0, 1, 0, '0', '.'}, {0x28, 7, 2, 0, 1, 0, 'h', '.'},
    {0x29, 0, 1, 1, 0, 1, 'd', '.'}, {0x29, 1, 1, 1, 0, 1, 'd', '.'}, {0x29, 2, 2, 1, 0, 1, 'd', '.'}, {0x29, 3, 1, 1, 0, 1, 'd', '.'}, {0x29, 4, 1, 1, 0, 1, 'd', '.'}, {0x29, 5, 1, 1, 0, 1, 'd', '.'}, {0x29, 6, 3, 1, 2, 1, 'd', '.'},
    {0x2A, 0, 1, 0, 0, 1, 'm', '.'}, {0x2A, 1, 1, 0, 1, 0, 'r', '.'}, {0x2B, 0, 1, 0, 1, 0, '0', '.'}, {0x2B, 1, 2, 0, 1, 0, '0', '.'}, {0x2B, 2, 1, 0, 1, 0, 'c', '.'},
    {0x30, 0, 2, 1, 1, 0, 'm', '.'}, {0x30, 1, 3, 1, 1, 0, 'm', '.'}, {0x30, 2, 4, 0, 1, 0, '0', '.'}, {0x31, 0, 1, 0, 1, 0, '0', '.'}, {0x31, 1, 2, 0, 1, 0, 'p', '.'}, {0x32, 0, 0, 0, 0, 0, 'n', '.'}, {0x33, 0, 0, 0, 0, 0, 'm', '.'},
    {0x34, 0, 1, 0, 1, 0, 'b', '.'}, {0x34, 1, 2, 0, 1, 0, 'b', '.'},
    {0x38, 0, 0, 0, 0, 0, 'j', '>'}, {0x38, 1, 1, 0, 0, 0, 'j', '?'}, {0x38, 2, 1, 0, 0, 0, 'j', '?'}, {0x38, 3, 1, 0, 0, 0, 'j', '?'}, {0x38, 4, 1, 0, 0, 0, 'j', '?'}, {0x39, 0, 1, 0, 2, 0, 'j', '?'},
    {0x3A, 0, 1, 0, 1, 0, '0', '.'}, {0x3A, 1, 1, 0, 1, 0, '0', '.'}, {0x3A, 2, 1, 0, 1, 0, '2', '.'}, {0x3A, 3, 1, 0, 1, 0, '0', '.'}, {0x3A, 4, 1, 0, 2, 0, '0', '.'},
    {0x3B, 0, 2, 0, 2, 0, 'j', '?'}, {0x3B, 1, 2, 0, 1, 0, '0', '.'}, {0x3B, 2, 3, 0, 2, 0, '0', '.'}, {0x3B, 3, 1, 0, 1, 0, '1', '.'}, {0x3B, 4, 0, 0, 1, 0, '0', '.'},
    {0x40, 0, 1, 0, 0, 0, '0', 'x'}, {0x41, 0, 0, 1, 0, 0, '2', 'x'}, {0x42, 0, 1, 0, 0, 0, '2', 'x'},
    {0x43, 0, 1, 0, 2, 0, '0', '.'}, {0x43, 1, 1, 0, 0, 0, '0', '.'}, {0x43, 2, 5, 0, 6, 0, '0', '.'}, {0x43, 3, 2, 0, 2, 0, '0', '.'}, {0x43, 4, 2, 0, 2, 0, '0', '.'}, {0x43, 5, 2, 0, 0, 0, '0', '.'},
    {0x48, 0, 2, 0, 1, 0, 'n', '.'}, {0x48, 1, 1, 0, 2, 0, 'n', '.'}, {0x50, 0, 3, 0, 1, 0, 'm', '.'}, {0x50, 1, 1, 0, 2, 0, '0', '.'}, {0x50, 2, 1, 0, 2, 0, '0', '.'}, {0x50, 3, 2, 0, 3, 0, '0', '.'}, {0x50, 4, 1, 0, 2, 0, '0', '.'}};
static CodeWord code_word(uint32_t op, uint32_t kind) {
    const CodeWord none = {0};
    if ((op == 0x20 && kind < 13) || (op == 0x22 && kind < 10)) return (CodeWord){(uint8_t)op, (uint8_t)kind, 2, 0, 1, 0, op == 0x22 && kind > 5 ? '0' : '1', '.'};
    for (size_t k = 0; k < sizeof CODE_WORD / sizeof *CODE_WORD; k++) if (CODE_WORD[k].op == op && CODE_WORD[k].kind == kind) return CODE_WORD[k];
    return none;
}
static int code_number_ok(char num, uint64_t x, uint64_t names, uint64_t constants) {
    switch (num) {
    case '0': return !x;
    case '1': case '2': case '3': return x <= (uint64_t)(num - '0');
    case 'n': return x < names;
    case 'k': return x < constants;
    case 'd': return x && x <= 1000;
    case 'm': return x <= 65536;
    case 's': return x == 2 || x == 3;
    case 'h': return x < 16;
    case 'r': return x < 1u << 24;
    case 'c': return x && x < 4;
    case 'p': return x && x <= 16 && !(x & (x - 1));
    case 'b': return x < 256;
    }
    return 1;
}
/* w: n words of a method; c: its catches, [from, until, handler, 2 * depth + 1 bit] */
static void code_method(V5cCtx *c, const uint8_t *w, uint64_t n, const uint64_t *catches, uint64_t nc, uint64_t names, uint64_t constants) {
    NEED(c, n <= 1u << 20 && names <= 65536 && constants <= 65536, "code: too large a method");
    if (!n) { NEED(c, !nc, "code: catches without words"); return; }
    NEED(c, v5c_le(w, 8) == 0x1F01000000000000ull, "code: no seal");
    uint32_t *high = (uint32_t *)v5c_zalloc(c, 4 * n + 4), *todo = (uint32_t *)v5c_alloc(c, 4 * n + 4), *by = (uint32_t *)v5c_zalloc(c, 4 * n + 4), have = 0;
    CodeWord *is = (CodeWord *)v5c_alloc(c, n * sizeof *is + 1);
    for (uint64_t i = 0; i < n; i++) {
        const uint64_t x = v5c_le(w + 8 * i, 8);
        is[i] = code_word((uint32_t)(x >> 48 & 255), (uint32_t)(x >> 40 & 255));
        NEED(c, x >> 56 == 0x1F && !(x >> 32 & 255) && is[i].op && (is[i].op != 1 || !i), "code: a word that does not exist");
        NEED(c, code_number_ok(is[i].num, x & 0xFFFFFFFFu, names, constants), "code: a number that is not allowed");
    }
    uint64_t end = 1;
    for (uint64_t k = 0; k < nc; k++) {
        const uint64_t *x = catches + 4 * k;
        NEED(c, x[0] >= end && x[1] > x[0] && x[1] <= n && x[2] && x[2] < n && x[3] <= 2001, "code: catches");
        for (uint64_t i = x[0]; i < x[1]; i++) by[i] = (uint32_t)(k + 1);
        end = x[1];
    }
#define SEE(to, h) do { const uint64_t z_ = (to), y_ = (h); NEED(c, z_ < n && y_ <= 1000, "code: it runs off the end, or piles up too much"); if (!high[z_]) { high[z_] = (uint32_t)y_ + 1; todo[have++] = (uint32_t)z_; } NEED(c, high[z_] == y_ + 1, "code: two heights at one word"); } while (0)
    SEE(0, 0);
    while (have) {
        const uint32_t i = todo[--have];
        const uint64_t h = high[i] - 1, x = v5c_le(w + 8ull * i, 4);
        const CodeWord *q = &is[i];
        uint64_t takes = q->t0 + q->tn * x, leaves = q->l0 + q->ln * x;
        if (q->num == 'r') leaves += x % 256 + x / 256;
        if (q->num == 'h') takes += x & 1;
        NEED(c, takes <= h, "code: it takes more than there is");
        if (by[i]) { const uint64_t *k = catches + 4 * (by[i] - 1ull); NEED(c, k[3] / 2 <= h, "code: a catch below the pile"); SEE(k[2], k[3] / 2 + k[3] % 2 + 1); }
        if (q->num == 'j') { const uint64_t far = x / 2 + x % 2; NEED(c, x % 2 ? far < i : i + far < n && i + far, "code: it leads out of the method"); SEE(x % 2 ? i - far : i + far, h - takes + leaves); }
        if (q->flow == '.' || q->flow == '?') SEE(i + 1ull, h - takes + leaves);
    }
#undef SEE
    for (uint64_t i = 0; i < n; i++) if (is[i].num == 'j') { const uint64_t x = v5c_le(w + 8 * i, 4), far = x / 2 + x % 2; NEED(c, x % 2 ? far < i : i + far < n, "code: it leads out of the method"); }      /* also where nothing gets to */
}
static void code_column(V5cCtx *c, V5cFile *f, uint32_t t) {
    enum { M, W, C, N, K, NP };                                        /* methods, words, catches, names, constants */
    static const uint8_t must[NP][6] = {{2, 19, 71, 72, 73, 74}, {2, 69}, {2, 75, 76, 77, 78}, {2, 19}, {2, 62}}, may[NP][2] = {{62, 79}, {70}, {0}, {0}, {80}};
    const V5cCol *q = &f->cols[t].c;
    uint32_t top[96], kid[NP][96];
    uint64_t space[NP], total[NP], nulls = 0;
    const uint8_t *all[NP][96], *ends[NP];
    memset(top, 0xFF, sizeof top); memset(kid, 0xFF, sizeof kid); memset(all, 0, sizeof all);
    NEED(c, !q->elem && !q->rank && q->extra_len == 11 && !memcmp(q->extra, "{\"code\": 1}", 11), "code: the column");
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5cCol *k = &f->cols[i].c;
        if (k->parent != t) continue;
        NEED(c, (k->role == 1 || k->role == 62 || (k->role >= 64 && k->role <= 68)) && top[k->role] == NONE && k->space == q->space, "code: a part it does not have");
        top[k->role] = i;
        if (k->role == 1) tree_part(c, f, t, i, 0, 0x50);
        else if (k->role == 62) NEED(c, k->dtype == 0xEA, "code: documents");
        else NEED(c, k->dtype == 0xEC && !k->elem && !k->rank && !k->extra_len && !k->nulls, "code: a table");
    }
    for (int p = 0; p < NP; p++) {
        const uint32_t own = top[64 + p];
        NEED(c, own != NONE, "code: a part is missing");
        for (uint32_t i = 0; i < f->nc; i++) {
            const uint32_t r = f->cols[i].c.role;
            if (f->cols[i].c.parent != own) continue;
            int known = 0;
            for (int z = 0; z < 6; z++) known |= must[p][z] == r;
            for (int z = 0; z < 2; z++) known |= may[p][z] == r;
            NEED(c, r && known && kid[p][r] == NONE, "code: a part it does not have");
            kid[p][r] = i;
        }
        for (int z = 0; z < 6; z++) NEED(c, !must[p][z] || kid[p][must[p][z]] != NONE, "code: a part is missing");
        space[p] = NONE;
        for (uint32_t s = 0; s < f->ns; s++) if (f->spaces[s][2] == kid[p][2]) { NEED(c, space[p] == NONE, "code: ends"); space[p] = s; }
        NEED(c, space[p] != NONE && f->spaces[space[p]][0] == q->space, "code: space");
        total[p] = f->spaces[space[p]][1];
        ends[p] = NULL;
        for (uint32_t r = 1; r < 96; r++) {
            if (kid[p][r] == NONE) continue;
            const uint32_t i = kid[p][r]; const V5cCol *k = &f->cols[i].c;
            NEED(c, k->space == (r == 2 ? q->space : space[p]), "code: a part in the wrong space");
            if (r == 19) NEED(c, k->dtype == 0x90 && !k->rank && !k->extra_len && !k->nulls && child_of(f, i, 1) == NONE, "code: names");
            else if (r == 79) NEED(c, k->dtype == 0x90 && !k->rank && !k->extra_len, "code: sources");
            else if (r == 62) NEED(c, k->dtype == 0xEA, "code: documents");
            else {
                NEED(c, k->dtype == k->elem && k->elem >= 0x50 && k->elem <= 0x53 && !k->rank && !k->extra_len && !k->nulls && ((r != 2 && r != 69) || k->elem == 0x53), "code: a bad part");
                for (uint32_t j = 0; j < f->nc; j++) NEED(c, f->cols[j].c.parent != i, "code: a part with children");
                all[p][r] = safe_all(c, f, i);
                if (r == 2) ends[p] = all[p][r];
            }
        }
    }
    const uint8_t *valid = top[1] == NONE ? NULL : safe_all(c, f, top[1]), *said = NULL;
    const uint32_t docs = child_of(f, kid[K][62], 1);
    if (docs != NONE) said = safe_all(c, f, docs);
#define AT(p, r, i) (all[p][r] ? tree_at(all[p][r], &f->cols[kid[p][r]].c, (i)) : 0)
    for (uint64_t i = 0; i < total[K]; i++) NEED(c, !AT(K, 80, i) == (!said || said[i]), "code: a constant is a document or a method");
    uint64_t from[NP] = {0}, to[NP];
    for (uint64_t g = 0; g < q->rows; g++) {
        const int here = !valid || valid[g];
        NEED(c, !valid || valid[g] < 2, "code: validity");
        nulls += !here;
        for (int p = 0; p < NP; p++) { to[p] = v5c_le(ends[p] + 8 * g, 8); NEED(c, to[p] >= from[p] && to[p] <= total[p] && (here || to[p] == from[p]), "code: ends"); }
        size_t mark = v5c_mark(c);
        const uint64_t many = to[M] - from[M];
        uint8_t *deep = (uint8_t *)v5c_zalloc(c, many + 1);
        uint64_t was[4] = {0}, now[4];
        for (uint64_t m = 0; m < many; m++) {
            for (int z = 0; z < 4; z++) { now[z] = AT(M, 71 + z, from[M] + m); NEED(c, now[z] >= was[z] && now[z] <= to[1 + z] - from[1 + z], "code: the parts of a method"); }
            size_t inside = v5c_mark(c);
            const uint64_t nc = now[1] - was[1];
            uint64_t *x = (uint64_t *)v5c_alloc(c, 32 * nc + 8);
            for (uint64_t k = 0; k < nc; k++) for (int z = 0; z < 4; z++) x[4 * k + (uint64_t)z] = AT(C, 75 + z, from[C] + was[1] + k);
            code_method(c, all[W][69] + 8 * (from[W] + was[0]), now[0] - was[0], x, nc, now[2] - was[2], now[3] - was[3]);
            v5c_release(c->tmp, inside);
            for (uint64_t k = was[3]; k < now[3]; k++) {
                const uint64_t y = AT(K, 80, from[K] + k);
                if (!y) continue;
                NEED(c, y - 1 > m && y <= many && deep[m] < 63, "code: a method inside of another");
                if (deep[y - 1] <= deep[m]) deep[y - 1] = (uint8_t)(deep[m] + 1);
            }
            memcpy(was, now, sizeof was);
        }
        for (int z = 0; z < 4; z++) NEED(c, was[z] == to[1 + z] - from[1 + z], "code: parts of no method");
        v5c_release(c->tmp, mark);
        memcpy(from, to, sizeof from);
    }
#undef AT
    for (int p = 0; p < NP; p++) NEED(c, from[p] == total[p], "code: parts of no row");
    NEED(c, nulls == q->nulls, "code: null count");
}
/* SPEC 19.19: one of parts, runs and ref, and the column above it */
static void run_part(V5cCtx *c, V5cFile *f, uint32_t i) {
    const V5cCol *q = &f->cols[i].c;
    NEED(c, q->parent != NONE, "runs: no column above");
    const V5cCol *p = &f->cols[q->parent].c, *h = (p->role == 1 || p->role == 4) && p->parent != NONE ? &f->cols[p->parent].c : p;
    NEED(c, h->parent != NONE && h->role != 1 && h->role != 2 && p->role != 2 && h->space == p->space, "runs: a column that cannot have them");
    const V5cCol *t = &f->cols[h->parent].c;
    NEED(c, t->dtype == 0xED || (t->dtype == 0xEC && (t->role == 20 || t->role == 21 || t->role == 28 || (t->role >= 47 && t->role <= 49))), "runs: outside of a tree, a graph or a machine");
    NEED(c, p->elem && !p->rank && !p->parts && q->elem == q->dtype && !q->rank && !q->nulls && !q->extra_len && q->space < f->ns && f->spaces[q->space][0] == p->space, "runs: a part");
    NEED(c, q->role == 32 ? q->elem == p->elem : q->elem == 0x52 || q->elem == 0x53, "runs: a part");
    uint32_t seen[3] = {0, 0, 0}, space[3] = {0, 0, 0};
    for (uint32_t j = 0; j < f->nc; j++) {
        const V5cCol *k = &f->cols[j].c;
        NEED(c, k->parent != i, "runs: a part with children");
        if (k->parent == q->parent && (k->role == 32 || k->role == 33 || k->role == 37)) { const int z = k->role == 32 ? 0 : k->role == 33 ? 1 : 2; seen[z]++; space[z] = k->space; }
    }
    NEED(c, seen[0] == 1 && seen[1] == 1 && seen[2] == 1 && space[1] == space[2], "runs: a part is missing or there twice");
    if (q->role == 37 && p->rows) { const uint64_t none = 0; uint8_t b = 0; run_column(c, f, q->parent, &none, &none, 0, &b, 0); }      /* the runs themselves, also of fields that nothing else here reads */
}
int64_t v5c_trees(V5cFile *f, char *err, size_t errlen) {
    CALL(f, err, errlen);
    int64_t n = 0;
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5cCol *q = &f->cols[i].c;
        const V5cCol *p = q->parent == NONE ? NULL : &f->cols[q->parent].c;
        if (q->dtype >= 0xED && q->dtype <= 0xF0) { size_t mark = v5c_mark(&c); (q->dtype == 0xED ? tree_column : q->dtype == 0xEE ? graph_column : q->dtype == 0xEF ? machine_column : code_column)(&c, f, i); v5c_release(c.tmp, mark); n++; }
        if (fielded(q->dtype) || q->dtype == 0x80 || q->dtype == 0x99 || q->dtype == 0xF2) form_column(&c, f, i);
        const int table = q->role >= 47 && q->role <= 49, both = q->role == 20 || q->role == 21;                          /* the tables of a machine; those that a graph has, too */
        if (q->role == 32 || q->role == 33 || q->role == 37) run_part(&c, f, i);
        else if (q->role >= 64 || (p && p->dtype == 0xF0) || (p && p->role >= 64 && p->role <= 68))                       /* code_column has looked at what is in one */
            NEED(&c, p && (q->role <= 2 || (q->role == 19 || q->role == 62 || q->role >= 64)) && (p->dtype == 0xF0 || (p->dtype == 0xEC && p->role >= 64 && p->role <= 68)), "tree: a part of code outside of code");
        else if (q->role >= 15) NEED(&c, p && (table ? p->dtype == 0xEF : both ? p->dtype == 0xEE || p->dtype == 0xEF : q->role == 28 ? p->dtype == 0xEC && p->role == 21 : q->role == 29 || q->role == 30 ? p->dtype == 0xEC && p->role == 28 : p->dtype == 0xED || (p->dtype == 0xEC && (p->role == 20 || p->role == 21 || p->role == 28 || (p->role >= 47 && p->role <= 49)))), "tree: a part without a tree, a graph or a machine");
    }
    v5c_release(&f->tmp, 0);
    return n;
}

/* SIG5, section 6.1: only its form */
int64_t v5c_signed(const uint8_t *b, uint64_t len, char *err, size_t errlen) {
    uint64_t whole = len, block = 0;
    if (len >= 72 && !memcmp(b + len - 8, "CEFVCEFV", 8)) {          /* repair bytes stand behind everything else: they are taken off, never used */
        const uint8_t *f = b + (len - 72);
        const uint64_t start = v5c_le(f + 8, 8), data = v5c_le(f + 16, 8), n = v5c_le(f + 24, 8);
        if (memcmp(f, "FEC5\x01\0\0\0", 8) || start % 8 || start >= len || n != len - start || n < 104 || !data || data > start || start - data >= 8 || !v5c_zero(b + data, start - data)) {
            if (err && errlen) snprintf(err, errlen, "FEC5: a footer that does not fit the file");
            return -1;
        }
        block = start; len = data;
    }
    if (whole >= V5C_PREFIX && v5c_hdr_prefix_ok(b)) {               /* safe S3: the size is that of the whole file, and the places are those of the repair bytes. One that grows gives neither */
        uint64_t e[6];
        int ok;
        for (int k = 0; k < 6; k++) e[k] = v5c_le(b + 208 + 8 * k, 8);
        if (v5c_grows(b)) ok = !v5c_le(b + 88, 8) && v5c_zero(b + 208, 48);
        else if (!block) ok = v5c_le(b + 88, 8) == whole && v5c_zero(b + 208, 32) && e[4] == whole && !e[5];
        else ok = v5c_le(b + 88, 8) == whole && e[0] == block && !(e[2] % 8) && !(e[4] % 8) && e[2] >= e[0] && e[1] == e[2] - e[0] && e[4] >= e[2] && e[3] == e[4] - e[2] && e[4] <= whole && e[5] == whole - e[4];
        if (!ok) {
            if (err && errlen) snprintf(err, errlen, "safe S3: the size, or the places of the repair bytes");
            return -1;
        }
    }
    if (len < 24 || memcmp(b + len - 8, "5GIS5GIS", 8)) return (int64_t)len;
    uint64_t n = v5c_le(b + len - 24, 8), names, list, end;
    const uint8_t *s;
    const char *bad = "SIG5: length";
    if (n < 152 || n > 24 + 4096 + 832 + 24 || n >= len) goto no;
    s = b + (len - n);
    names = v5c_le(s + 16, 4);
    bad = "SIG5: head";
    if (memcmp(s, "SIG5", 4) || v5c_le(s + 4, 2) != 1 || v5c_le(s + 8, 8) != len - n || names > 4096 || v5c_le(s + 20, 4)) goto no;
    list = 24 + (names + 7) / 8 * 8; end = list + 104 * v5c_le(s + 6, 2);
    if (end == list || end > list + 832 || end + 24 != n || v5c_le(s + n - 12, 4)) goto no;
    bad = "SIG5: checksum";
    if (!V5C_NOSUMS && v5c_crc32(0, s, n - 16) != v5c_le(s + n - 16, 4)) goto no;
    bad = "SIG5: names";
    if (!v5c_zero(s + 24 + names, list - 24 - names) || (names && s[23 + names] != '\n')) goto no;
    for (uint64_t at = 24, was = 0, wn = 0; at < 24 + names;) {        /* name=value, the names rising */
        uint64_t q = at, e = at;
        while (s[e] != '\n') { if (s[e] < 32 || s[e] == 127) goto no; e++; }
        while (q < e && s[q] != '=') q++;
        if (q == e || q == at) goto no;
        if (was) {
            uint64_t k = 0, m = q - at < wn ? q - at : wn;
            while (k < m && s[was + k] == s[at + k]) k++;
            if (k == m ? q - at <= wn : s[was + k] > s[at + k]) goto no;
        }
        for (uint64_t k = at; k < e;) {                                  /* UTF-8, without U+0080 .. U+009F */
            unsigned x = s[k], more = x < 0x80 ? 0 : x >= 0xC2 && x < 0xE0 ? 1 : (x & 0xF0) == 0xE0 ? 2 : x >= 0xF0 && x < 0xF5 ? 3 : 9;
            if (more == 9 || more > e - k - 1) goto no;
            uint32_t v = more == 0 ? x : x & (0x3Fu >> more);
            for (unsigned j = 1; j <= more; j++) { if ((s[k + j] & 0xC0) != 0x80) goto no; v = v << 6 | (s[k + j] & 0x3F); }
            if ((more == 1 && v < 0xA0) || (more == 2 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) || (more == 3 && (v < 0x10000 || v > 0x10FFFF))) goto no;
            k += 1 + more;
        }
        was = at; wn = q - at; at = e + 1;
    }
    bad = "SIG5: signatures";
    for (uint64_t k = list; k < end; k += 104)
        if (v5c_le(s + k + 96, 8) != 1 || (k > list && memcmp(s + k - 104, s + k, 32) >= 0)) goto no;
    return (int64_t)(len - n);
no:
    if (err && errlen) snprintf(err, errlen, "%s", bad);
    return -1;
}
int v5c_safe(V5cFile *f, int no_nan, char *err, size_t errlen) {
    CALL(f, err, errlen);
    V5cBuf h = at(&c, f, 0, V5C_HEAD_READ);                          /* S3 is checked by v5c_signed, which sees all of the file */
    h = at(&c, f, v5c_hdr_at(h.p), 200);
    NEED(&c, f->nc <= 65536 && f->np <= 65536, "safe: limit");
    NEED(&c, !f->ntables, "safe: several tables");
    NEED(&c, !f->content && !f->have[4] && !f->have[5], "safe S7");
    if (f->have[6]) safe_records(&c, f);
    uint64_t next = 40ull * f->nc;
    for (uint32_t i = 0; i < f->nc; i++) {
        const uint8_t *x = f->part[2].p + 40ull * i;
        uint64_t n = v5c_le(x + 36, 4);
        NEED(&c, v5c_le(x + 32, 4) == (n ? next : 0), "safe S9");
        next += n;
    }
    NEED(&c, next == f->part[2].n, "safe S9");
    NEED(&c, !f->nm, "safe S10");
    uint32_t *part = (uint32_t *)v5c_alloc(&c, 16ull * f->nc);      /* per column and role 1, 2, 3: the child */
    uint8_t *space = (uint8_t *)v5c_zalloc(&c, f->ns);
    uint32_t *around = (uint32_t *)v5c_alloc(&c, 4ull * f->nc + 4);      /* the next column above that has nulls: a field is null there too */
    memset(part, 0xFF, 16ull * f->nc);
    int valid = 0;
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5cCol *q = &f->cols[i].c, *p = q->parent == NONE ? NULL : &f->cols[q->parent].c;
        uint64_t tail = q->extra_len - 4ull * q->rank;
        int bytes = q->dtype == 0x90 || q->dtype == 0x99 || q->dtype == 0xF3 || (q->dtype >= 0xE1 && q->dtype <= 0xE3);
        around[i] = NONE;
        NEED(&c, q->stages == 1, "safe S12");
        NEED(&c, !q->quality && !q->order && v5c_zero(f->part[2].p + 40ull * i + 20, 4) && tail <= (q->dtype == 0xF1 || q->dtype == 0xF2 ? 1u << 20 : 4096u), "safe 3: column");
        NEED(&c, !q->rows || !q->width || q->parts, "safe 3: rows that are not stored");
        if (!q->role) {
            NEED(&c, !q->space && (!p || (!p->role && fielded(p->dtype) && !q->name[0])), "safe 3: parent");
            for (uint32_t k = 0; !p && k < q->name_len; k++) NEED(&c, q->name[k], "safe S15");
            NEED(&c, p || safe_utf8(q->name, q->name_len), "safe S15");
            if (p) around[i] = p->nulls && !(p->dtype == 0x43 && p->extra_len) ? q->parent : around[q->parent];
            if (fielded(q->dtype) || q->dtype == 0x80 || q->dtype == 0x99 || q->dtype == 0xF2) form_column(&c, f, i);
            if (fielded(q->dtype) || q->dtype == 0x80 || q->dtype == 0xF2) { NEED(&c, q->dtype != 0x80 || !tail, "safe 3: type"); continue; }
            if (bytes && !q->elem) { NEED(&c, !q->rank && !tail && !q->parts, "safe 3: text"); continue; }
            unsigned kind = q->elem >> 4;
            int number = kind == 4 || kind == 5 || kind == 6;
            if (q->dtype >= 0xE1 && q->dtype <= 0xEC) NEED(&c, safe_array(q->dtype, q->rank) && number && !tail && q->width, "safe 3: array");
            else if (q->dtype > 0xFF) NEED(&c, q->elem == 0x43 && !q->rank && !tail, "safe 3: decimal");
            else {
                NEED(&c, q->elem == q->dtype && !q->rank, "safe 3: type");
                if (tail) {
                    int ok = q->dtype == 0x43 && tail >= 17 && tail <= 18 && !memcmp(q->extra, "{\"datetime\": \"", 14) && !memcmp(q->extra + tail - 2, "\"}", 2);
                    const char *u = (const char *)q->extra + 14;
                    if (ok && tail == 17) ok = memchr("YMWDhms", u[0], 7) != NULL;
                    else if (ok) ok = u[1] == 's' && (u[0] == 'm' || u[0] == 'u' || u[0] == 'n');
                    NEED(&c, ok, "safe 3: description");
                }
            }
        } else {
            NEED(&c, p && !q->name[0] && q->role <= 3 && !p->role && part[4ull * q->parent + q->role] == NONE, "safe 3: role");
            NEED(&c, q->elem == q->dtype && q->dtype == (q->role == 2 ? 0x53 : 0x50) && !q->rank && !tail && !q->nulls, "safe 3: part");
            part[4ull * q->parent + q->role] = i;
            if (q->role == 1) valid = 1;
            else NEED(&c, (p->dtype == 0x90 || p->dtype == 0x99 || p->dtype == 0xF3 || (p->dtype >= 0xE1 && p->dtype <= 0xE3)) && !p->elem, "safe 3: part");
            if (q->role == 3) { NEED(&c, q->space && !space[q->space], "safe 3: space"); space[q->space] = 1; }
            else NEED(&c, !q->space, "safe 3: space");
        }
    }
    for (uint32_t s = 1; s < f->ns; s++) NEED(&c, space[s], "safe 3: space");
    for (uint32_t i = 0; i < f->nc; i++) for (uint32_t j = 0; j < i && !f->cols[i].c.role && f->cols[i].c.parent == NONE; j++)
        NEED(&c, f->cols[j].c.role || f->cols[j].c.parent != NONE || f->cols[j].c.name_len != f->cols[i].c.name_len || memcmp(f->cols[j].c.name, f->cols[i].c.name, f->cols[i].c.name_len), "safe S15");
    NEED(&c, h.p[82] == valid && v5c_zero(h.p + 83, 33), "safe S11");
    uint64_t chunks = 0;
    for (uint32_t i = 0; i < f->np; i++) {
        const Part *p = &f->parts[i];
        NEED(&c, p->nprog == 1 && !p->grain && (p->flags & 3) == 0 && !p->su, "safe S13");
        const Prog *g = &p->progs[0];
        NEED(&c, (chunks += p->chunks) <= 1u << 24, "safe: limit");
        NEED(&c, p->ncols < 128 && g->n == 2 * p->ncols && g->ns == p->ncols && g->ng == p->ncols && (g->lw == 1 || g->lw == 2 || g->lw == 4), "safe S14");
        for (uint32_t k = 0; k < p->ncols; k++) {
            const Ins *l = &g->ins[2 * k], *e = l + 1;
            NEED(&c, g->groups[k] == k && !l->op && l->out == k && !l->a && !l->x && !l->arg && e->op == 0xFF && !e->out && e->a == k && !e->x && e->arg == p->cols[k], "safe S14");
            uint64_t row = f->cols[p->cols[k]].c.width, most = p->chunk < 32 && 1ull << p->chunk < p->rows ? 1ull << p->chunk : p->rows;
            NEED(&c, mul_sat(row, most) <= 16 * V5C_MB, "safe: limit");
        }
        uint64_t row = 4 + g->lw, one = 0;                             /* a chunk is its checksums, its lengths and its rows, and nothing more */
        for (uint32_t k = 0; k < p->ncols; k++) one += f->cols[p->cols[k]].c.width;
        tables(&c, f, i);
        for (uint32_t k = 0; p->flags & 4 && k < p->ncols; k++) NEED(&c, f->cols[p->cols[k]].c.elem != 0x61 && !f->cols[p->cols[k]].c.rank, "safe 3: level table");
        if (p->flags & 4 && p->ncols % 2) NEED(&c, v5c_zero(p->t + 8 + 4ull * p->ncols, 4), "safe S16");
        for (uint32_t q = 0; q < p->chunks; q++) {
            uint64_t rows = q + 1 < p->chunks ? 1ull << p->chunk : p->rows - ((uint64_t)q << p->chunk);
            NEED(&c, p->start[q + 1] - p->start[q] == row * p->ncols + rows * one, "safe 2.1");
        }
    }
    if (f->have[6]) safe_hashes(&c, f);
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5cCol *q = &f->cols[i].c;
        if (q->role) continue;
        const uint32_t *kid = part + 4ull * i;
        size_t here = v5c_mark(&c);
        const int own = !fielded(q->dtype);
        int text = own && (kid[2] != NONE || kid[3] != NONE || !q->elem), when = q->dtype == 0x43 && q->extra_len;
        const uint8_t *v = kid[1] == NONE ? NULL : safe_all(&c, f, kid[1]);
        uint64_t nulls = 0;
        uint8_t *in = NULL;                                          /* 0: null because of the struct around it */
        if (around[i] != NONE) { in = (uint8_t *)v5c_alloc(&c, q->rows + 1); memset(in, 1, q->rows); }
        for (uint32_t a = around[i]; a != NONE; a = around[a]) {
            const size_t m = v5c_mark(&c);
            NEED(&c, part[4ull * a + 1] != NONE, "safe 3: nulls");
            const uint8_t *z = safe_all(&c, f, part[4ull * a + 1]);
            for (uint64_t r = 0; r < q->rows; r++) in[r] &= z[r];
            v5c_release(&f->tmp, m);
        }
        for (uint64_t r = 0; in && v && r < q->rows; r++) NEED(&c, in[r] || !v[r], "safe 3: a value under a null");
#define GONE(r) ((v && !v[r]) || (in && !in[r]))
        NEED(&c, !(when && v) && (when || !v == !q->nulls), "safe 3: nulls");
        for (uint64_t r = 0; v && r < q->rows; r++) { NEED(&c, v[r] < 2, "safe 3: validity"); nulls += !v[r]; }
        if (text) {
            NEED(&c, kid[2] != NONE && kid[3] != NONE, "safe 3: text");
            const V5cCol *u = &f->cols[kid[3]].c;
            NEED(&c, f->spaces[u->space][0] == 0 && f->spaces[u->space][2] == kid[2], "safe 3: ends");
            const uint8_t *e = safe_all(&c, f, kid[2]), *b = safe_all(&c, f, kid[3]);
            uint64_t was = 0;
            for (uint64_t r = 0; r < q->rows; r++) {
                uint64_t z = v5c_le(e + 8 * r, 8);
                NEED(&c, z >= was && z <= u->rows && z - was <= 16 * V5C_MB && (!GONE(r) || z == was), "safe 3: ends");
                NEED(&c, q->dtype != 0x90 || safe_utf8(b + was, z - was), "safe 3: UTF-8");
                was = z;
            }
            NEED(&c, was == u->rows, "safe 3: ends");
        } else if (own) {
            const uint8_t *x = safe_all(&c, f, i);
            unsigned w = (unsigned)WIDTH(q->elem);
            uint64_t per = q->width / w;
            for (uint64_t r = 0; r < q->rows; r++, x += q->width) {
                if (GONE(r)) NEED(&c, v5c_zero(x, q->width), "safe 3: a value under a null");
                uint64_t one = v5c_le(x, w);
                if (q->dtype == 0x30) NEED(&c, one < 2, "safe 3: bool");
                if (q->dtype >> 4 == 7) NEED(&c, one <= (w == 1 ? 0x7Fu : 0x10FFFFu) && (one < 0xD800 || one > 0xDFFF), "safe 3: char");
                if (when) nulls += one == 1ull << 63;
                for (uint64_t k = 0; no_nan && q->elem >> 4 == 6 && k < per; k++) {
                    uint64_t bits = v5c_le(x + k * w, w), top = w == 2 ? 0x7C00 : w == 4 ? 0x7F800000 : 0x7FF0000000000000ull;
                    NEED(&c, (bits & top) != top, "safe 3: NaN or infinity");
                }
            }
        }
#undef GONE
        NEED(&c, nulls == q->nulls, "safe 3: nulls");
        v5c_release(&f->tmp, here);
    }
    v5c_release(&f->tmp, 0);
    return 0;
}

/* ---------------------------------------------------------------- a database file: SPEC 20, read without db.c */

typedef struct { int fd; uint64_t end; const char *path; char *err; size_t errlen; uint64_t ver; } V5cDb;      /* ver: of the file root */
typedef struct { uint64_t off, len, row, rows; uint32_t group, flags, bound, nb; } V5cSeg;
static int v5c_db_no(V5cDb *d, const char *what, uint32_t k) { if (d->err && d->errlen) snprintf(d->err, d->errlen, "database file: %s (%u)", what, k); return -1; }
static uint8_t *v5c_db_get(V5cDb *d, uint64_t off, uint64_t n, uint32_t crc, const char *what, uint32_t k) {
    uint8_t *p = off % 8 || off > d->end || n > d->end - off || n > (1u << 31) ? NULL : (uint8_t *)malloc((size_t)n + 1);
    if (!p) { v5c_db_no(d, what, k); return NULL; }
    if (v5c_pread(d->fd, p, (size_t)n, off) != (int64_t)n || (v5c_crc32(0, p, n) != crc && !V5C_NOSUMS)) { free(p); v5c_db_no(d, what, k); return NULL; }
    return p;
}
static int v5c_seg_row(const void *a, const void *b) { const V5cSeg *x = (const V5cSeg *)a, *y = (const V5cSeg *)b; return x->group != y->group ? (x->group > y->group) - (x->group < y->group) : (x->row > y->row) - (x->row < y->row); }
static int v5c_seg_off(const void *a, const void *b) { uint64_t x = ((const V5cSeg *)a)->off, y = ((const V5cSeg *)b)->off; return (x > y) - (x < y); }
/* no value of the segment lies outside the bounds that the list gives for it (SPEC 15.1): 24 bytes for each column */
static int v5c_bounds_ok(V5cFile *f, const uint8_t *b, uint64_t nb) {
    uint64_t last = 0;
    for (uint64_t k = 0; k < nb; k++, b += 24) {
        const uint64_t col = v5c_le(b + 16, 4); const unsigned kind = b[20], unit = b[21];
        uint64_t at = 0; uint32_t i = 0; V5cCol q;
        if (kind > 3 || (unit > 9 && unit != 255) || v5c_le(b + 22, 2) || (k && col <= last)) return 0;
        const uint64_t from = v5c_le(b, 8), to = v5c_le(b + 8, 8); double fa, fb; memcpy(&fa, &from, 8); memcpy(&fb, &to, 8);
        if (kind == 1 ? from > to : kind == 2 ? !(fa <= fb) : (int64_t)from > (int64_t)to) return 0;
        last = col;
        for (;; i++) { if (v5c_col(f, i, &q)) return 0; if (!q.role && at++ == col) break; }
        static const char *const names[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
        if (unit != 255) {                                           /* the description of the column begins {"datetime": "unit" */
            char want[32]; const int n = snprintf(want, sizeof want, "{\"datetime\": \"%s\"", names[unit]);
            if (q.dtype != 0x43 || q.extra_len - 4u * q.rank < (uint32_t)n || memcmp(q.extra + 4 * q.rank, want, (size_t)n)) return 0;
        }
        if (kind == 3) { V5cCol z; int tree = 0; for (uint32_t j = 0; !v5c_col(f, j, &z); j++) tree |= z.role && z.parent == i; if (!tree || unit == 255 || (int64_t)v5c_le(b, 8) > (int64_t)v5c_le(b + 8, 8)) return 0; continue; }      /* its values are not looked at here */
        const unsigned w = (unsigned)q.width; const uint32_t d = q.dtype;
        const int have = (d >= 0x40 && d <= 0x43) || d >= 0xC0004000u ? 0 : d >= 0x50 && d <= 0x53 ? 1 : d == 0x62 || d == 0x63 ? 2 : -1;
        if (have != (int)kind || q.rank || !(w == 1 || w == 2 || w == 4 || w == 8)) return 0;
        const uint64_t step = (1u << 20) / w;
        uint8_t *x = (uint8_t *)malloc(1u << 20);
        int ok = x != NULL;
        for (uint64_t r = 0; r < q.rows && ok; r += step) {
            const uint64_t n = q.rows - r < step ? q.rows - r : step; char e[8];
            ok = !v5c_read(f, i, &r, &n, 1, x, n * w, e, sizeof e);
            for (uint64_t z = 0; z < n && ok; z++) {
                uint64_t v = v5c_le(x + z * w, w); const uint64_t lo = v5c_le(b, 8), hi = v5c_le(b + 8, 8);
                if (kind == 1) ok = v >= lo && v <= hi;
                else if (kind == 0) { if (w < 8 && v >> (8 * w - 1)) v |= ~0ull << (8 * w); ok = (int64_t)v >= (int64_t)lo && (int64_t)v <= (int64_t)hi; }
                else { double y, a, c; float g; const uint32_t v4 = (uint32_t)v; memcpy(&g, &v4, 4); memcpy(&y, &v, 8); if (w == 4) y = g; memcpy(&a, &lo, 8); memcpy(&c, &hi, 8); ok = y != y || (y >= a && y <= c); }
            }
        }
        free(x);
        if (!ok) return 0;
    }
    return 1;
}
/* a list in pages as one piece: n entries of 48 bytes; bound[k]: where those of entry k begin in *bounds */
static uint8_t *v5c_list(V5cDb *d, const uint8_t *root, uint32_t pages, uint32_t n, uint8_t **bounds, uint32_t *bound, uint32_t no) {
    uint8_t *l = (uint8_t *)malloc(48ull * n + 1), *b = NULL; uint32_t at = 0, nb = 0;
    int ok = l != NULL;
    for (uint32_t p = 0; p < pages && ok; p++, root += 24) {
        const uint64_t len = v5c_le(root + 8, 4), m = v5c_le(root + 12, 4); uint64_t sum = 0;
        uint8_t *g = !m || m > 64 || m > n - at || len < 48 * m || len > 240 * m || (len - 48 * m) % 24 || v5c_le(root + 20, 4) ? NULL : v5c_db_get(d, v5c_le(root, 8), len, (uint32_t)v5c_le(root + 16, 4), "bad page of a segment list", no);
        ok = g != NULL;
        const uint32_t more = ok ? (uint32_t)((len - 48 * m) / 24) : 0;
        uint8_t *t = ok ? (uint8_t *)realloc(b, 24ull * (nb + more) + 1) : NULL;
        if (t) b = t; else ok = 0;
        for (uint64_t k = 0; k < m && ok; k++) { bound[at + k] = nb + (uint32_t)sum; const uint64_t c = v5c_le(g + 48 * k + 44, 4); ok = c <= 8; sum += c; }
        ok = ok && sum == more;
        if (ok) { memcpy(l + 48ull * at, g, 48 * m); memcpy(b + 24ull * nb, g + 48 * m, 24ull * more); nb += more; at += (uint32_t)m; }
        free(g);
    }
    if (!ok || at != n) { free(l); free(b); v5c_db_no(d, "bad page of a segment list", no); return NULL; }
    *bounds = b;
    return l;
}
/* one 96-byte entry of a table page */
static int64_t v5c_db_table(V5cDb *d, const uint8_t *e) {
    uint32_t no = (uint32_t)v5c_le(e + 16, 4), n = (uint32_t)v5c_le(e + 48, 4), groups = (uint32_t)v5c_le(e + 52, 4), hl = (uint32_t)v5c_le(e + 72, 4);
    uint64_t rows = v5c_le(e + 32, 8), list = v5c_le(e + 40, 8), live = v5c_le(e + 80, 8), sum = 0;
    if (hl < 8 + 48) return v5c_db_no(d, "bad head of a table", no);
    uint8_t *h = v5c_db_get(d, v5c_le(e + 64, 8), hl, (uint32_t)v5c_le(e + 60, 4), "bad head of a table", no);
    if (!h) return -1;
    uint64_t j = v5c_le(h, 4), b = v5c_le(h + 4, 4);
    const uint8_t *r = h + 8 + j;
    int ok = 8 + j + b == hl && b >= 48 && j >= 2 && h[8] == '{' && !memcmp(r, "VDB5", 4) && r[4] == 1 && r[5] >= 1 && r[5] <= 2 && !memcmp(r + 8, e, 16) && 48 + v5c_le(r + 36, 4) == b;
    free(h);
    if (!ok) return v5c_db_no(d, "bad vcol.db block of a table", no);
    const uint32_t pages = (uint32_t)v5c_le(e + 76, 4);
    if ((pages && (d->ver < 2 || pages > n || n > 64ull * pages)) || n > d->end / 208 || !n != !rows || !n != !list || (n && (!groups || groups > n))) return v5c_db_no(d, "bad entry of a table", no);
    if (!n) return live ? v5c_db_no(d, "an empty table with live bytes", no) : 0;
    uint8_t *l = v5c_db_get(d, list, pages ? 24ull * pages : 48ull * n, (uint32_t)v5c_le(e + 56, 4), "bad segment list of a table", no), *bounds = NULL;
    uint32_t *bound = (uint32_t *)calloc(n, 4);
    if (pages && l && bound) { uint8_t *root = l; l = v5c_list(d, root, pages, n, &bounds, bound, no); free(root); }
    V5cSeg *s = l && bound ? (V5cSeg *)malloc(sizeof *s * n) : NULL;
    if (!s) { free(bound); free(bounds); if (!l) return -1; free(l); return v5c_db_no(d, "out of memory", no); }
    ok = 1;
    for (uint32_t k = 0; k < n && ok; k++) {
        const uint8_t *x = l + 48ull * k; uint8_t f[72];
        s[k] = (V5cSeg){v5c_le(x, 8), v5c_le(x + 8, 8), v5c_le(x + 16, 8), v5c_le(x + 24, 8), (uint32_t)v5c_le(x + 32, 4), (uint32_t)v5c_le(x + 36, 4), bound[k], pages ? (uint32_t)v5c_le(x + 44, 4) : 0};
        sum += s[k].len;
        ok = (pages ? !s[k].nb || !s[k].flags : !v5c_le(x + 44, 4)) && s[k].flags <= 2 && !(s[k].flags && (s[k].group || s[k].row)) && s[k].off % 8 == 0 && s[k].len >= 56 + 32 + 72 && s[k].off <= d->end && s[k].len <= d->end - s[k].off && s[k].rows && s[k].group < groups;
        ok = ok && v5c_pread(d->fd, f, 72, s[k].off + s[k].len - 72) == 72 && (V5C_NOSUMS || v5c_crc32(0, f, 72) == v5c_le(x + 40, 4));
    }
    free(l); free(bound);
    if (ok && sum != live) ok = 0;
    if (ok) { qsort(s, n, sizeof *s, v5c_seg_off); for (uint32_t k = 1; k < n; k++) if (s[k - 1].off + s[k - 1].len > s[k].off) ok = 0; }
    if (ok) {                                                        /* the segments of every group cover all rows, once */
        uint64_t at = 0; uint32_t g = 0; int any = 0;
        qsort(s, n, sizeof *s, v5c_seg_row);
        for (uint32_t k = 0; k < n && ok; k++) {
            if (s[k].flags) continue;
            if (s[k].group != g) { ok = at == rows && s[k].group == g + 1; g++; at = 0; }
            ok = ok && s[k].row == at; at += s[k].rows; any = 1;
        }
        ok = ok && any && at == rows && g + 1 == groups;
    }
    for (uint32_t k = 0; k < n && ok; k++) {
        V5cFile *f = v5c_open(d->path, s[k].off, s[k].len, 2 | V5C_KNOWS, d->err, d->errlen);
        int bad = !f || v5c_verify(f, d->err, d->errlen);
        uint64_t o[8] = {0};
        if (f) v5c_info(f, o);
        if (!bad && s[k].nb && !v5c_bounds_ok(f, bounds + 24ull * s[k].bound, s[k].nb)) { bad = 1; v5c_db_no(d, "bad bounds of a segment, or a value outside of them", no); }
        v5c_close(f);
        if (bad) { free(s); free(bounds); return -1; }
        if (!s[k].flags && o[0] != s[k].rows) ok = 0;
    }
    free(s); free(bounds);
    return ok ? (int64_t)n : v5c_db_no(d, "the segments of a table do not fit", no);
}
/* one 64-byte entry of a database page */
static int64_t v5c_db_one(V5cDb *d, const uint8_t *e) {
    uint32_t no = (uint32_t)v5c_le(e + 16, 4), rl = (uint32_t)v5c_le(e + 40, 4), at = 0, last = 0;
    if (rl < 64) return v5c_db_no(d, "bad root of a database", no);
    uint8_t *r = v5c_db_get(d, v5c_le(e + 32, 8), rl, (uint32_t)v5c_le(e + 44, 4), "bad root of a database", no), *h = NULL;
    if (!r) return -1;
    uint64_t next = v5c_le(r + 24, 4), nt = v5c_le(r + 28, 4), pages = v5c_le(r + 48, 4);
    int64_t n = 0;
    if (memcmp(r, "VDBR", 4) || v5c_le(r + 4, 4) != 1 || memcmp(r + 8, e, 16) || v5c_le(r + 52, 4) || v5c_le(r + 56, 8) || rl != 64 + 16 * pages) n = v5c_db_no(d, "bad root of a database", no);
    else if (!(h = v5c_db_get(d, v5c_le(r + 32, 8), v5c_le(r + 40, 4), (uint32_t)v5c_le(r + 44, 4), "bad head of a database", no))) n = -1;
    free(h);
    for (uint64_t p = 0; p < pages && n >= 0; p++) {
        const uint8_t *x = r + 64 + 16 * p; uint32_t m = (uint32_t)v5c_le(x + 8, 4);
        uint8_t *g = !m || m > 64 ? NULL : v5c_db_get(d, v5c_le(x, 8), 96ull * m, (uint32_t)v5c_le(x + 12, 4), "bad table page", no);
        if (!g) { n = v5c_db_no(d, "bad table page", no); break; }
        for (uint32_t k = 0; k < m && n >= 0; k++, at++) {
            uint32_t t = (uint32_t)v5c_le(g + 96 * k + 16, 4);
            int64_t c = t >= next || (at && t <= last) ? v5c_db_no(d, "bad number of a table", t) : v5c_db_table(d, g + 96 * k);
            last = t;
            n = c < 0 ? -1 : n + c;
        }
        free(g);
    }
    if (n >= 0 && at != nt) n = v5c_db_no(d, "the number of tables does not fit", no);
    free(r);
    return n;
}
int64_t v5c_db_verify(const char *path, char *err, size_t errlen) {
    V5cDb d = {v5c_open_ro(path), 0, path, err, errlen, 0};
    uint8_t t[72], *r = NULL, *h = NULL;
    int64_t n = -1;
    if (err && errlen) err[0] = 0;
    if (d.fd < 0 || v5c_fsize_reg(d.fd, &d.end)) { if (err && errlen) snprintf(err, errlen, "cannot read %s", path); goto out; }
    if (v5c_behind(d.fd, &d.end, 0, err, errlen)) goto out;
    if (d.end < 72 || v5c_pread(d.fd, t, 72, d.end - 72) != 72 || memcmp(t, "VCLT", 4) || memcmp(t + 64, "TRLCVCLV", 8) || v5c_le(t + 4, 2) != 5) { v5c_db_no(&d, "there is no trailer of version 5", 0); goto out; }
    uint64_t ndb = v5c_le(t + 40, 4), pages = v5c_le(t + 44, 4), dead = v5c_le(t + 48, 4), at = 0, to = 0; uint32_t last = 0;
    if ((v5c_crc32(0, t, 60) != v5c_le(t + 60, 4) && !V5C_NOSUMS) || v5c_le(t + 6, 2) || v5c_le(t + 8, 8) != d.end || v5c_le(t + 52, 4) || !ndb || ndb > 64 * pages) { v5c_db_no(&d, "bad trailer", 0); goto out; }
    if (!(r = v5c_db_get(&d, v5c_le(t + 32, 8), 64 + 16 * (pages + dead), (uint32_t)v5c_le(t + 56, 4), "bad file root", 0))) goto out;
    d.ver = v5c_le(r + 4, 4);
    if (memcmp(r, "VREG", 4) || d.ver < 1 || d.ver > 2 || (d.ver < 2 && dead) || v5c_le(r + 28, 4) > 1) { v5c_db_no(&d, "bad file root", 0); goto out; }
    if (!(h = v5c_db_get(&d, v5c_le(r + 32, 8), v5c_le(r + 40, 4), (uint32_t)v5c_le(r + 44, 4), "bad file head", 0))) goto out;
    n = 0;
    for (uint64_t p = 0; p < pages && n >= 0; p++) {
        const uint8_t *x = r + 64 + 16 * p; uint32_t m = (uint32_t)v5c_le(x + 8, 4);
        uint8_t *g = !m || m > 64 ? NULL : v5c_db_get(&d, v5c_le(x, 8), 64ull * m, (uint32_t)v5c_le(x + 12, 4), "bad database page", (uint32_t)p);
        if (!g) { n = v5c_db_no(&d, "bad database page", (uint32_t)p); break; }
        for (uint32_t k = 0; k < m && n >= 0; k++, at++) {
            uint32_t no = (uint32_t)v5c_le(g + 64 * k + 16, 4);
            int64_t c = v5c_le(g + 64 * k + 20, 4) || no >= v5c_le(r + 24, 4) || (at && no <= last) ? v5c_db_no(&d, "bad entry of a database", no) : v5c_db_one(&d, g + 64 * k);
            last = no;
            n = c < 0 ? -1 : n + c;
        }
        free(g);
    }
    if (n >= 0 && at != ndb) n = v5c_db_no(&d, "the number of databases does not fit", 0);
    for (uint64_t p = 0; p < dead && n >= 0; p++) {                  /* dead ranges, by offset, none over another */
        const uint8_t *x = r + 64 + 16 * (pages + p); const uint32_t m = (uint32_t)v5c_le(x + 8, 4);
        uint8_t *g = !m || m > 256 ? NULL : v5c_db_get(&d, v5c_le(x, 8), 16ull * m, (uint32_t)v5c_le(x + 12, 4), "bad page of dead ranges", (uint32_t)p);
        if (!g) { n = v5c_db_no(&d, "bad page of dead ranges", (uint32_t)p); break; }
        for (uint32_t k = 0; k < m && n >= 0; k++) {
            const uint64_t off = v5c_le(g + 16 * k, 8), len = v5c_le(g + 16 * k + 8, 8);
            if (off < to || !len || off > d.end || len > d.end - off) n = v5c_db_no(&d, "bad dead range", (uint32_t)p);
            to = off + len;
        }
        free(g);
    }
out:
    if (d.fd >= 0) v5c_close_fd(d.fd);
    free(r); free(h);
    return n;
}
#undef NONE
#undef MB
#undef CALL

/* ================================================================================================================================ */

/* The checking reader's helpers: arena, hashes, zstd as the zstandard module does it, the entropy coders and the model kinds of SPEC.md 19.5/19.6.
 * Ported from vcol/v5py.py; shares no code with native/v5ops.c, native/v5words.c or native/vcol9v5.c. */

/* ------------------------------------------------------------------ failing and memory */

void v5c_fail(V5cCtx *c, const char *what) {
    snprintf(c->msg, sizeof c->msg, "%s", what);
    longjmp(c->jb, 1);
}

static void arena_push(V5cCtx *c, V5cArena *a, void *p, void (*fn)(void *)) {
    if (a->n == a->cap) {
        size_t cap = a->cap ? 2 * a->cap : 64;
        V5cEnt *e = (V5cEnt *)realloc(a->e, cap * sizeof *e);
        if (!e) { fn(p); v5c_fail(c, "out of memory"); }
        a->e = e; a->cap = cap;
    }
    a->e[a->n].p = p; a->e[a->n].fn = fn; a->n++;
}
void v5c_own(V5cCtx *c, void *p, void (*fn)(void *)) {
    if (!p) v5c_fail(c, "out of memory");
    arena_push(c, c->tmp, p, fn);
}
void *v5c_alloc(V5cCtx *c, uint64_t n) {
    if (n > (8ull << 30)) v5c_fail(c, "out of memory");
    void *p = malloc(n ? (size_t)n : 1);
    v5c_own(c, p, free);
    return p;
}
void *v5c_zalloc(V5cCtx *c, uint64_t n) {
    if (n > (8ull << 30)) v5c_fail(c, "out of memory");
    void *p = calloc(1, n ? (size_t)n : 1);
    v5c_own(c, p, free);
    return p;
}
size_t v5c_mark(V5cCtx *c) { return c->tmp->n; }
void v5c_release(V5cArena *a, size_t mark) {
    while (a->n > mark) { a->n--; a->e[a->n].fn(a->e[a->n].p); }
}
void v5c_move(V5cCtx *c, size_t mark, V5cArena *to) {
    V5cArena *a = c->tmp;
    size_t k = a->n - mark;
    if (to->cap - to->n < k) {
        size_t cap = to->cap ? to->cap : 64;
        while (cap - to->n < k) cap *= 2;
        V5cEnt *e = (V5cEnt *)realloc(to->e, cap * sizeof *e);
        if (!e) v5c_fail(c, "out of memory");
        to->e = e; to->cap = cap;
    }
    memcpy(to->e + to->n, a->e + mark, k * sizeof *a->e);
    to->n += k; a->n = mark;
}

uint64_t v5c_num(V5cCtx *c, V5cBuf b, uint64_t at, unsigned n) {
    NEED(c, at <= b.n && n <= b.n - at, "truncated structure");
    return v5c_le(b.p + at, n);
}
int v5c_zero(const uint8_t *p, uint64_t n) { for (uint64_t i = 0; i < n; i++) if (p[i]) return 0; return 1; }

/* ------------------------------------------------------------------ CRC-32, CRC-32C, SHA-256 */

static _Thread_local uint32_t crc_t[256], crcc_t[256];                /* each thread fills its own: no other one can see them half done */
static void crc_tables(void) {
    if (crc_t[1]) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t a = i, b = i;
        for (int k = 0; k < 8; k++) { a = a >> 1 ^ (0xEDB88320u & (0u - (a & 1))); b = b >> 1 ^ (0x82F63B78u & (0u - (b & 1))); }
        crcc_t[i] = b; crc_t[i] = a;
    }
}
uint32_t v5c_crc32(uint32_t crc, const uint8_t *p, uint64_t n) {
    crc_tables();
    crc = ~crc;
    for (uint64_t i = 0; i < n; i++) crc = crc_t[(crc ^ p[i]) & 255] ^ crc >> 8;
    return ~crc;
}
uint32_t v5c_crc32c(const uint8_t *p, uint64_t n) {
    crc_tables();
    uint32_t c = 0xFFFFFFFFu;
    for (uint64_t i = 0; i < n; i++) c = crcc_t[(c ^ p[i]) & 255] ^ c >> 8;
    return c ^ 0xFFFFFFFFu;
}

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))
static void sha_block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ w[i - 15] >> 3, s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ w[i - 2] >> 10;
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}
static void sha_from(uint32_t h[8], uint64_t before, const uint8_t *p, uint64_t n, uint8_t out[32]);
void v5c_sha256(const uint8_t *p, uint64_t n, uint8_t out[32]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    sha_from(h, 0, p, n, out);
}
/* of a byte and what follows it (SPEC 19.2.1): 0 before bytes of the file, 1 before the leaves of a partition, 2 before what all data is */
static void sha_after(uint8_t kind, const uint8_t *p, uint64_t n, uint8_t out[32]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t first[64] = {kind};
    if (n < 63) { if (n) memcpy(first + 1, p, n); sha_from(h, 0, first, n + 1, out); return; }
    memcpy(first + 1, p, 63);
    sha_block(h, first);
    sha_from(h, 64, p + 63, n - 63, out);
}
static void sha_from(uint32_t h[8], uint64_t before, const uint8_t *p, uint64_t n, uint8_t out[32]) {
    uint64_t i = 0;
    for (; n - i >= 64; i += 64) sha_block(h, p + i);
    uint8_t last[128] = {0};
    uint64_t r = n - i, bits = (before + n) * 8;
    if (r) memcpy(last, p + i, r);
    last[r] = 0x80;
    unsigned len = r < 56 ? 64 : 128;
    for (int k = 0; k < 8; k++) last[len - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha_block(h, last);
    if (len == 128) sha_block(h, last + 64);
    for (int k = 0; k < 8; k++) for (int j = 0; j < 4; j++) out[4 * k + j] = (uint8_t)(h[k] >> (24 - 8 * j));
}

/* ------------------------------------------------------------------ zstd */

static void ddict_free(void *p) { ZSTD_freeDDict((ZSTD_DDict *)p); }

/* zstandard: ZstdDecompressor(dict_data=...).decompress(b, max_output_size=cap). The size in the frame header decides the buffer; one call of
 * ZSTD_decompressStream must finish the frame; bytes after it are ignored. */
V5cBuf v5c_unzstd(V5cCtx *c, ZSTD_DCtx *d, V5cBuf src, V5cBuf dict, int dict_type, int64_t size) {
    unsigned long long says = ZSTD_getFrameContentSize(src.p, (size_t)src.n);
    NEED(c, says != ZSTD_CONTENTSIZE_ERROR, "bad compressed stream");
    int unknown = says == ZSTD_CONTENTSIZE_UNKNOWN;
    uint64_t n;
    if (size < 0) { NEED(c, !unknown, "bad compressed stream"); n = says; }
    else { n = (uint64_t)size; NEED(c, unknown || says == n, "bad compressed stream"); }
    NEED(c, n <= 64 * V5C_MB, "bad compressed stream");
    ZSTD_DCtx_reset(d, ZSTD_reset_session_and_parameters);
    if (dict_type) {
        ZSTD_DDict *dd = ZSTD_createDDict_advanced(dict.p, (size_t)dict.n, ZSTD_dlm_byRef, dict_type == 2 ? ZSTD_dct_rawContent : ZSTD_dct_auto, ZSTD_defaultCMem);
        NEED(c, dd != NULL, "bad compressed stream");
        v5c_own(c, dd, ddict_free);
        NEED(c, !ZSTD_isError(ZSTD_DCtx_refDDict(d, dd)), "bad compressed stream");
    }
    ZSTD_FrameHeader h;
    NEED(c, ZSTD_getFrameHeader(&h, src.p, (size_t)src.n) == 0, "bad compressed stream");
    uint64_t out_size = h.frameContentSize;
    NEED(c, h.frameType != ZSTD_skippableFrame || !out_size, "bad compressed stream");      /* nothing comes out of it, and its length was asked for */
    V5cBuf out = {NULL, 0};
    if (out_size) {
        uint64_t cap = out_size == ZSTD_CONTENTSIZE_UNKNOWN ? (n ? n : 1) : out_size;
        NEED(c, cap <= (1ull << 32), "bad compressed stream");                        /* only a skippable frame says more than n here */
        uint8_t *o = (uint8_t *)v5c_alloc(c, cap);
        ZSTD_outBuffer ob = {o, (size_t)cap, 0};
        ZSTD_inBuffer ib = {src.p, (size_t)src.n, 0};
        size_t r = ZSTD_decompressStream(d, &ob, &ib);
        NEED(c, !ZSTD_isError(r) && r == 0, "bad compressed stream");
        NEED(c, out_size == ZSTD_CONTENTSIZE_UNKNOWN || ob.pos == out_size, "bad compressed stream");
        out.p = o; out.n = ob.pos;
    }
    if (dict_type) ZSTD_DCtx_refDDict(d, NULL);
    NEED(c, out.n == n, "bad compressed stream");
    return out;
}

/* ------------------------------------------------------------------ frequencies */

void v5c_shares(V5cCtx *c, const uint8_t *code, uint64_t m, unsigned bits, uint32_t base, V5cFreq *o) {
    uint64_t one = 1ull << bits, total = 0, sum = 0, best = 0;
    NEED(c, m > 0 && m <= one, "bad vocabulary");
    for (uint64_t i = 0; i < m; i++) NEED(c, code[i] < 64, "bad vocabulary");
    uint64_t *w = (uint64_t *)v5c_alloc(c, 8 * m);
    for (uint64_t i = 0; i < m; i++) {
        unsigned q = code[i];
        w[i] = q < 4 ? q : (uint64_t)(4 + (q & 3)) << ((q >> 2) - 1);
        total += w[i];
        if (w[i] > w[best]) best = i;
    }
    o->m = (uint32_t)m; o->bits = bits; o->base = base;
    o->f = (uint32_t *)v5c_alloc(c, 4 * m); o->start = (uint32_t *)v5c_alloc(c, 4 * m); o->slot = (uint32_t *)v5c_alloc(c, 4 * one);
    uint64_t room = one - m;
    for (uint64_t i = 0; i < m; i++) { o->f[i] = (uint32_t)(1 + (total ? w[i] * room / total : 0)); sum += o->f[i]; }
    o->f[best] += (uint32_t)(one - sum);
    uint64_t at = 0;
    for (uint64_t i = 0; i < m; i++) { o->start[i] = (uint32_t)at; for (uint32_t k = 0; k < o->f[i]; k++) o->slot[at + k] = base + (uint32_t)i; at += o->f[i]; }
}

/* ------------------------------------------------------------------ vocabulary and SYMBOLS */

void v5c_words_open(V5cCtx *c, V5cBuf b, V5cWords *t) {
    NEED(c, b.n >= 8, "bad vocabulary");
    uint64_t n = v5c_le(b.p, 4), k = b.p[4], cb = b.p[5], head = 8 + 5 * k + k * k;
    NEED(c, k >= 1 && k <= 128 && cb >= 7 && cb <= 14 && !b.p[6] && !b.p[7] && k <= n && n <= 65536 && b.n >= head + 3 * n, "bad vocabulary");
    uint64_t room = 0, total = 0, least = UINT64_MAX; unsigned most = 0;
    for (uint64_t j = 0; j < k; j++) {
        unsigned x = b.p[8 + j]; uint64_t many = v5c_le(b.p + 8 + k + 4 * j, 4);
        if (x > most) most = x;
        if (x <= 63) room += 1ull << x; else room = UINT64_MAX;
        total += many; if (many < least) least = many;
    }
    NEED(c, most <= 16 && room <= (1ull << 20) && least > 0 && total == n, "bad vocabulary");
    t->n = (uint32_t)n; t->k = (uint32_t)k; t->cb = (uint32_t)cb; t->b = b.p;
    t->first[0] = 0;
    for (uint64_t j = 0; j < k; j++) { t->bits[j] = b.p[8 + j]; t->first[j + 1] = t->first[j] + (uint32_t)v5c_le(b.p + 8 + k + 4 * j, 4); }
    t->classes = (V5cFreq *)v5c_alloc(c, k * sizeof *t->classes);
    t->rows = (V5cFreq *)v5c_alloc(c, k * sizeof *t->rows);
    for (uint64_t j = 0; j < k; j++) v5c_shares(c, b.p + head + t->first[j], t->first[j + 1] - t->first[j], t->bits[j], t->first[j], &t->classes[j]);
    for (uint64_t j = 0; j < k; j++) v5c_shares(c, b.p + 8 + 5 * k + k * j, k, (unsigned)cb, 0, &t->rows[j]);
    t->off = (uint64_t *)v5c_alloc(c, 8 * n); t->len = (uint32_t *)v5c_alloc(c, 4 * n);
    uint64_t at = head + 3 * n;
    for (uint64_t i = 0; i < n; i++) {
        uint32_t s = (uint32_t)v5c_le(b.p + head + n + 2 * i, 2);
        NEED(c, s > 0, "bad vocabulary");
        t->off[i] = at; t->len[i] = s; at += s;
    }
    NEED(c, at == b.n, "bad vocabulary");
}

uint16_t *v5c_symbols(V5cCtx *c, V5cBuf b, uint64_t n, const V5cWords *t) {
    NEED(c, b.n >= 32 && b.n % 4 == 0, "bad symbol stream");
    uint64_t x[4], nw = (b.n - 32) / 4, wi = 0, part = n / 4, cm = (1ull << t->cb) - 1;
    uint32_t before[4] = {0, 0, 0, 0};
    for (int j = 0; j < 4; j++) { x[j] = v5c_le(b.p + 8 * j, 8); NEED(c, x[j] >= (1ull << 32), "bad symbol stream"); }
    uint16_t *out = (uint16_t *)v5c_alloc(c, 2 * n);
    for (uint64_t i = 0, step = 0; step < n; step++) {
        uint64_t at; unsigned j;
        if (step < 4 * part) { i = step / 4; j = (unsigned)(step & 3); at = j * part + i; }
        else { at = step; j = 3; }
        uint64_t s = x[j];
        const V5cFreq *r = &t->rows[before[j]];
        uint64_t low = s & cm; uint32_t cl = r->slot[low];
        before[j] = cl;
        s = r->f[cl] * (s >> t->cb) + (low - r->start[cl]);
        const V5cFreq *q = &t->classes[cl];
        uint64_t mask = (1ull << q->bits) - 1;
        low = s & mask;
        uint32_t k = q->slot[low], kl = k - q->base;
        out[at] = (uint16_t)k;
        s = q->f[kl] * (s >> q->bits) + (low - q->start[kl]);
        if (s < (1ull << 32)) { NEED(c, wi < nw, "bad symbol stream"); s = s << 32 | v5c_le(b.p + 32 + 4 * wi, 4); wi++; }
        x[j] = s;
    }
    for (int j = 0; j < 4; j++) NEED(c, x[j] == (1ull << 32), "bad symbol stream");
    NEED(c, wi == nw, "bad symbol stream");
    return out;
}

/* ------------------------------------------------------------------ SIZES */

void v5c_sizes_open(V5cCtx *c, V5cBuf b, V5cSizes *t) {
    NEED(c, b.n >= 1040, "bad size table");
    uint32_t form = b.p[0], width = b.p[1], near = b.p[2], zero = b.p[3], far = (uint32_t)v5c_le(b.p + 4, 4), many = (uint32_t)v5c_le(b.p + 8, 4), last = (uint32_t)v5c_le(b.p + 12, 4);
    uint64_t n = width == 1 ? 32 : 64;
    NEED(c, (form == 1 || form == 2) && (width == 1 || width == 2) && near >= 1 && near <= 15 && !zero && !last && (form == 1 ? near < far && far < (1u << 24) : !far) &&
         many >= 1 && many <= 64 && b.n == 1040 + many * n, "bad size table");
    for (int i = 16; i < 1040; i++) NEED(c, b.p[i] < many, "bad size table");
    t->form = form; t->width = width; t->near = near; t->far = far; t->many = many; t->map = b.p + 16;
    for (uint32_t k = 0; k < many; k++) v5c_shares(c, b.p + 1040 + k * n, n, 12, 0, &t->rows[k]);
}

static unsigned bitlen(uint64_t v) { unsigned n = 0; while (v) { n++; v >>= 1; } return n; }

V5cBuf v5c_differences(V5cCtx *c, V5cBuf b, uint64_t n, const V5cSizes *t) {
    NEED(c, b.n >= 16 && b.n % 2 == 0, "bad stream of differences");
    uint64_t x[4], nw = (b.n - 16) / 2, wi = 0;
    for (int j = 0; j < 4; j++) { x[j] = v5c_le(b.p + 4 * j, 4); NEED(c, x[j] >= (1u << 16), "bad stream of differences"); }
    uint64_t near = t->near, far = t->far, edge = near + far, q = n / 4 / near * near;
    uint64_t cnt[4] = {0, 0, 0, 0}, base[4] = {0, q, 2 * q, 3 * q}, mean[4][15], last[4][15];
    memset(mean, 0, sizeof mean); memset(last, 0, sizeof last);
    uint32_t *v = (uint32_t *)v5c_alloc(c, 4 * n), *u[4] = {NULL, NULL, NULL, NULL};
    if (t->form == 1)
        for (int j = 0; j < 4; j++) u[j] = (uint32_t *)v5c_zalloc(c, 4 * (edge + (j < 3 ? q : n - 3 * q)));
    for (uint64_t i = 0; i < n; i++) {
        unsigned lane = i < 4 * q ? (unsigned)(i & 3) : 3;
        uint64_t k = cnt[lane], ch = k % near, at;
        if (t->form == 1) {
            uint32_t *w = u[lane]; uint64_t kk = edge + k;
            uint64_t s = 2ull * w[kk - near] + 2ull * w[kk - far] + w[kk - far - near] + w[kk - far + near];
            uint64_t h;
            if (s < 2) h = s;
            else { unsigned e = bitlen(s) - 1; h = 2ull * e + (s >> (e - 1) & 1); }
            if (h > 31) h = 31;
            uint64_t lb = ch ? bitlen(w[kk - 1]) : 0;
            if (lb > 7) lb = 7;
            at = (ch < 3 ? ch : 3) << 8 | h << 3 | lb;
        } else {
            uint64_t m = mean[lane][ch], g;
            if (m < 4) g = m;
            else { unsigned e = bitlen(m) - 1; g = 4ull * (e - 1) + (m >> (e - 2) & 3); }
            int64_t d = (int64_t)bitlen(last[lane][ch]) - (int64_t)bitlen(m >> 4) + 4;
            if (d < 0) d = 0;
            if (d > 7) d = 7;
            at = g << 3 | (uint64_t)d;
        }
        NEED(c, at < 1024, "bad stream of differences");
        const V5cFreq *r = &t->rows[t->map[at]];
        uint64_t s = x[lane];
        uint64_t val = r->slot[s & 4095];
        s = r->f[val] * (s >> 12) + ((s & 4095) - r->start[val]);
        for (int again = 0; again < 2; again++) {
            if (s < (1u << 16)) { NEED(c, wi < nw, "bad stream of differences"); s = s << 16 | v5c_le(b.p + 16 + 2 * wi, 2); wi++; }
            if (again || val < 16) break;
            unsigned raw = (unsigned)((val - 16) / 4 + 2);
            val = (4 + (val & 3)) << raw | (s & ((1ull << raw) - 1));
            s >>= raw;
        }
        x[lane] = s;
        if (t->form == 1) u[lane][edge + k] = (uint32_t)val;
        else { mean[lane][ch] += val - (mean[lane][ch] >> 4); last[lane][ch] = val; }
        v[base[lane] + k] = (uint32_t)val;
        cnt[lane]++;
    }
    for (int j = 0; j < 4; j++) NEED(c, x[j] == (1u << 16), "bad stream of differences");
    NEED(c, wi == nw, "bad stream of differences");
    uint8_t *o = (uint8_t *)v5c_alloc(c, n * t->width);
    for (uint64_t i = 0; i < n; i++) {
        uint32_t z = v[i] >> 1 ^ (0u - (v[i] & 1));
        o[i * t->width] = (uint8_t)z;
        if (t->width == 2) o[2 * i + 1] = (uint8_t)(z >> 8);
    }
    return (V5cBuf){o, n * t->width};
}

/* ------------------------------------------------------------------ ANS and MARKOV */

V5cBuf v5c_rans(V5cCtx *c, V5cBuf b, uint64_t n, const uint8_t *table, int markov, const uint16_t *one) {
    NEED(c, b.n >= 16 && b.n % 2 == 0, "bad ANS stream");
    uint64_t x[4], nw = (b.n - 16) / 2, wi = 0;
    for (int j = 0; j < 4; j++) { x[j] = v5c_le(b.p + 4 * j, 4); NEED(c, x[j] >= (1u << 16), "bad ANS stream"); }
    unsigned rows = markov ? 256 : 1;
    uint16_t *f = (uint16_t *)v5c_alloc(c, 2 * 256 * rows);
    uint16_t *cum = (uint16_t *)v5c_alloc(c, 2 * 257 * rows);
    uint8_t *slot = (uint8_t *)v5c_alloc(c, 4096 * (uint64_t)rows), *ready = (uint8_t *)v5c_zalloc(c, rows);
    uint8_t *out = (uint8_t *)v5c_alloc(c, n);
    unsigned prev = 0;
    for (uint64_t i = 0; i < n; i++) {
        if (!ready[prev]) {
            uint16_t *fr = f + 256 * prev, *cu = cum + 257 * prev; uint64_t sum = 0;
            for (int k = 0; k < 256; k++) { fr[k] = markov ? (uint16_t)v5c_le(table + 512 * prev + 2 * k, 2) : one[k]; sum += fr[k]; }
            NEED(c, sum == 4096, "bad ANS table");
            cu[0] = 0;
            for (int k = 0; k < 256; k++) { cu[k + 1] = (uint16_t)(cu[k] + fr[k]); for (unsigned z = cu[k]; z < cu[k + 1]; z++) slot[4096 * prev + z] = (uint8_t)k; }
            ready[prev] = 1;
        }
        uint64_t s = x[i & 3];
        unsigned k = slot[4096 * prev + (s & 4095)];
        s = f[256 * prev + k] * (s >> 12) + ((s & 4095) - cum[257 * prev + k]);
        if (s < (1u << 16)) { NEED(c, wi < nw, "bad ANS stream"); s = s << 16 | v5c_le(b.p + 16 + 2 * wi, 2); wi++; }
        x[i & 3] = s;
        out[i] = (uint8_t)k;
        if (markov) prev = k;
    }
    for (int j = 0; j < 4; j++) NEED(c, x[j] == (1u << 16), "bad ANS stream");
    NEED(c, wi == nw, "bad ANS stream");
    return (V5cBuf){out, n};
}

/* ------------------------------------------------------------------ HUFFMAN and RANGE */

V5cBuf v5c_huffman(V5cCtx *c, V5cBuf b, uint64_t n) {
    NEED(c, b.n >= 140 && n, "bad Huffman stream");
    unsigned size[256], count[16] = {0}; uint64_t first[16] = {0}, code = 0, total = 0;
    uint8_t sym[16][256];
    for (int s = 0; s < 256; s++) size[s] = b.p[s / 2] >> (4 * (s & 1)) & 15;
    for (unsigned k = 1; k < 16; k++) {
        first[k] = code;
        for (int s = 0; s < 256; s++)
            if (size[s] == k) {
                NEED(c, k <= 11 && !(code >> k), "bad Huffman table");
                sym[k][count[k]++] = (uint8_t)s;
                code++;
                total += 1ull << (11 - k);
            }
        code <<= 1;
    }
    NEED(c, total == 2048, "bad Huffman table");
    uint8_t *out = (uint8_t *)v5c_alloc(c, n);
    uint64_t got = 0, at = 140, each = (n + 3) / 4;
    for (int k = 0; k < 4; k++) {
        uint64_t m = each < n - got ? each : n - got;
        uint64_t stop = k < 3 ? at + v5c_le(b.p + 128 + 4 * k, 4) : b.n;
        NEED(c, stop <= b.n, "bad Huffman stream");
        uint64_t nbits = (stop - at) * 8, pos = 0;
        const uint8_t *p = b.p + at;
        for (uint64_t i = 0; i < m; i++) {
            uint64_t cd = 0; unsigned len = 0;
            for (;;) {
                NEED(c, pos < nbits && len < 11, "bad Huffman stream");
                cd = cd << 1 | (p[pos >> 3] >> (pos & 7) & 1);
                len++; pos++;
                if (cd >= first[len] && cd - first[len] < count[len]) break;
            }
            out[got++] = sym[len][cd - first[len]];
        }
        NEED(c, nbits - pos < 8, "bad Huffman stream");
        for (; pos < nbits; pos++) NEED(c, !(p[pos >> 3] >> (pos & 7) & 1), "bad Huffman stream");
        at = stop;
    }
    return (V5cBuf){out, n};
}

V5cBuf v5c_ranged(V5cCtx *c, V5cBuf b, uint64_t n, uint64_t back) {
    NEED(c, b.n >= 5 && !b.p[0], "bad range coded stream");
    uint16_t *chance = (uint16_t *)v5c_alloc(c, 2 * 256 * 256);
    uint8_t *ready = (uint8_t *)v5c_zalloc(c, 256), *out = (uint8_t *)v5c_alloc(c, n);
    uint64_t span = 0xFFFFFFFFu, code = (uint64_t)b.p[1] << 24 | (uint64_t)b.p[2] << 16 | (uint64_t)b.p[3] << 8 | b.p[4], at = 5;
    for (uint64_t i = 0; i < n; i++) {
        unsigned ctx = back && i >= back ? out[i - back] : 0;
        uint16_t *t = chance + 256 * ctx;
        if (!ready[ctx]) { for (int k = 0; k < 256; k++) t[k] = 1024; ready[ctx] = 1; }
        unsigned s = 1;
        while (s < 256) {
            uint64_t bound = (span >> 11) * t[s];
            if (code < bound) { span = bound; t[s] = (uint16_t)(t[s] + ((2048 - t[s]) >> 4)); s = 2 * s; }
            else { span -= bound; code -= bound; t[s] = (uint16_t)(t[s] - (t[s] >> 4)); s = 2 * s + 1; }
            if (span < (1u << 24)) {
                NEED(c, at < b.n, "bad range coded stream");
                span <<= 8; code = (code << 8 | b.p[at]) & 0xFFFFFFFFu; at++;
            }
        }
        out[i] = (uint8_t)(s & 255);
    }
    NEED(c, at == b.n && !code, "bad range coded stream");
    return (V5cBuf){out, n};
}

/* ------------------------------------------------------------------ FILTER, MOTION, PREDICT */

V5cBuf v5c_filtered(V5cCtx *c, V5cBuf d, V5cBuf coefs, int have, uint32_t arg) {
    unsigned order = arg & 255, ch = arg >> 8 & 255, shift = arg >> 16 & 255, block = arg >> 24;
    uint64_t n = d.n / 2;
    NEED(c, order >= 1 && order <= 32 && ch >= 1 && ch <= 15 && shift >= 1 && shift <= 15 && block >= 8 && block <= 20 && n % ch == 0, "bad filter");
    uint64_t rows = n / ch, blocks = v5c_up(rows, 1ull << block) >> block;
    NEED(c, have && coefs.n / 2 == ch * order * blocks, "bad filter");
    uint16_t *out = (uint16_t *)v5c_alloc(c, 2 * n);
    int64_t hist[64];
    for (unsigned k = 0; k < ch; k++) {
        memset(hist, 0, sizeof hist);                    /* hist[j]: the sample j + 1 moments back */
        for (uint64_t i = 0; i < rows; i++) {
            const uint8_t *cf = coefs.p + 2 * ((k * blocks + (i >> block)) * order);
            int64_t s = 0;
            for (unsigned j = 0; j < order; j++) s += (int64_t)(int16_t)v5c_le(cf + 2 * j, 2) * hist[j];
            uint64_t u = (uint64_t)(s + (1ll << (shift - 1))) & 0xFFFFFFFFu;
            int64_t sv = (int64_t)u - (int64_t)((u >> 31) << 32);
            uint64_t v = ((uint64_t)v5c_le(d.p + 2 * (i * ch + k), 2) + (uint64_t)(sv >> shift)) & 0xFFFF;
            memmove(hist + 1, hist, 31 * sizeof *hist);
            hist[0] = (int64_t)v - (int64_t)((v >> 15) << 16);
            out[i * ch + k] = (uint16_t)v;
        }
    }
    uint8_t *o = (uint8_t *)v5c_alloc(c, 2 * n);
    for (uint64_t i = 0; i < n; i++) { o[2 * i] = (uint8_t)out[i]; o[2 * i + 1] = (uint8_t)(out[i] >> 8); }
    return (V5cBuf){o, 2 * n};
}

V5cBuf v5c_motion(V5cCtx *c, V5cBuf b, V5cBuf v, uint32_t arg) {
    uint64_t w = arg & 8191, h = arg >> 13 & 8191, ch = (arg >> 26 & 3) + 1, size = (arg >> 28 & 1) + 1, e = arg >> 29 & 1 ? 16 : 8, frame = w * h * ch * size;
    NEED(c, b.n && b.n % frame == 0, "bad motion");
    uint64_t frames = b.n / frame, rows = (h + e - 1) / e, cols = (w + e - 1) / e;
    NEED(c, v.n == 2 * (frames - 1) * rows * cols, "bad motion");
    uint8_t *x = (uint8_t *)v5c_alloc(c, b.n);
    memcpy(x, b.p, b.n);
    for (uint64_t t = 1; t < frames; t++) {
        uint8_t *cur = x + t * frame; const uint8_t *prev = cur - frame;
        for (uint64_t r = 0; r < rows; r++)
            for (uint64_t cc = 0; cc < cols; cc++) {
                int64_t dy = (int8_t)v.p[((t - 1) * rows + r) * cols + cc], dx = (int8_t)v.p[(((frames - 1) + t - 1) * rows + r) * cols + cc];
                uint64_t y1 = r * e + e < h ? r * e + e : h, x1 = cc * e + e < w ? cc * e + e : w;
                for (uint64_t yy = r * e; yy < y1; yy++)
                    for (uint64_t xx = cc * e; xx < x1; xx++) {
                        int64_t sy = (int64_t)yy + dy, sx = (int64_t)xx + dx;
                        sy = sy < 0 ? 0 : sy > (int64_t)h - 1 ? (int64_t)h - 1 : sy;
                        sx = sx < 0 ? 0 : sx > (int64_t)w - 1 ? (int64_t)w - 1 : sx;
                        for (uint64_t k = 0; k < ch; k++) {
                            uint8_t *o = cur + ((yy * w + xx) * ch + k) * size; const uint8_t *s = prev + (((uint64_t)sy * w + (uint64_t)sx) * ch + k) * size;
                            if (size == 1) o[0] = (uint8_t)(o[0] + s[0]);
                            else { uint16_t z = (uint16_t)(v5c_le(o, 2) + v5c_le(s, 2)); o[0] = (uint8_t)z; o[1] = (uint8_t)(z >> 8); }
                        }
                    }
            }
    }
    return (V5cBuf){x, b.n};
}

static uint64_t absdiff(uint64_t a, uint64_t b) { return a > b ? a - b : b - a; }
V5cBuf v5c_predict(V5cCtx *c, V5cBuf d, unsigned w, unsigned mode, uint64_t near, uint64_t far) {
    NEED(c, d.n % w == 0, "bad register length");
    uint64_t n = d.n / w, mask = w == 8 ? UINT64_MAX : (1ull << (8 * w)) - 1;
    uint64_t *x = (uint64_t *)v5c_alloc(c, 8 * n);
    for (uint64_t i = 0; i < n; i++) {
        uint64_t v = v5c_le(d.p + i * w, w), g;
        if (mode < 3) {
            uint64_t step = mode == 1 ? near : far;
            g = i >= step ? x[i - step] : 0;
        } else {
            uint64_t a = i >= near ? x[i - near] : 0, bb = i >= far ? x[i - far] : 0, cc = i >= near + far ? x[i - near - far] : 0;
            if (mode == 4) {
                uint64_t lo = a < bb ? a : bb, hi = a < bb ? bb : a;
                g = cc >= hi ? lo : cc <= lo ? hi : (a + bb - cc) & mask;
            } else {
                uint64_t s = (a + bb - cc) & mask, pa = absdiff(bb, cc), pb = absdiff(a, cc), pc = absdiff(s, cc);
                g = pa <= pb && pa <= pc ? a : pb <= pc ? bb : cc;
            }
        }
        x[i] = (v + g) & mask;
    }
    uint8_t *o = (uint8_t *)v5c_alloc(c, d.n);
    for (uint64_t i = 0; i < n; i++) for (unsigned k = 0; k < w; k++) o[i * w + k] = (uint8_t)(x[i] >> (8 * k));
    return (V5cBuf){o, d.n};
}

/* ------------------------------------------------------------------ atoms (model kind 8) */

static uint64_t cb_mul_sat(uint64_t a, uint64_t b) { unsigned __int128 r = (unsigned __int128)a * b; return r >> 64 ? UINT64_MAX : (uint64_t)r; }
static double f4at(const uint8_t *p) { uint32_t u = (uint32_t)v5c_le(p, 4); float f; memcpy(&f, &u, 4); return (double)f; }

void v5c_atoms_open(V5cCtx *c, V5cBuf b, V5cAtoms *a) {
    NEED(c, b.n >= 28 && b.p[0] >= 1 && b.p[0] <= 4 && b.p[1] >= 1 && b.p[1] <= 4 && (b.p[2] == 1 || b.p[2] == 2) && b.p[3], "bad atoms");
    unsigned form = b.p[0], order = b.p[1];
    uint64_t n = v5c_le(b.p + 4, 4), dim[4], r = v5c_le(b.p + 24, 4), size = 1, sum = 0;
    for (int k = 0; k < 4; k++) dim[k] = v5c_le(b.p + 8 + 4 * k, 4);
    int ok = n && n <= 65536 && (r != 0) == (form != 1);
    for (unsigned k = 0; k < 4; k++) ok = ok && (k < order ? dim[k] != 0 : dim[k] == 0);
    NEED(c, ok, "bad atoms");
    for (unsigned k = 0; k < order; k++) { size = cb_mul_sat(size, dim[k]); sum += dim[k]; }
    NEED(c, cb_mul_sat(cb_mul_sat(n, size), 4) <= 64 * V5C_MB && cb_mul_sat(cb_mul_sat(n, size), r ? r : 1) <= (1ull << 32) && r <= (form == 3 ? 64u : 4096u), "bad atoms");
    unsigned __int128 one = form == 1 ? size : form == 2 ? (unsigned __int128)r * sum : 2 * (unsigned __int128)r;
    if (form == 3) { unsigned __int128 p = 1; for (unsigned k = 0; k < order; k++) p *= r; one = p + (unsigned __int128)r * sum; }
    NEED(c, (unsigned __int128)b.n == 28 + 4 * (unsigned __int128)n * one, "bad atoms");
    uint64_t on = (uint64_t)one;
    const uint8_t *x = b.p + 28;
    a->terms = b.p[3]; a->iw = b.p[2]; a->n = (uint32_t)n; a->size = size;
    float *t = (float *)v5c_alloc(c, 4 * n * size);
    a->table = t;
    if (form == 1) { memcpy(t, x, 4 * n * size); return; }                  /* the stored floats as they are */
    if (form == 4) {
        for (uint64_t k = 0; k < n; k++) {
            float *o = t + k * size; const uint8_t *row = x + 4 * k * on;
            for (uint64_t i = 0; i < size; i++) o[i] = 0.0f;
            for (uint64_t j = 0; j < r; j++) {
                uint64_t at = v5c_le(row + 8 * j, 4);
                NEED(c, at < size && (!j || at > v5c_le(row + 8 * (j - 1), 4)), "bad atoms");
            }
            for (uint64_t j = 0; j < r; j++) o[v5c_le(row + 8 * j, 4)] = (float)f4at(row + 8 * j + 4);
        }
        return;
    }
    double *acc = (double *)v5c_alloc(c, 8 * size), *q = (double *)v5c_alloc(c, 8 * size), *q2 = (double *)v5c_alloc(c, 8 * size);
    for (uint64_t k = 0; k < n; k++) {
        const uint8_t *row = x + 4 * k * on;
        for (uint64_t i = 0; i < size; i++) acc[i] = 0.0;
        if (form == 2) {
            for (uint64_t s = 0; s < r; s++) {
                const uint8_t *v = row + 4 * s * sum;
                uint64_t len = dim[0], at = dim[0];
                for (uint64_t i = 0; i < dim[0]; i++) q[i] = f4at(v + 4 * i);
                for (unsigned j = 1; j < order; j++) {
                    for (uint64_t i = 0; i < len; i++) for (uint64_t l = 0; l < dim[j]; l++) q2[i * dim[j] + l] = q[i] * f4at(v + 4 * (at + l));
                    len *= dim[j]; at += dim[j];
                    double *z = q; q = q2; q2 = z;
                }
                for (uint64_t i = 0; i < size; i++) acc[i] += q[i];
            }
        } else {
            uint64_t core = 1, fat[4], at;
            for (unsigned j = 0; j < order; j++) core *= r;
            at = core;
            for (unsigned j = 0; j < order; j++) { fat[j] = at; at += dim[j] * r; }
            for (uint64_t cc = 0; cc < core; cc++) {
                uint64_t len = 1, div = core;
                q[0] = f4at(row + 4 * cc);
                for (unsigned j = 0; j < order; j++) {
                    div /= r;
                    uint64_t cj = cc / div % r;
                    for (uint64_t i = 0; i < len; i++) for (uint64_t l = 0; l < dim[j]; l++) q2[i * dim[j] + l] = q[i] * f4at(row + 4 * (fat[j] + l * r + cj));
                    len *= dim[j];
                    double *z = q; q = q2; q2 = z;
                }
                for (uint64_t i = 0; i < size; i++) acc[i] += q[i];
            }
        }
        for (uint64_t i = 0; i < size; i++) t[k * size + i] = (float)acc[i];
    }
}

/* ------------------------------------------------------------------ waves (model kind 9) and WAVE */

void v5c_wave_open(V5cCtx *c, V5cBuf b, V5cWave *t) {
    NEED(c, b.n >= 16 && (b.p[0] == 1 || b.p[0] == 2) && b.p[1] >= 2 && b.p[1] <= 9 && (b.p[2] == 0x40 || b.p[2] == 0x41 || b.p[2] == 0x50 || b.p[2] == 0x51) && b.p[3] && b.p[8] < 2 &&
         v5c_zero(b.p + 9, 7), "bad spectrum table");
    uint32_t mode = b.p[0], n = 1u << b.p[1], ch = b.p[3], h = (uint32_t)v5c_le(b.p + 4, 2), w = (uint32_t)v5c_le(b.p + 6, 2), color = b.p[8];
    uint64_t per = mode == 1 ? (uint64_t)n * n : n;
    NEED(c, h && h % n == 0 && (mode == 1 ? n <= 32 && w && w % n == 0 : !w) && (!color || ch == 3) && b.n == 16 + 2 * per * ch, "bad spectrum table");
    t->steps = (int64_t *)v5c_alloc(c, 8 * per * ch);
    for (uint64_t i = 0; i < per * ch; i++) { t->steps[i] = (int64_t)v5c_le(b.p + 16 + 2 * i, 2); NEED(c, t->steps[i] > 0, "bad spectrum table"); }
    NEED(c, (uint64_t)h * (w ? w : 1) * ch * 4 <= 32 * V5C_MB, "bad spectrum table");
    t->mode = mode; t->n = n; t->elem = b.p[2]; t->ch = ch; t->h = h; t->w = w; t->color = color; t->per = (uint32_t)per;
    t->blocks = mode == 1 ? (uint64_t)h * w / per : h / n + 1;
    t->bytes = (uint64_t)h * (w ? w : 1) * ch * (t->elem & 1 ? 2 : 1);
    uint64_t xs = mode == 1 ? n : 2ull * n;
    t->basis = (int64_t *)v5c_alloc(c, 8 * n * xs);
    for (uint64_t k = 0; k < n; k++)
        for (uint64_t x = 0; x < xs; x++) {
            double v;
            if (mode == 1) v = 8192 * sqrt((k ? 2.0 : 1.0) / n) * cos(M_PI * (double)((2 * x + 1) * k % (4ull * n)) / (double)(2ull * n));
            else v = 8192 * sqrt(2.0 / n) * sin(M_PI * (double)(2 * x + 1) / (double)(4ull * n)) * cos(M_PI * (double)((2 * x + 1 + n) * (2 * k + 1) % (8ull * n)) / (double)(4ull * n));
            t->basis[k * xs + x] = (int64_t)floor(v + .5);
        }
    t->scan = NULL;
    if (mode == 1) {
        t->scan = (uint32_t *)v5c_alloc(c, 8 * per);
        uint64_t k = 0;
        for (uint64_t d = 0; d < 2ull * n - 1; d++)
            for (uint64_t y = 0; y < n; y++)
                if (d >= y && d - y < n) { t->scan[2 * k] = (uint32_t)(d - y); t->scan[2 * k + 1] = (uint32_t)y; k++; }      /* (column, line) */
    }
}

V5cBuf v5c_wave_run(V5cCtx *c, const V5cWave *t, V5cBuf b) {
    uint64_t unit = t->blocks * t->per * t->ch, rows = b.n / 2 / unit, n = t->n, ch = t->ch, nb = rows * t->blocks;
    NEED(c, b.n == 2 * rows * unit, "bad spectrum");
    int64_t big = 1ll << 28;
    for (uint64_t i = 0; i < b.n / 2; i++) {
        int64_t v = (int16_t)v5c_le(b.p + 2 * i, 2) * t->steps[i / nb];
        NEED(c, (v < 0 ? -v : v) <= (1ll << 24), "bad spectrum");
    }
    uint64_t pix = t->mode == 1 ? rows * t->h * t->w : rows * t->h;
    int64_t *s = (int64_t *)v5c_alloc(c, 8 * pix * ch);
    if (t->mode == 1) {
        int64_t f[32 * 32], tt[32 * 32];
        uint64_t bw = t->w / n, bh = t->h / n;
        for (uint64_t p = 0; p < ch; p++)
            for (uint64_t B = 0; B < nb; B++) {
                for (uint64_t k = 0; k < n * n; k++) {
                    uint64_t at = (p * t->per + k) * nb + B;
                    f[t->scan[2 * k + 1] * n + t->scan[2 * k]] = (int16_t)v5c_le(b.p + 2 * at, 2) * t->steps[p * t->per + k];
                }
                for (uint64_t y = 0; y < n; y++)
                    for (uint64_t u = 0; u < n; u++) {
                        int64_t z = 0;
                        for (uint64_t v = 0; v < n; v++) z += t->basis[v * n + y] * f[v * n + u];
                        tt[y * n + u] = (z + 512) >> 10;
                    }
                uint64_t r = B / t->blocks, in = B % t->blocks, br = in / bw, bc = in % bw;
                (void)bh;
                for (uint64_t y = 0; y < n; y++)
                    for (uint64_t x = 0; x < n; x++) {
                        int64_t z = 0;
                        for (uint64_t u = 0; u < n; u++) z += t->basis[u * n + x] * tt[y * n + u];
                        z = (z + (1 << 18)) >> 19;
                        z = z < -big ? -big : z > big ? big : z;
                        s[((r * t->h + br * n + y) * t->w + bc * n + x) * ch + p] = z;
                    }
            }
    } else {
        int64_t *y = (int64_t *)v5c_alloc(c, 8 * t->blocks * 2 * n);
        for (uint64_t p = 0; p < ch; p++)
            for (uint64_t r = 0; r < rows; r++) {
                for (uint64_t blk = 0; blk < t->blocks; blk++)
                    for (uint64_t x = 0; x < 2 * n; x++) {
                        int64_t z = 0;
                        for (uint64_t k = 0; k < n; k++) z += t->basis[k * 2 * n + x] * ((int16_t)v5c_le(b.p + 2 * ((p * t->per + k) * nb + r * t->blocks + blk), 2) * t->steps[p * t->per + k]);
                        y[blk * 2 * n + x] = z;
                    }
                for (uint64_t blk = 0; blk + 1 < t->blocks; blk++)
                    for (uint64_t x = 0; x < n; x++) {
                        int64_t z = (y[blk * 2 * n + n + x] + y[(blk + 1) * 2 * n + x] + 32768) >> 16;
                        z = z < -big ? -big : z > big ? big : z;
                        s[((r * t->h) + blk * n + x) * ch + p] = z;
                    }
            }
    }
    int64_t lo, hi, add;
    switch (t->elem) {
    case 0x50: lo = 0; hi = 255; add = 128; break;
    case 0x40: lo = -128; hi = 127; add = 0; break;
    case 0x51: lo = 0; hi = 65535; add = 32768; break;
    default: lo = -32768; hi = 32767; add = 0; break;
    }
    unsigned es = t->elem & 1 ? 2 : 1;
    uint8_t *o = (uint8_t *)v5c_alloc(c, pix * ch * es);
    for (uint64_t i = 0; i < pix; i++) {
        int64_t *v = s + i * ch;
        if (t->color) {
            int64_t a = v[0] - (v[2] >> 1), g = v[2] + a, cc = a - (v[1] >> 1);
            v[0] = cc + v[1]; v[1] = g; v[2] = cc;
        }
        for (uint64_t k = 0; k < ch; k++) {
            int64_t z = v[k] + add;
            z = z < lo ? lo : z > hi ? hi : z;
            o[(i * ch + k) * es] = (uint8_t)z;
            if (es == 2) o[(i * ch + k) * 2 + 1] = (uint8_t)((uint64_t)z >> 8);
        }
    }
    return (V5cBuf){o, pix * ch * es};
}
#undef ROR

/* ================================================================================================================================ */

/* The checking reader's GS-RVQ tensor decoder (instruction 0x11 of version 5), ported from vcol/gsrvqpy.py. It shares no code with native/codecs/gs_rvq_t.c.
 * Sums are done in the order and the precision of the Python port (which follows the C decoder); exp, cos and sqrt are libm's. Build with -ffp-contract=off. */

enum { F16, BF16, F32, F64, I8, I16, I32, I64, U8, U16, U32, U64 };
static const unsigned V5C_ESIZE[12] = {2, 2, 4, 8, 1, 2, 4, 8, 1, 2, 4, 8};
#define MAX_OUT (32ull << 20)
#define MAX_FRAME (256ull << 20)

typedef struct { const uint8_t *p; uint64_t n, at; } Cur;
static const uint8_t *take(V5cCtx *c, Cur *k, uint64_t n) {
    NEED(c, n <= k->n - k->at, "truncated tensor data");
    k->at += n;
    return k->p + k->at - n;
}
static uint64_t cnum(V5cCtx *c, Cur *k, unsigned n) { return v5c_le(take(c, k, n), n); }
static const uint8_t *carray(V5cCtx *c, Cur *k, uint64_t n, unsigned size) {
    NEED(c, n <= (UINT64_MAX >> 4), "truncated tensor data");
    return take(c, k, n * size);
}
static uint64_t uleb(V5cCtx *c, Cur *k) {
    uint64_t v = 0; unsigned shift = 0;
    for (;;) {
        uint64_t x = cnum(c, k, 1);
        NEED(c, shift < 63 || (shift == 63 && (x & 127) < 2), "bad variable length number");
        v |= (x & 127) << shift;
        if (x < 128) return v;
        shift += 7;
    }
}
static void cend(V5cCtx *c, Cur *k) { NEED(c, k->at == k->n, "bytes left over in tensor data"); }

static float f4of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t bitsf(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static double f8of(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint64_t bitsd(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static void cg_put(uint8_t *p, uint64_t i, unsigned w, uint64_t v) { for (unsigned k = 0; k < w; k++) p[i * w + k] = (uint8_t)(v >> (8 * k)); }
static uint64_t cg_get(const uint8_t *p, uint64_t i, unsigned w) { return v5c_le(p + i * w, w); }
static uint64_t cg_wmask(unsigned w) { return w == 8 ? UINT64_MAX : (1ull << (8 * w)) - 1; }

/* ------------------------------------------------------------------ numbers */

static uint32_t half_bits(uint32_t u) {          /* float32 bits -> float16 bits, ties to even */
    uint32_t s = u >> 16 & 0x8000, r;
    int64_t e = (int64_t)(u >> 23 & 255) - 112, m = u & 0x7FFFFF;
    if (e == 143) r = m > 0 ? 0x7E00 | (uint32_t)(m >> 13 > 0 ? m >> 13 : 1) : 0x7C00;
    else if (e >= 31) r = 0x7C00;
    else if (e <= 0) {
        if (e < -10) r = 0;
        else {
            int64_t shift = 14 - e, k = m | 0x800000;
            if (shift > 25) shift = 25;
            r = (uint32_t)((k + (1ll << (shift - 1)) + (k >> shift & 1) - 1) >> shift);
        }
    } else {
        int64_t v = (e << 10) + ((m + 0xFFF + (m >> 13 & 1)) >> 13);
        r = (uint32_t)(v < 0x7C00 ? v : 0x7C00);
    }
    return (s | r) & 0xFFFF;
}
static uint64_t half_to_double_bits(uint32_t h) {  /* as numpy does it, bit by bit */
    uint64_t sgn = (uint64_t)(h & 0x8000u) << 48; uint32_t e = h & 0x7c00u, sig;
    if (e == 0) {
        sig = h & 0x03ffu;
        if (!sig) return sgn;
        sig <<= 1;
        while (!(sig & 0x0400u)) { sig <<= 1; e++; }
        return sgn + ((uint64_t)(1023 - 15 - e) << 52) + ((uint64_t)(sig & 0x03ffu) << 42);
    }
    if (e == 0x7c00u) return sgn + 0x7ff0000000000000ull + ((uint64_t)(h & 0x03ffu) << 42);
    return sgn + (((uint64_t)(h & 0x7fffu) + 0xfc000u) << 42);
}
static float half_to_float(uint32_t h) { return (float)f8of(half_to_double_bits(h)); }      /* exact: every half fits a float */

static uint64_t to_bits(double x, unsigned dt) {   /* float64 -> the stored bits of dt; integers round half up and stay in range */
    if (dt == F64) return bitsd(x);
    if (dt <= F32) {
        uint32_t u = bitsf((float)x);
        if (dt == F32) return u;
        if (dt == F16) return half_bits(u);
        if ((u & 0x7FFFFFFF) > 0x7F800000) return (u >> 16 | 0x40) & 0xFFFF;
        return (((uint64_t)u + 0x7FFF + (u >> 16 & 1)) >> 16) & 0xFFFF;
    }
    double r = floor((isfinite(x) ? x : 0.0) + 0.5);
    switch (dt) {
    case I8: return (uint8_t)(int8_t)(r < -128 ? -128 : r > 127 ? 127 : r);
    case I16: return (uint16_t)(int16_t)(r < -32768 ? -32768 : r > 32767 ? 32767 : r);
    case I32: return (uint32_t)(int32_t)(r < -2147483648.0 ? -2147483648.0 : r > 2147483647.0 ? 2147483647.0 : r);
    case U8: return (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : r);
    case U16: return (uint16_t)(r < 0 ? 0 : r > 65535 ? 65535 : r);
    case U32: return (uint32_t)(r < 0 ? 0 : r > 4294967295.0 ? 4294967295.0 : r);
    case I64: return r < -9223372036854775808.0 ? (uint64_t)INT64_MIN : r >= 9223372036854775808.0 ? (uint64_t)INT64_MAX : (uint64_t)(int64_t)r;
    default: return r < 0.0 ? 0 : r >= 18446744073709551616.0 ? UINT64_MAX : (uint64_t)r;
    }
}
static double to_f64(uint64_t u, unsigned dt) {
    switch (dt) {
    case BF16: return (double)f4of((uint32_t)u << 16);
    case F16: return f8of(half_to_double_bits((uint32_t)u));
    case F32: return (double)f4of((uint32_t)u);
    case F64: return f8of(u);
    case I8: return (double)(int8_t)u;
    case I16: return (double)(int16_t)u;
    case I32: return (double)(int32_t)u;
    case I64: return (double)(int64_t)u;
    default: return (double)u;
    }
}

static unsigned tag_ext(unsigned tag) {
    switch (tag) { case 247: return 1; case 248: return 4; case 249: return 8; case 250: return 4; case 251: return 8; case 252: return 4; case 253: return 8; case 254: return 2; }
    return 0;
}
static uint64_t tag_bits(unsigned tag, uint64_t ext, unsigned dt) {      /* the stored bits of one value of the sparse code */
    if ((tag == 254 && (dt == F16 || dt == BF16 || dt == U16)) || (tag == 252 && dt == F32) || (tag == 253 && dt == F64) || (tag == 249 && (dt == U64 || dt == I64)) ||
        (tag == 250 && dt == F32) || (tag == 251 && dt == F64) || (tag == 248 && (dt == I32 || dt == U32))) return ext;
    if (tag == 246 && dt == F32) return 1ull << 31;
    if (tag == 246 && dt == F64) return 1ull << 63;
    if (tag == 246 && (dt == F16 || dt == BF16)) return 1ull << 15;
    if (tag == 5 && dt == F32) return 0x7FC00000;
    if (tag == 5 && dt == F64) return 0x7FF8ull << 48;
    double x;
    if (tag == 247) x = (double)(int8_t)ext;
    else if (tag == 248) x = (double)(int32_t)ext;
    else if (tag == 249) x = (double)(int64_t)ext;
    else if (tag == 250 || tag == 252) x = (double)f4of((uint32_t)ext);
    else if (tag == 251 || tag == 253) x = f8of(ext);
    else if (tag == 1) x = 1.0;
    else if (tag == 2) x = -1.0;
    else if (tag == 3) x = INFINITY;
    else if (tag == 4) x = -INFINITY;
    else if (tag == 5) x = f8of(0x7FF8000000000000ull);
    else if (tag == 246) x = -0.0;
    else if (tag == 254) x = (double)ext;
    else x = tag & 1 ? -(double)(2 + (tag - 7) / 2) : (double)(2 + (tag - 6) / 2);
    return to_bits(x, dt);
}

/* values in rising order of tag and bits, each with the gaps between its places; all other places are 0. out: n numbers of SIZE[dt] bytes, or NULL */
static uint8_t *sparse(V5cCtx *c, Cur *k, uint64_t len, uint64_t n, unsigned dt, int keep) {
    Cur s = {take(c, k, len), len, 0};
    unsigned w = V5C_ESIZE[dt];
    NEED(c, cnum(c, &s, 1) == 0x53 && uleb(c, &s) == n, "bad sparse data");
    uint64_t values = uleb(c, &s), left = n;
    NEED(c, values <= n, "bad sparse data");
    uint8_t *out = keep ? (uint8_t *)v5c_zalloc(c, n * w) : NULL;
    unsigned ltag = 0; uint64_t lext = 0; int first = 1;
    for (uint64_t v = 0; v < values; v++) {
        unsigned tag = (unsigned)cnum(c, &s, 1);
        NEED(c, tag > 0 && tag < 255, "bad sparse data");
        uint64_t ext = cnum(c, &s, tag_ext(tag));
        NEED(c, first || tag > ltag || (tag == ltag && ext > lext), "bad sparse data");
        first = 0; ltag = tag; lext = ext;
        uint64_t count = uleb(c, &s);
        NEED(c, count > 0 && count <= left, "bad sparse data");
        left -= count;
        NEED(c, count <= s.n - s.at, "truncated tensor data");                     /* a gap takes a byte or more */
        uint64_t bits = keep ? tag_bits(tag, ext, dt) : 0, next = 0;
        for (uint64_t j = 0; j < count; j++) {
            uint64_t gap = uleb(c, &s);
            NEED(c, next < n && gap < n - next, "bad sparse data");
            uint64_t p = next + gap;
            if (keep) cg_put(out, p, w, bits);
            next = p + 1;
        }
    }
    cend(c, &s);
    return out;
}

/* n numbers (int8 or float32), plain or sparse: their bits */
static const uint8_t *matrix(V5cCtx *c, Cur *k, uint64_t n, unsigned dt, int keep) {
    uint64_t kind = cnum(c, k, 1);
    NEED(c, kind < 2, "bad matrix");
    if (kind) { uint64_t len = cnum(c, k, 4); return sparse(c, k, len, n, dt, keep); }
    return carray(c, k, n, V5C_ESIZE[dt]);
}

/* ------------------------------------------------------------------ tables */

typedef struct { int kind; uint32_t k, d, shared; const uint8_t *m, *rows, *which, *gain, *rest; float scale, step; } RowTab;
typedef struct { uint32_t side, n; double ratio; uint16_t a[16]; int8_t q[16]; } Recipe;
typedef struct {
    uint32_t P, da, fmt, dc, mu_bits, w_bits, stages, tr, tc, k, motifs, count, hot, kst[4];
    double q_spec, mu0, mu1, log0, log1;
    float *atoms; RowTab motif, stage[4]; Recipe *recipes; uint64_t ids;
} Tables;

static void table(V5cCtx *c, Cur *k, uint32_t n, uint32_t d, RowTab *t) {
    uint64_t kind = cnum(c, k, 1);
    NEED(c, kind < 2, "bad table");
    t->kind = (int)kind; t->k = n; t->d = d;
    if (!kind) { t->m = matrix(c, k, (uint64_t)n * d, F32, 1); return; }
    uint64_t shared = cnum(c, k, 4);
    const uint8_t *two = carray(c, k, 2, 4);
    t->scale = f4of((uint32_t)v5c_le(two, 4)); t->step = f4of((uint32_t)v5c_le(two + 4, 4));
    NEED(c, shared > 0 && shared <= (n < 255 ? n : 255), "bad table");
    t->shared = (uint32_t)shared;
    t->rows = matrix(c, k, shared * d, I8, 1);
    t->which = carray(c, k, n, 1); t->gain = carray(c, k, n, 4);
    t->rest = matrix(c, k, (uint64_t)n * d, I8, 1);
    for (uint32_t i = 0; i < n; i++) NEED(c, t->which[i] < shared, "bad table");
}
static void row_of(const RowTab *t, uint32_t id, float *out) {
    if (!t->kind) { for (uint32_t j = 0; j < t->d; j++) out[j] = f4of((uint32_t)v5c_le(t->m + 4 * ((uint64_t)id * t->d + j), 4)); return; }
    float g = f4of((uint32_t)v5c_le(t->gain + 4ull * id, 4));
    const int8_t *r = (const int8_t *)t->rows + (uint64_t)t->which[id] * t->d, *z = (const int8_t *)t->rest + (uint64_t)id * t->d;
    for (uint32_t j = 0; j < t->d; j++) {
        float a = (float)r[j] * t->scale, b = g * a, e = (float)z[j] * t->step;
        out[j] = b + e;
    }
}

static double between(double q, double low, double high, unsigned bits) { return high <= low ? low : low + q / (double)((1u << bits) - 1) * (high - low); }

static void tables_open(V5cCtx *c, V5cBuf b, Tables *m) {
    Cur k = {b.p, b.n, 0};
    const uint8_t *h = take(c, &k, 48);
    m->P = (uint32_t)v5c_le(h, 4); m->da = (uint32_t)v5c_le(h + 4, 4); m->fmt = h[12]; m->dc = h[13]; m->mu_bits = h[15]; m->w_bits = h[16]; m->stages = h[17]; m->tr = h[22]; m->tc = h[23];
    m->q_spec = f4of((uint32_t)v5c_le(h + 24, 4)); m->mu0 = f4of((uint32_t)v5c_le(h + 28, 4)); m->mu1 = f4of((uint32_t)v5c_le(h + 32, 4));
    m->log0 = f4of((uint32_t)v5c_le(h + 36, 4)); m->log1 = f4of((uint32_t)v5c_le(h + 40, 4));
    uint32_t P = m->P, da = m->da;
    NEED(c, P > 0 && P <= 4096 && da > 0 && da <= P && m->stages <= 4 && m->fmt <= 2 && m->mu_bits > 0 && m->mu_bits <= 8 && m->w_bits > 0 && m->w_bits <= 8, "bad tensor tables");
    uint64_t n = cnum(c, &k, 4);
    float scale = f4of((uint32_t)v5c_le(carray(c, &k, 1, 4), 4));
    NEED(c, n <= 4096 && (m->fmt || !n || da <= 64), "bad tensor tables");
    m->k = (uint32_t)n;
    m->atoms = (float *)v5c_alloc(c, 4 * n * da);
    if (m->fmt == 0) {
        const uint8_t *a = carray(c, &k, 2 * n, 8);
        for (uint64_t i = 0; i < n; i++) {
            uint64_t p = v5c_le(a + 16 * i, 8), q = v5c_le(a + 16 * i + 8, 8);
            NEED(c, !(p & q) && (p | q), "bad atoms");
        }
        unsigned used = da < 64 ? da : 64;
        for (uint64_t i = 0; i < n; i++) {
            uint64_t p = v5c_le(a + 16 * i, 8), q = v5c_le(a + 16 * i + 8, 8);
            float cnt = 0.0f;
            for (unsigned j = 0; j < used; j++) cnt += (float)(p >> j & 1) + (float)(q >> j & 1);
            float s = 1.0f / sqrtf(cnt > 1.0f ? cnt : 1.0f);
            for (unsigned j = 0; j < used; j++) m->atoms[i * da + j] = ((float)(p >> j & 1) - (float)(q >> j & 1)) * s;
        }
    } else if (m->fmt == 1) {
        if (n) { const uint8_t *a = matrix(c, &k, n * da, I8, 1); for (uint64_t i = 0; i < n * da; i++) m->atoms[i] = (float)(int8_t)a[i] * scale; }
    } else {
        const uint8_t *a = carray(c, &k, n * da, 2);
        for (uint64_t i = 0; i < n * da; i++) m->atoms[i] = half_to_float((uint32_t)v5c_le(a + 2 * i, 2));
    }
    m->motifs = (uint32_t)cnum(c, &k, 4);
    take(c, &k, 4);
    NEED(c, m->motifs <= 4096, "bad tensor tables");
    if (m->motifs) table(c, &k, m->motifs, P, &m->motif);
    uint64_t count = cnum(c, &k, 4), hot = cnum(c, &k, 4);
    NEED(c, hot <= count && count <= 65536, "bad tensor tables");
    m->count = (uint32_t)count; m->hot = (uint32_t)hot;
    m->recipes = (Recipe *)v5c_alloc(c, sizeof *m->recipes * (count ? count : 1));
    for (uint64_t i = 0; i < count; i++) {
        const uint8_t *r = take(c, &k, 6);
        Recipe *q = &m->recipes[i];
        q->n = r[0]; q->side = r[1]; q->ratio = f4of((uint32_t)v5c_le(r + 2, 4));
        NEED(c, q->n <= 16, "bad recipe");
        const uint8_t *t = take(c, &k, 3ull * q->n);
        for (uint32_t j = 0; j < q->n; j++) { q->a[j] = (uint16_t)v5c_le(t + 3 * j, 2); q->q[j] = (int8_t)t[3 * j + 2]; NEED(c, q->a[j] < n, "bad recipe"); }
    }
    for (uint32_t s = 0; s < m->stages; s++) {
        uint64_t z = cnum(c, &k, 4);
        take(c, &k, 4);
        NEED(c, z <= 4096, "bad tensor tables");
        m->kst[s] = (uint32_t)z;
        if (z) table(c, &k, (uint32_t)z, P, &m->stage[s]);
    }
    m->ids = 1ull + m->motifs + count + (m->stages ? m->kst[0] : 0);
    uint64_t spectra = cnum(c, &k, 4);
    NEED(c, spectra <= 65536 && (spectra + hot) * P <= (1u << 24), "bad tensor tables");
    if (spectra) matrix(c, &k, spectra * P, F32, 0);                          /* spectra that no block refers to */
    cend(c, &k);
}

static void recipe(const Tables *m, uint32_t i, double scale, double *out) {     /* adds recipe i: its atoms side by side, or all on top of each other */
    const Recipe *r = &m->recipes[i];
    for (uint32_t s = 0; s < r->n; s++) {
        uint64_t at = r->side ? (uint64_t)s * m->da : 0;
        if (at + m->da > m->P) break;
        double coef = scale * ((double)r->q[s] * r->ratio);
        const float *a = m->atoms + (uint64_t)r->a[s] * m->da;
        for (uint32_t j = 0; j < m->da; j++) out[at + j] += coef * (double)a[j];
    }
}
/* row of stage 1 for id i (f4), or NULL for a recipe that is built in double precision every time */
static const float *first_row(const Tables *m, uint64_t i, float *out, double *tmp) {
    if (i <= m->motifs) { row_of(&m->motif, (uint32_t)(i - 1), out); return out; }
    i -= 1 + m->motifs;
    if (i >= m->count) { row_of(&m->stage[0], (uint32_t)(i - m->count), out); return out; }
    if (i >= m->hot) return NULL;
    for (uint32_t j = 0; j < m->P; j++) tmp[j] = 0.0;                     /* the Python port keeps these; they are the same every time */
    recipe(m, (uint32_t)i, 1.0, tmp);
    for (uint32_t j = 0; j < m->P; j++) out[j] = (float)tmp[j];
    return out;
}

/* ------------------------------------------------------------------ the archive */

struct V5cArchive {
    const uint8_t *b; uint64_t size, data, tiles, nblocks, prod;
    uint32_t dt, rank, flags, per, P, spatial, nlanes;
    uint64_t shape[8], tile[8], grid[8], *ends;
    uint32_t *lanes, *coord;               /* coord: rank x nlanes */
    Tables *tables; ZSTD_DDict *dd; ZSTD_DCtx *z;
};

static void dctx_free(void *p) { ZSTD_freeDCtx((ZSTD_DCtx *)p); }
static void cg_ddict_free(void *p) { ZSTD_freeDDict((ZSTD_DDict *)p); }

static uint64_t frame_length(V5cCtx *c, const uint8_t *b, uint64_t n) {          /* bytes of the first zstd frame, which is known to be sound */
    NEED(c, n >= 5, "bad compressed stream");
    unsigned f = b[4];
    static const unsigned did[4] = {0, 1, 2, 4};
    uint64_t at = 5 + !(f >> 5 & 1) + did[f & 3] + (f >> 6 == 0 ? (f >> 5 & 1) : f >> 6 == 1 ? 2 : f >> 6 == 2 ? 4 : 8);
    for (;;) {
        NEED(c, at + 3 <= n, "bad compressed stream");
        uint64_t h = v5c_le(b + at, 3);
        at += 3 + ((h >> 1 & 3) == 1 ? 1 : h >> 3);
        if (h & 1) return at + 4 * (f >> 2 & 1);
    }
}
static void zstart(ZSTD_DCtx *z, ZSTD_DDict *dd) { ZSTD_DCtx_reset(z, ZSTD_reset_session_and_parameters); if (dd) ZSTD_DCtx_refDDict(z, dd); }

/* one frame that says its size; as in the C library, frames without content may follow */
static V5cBuf unzstd(V5cCtx *c, ZSTD_DCtx *z, ZSTD_DDict *dd, const uint8_t *b, uint64_t len, uint64_t most) {
    unsigned long long n = ZSTD_getFrameContentSize(b, (size_t)len);
    NEED(c, n != ZSTD_CONTENTSIZE_ERROR, "bad compressed stream");
    NEED(c, n != ZSTD_CONTENTSIZE_UNKNOWN && n > 0 && n <= (most < MAX_FRAME ? most : MAX_FRAME), "bad compressed stream");
    zstart(z, dd);
    uint8_t *out = (uint8_t *)v5c_alloc(c, n);
    ZSTD_outBuffer ob = {out, (size_t)n, 0};
    ZSTD_inBuffer ib = {b, (size_t)len, 0};
    size_t r = ZSTD_decompressStream(z, &ob, &ib);
    NEED(c, !ZSTD_isError(r) && !r && ob.pos == n, "bad compressed stream");
    uint64_t at = frame_length(c, b, len);
    while (at < len) {
        const uint8_t *p = b + at; uint64_t left = len - at, size;
        NEED(c, left >= 5, "bad compressed stream");
        if ((v5c_le(p, 4) & 0xFFFFFFF0u) == 0x184D2A50u) {
            size = 8 + v5c_le(p + 4, left < 8 ? (unsigned)left - 4 : 4);
            NEED(c, 8 <= left && size <= left, "bad compressed stream");
        } else {
            uint8_t room[1024];
            zstart(z, dd);
            ZSTD_inBuffer in = {p, (size_t)left, 0};
            int eof = 0;
            for (;;) {
                ZSTD_outBuffer o = {room, sizeof room, 0};
                size_t q = ZSTD_decompressStream(z, &o, &in);
                NEED(c, !ZSTD_isError(q) && !o.pos, "bad compressed stream");
                if (!q) { eof = 1; break; }
                if (in.pos == in.size) break;
            }
            NEED(c, eof, "bad compressed stream");
            size = frame_length(c, p, left);
        }
        at += size;
    }
    return (V5cBuf){out, n};
}

V5cArchive *v5c_archive(V5cCtx *c, V5cBuf buf) {
    const uint8_t *b = buf.p; uint64_t len = buf.n;
    NEED(c, len >= 128 && !memcmp(b, "GSRVT001", 8), "bad tensor archive");
    uint8_t head[128];
    memcpy(head, b, 128); memset(head + 32, 0, 4);
    NEED(c, v5c_crc32c(head, 128) == v5c_le(b + 32, 4), "bad tensor archive");
    V5cArchive *a = (V5cArchive *)v5c_zalloc(c, sizeof *a);
    a->b = b; a->size = len;
    uint64_t version = v5c_le(b + 8, 2), blocks = v5c_le(b + 16, 4), keys = v5c_le(b + 28, 4), index = v5c_le(b + 40, 8), models = v5c_le(b + 48, 8), zdict = v5c_le(b + 56, 8);
    uint64_t stats = v5c_le(b + 72, 8), size = v5c_le(b + 80, 8), nm = v5c_le(b + 88, 4), nz = v5c_le(b + 92, 4), ns = v5c_le(b + 96, 4), seq = v5c_le(b + 100, 4);
    a->dt = b[10]; a->rank = b[11]; a->flags = (uint32_t)v5c_le(b + 12, 4); a->per = (uint32_t)v5c_le(b + 20, 4); a->P = (uint32_t)v5c_le(b + 24, 4); a->data = v5c_le(b + 64, 8);
    NEED(c, version == 1 && a->dt < 12 && a->rank >= 1 && a->rank <= 8 && a->per > 0 && a->per <= 65536 && (blocks > keys ? blocks : keys) <= len / 4 && a->P > 0 && a->P <= 4096 && seq,
         "bad tensor archive");
    NEED(c, size == len && index == 128 && a->data <= size && models <= size && nm <= size - models && zdict <= size && nz <= size - zdict && stats <= size && ns <= size - stats,
         "bad tensor archive");
    NEED(c, seq == 1, "tensor archives with several steps are not supported");
    uint64_t want = 12ull * a->rank + (blocks + 1) * (a->flags & 2 ? 4 : 8) + 4 * keys;
    Cur k = {b + 128, len - 128 < want ? len - 128 : want, 0};
    const uint8_t *sh = carray(c, &k, a->rank, 8), *tl = carray(c, &k, a->rank, 4);
    unsigned __int128 prod = 1; uint64_t tprod = 1; int ok = 1;
    for (uint32_t d = 0; d < a->rank; d++) {
        a->shape[d] = v5c_le(sh + 8 * d, 8); a->tile[d] = v5c_le(tl + 4 * d, 4);
        ok = ok && a->shape[d] && a->tile[d];
    }
    for (uint32_t d = 0; ok && d < a->rank; d++) {
        tprod = tprod > 4096 ? tprod : tprod * a->tile[d];
        if (prod <= UINT64_MAX) prod *= a->shape[d];
    }
    NEED(c, ok && tprod == a->P && prod <= UINT64_MAX, "bad tensor shape");
    a->prod = (uint64_t)prod;
    a->tiles = 1;
    for (uint32_t d = 0; d < a->rank; d++) { a->grid[d] = (a->shape[d] - 1) / a->tile[d] + 1; a->tiles *= a->grid[d]; }
    uint64_t nb = ((a->tiles + a->per - 1) / a->per) & 0xFFFFFFFFu;
    a->nblocks = nb ? nb : 1;
    NEED(c, a->nblocks == blocks, "bad tensor archive");
    unsigned ew = a->flags & 2 ? 4 : 8;
    const uint8_t *e = carray(c, &k, blocks + 1, ew);
    a->ends = (uint64_t *)v5c_alloc(c, 8 * (blocks + 1));
    for (uint64_t i = 0; i <= blocks; i++) {
        a->ends[i] = v5c_le(e + ew * i, ew);
        NEED(c, (!i || a->ends[i] >= a->ends[i - 1]) && a->data + a->ends[i] <= size, "bad block index");
    }
    const uint8_t *kk = carray(c, &k, keys, 4);
    NEED(c, !keys || (keys == 1 && !v5c_le(kk, 4)), "bad block index");                    /* step 0 is a whole one under every sequence mode */
    a->spatial = a->flags >> 7 & 1;
    a->z = ZSTD_createDCtx();
    v5c_own(c, a->z, dctx_free);
    if (a->flags & 4 && nm) {
        a->tables = (Tables *)v5c_zalloc(c, sizeof *a->tables);
        tables_open(c, unzstd(c, a->z, NULL, b + models, nm, MAX_FRAME), a->tables);
    }
    if (a->flags & 1 && nz) {
        a->dd = ZSTD_createDDict_advanced(b + zdict, (size_t)nz, ZSTD_dlm_byRef, ZSTD_dct_auto, ZSTD_defaultCMem);
        NEED(c, a->dd != NULL, "bad trained dictionary");
        v5c_own(c, a->dd, cg_ddict_free);
    }
    a->lanes = (uint32_t *)v5c_alloc(c, 4ull * a->P); a->coord = (uint32_t *)v5c_alloc(c, 4ull * a->P * a->rank);
    for (uint32_t p = 0; p < a->P; p++) {
        uint64_t at = 1; int in = 1; uint32_t co[8];
        for (int d = (int)a->rank - 1; d >= 0; d--) { co[d] = (uint32_t)(p / at % a->tile[d]); at *= a->tile[d]; in = in && co[d] < (a->shape[d] < 4096 ? a->shape[d] : 4096); }
        if (!in) continue;
        for (uint32_t d = 0; d < a->rank; d++) a->coord[(uint64_t)d * a->P + a->nlanes] = co[d];
        a->lanes[a->nlanes++] = p;
    }
    return a;
}
uint32_t v5c_archive_dtype(const V5cArchive *a) { return a->dt; }
uint64_t v5c_archive_blocks(const V5cArchive *a) { return a->nblocks; }
int v5c_archive_shape(const V5cArchive *a, uint64_t *prod) { *prod = a->prod; return 0; }

/* the place in the tensor of every element of tile t, lane by lane (UINT64_MAX: outside) */
static void places(const V5cArchive *a, uint64_t t, uint64_t *pos) {
    uint64_t base[8], lim[8];
    for (int d = (int)a->rank - 1; d >= 0; d--) { base[d] = t % a->grid[d] * a->tile[d]; lim[d] = a->shape[d]; t /= a->grid[d]; }
    for (uint32_t l = 0; l < a->nlanes; l++) {
        uint64_t p = 0, stride = 1; int ok = 1;
        for (int d = (int)a->rank - 1; d >= 0; d--) {
            uint64_t x = base[d] + a->coord[(uint64_t)d * a->P + l];
            ok = ok && x < lim[d];
            p += x * stride; stride *= lim[d];
        }
        pos[l] = ok ? p : UINT64_MAX;
    }
}
static uint64_t inside(const V5cArchive *a, uint64_t first, uint64_t tiles) {
    uint64_t total = 0;
    for (uint64_t t = first; t < first + tiles; t++) {
        uint64_t n = 1, x = t;
        for (int d = (int)a->rank - 1; d >= 0; d--) {
            uint64_t s = x % a->grid[d] * a->tile[d], left = a->shape[d] - s;
            n *= a->tile[d] < left ? a->tile[d] : left;
            x /= a->grid[d];
        }
        total += n;
    }
    return total;
}

/* n packed numbers of 0, 1, 2, 4 or 8 bits that choose from a list */
static uint8_t *pick(V5cCtx *c, Cur *k, const uint8_t *values, uint64_t count, unsigned w, uint64_t n) {
    uint64_t bits = cnum(c, k, 1);
    NEED(c, bits == 0 || bits == 1 || bits == 2 || bits == 4 || bits == 8, "bad palette");
    uint8_t *out = (uint8_t *)v5c_alloc(c, n * w);
    if (!bits) { for (uint64_t i = 0; i < n; i++) memcpy(out + i * w, values, w); return out; }
    const uint8_t *ids = carray(c, k, (n * bits + 7) / 8, 1);
    NEED(c, n > 0, "bad palette");                                       /* numpy: max() of nothing */
    for (uint64_t i = 0; i < n; i++) {
        uint64_t id = bits == 8 ? ids[i] : (uint64_t)(ids[i * bits / 8] >> (i * bits % 8) & ((1u << bits) - 1));
        NEED(c, id < count, "bad palette");
        memcpy(out + i * w, values + id * w, w);
    }
    return out;
}

static uint8_t *planes(V5cCtx *c, Cur *k, uint64_t n, unsigned w) {
    const uint8_t *p = carray(c, k, n * w, 1);
    uint8_t *o = (uint8_t *)v5c_alloc(c, n * w);
    for (uint64_t i = 0; i < n; i++) for (unsigned j = 0; j < w; j++) o[i * w + j] = p[j * n + i];
    return o;
}

/* the exact tail: stored differences to a guess (NULL: 0), in an order of the bits that follows the order of the values */
static uint8_t *lossless(V5cCtx *c, Cur *k, const double *guess, uint64_t n, unsigned dt, uint64_t rows, uint64_t cols) {
    unsigned w = V5C_ESIZE[dt];
    uint64_t kind = cnum(c, k, 1), mask = cg_wmask(w), top = 1ull << (8 * w - 1);
    uint8_t *d;
    if (kind == 2) {
        uint64_t count = cnum(c, k, 2);
        NEED(c, count > 0 && count <= 256, "bad palette");
        const uint8_t *v = carray(c, k, count, w);
        uint8_t *sum = (uint8_t *)v5c_alloc(c, count * w); uint64_t s = 0;
        for (uint64_t i = 0; i < count; i++) { s = (s + cg_get(v, i, w)) & mask; cg_put(sum, i, w, s); }
        return pick(c, k, sum, count, w, n);
    }
    if (kind == 0) d = planes(c, k, n, w);
    else if (kind == 1) d = sparse(c, k, cnum(c, k, 4), n, dt, 1);
    else {
        NEED(c, kind == 3 && rows > 1 && cols > 1 && rows * cols == n && w <= 4, "bad exact data");
        const uint8_t *modes = take(c, k, rows);
        for (uint64_t r = 0; r < rows; r++) NEED(c, modes[r] < 4, "bad exact data");
        d = planes(c, k, n, w);
        for (uint64_t r = 0; r < rows; r++) {
            uint8_t *line = d + r * cols * w; const uint8_t *above = r ? line - cols * w : NULL;
            if (modes[r] == 1) { uint64_t s = 0; for (uint64_t j = 0; j < cols; j++) { s = (s + cg_get(line, j, w)) & mask; cg_put(line, j, w, s); } }
            else if (modes[r] == 2 && r) { for (uint64_t j = 0; j < cols; j++) cg_put(line, j, w, (cg_get(line, j, w) + cg_get(above, j, w)) & mask); }
            else if (modes[r] == 3) {
                int64_t left = 0, corner = 0;
                for (uint64_t j = 0; j < cols; j++) {
                    int64_t upv = above ? (int64_t)cg_get(above, j, w) : 0;
                    int64_t pa = llabs(upv - corner), pb = llabs(left - corner), pc = llabs(left + upv - 2 * corner);
                    int64_t g = pa <= pb && pa <= pc ? left : pb <= pc ? upv : corner;
                    left = (int64_t)((cg_get(line, j, w) + (uint64_t)g) & mask);
                    cg_put(line, j, w, (uint64_t)left);
                    corner = upv;
                }
            }
        }
    }
    uint8_t *o = (uint8_t *)v5c_alloc(c, n * w);
    int fl = dt <= F64;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t g = guess ? to_bits(guess[i], dt) : 0;
        if (fl) g = (g & top ? ~g : g ^ top) & mask;
        uint64_t v = (g + cg_get(d, i, w)) & mask;
        if (fl) v = (v & top ? v ^ top : ~v) & mask;
        cg_put(o, i, w, v);
    }
    return o;
}

/* 2D inverse DCT of one tile of rows x cols, columns first */
static void idct(const double *in, unsigned rows, unsigned cols, double *out, double *t) {
    double s0 = sqrt(1.0 / rows), sk = sqrt(2.0 / rows);
    for (unsigned cc = 0; cc < cols; cc++)
        for (unsigned i = 0; i < rows; i++) {
            double s = in[cc] * s0;
            for (unsigned k = 1; k < rows; k++) s = s + in[k * cols + cc] * sk * cos(M_PI / rows * (i + 0.5) * k);
            t[i * cols + cc] = s;
        }
    s0 = sqrt(1.0 / cols); sk = sqrt(2.0 / cols);
    for (unsigned r = 0; r < rows; r++)
        for (unsigned j = 0; j < cols; j++) {
            double s = t[r * cols] * s0;
            for (unsigned k = 1; k < cols; k++) s = s + t[r * cols + k] * sk * cos(M_PI / cols * (j + 0.5) * k);
            out[r * cols + j] = s;
        }
}

typedef struct { uint64_t tile, lane, bits; } Exact;
typedef struct { uint64_t tile, lane, no; } ExKey;
static int by_key(const void *x, const void *y) {
    const ExKey *a = (const ExKey *)x, *b = (const ExKey *)y;
    if (a->tile != b->tile) return a->tile < b->tile ? -1 : 1;
    if (a->lane != b->lane) return a->lane < b->lane ? -1 : 1;
    return a->no < b->no ? -1 : a->no > b->no;
}

/* patches as sums of table rows: patch mean + row of stage 1 x gain + rows of later stages x gain + spectrum, then exact values and the exact tail */
static uint8_t *stages(V5cCtx *c, V5cArchive *a, Cur *k, uint64_t first, uint64_t tiles, uint64_t n, uint64_t rows, uint64_t cols) {
    Tables *m = a->tables;
    unsigned dt = a->dt, w = V5C_ESIZE[dt]; uint32_t P = a->P;
    uint64_t head = cnum(c, k, 1), ns = head & 15;
    NEED(c, ns >= 1 && ns <= 4, "bad block");
    double floor_ = dt == F32 ? ldexp(1.0, -126) : ldexp(1.0, -1022);
    double gains[512]; uint8_t have[512] = {0};
    #define GAIN(out) do { \
        uint64_t x_ = cnum(c, k, 1); \
        if (m->w_bits == 8) { NEED(c, x_ < 2, "bad gain"); x_ = x_ << 8 | cnum(c, k, 1); } else x_ = (x_ & 128) << 1 | (x_ & 127); \
        if (!have[x_]) { \
            double e_ = between((double)(x_ & 255), m->log0, m->log1, m->w_bits); \
            double y_ = e_ > 700 ? 1.7976931348623157e308 * 1e-6 : e_ < -740 ? floor_ : exp(e_); \
            gains[x_] = (x_ >> 8 ? -1.0 : 1.0) * (y_ < floor_ ? floor_ : y_); have[x_] = 1; \
        } \
        (out) = gains[x_]; \
    } while (0)
    const uint8_t *mean = m->dc ? carray(c, k, tiles, 1) : NULL;
    unsigned iw = head & 128 ? 2 : 1;
    const uint8_t *idp = carray(c, k, tiles, iw);
    uint64_t *ids = (uint64_t *)v5c_alloc(c, 8 * tiles);
    for (uint64_t i = 0; i < tiles; i++) { ids[i] = v5c_le(idp + iw * i, iw); NEED(c, ids[i] < m->ids, "bad block"); }
    double *g = (double *)v5c_alloc(c, 8 * tiles);
    uint64_t *on = (uint64_t *)v5c_alloc(c, 8 * tiles), non = 0;
    for (uint64_t i = 0; i < tiles; i++) { g[i] = 1.0; if (ids[i] > m->motifs) { GAIN(g[i]); on[non++] = i; } }
    /* later stages: per tile its row (0: none) and gain */
    uint32_t *srow[4] = {NULL, NULL, NULL, NULL}; double *sgain[4] = {NULL, NULL, NULL, NULL};
    for (uint64_t s = 1; s < ns; s++) {
        NEED(c, s < m->stages && m->kst[s], "bad block");
        const uint8_t *row = carray(c, k, non, 1);
        for (uint64_t i = 0; i < non; i++) NEED(c, row[i] <= m->kst[s], "bad block");
        srow[s] = (uint32_t *)v5c_zalloc(c, 4 * tiles); sgain[s] = (double *)v5c_alloc(c, 8 * tiles);
        uint64_t kept = 0;
        for (uint64_t i = 0; i < non; i++) if (row[i]) { srow[s][on[i]] = row[i]; on[kept++] = on[i]; }
        non = kept;
        for (uint64_t i = 0; i < non; i++) GAIN(sgain[s][on[i]]);
    }
    const uint8_t *freq = NULL; uint64_t nspec = 0; uint64_t *specat = NULL; double step = 0;
    if (head & 64) {
        const uint8_t *mask = carray(c, k, (tiles + 7) / 8, 1);
        specat = (uint64_t *)v5c_alloc(c, 8 * tiles);
        for (uint64_t i = 0; i < tiles; i++) specat[i] = mask[i >> 3] >> (i & 7) & 1 ? nspec++ : UINT64_MAX;
        freq = matrix(c, k, nspec * P, I8, 1);
        NEED(c, !nspec || (P <= 256 && m->tr <= 64 && (uint32_t)m->tr * m->tc == P), "bad spectrum");
        step = m->q_spec > 0 ? m->q_spec : 0.1;
    }
    Exact *ex = NULL; uint64_t nex = 0;
    if (head & 16) {
        uint64_t count = cnum(c, k, 4);
        NEED(c, count <= (1u << 24), "bad exact values");
        ex = (Exact *)v5c_alloc(c, sizeof *ex * (count ? count : 1));
        for (uint64_t i = 0; i < count; i++) {
            uint64_t at = uleb(c, k), x = cnum(c, k, w);
            NEED(c, at / P < tiles, "bad exact values");
            ex[nex].tile = at / P; ex[nex].lane = at % P; ex[nex].bits = x; nex++;
        }
        /* a later value for the same place replaces the earlier one (a dict in the Python port); then by tile */
        ExKey *key = (ExKey *)v5c_alloc(c, sizeof *key * (nex ? nex : 1));
        for (uint64_t i = 0; i < nex; i++) { key[i].tile = ex[i].tile; key[i].lane = ex[i].lane; key[i].no = i; }
        qsort(key, nex, sizeof *key, by_key);
        Exact *kept = (Exact *)v5c_alloc(c, sizeof *ex * (nex ? nex : 1));
        uint64_t nk = 0;
        for (uint64_t i = 0; i < nex; i++) {
            while (i + 1 < nex && key[i + 1].tile == key[i].tile && key[i + 1].lane == key[i].lane) i++;
            kept[nk++] = ex[key[i].no];
        }
        ex = kept; nex = nk;
    }
    double *x = (double *)v5c_alloc(c, 8 * (n ? n : 1)), *y = (double *)v5c_alloc(c, 8ull * P), *sp = (double *)v5c_alloc(c, 8ull * P), *tt = (double *)v5c_alloc(c, 8ull * P),
           *ti = (double *)v5c_alloc(c, 8ull * P);
    float *row = (float *)v5c_alloc(c, 4ull * P);
    uint64_t *pos = (uint64_t *)v5c_alloc(c, 8ull * a->nlanes), *flat = (uint64_t *)v5c_alloc(c, 8ull * P), at = 0, e = 0;
    int64_t *lanecol = (int64_t *)v5c_alloc(c, 8ull * P);
    for (uint32_t p = 0; p < P; p++) lanecol[p] = -1;
    for (uint32_t l = 0; l < a->nlanes; l++) lanecol[a->lanes[l]] = l;
    uint64_t *ep = (uint64_t *)v5c_alloc(c, 8 * (nex ? nex : 1)), *eb = (uint64_t *)v5c_alloc(c, 8 * (nex ? nex : 1)), nep = 0;
    for (uint64_t t = 0; t < tiles; t++) {
        double mu = m->dc ? between((double)mean[t], m->mu0, m->mu1, m->mu_bits) : 0.0;
        for (uint32_t j = 0; j < P; j++) y[j] = 0.0;
        if (m->dc) for (uint32_t j = 0; j < P; j++) y[j] += mu;
        if (ids[t] > 0) {
            const float *r = first_row(m, ids[t], row, tt);
            if (!r) recipe(m, (uint32_t)(ids[t] - 1 - m->motifs), g[t], y);
            else for (uint32_t j = 0; j < P; j++) y[j] += g[t] * (double)r[j];
        }
        for (uint64_t s = 1; s < ns; s++)
            if (srow[s][t]) {
                row_of(&m->stage[s], srow[s][t] - 1, row);
                for (uint32_t j = 0; j < P; j++) y[j] += sgain[s][t] * (double)row[j];
            }
        if (specat && specat[t] != UINT64_MAX) {
            for (uint32_t j = 0; j < P; j++) ti[j] = (double)(int8_t)freq[(uint64_t)j * nspec + specat[t]] * step;
            idct(ti, m->tr, m->tc, sp, tt);
            for (uint32_t j = 0; j < P; j++) y[j] += sp[j];
        }
        places(a, first + t, pos);
        for (uint32_t l = 0; l < a->nlanes; l++) if (pos[l] != UINT64_MAX) { flat[a->lanes[l]] = at; x[at++] = y[a->lanes[l]]; } else flat[a->lanes[l]] = UINT64_MAX;
        for (; e < nex && ex[e].tile == t; e++)
            if (lanecol[ex[e].lane] >= 0 && flat[ex[e].lane] != UINT64_MAX) { ep[nep] = flat[ex[e].lane]; eb[nep] = ex[e].bits; nep++; }
    }
    uint8_t *v = (uint8_t *)v5c_alloc(c, n * w);
    for (uint64_t i = 0; i < n; i++) cg_put(v, i, w, to_bits(x[i], dt));
    for (uint64_t i = 0; i < nep; i++) { cg_put(v, ep[i], w, eb[i]); x[ep[i]] = to_f64(eb[i], dt); }
    if (head & 32) v = lossless(c, k, x, n, dt, rows, cols);
    #undef GAIN
    return v;
}

static uint8_t *block(V5cCtx *c, V5cArchive *a, const uint8_t *b, uint64_t len, uint64_t first, uint64_t tiles) {
    unsigned dt = a->dt, w = V5C_ESIZE[dt];
    uint64_t n = inside(a, first, tiles);
    V5cBuf raw = unzstd(c, a->z, a->dd, b, len, 65536 + tiles * ((uint64_t)a->P * (w + 12) * 4 + 256));
    Cur k = {raw.p, raw.n, 0};
    uint64_t mode = cnum(c, &k, 1);
    int grid = a->spatial && a->rank > 1 && a->shape[a->rank - 2] > 1 && a->shape[a->rank - 1] > 1;
    uint64_t cols = grid ? a->shape[a->rank - 1] : 0, rows = grid ? n / cols : 0;
    uint8_t *v;
    if (mode == 7) v = (uint8_t *)v5c_zalloc(c, n * w);
    else if (mode == 1) v = planes(c, &k, n, w);
    else if (mode == 4) v = sparse(c, &k, k.n - k.at, n, dt, 1);
    else if (mode == 6) v = lossless(c, &k, NULL, n, dt, rows, cols);
    else if (mode == 2) {
        uint64_t group = cnum(c, &k, 4);
        NEED(c, group, "bad scaled numbers");
        const uint8_t *scale = carray(c, &k, (n + group - 1) / group, 4), *q = carray(c, &k, n, 1);
        v = (uint8_t *)v5c_alloc(c, n * w);
        for (uint64_t i = 0; i < n; i++) cg_put(v, i, w, to_bits((double)(int8_t)q[i] * (double)f4of((uint32_t)v5c_le(scale + 4 * (i / group), 4)), dt));
        uint64_t count = cnum(c, &k, 4);
        NEED(c, count <= n, "bad scaled numbers");
        for (uint64_t j = 0; j < count; j++) {
            uint64_t i = uleb(c, &k), x = cnum(c, &k, w);
            NEED(c, i < n, "bad scaled numbers");
            cg_put(v, i, w, x);
        }
    } else if (mode == 3) {
        uint64_t count = cnum(c, &k, 2);
        NEED(c, count > 0 && count <= 256, "bad palette");
        const uint8_t *values = carray(c, &k, count, w);
        v = pick(c, &k, values, count, w, n);
    } else {
        NEED(c, mode == 5 && a->tables && a->tables->P == a->P, "bad block");
        v = stages(c, a, &k, first, tiles, n, rows, cols);
    }
    cend(c, &k);
    return v;
}

static V5cBuf cg_decode(V5cCtx *c, V5cArchive *a, const uint8_t *const *bp, const uint64_t *bl) {
    unsigned w = V5C_ESIZE[a->dt];
    uint64_t n = a->prod;
    NEED(c, n <= MAX_OUT / w, "a tensor is too large");
    uint8_t *out = (uint8_t *)v5c_zalloc(c, n * w);
    uint64_t *pos = (uint64_t *)v5c_alloc(c, 8ull * a->nlanes);
    for (uint64_t i = 0; i < a->nblocks; i++) {
        uint64_t first = i * a->per, tiles = a->per < a->tiles - first ? a->per : a->tiles - first, at = 0;
        size_t mark = v5c_mark(c);
        uint8_t *v = block(c, a, bp[i], bl[i], first, tiles);
        for (uint64_t t = first; t < first + tiles; t++) {
            places(a, t, pos);
            for (uint32_t l = 0; l < a->nlanes; l++) if (pos[l] != UINT64_MAX) { memcpy(out + pos[l] * w, v + at * w, w); at++; }
        }
        v5c_release(c->tmp, mark);
    }
    return (V5cBuf){out, n * w};
}

V5cBuf v5c_archive_step(V5cCtx *c, V5cArchive *a) {
    const uint8_t **bp = (const uint8_t **)v5c_alloc(c, sizeof *bp * a->nblocks); uint64_t *bl = (uint64_t *)v5c_alloc(c, 8 * a->nblocks);
    for (uint64_t i = 0; i < a->nblocks; i++) {
        uint64_t x = a->data + a->ends[i], y = a->data + a->ends[i + 1];
        NEED(c, x <= y, "bad block index");
        bp[i] = a->b + x; bl[i] = y - x;
    }
    return cg_decode(c, a, bp, bl);
}
V5cBuf v5c_archive_payload(V5cCtx *c, V5cArchive *a, V5cBuf buf) {
    Cur k = {buf.p, buf.n, 0};
    const uint8_t *sz = carray(c, &k, a->nblocks, 4);
    const uint8_t **bp = (const uint8_t **)v5c_alloc(c, sizeof *bp * a->nblocks); uint64_t *bl = (uint64_t *)v5c_alloc(c, 8 * a->nblocks);
    for (uint64_t i = 0; i < a->nblocks; i++) { bl[i] = v5c_le(sz + 4 * i, 4); bp[i] = take(c, &k, bl[i]); }
    cend(c, &k);
    return cg_decode(c, a, bp, bl);
}
#undef MAX_OUT
#undef MAX_FRAME
#undef GAIN
