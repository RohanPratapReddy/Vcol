/* codec/program.c: runs the programs of a file: chunks, models, partitions; error correction. Part of vcol.c, which includes it. */

/* see vcol9v5.h */
#ifdef __SSE2__
#include <emmintrin.h>
#endif

#undef SUMS_OFF
#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
#define SUMS_OFF 1
#else
#define SUMS_OFF 0
#endif

enum { FOOT = 72, FIXED_HDR = 344, MAX_STEPS = 255 };
enum { SPARES = 6, SPARE_MOST = 1 << 21 };           /* this many blocks of memory of at most so many bytes wait for the next chunk */
enum { KEEP = 63, KEEP_BYTES = 1 << 17, KEEP_ALL = 7 << 17, STRAIGHT = 1 << 15 };
#define MAX_HEAD (64u << 20)
#define MAX_META (1u << 30)
#define MAX_CHUNK (16u << 20)            /* raw bytes of one column in one chunk */
#define MAX_REG (32u << 20)
#define MAX_WORK (256u << 20)            /* all registers of one chunk */
#define MAX_MODEL (64u << 20)

static inline uint16_t v5f_r16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t v5f_r32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint64_t r64(const uint8_t *p) { return v5f_r32(p) | (uint64_t)v5f_r32(p + 4) << 32; }
static inline uint64_t rn(const uint8_t *p, unsigned n) { uint64_t v = 0; for (unsigned k = 0; k < n; k++) v |= (uint64_t)p[k] << (8 * k); return v; }
static inline void wn(uint8_t *p, uint64_t v, unsigned n) { for (unsigned k = 0; k < n; k++) p[k] = (uint8_t)(v >> (8 * k)); }
static inline uint64_t up(uint64_t x, uint64_t a) { return (x + a - 1) / a * a; }
#define crc_of v5_crc
static inline int fail(char *err, size_t n, const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    if (err && n) vsnprintf(err, n, fmt, a);
    va_end(a);
    return -1;
}
#define FAIL(...) do { fail(err, errlen, __VA_ARGS__); goto bad; } while (0)
#define RFAIL(...) return fail(err, errlen, __VA_ARGS__)

static inline unsigned elem_size(uint32_t e) {
    switch (e) {
    case 0x30: case 0x40: case 0x50: case 0x70: return 1;
    case 0x41: case 0x51: case 0x61: case 0x71: return 2;
    case 0x42: case 0x52: case 0x62: case 0x72: return 4;
    case 0x43: case 0x53: case 0x63: return 8;
    }
    return 0;
}
static inline int dtype_ok(uint32_t d) { return elem_size(d) || d == 0x90 || (d >= 0xE1 && d <= 0xF3) || d == 0x80 || d == 0x99 || (d >= 0xA1 && d <= 0xA3) || (d >= 0xA8 && d <= 0xAF) || (d >= 0xB0 && d <= 0xB3) || (d >= 0xC0004000u && d <= 0xC0004012u); }
static inline int zero(const uint8_t *p, uint64_t n) { for (uint64_t i = 0; i < n; i++) if (p[i]) return 0; return 1; }

/* ------------------------------------------------------------------ the open file */

typedef struct {
    V5Col c;
    uint32_t *plist;                       /* its partitions, by first row */
    uint8_t *data; uint64_t cap, first, n; /* one decoded chunk: rows [first, first + n) of the column; n 0 = none */
    struct Old { uint8_t *data; uint64_t cap, first, n; } *old; unsigned turn;      /* small chunks decoded before, so that fetching here and there does not decode again */
    uint64_t *run, *ref, nrun; uint32_t parts_col;     /* SPEC 19.19: where its runs begin, and where they go on in parts. Read once, small beside the values */
} v5f_Col;
typedef struct {
    uint64_t first, rows, off, len, blobs, sect;         /* sect: length of the level tables */
    uint32_t nchunks, nprog, ncols, *cols;
    uint8_t chunk, grain, levels, ow, su, flags, group;  /* group: a leaf of the digest is 2^group chunks (version 6) */
    const uint8_t **prog; uint16_t *plen;
    uint8_t *tables; uint32_t *cut;                      /* loaded on first use; cut: first row of each variable chunk, and the end */
    uint64_t rowmap, table;
} v5f_Part;
typedef struct { uint64_t off, stored, raw; const uint8_t *sha; uint8_t kind, packing, depth; uint32_t earlier; GSRVTReader *tensor; V5Atoms atoms; V5Wave wave; V5Words words; V5Sizes sizes; uint8_t *data; uint32_t *pair; uint8_t *slot; ZSTD_DDict *dd; } v5f_Model;

/* added to the profile, for who compares two files (utils/cleanup): the text of trees, graphs and state machines says the same for the same content, however the rows were divided into segments.
 * It is no JSON for anybody else: names that have a meaning begin with the byte 1 and those of fields with the byte 2, fields without a value are left out, a tree is always a list, and every
 * edge says whether it is directed */
#define V5_UNIFORM 0x200
struct V5File {
    int fd, profile; const uint8_t *mem; uint8_t *owned; void *map; uint64_t map_len;      /* mem: the bytes of the file. map: they are the file itself, mapped */
    uint64_t base, len, hlen, dstart, mlen, moff, rows;
    uint8_t *head, *master;
    const uint8_t *fixed;                                  /* head + B: the fields of the image are at fixed + VCOL_B_*, those of the prefix at head + VCOL_OFF_* */
    uint32_t nc, np, ns, nm; uint8_t content, ver, uniform;       /* ver: of the footer, 5 or 6; uniform: V5_UNIFORM */
    v5f_Col *cols; v5f_Part *parts; v5f_Model *models; const uint8_t *spaces;
    uint32_t *clist, *plists; const uint8_t **progs; uint16_t *plens;
    uint32_t cluster, order;
    V5Table *tabs; uint32_t ntab, tab_next; uint32_t *tab_of;      /* of a file with a table list: its tables, ids rising; the id for the next one; the table of every row space */
    const uint8_t *extra[2]; uint64_t extra_len[2];        /* metadata parts 5 and 6, inside head */
    uint64_t pa_off, pa_len; uint8_t *pa;
    uint64_t reads, read_bytes;
    const uint8_t *blob; uint8_t *blob_own; uint64_t blob_at, blob_len;      /* the chunk read last: columns of one set share it. In a mapped file it is used where it lies */
    uint8_t *ra_buf; uint64_t ra_off, ra_len, ra_cap, ra_win, ra_last_end, ra_advised_end; uint32_t ra_seq, ra_ops;  /* auto-scaling streaming read-ahead */
    ZSTD_DCtx *dctx;
    W5IO io; int has_io;
    struct { uint8_t *p; uint64_t cap; } spare[SPARES]; uint64_t blob_cap;      /* memory of decoding steps, used again by the next chunk; bytes of blob_own */
    CardStage *card;                                       /* a graphics card is to have the values: card.h */
    struct V5File **kin; uint32_t nkin;                    /* more handles on the same bytes, one per thread, for large reads */
};

static _Thread_local char v5_io_why[300];                   /* why a callback refused to give bytes: what the reader in Rust says about a piece of a file */
static inline const char *cannot(const V5File *f) { return f->has_io && v5_io_why[0] ? v5_io_why : !f->has_io && vfi_why()[0] ? vfi_why() : "cannot read the file"; }
static inline int src_read(V5File *f, uint64_t off, uint64_t n, uint8_t *out) {
    if (off > f->len || n > f->len - off) return -1;
    f->reads++; f->read_bytes += n;
    if (f->mem) { if (n) memcpy(out, f->mem + off, n); return 0; }
    if (f->has_io) {
        while (n) {
            size_t chunk = n > (1u << 30) ? (1u << 30) : (size_t)n;
            int64_t got = f->io.pread(f->io.ctx, out, chunk, f->base + off);
            if (got <= 0) return -1;
            out += got; off += (uint64_t)got; n -= (uint64_t)got;
        }
        return 0;
    }
    while (n) {
        int64_t got = v9_pread(f->fd, out, n > (1u << 30) ? 1u << 30 : (size_t)n, f->base + off);
        if (got <= 0) return -1;
        out += got; off += (uint64_t)got; n -= (uint64_t)got;
    }
    return 0;
}
/* a file needs one, 100 KiB: the last one that was given back waits for the next file */
static ZSTD_DCtx *dctx_spare;
static ZSTD_DCtx *dctx_take(void) { ZSTD_DCtx *d = __atomic_exchange_n(&dctx_spare, (ZSTD_DCtx *)NULL, __ATOMIC_ACQ_REL); return d ? d : ZSTD_createDCtx(); }
static void dctx_give(ZSTD_DCtx *d) {
    if (!d || ZSTD_isError(ZSTD_DCtx_reset(d, ZSTD_reset_session_and_parameters))) { ZSTD_freeDCtx(d); return; }
    ZSTD_freeDCtx(__atomic_exchange_n(&dctx_spare, d, __ATOMIC_ACQ_REL));
}

void v5_close(V5File *f) {
    if (!f) return;
    for (uint32_t k = 0; k < f->nkin; k++) v5_close(f->kin[k]);
    free(f->kin);
    if (f->fd >= 0) v9_close_fd(f->fd);
    if (f->has_io && f->io.close) f->io.close(f->io.ctx);
    if (f->map) v9_munmap(f->map, (size_t)f->map_len);
    if (f->cols) for (uint32_t i = 0; i < f->nc; i++) { free(f->cols[i].run); free(f->cols[i].ref); free(f->cols[i].data); if (f->cols[i].old) for (int k = 0; k < KEEP; k++) free(f->cols[i].old[k].data); free(f->cols[i].old); }
    if (f->parts) for (uint32_t i = 0; i < f->np; i++) { free(f->parts[i].tables); free(f->parts[i].cut); }
    if (f->models) for (uint32_t i = 0; i < f->nm; i++) { free(f->models[i].data); free(f->models[i].pair); free(f->models[i].slot); ZSTD_freeDDict(f->models[i].dd); gsrvt_close(f->models[i].tensor); free(f->models[i].atoms.table); v5o_wave_close(&f->models[i].wave); v5o_sizes_close(&f->models[i].sizes); v5w_close(&f->models[i].words); }
    for (int k = 0; k < SPARES; k++) free(f->spare[k].p);
    free(f->blob_own); free(f->ra_buf); free(f->owned); free(f->head); free(f->master); free(f->cols); free(f->parts); free(f->models); free(f->clist); free(f->plists);
    free(f->progs); free(f->plens); free(f->pa); free(f->tabs); free(f->tab_of); dctx_give(f->dctx); free(f);
}

/* ------------------------------------------------------------------ programs */

typedef struct { uint8_t op, out, a, b; uint32_t arg; } Ins;
static inline Ins ins_at(const uint8_t *prog, unsigned i) {
    const uint8_t *p = prog + up(4ull + prog[2], 8) + 8ull * i;
    Ins x = {p[0], p[1], p[2], p[3], v5f_r32(p + 4)};
    return x;
}
static inline unsigned width_ok(uint32_t w) { return w == 1 || w == 2 || w == 4 || w == 8; }

/* everything about a program that does not depend on a chunk, so that running it needs only length checks */
static inline int check_program(V5File *f, const v5f_Part *p, const uint8_t *g, uint32_t len, char *err, size_t errlen) {
    if (len < 16 || len % 8) RFAIL("bad program length");
    unsigned n = g[0], ns = g[1], ng = g[2], loads = 0, emits = 0;
    if (!n || !ng || ng > p->ncols || ng > (ns ? ns : 1u) || !(g[3] == 1 || g[3] == 2 || g[3] == 4) || len != up(4ull + ng, 8) + 8ull * n || !zero(g + 4 + ng, up(4ull + ng, 8) - 4 - ng)) RFAIL("bad program header");
    for (unsigned k = 0; k < ng; k++) if (k ? g[4 + k] <= g[3 + k] || g[4 + k] >= ns : g[4] != 0) RFAIL("bad stream groups");
    uint8_t set[256] = {0};
    unsigned char seen_stage = 0, level = 0;
    for (unsigned i = 0; i < n; i++) {
        Ins x = ins_at(g, i);
        int one = 0, mdl = 0;                                     /* reads register a; the model kind it needs */
        switch (x.op) {
        case V5_LOAD: if (x.a || x.b || x.arg) goto args; loads++; break;
        case V5_ZSTD: if (x.b) goto args; one = 1; if (x.arg) { mdl = V5M_ZDICT; x.arg--; } seen_stage |= 0x20; level |= 1; break;
        case V5_PLANES: if (x.b < 2 || x.b > 8 || x.arg || x.a + x.b > 256) goto args; for (unsigned k = 0; k < x.b; k++) if (!set[x.a + k]) goto order; break;
        case V5_ADD: if (!width_ok(x.arg) || !set[x.b]) goto args; one = 1; level |= 1; break;
        case V5_DELTA: if (!width_ok(x.arg & 255) || !width_ok(x.arg >> 8 & 255) || (x.arg >> 8 & 255) > (x.arg & 255) || x.arg >> 17 || !set[x.b]) goto args; one = 1; level |= 1; break;
        case V5_DICT: if (x.b != 1 && x.b != 2 && x.b != 4) goto args; one = 1; mdl = V5M_VALUES; level |= 1; break;
        case V5_CONST: if (x.a || x.b || x.arg > 255) goto args; break;
        case V5_SPLAT: if (x.b || x.arg) goto args; one = 1; break;
        case V5_RUNS: if (!width_ok(x.arg & 255) || !width_ok(x.arg >> 8 & 255) || (x.arg >> 8 & 255) > 4 || x.arg >> 16 || !set[x.b]) goto args; one = 1; level |= 1; break;
        case V5_BITS: if (!x.b || x.b > 64 || !width_ok(x.arg) || x.b > 8 * x.arg) goto args; one = 1; level |= 1; break;
        case V5_ANS: if (x.b || x.arg) goto args; one = 1; seen_stage |= 0x80; level |= 2; break;
        case V5_MARKOV: if (x.b) goto args; one = 1; mdl = V5M_MARKOV; seen_stage |= 0x10; level |= 2; break;
        case V5_PREDICT: if ((x.b & 15) < 1 || (x.b & 15) > 4 || !(x.b >> 4) || !width_ok(x.arg & 255) || !(x.arg >> 8)) goto args; one = 1; level |= 1; break;
        case V5_GSRVQ: if (x.b) goto args; one = 1; if (x.arg) { mdl = V5M_TENSOR; x.arg--; } seen_stage |= 0x02; level |= 2; break;
        case V5_SPARSE: if (!width_ok(x.arg & 255) || !width_ok(x.arg >> 8 & 255) || (x.arg >> 8 & 255) > 4 || x.arg >> 16 || !set[x.b]) goto args; one = 1; level |= 1; break;
        case V5_COPY: {
            if (x.b || x.arg >> 24 || x.a > 252) goto args;
            for (unsigned k = 0; k < 3; k++) { unsigned w = x.arg >> (8 * k) & 255; if (!width_ok(w) || w > 4) goto args; }
            for (unsigned k = 1; k < 4; k++) if (!set[x.a + k]) goto order;
            one = 1; seen_stage |= 0x20; level |= 1; break;
        }
        case V5_HUFFMAN: if (x.b || x.arg) goto args; one = 1; seen_stage |= 0x08; level |= 2; break;
        case V5_RANGE: if (x.b || x.arg > 255) goto args; one = 1; seen_stage |= 0x10; level |= 2; break;
        case V5_LZMA: if (x.b || !v5_lzma_arg_ok(x.arg)) goto args; one = 1; seen_stage |= 0x30; level |= 2; break;
        case V5_TEXT: if (x.b || x.arg < 12 || x.arg > 21) goto args; one = 1; seen_stage |= 0x10; level |= 2; break;
        case V5_ATOMS: if (!set[x.b]) goto args; one = 1; mdl = V5M_ATOMS; seen_stage |= 0x04; level |= 2; break;
        case V5_PATCH: if (!width_ok(x.arg & 255) || !width_ok(x.arg >> 8 & 255) || (x.arg >> 8 & 255) > (x.arg & 255) || !(x.arg >> 16) || !set[x.b]) goto args; one = 1; seen_stage |= 0x40; level |= 1; break;
        case V5_WAVE: if (x.b) goto args; one = 1; mdl = V5M_WAVE; level |= 2; break;
        case V5_PATCHIN: if (!width_ok(x.arg) || x.b > 254 || !set[x.b] || !set[x.b + 1]) goto args; one = 1; level |= 1; break;
        case V5_MOTION: if (!set[x.b] || x.arg >> 30 || !(x.arg & 8191) || !(x.arg >> 13 & 8191)) goto args; one = 1; level |= 1; break;
        case V5_TOKENS: if (x.b != 1 && x.b != 2) goto args; one = 1; mdl = V5M_WORDS; level |= 1; break;
        case V5_SYMBOLS: if (x.b) goto args; one = 1; mdl = V5M_WORDS; seen_stage |= 0x80; level |= 2; break;
        case V5_SIZES: if (x.b) goto args; one = 1; mdl = V5M_SIZES; seen_stage |= 0x10; level |= 2; break;
        case V5_FILTER: if (!set[x.b]) goto args; one = 1; level |= 1; break;      /* the numbers in arg are checked with the length */
        case V5_GREEN: if (x.b || ((x.arg & 255) != 1 && (x.arg & 255) != 2) || (x.arg >> 8 != 3 && x.arg >> 8 != 4)) goto args; one = 1; level |= 1; break;
        case V5_TIMES: if (!width_ok(x.arg & 255) || !width_ok(x.arg >> 8) || (x.arg >> 8) > (x.arg & 255) || !set[x.b]) goto args; one = 1; level |= 1; break;
        case V5_FIRST: if (!width_ok(x.arg) || !set[x.b]) goto args; one = 1; level |= 1; break;
        case V5_RADIX: if (x.b || !width_ok(x.arg)) goto args; one = 1; level |= 1; break;
        case V5_JOIN: if (x.arg || !set[x.b]) goto args; one = 1; break;
        case V5_SCALE: if (x.b > 18 || (x.arg != 4 && x.arg != 8)) goto args; one = 1; level |= 1; break;
        case V5_EMIT: {
            if (x.out || x.b || !set[x.a]) goto args;
            unsigned k = 0;
            while (k < p->ncols && p->cols[k] != x.arg) k++;
            if (k == p->ncols) RFAIL("a program gives a column that is not in its partition");
            for (unsigned j = 0; j < i; j++) { Ins y = ins_at(g, j); if (y.op == V5_EMIT && y.arg == x.arg) RFAIL("a program gives a column twice"); }
            emits++;
            continue;
        }
        default: RFAIL("unknown decoder instruction %u", x.op);
        }
        if (one && !set[x.a]) goto order;
        if (mdl && (x.arg >= f->nm || f->models[x.arg].kind != mdl)) RFAIL("a program names a missing model");
        if (set[x.out]) RFAIL("a register is written twice");
        set[x.out] = 1;
        continue;
    args:
        RFAIL("bad arguments of decoder instruction %u", x.op);
    order:
        RFAIL("a register is read before it is written");
    }
    if (loads != ns || emits != p->ncols) RFAIL("a program does not use its streams or does not give every column");
    if (level > (f->profile == 0 ? 0 : f->profile == 1 ? 1 : 3)) RFAIL("the file uses decoders above this profile");
    for (uint32_t k = 0; k < p->ncols; k++) if (seen_stage & ~f->cols[p->cols[k]].c.stages) RFAIL("a program uses a stage that its column does not name");
    return 0;
}

/* Numbers below a base that is no power of 2, several in one word: the digits of one large number in that base (as in RADIX-50 of 1965, three characters of 40 in 16 bits). 100000 different values take
 * 16.67 bits each and not 17. base u32 (2 .. 2^31), how many numbers u32, how many in a word u8, then the words, each as wide as base^each - 1, one behind the other, the first number the lowest digit.
 * A word has at most 63 bits: then the division is a multiplication with a 64 bit number and a shift, exact for every word (Granlund, Montgomery 1994) */
static inline int radix_shape(Radix *q, uint64_t base, uint64_t n, unsigned each) {
    if (base < 2 || base > 1ull << 31 || each < 2 || each > 63) return -1;
    q->base = base; q->n = n; q->each = each; q->top = 1;
    for (unsigned k = 0; k < each; k++) { if (q->top > (1ull << 63) / base) return -1; q->top *= base; }
    q->bits = 64 - (unsigned)__builtin_clzll(q->top - 1);
    if (q->bits > 63) return -1;
    q->words = (n + each - 1) / each;
    const unsigned l = 64 - (unsigned)__builtin_clzll(base - 1);
    q->mul = (uint64_t)((((unsigned __int128)1 << (63 + l)) + base - 1) / base); q->shift = l - 1;
    return 0;
}
static inline uint64_t radix_len(const Radix *q) { return 9 + (q->words * q->bits + 7) / 8; }
static inline int radix_open(Radix *q, const uint8_t *p, uint64_t len) { return len < 9 || radix_shape(q, v5f_r32(p), v5f_r32(p + 4), p[8]) || radix_len(q) != len ? -1 : 0; }
/* -1: a word that is too large, a number that does not fit w bytes, or bits behind the last word. The kernel takes all words but the last few, which could end too near to the end of p or o */
static inline int radix_read(const Radix *q, const uint8_t *p, uint64_t len, uint8_t *o, unsigned w) {
    if (w < 8 && (q->base - 1) >> 8 * w) return -1;
    const uint8_t *s = p + 9, *end = p + len;
    const uint64_t spare = 4 + 72 / q->bits, fast = q->words > spare + 8 ? (q->words - spare) / 8 * 8 : 0;
    uint64_t bad = fast ? vk()->radix(o, s, fast, q, w) : 0, at = fast * q->bits;
    o += fast * q->each * w;
    for (uint64_t j = fast; j < q->words; j++, at += q->bits) {
        const uint8_t *b = s + at / 8; const unsigned sh = at % 8, have = (unsigned)(end - b < 9 ? end - b : 9);
        uint64_t v = rn(b, have < 8 ? have : 8) >> sh;
        if (have == 9) v |= (uint64_t)b[8] << 1 << (63 - sh);
        v &= (1ull << q->bits) - 1;
        bad |= v >= q->top;
        const uint64_t left = q->n - j * q->each;
        for (unsigned k = 0; k < q->each && k < left; k++, o += w) { wn(o, v % q->base, w); v /= q->base; }
        bad |= v != 0;
    }
    if (at % 8) bad |= s[at / 8] >> at % 8;
    return bad ? -1 : 0;
}
/* the best number of digits for numbers below base, in words of at most `most` bits (50: the fast ones, 63: all); -1: whole bits are as good (less than 1 % more) */
static inline int radix_best(Radix *q, uint64_t base, uint64_t n, unsigned most) {
    Radix t; double best = base > 1 ? .99 * (64 - __builtin_clzll(base - 1)) : 0; int found = -1;
    if (base < 3 || n > UINT32_MAX) return -1;
    for (unsigned k = 2; k <= 63 && !radix_shape(&t, base, n, k) && t.bits <= most; k++) if ((double)t.bits / k < best * (found ? 1 : .9999)) { best = (double)t.bits / k; *q = t; found = 0; }
    return found;
}
/* x: numbers below q->base. o: radix_len bytes */
static inline void radix_write(const Radix *q, const uint8_t *x, unsigned w, uint8_t *o) {
    memset(o, 0, radix_len(q));
    wn(o, q->base, 4); wn(o + 4, q->n, 4); o[8] = (uint8_t)q->each;
    uint64_t at = 0;
    for (uint64_t j = 0; j < q->words; j++, at += q->bits) {
        const uint64_t from = j * q->each, to = from + q->each < q->n ? from + q->each : q->n;
        uint64_t v = 0;
        for (uint64_t k = to; k-- > from;) v = v * q->base + rn(x + k * w, w);
        const unsigned sh = at % 8, bytes = (sh + q->bits + 7) / 8; uint8_t *b = o + 9 + at / 8;
        const unsigned __int128 z = (unsigned __int128)v << sh;
        for (unsigned k = 0; k < bytes; k++) b[k] |= (uint8_t)(z >> 8 * k);
    }
}

static inline v5f_Model *model(V5File *f, uint32_t i, char *err, size_t errlen) {       /* an earlier model has a smaller number, at most 4 steps back */
    v5f_Model *m = &f->models[i];
    if (m->data) return m;
    uint8_t *z = (uint8_t *)malloc(m->stored ? m->stored : 1), *d = NULL, dg[32];
    uint32_t *pair = NULL; uint8_t *slot = NULL;
    if (!z) FAIL("out of memory");
    if (src_read(f, m->off, m->stored, z)) FAIL("%s", cannot(f));
    if (f->ver > 5) sha_tag(SHA_LEAF, z, m->stored, dg); else v9_sha256(z, m->stored, dg);
    if (!SUMS_OFF && memcmp(dg, m->sha, 32)) FAIL("model digest mismatch");
    if (m->packing == 2) {                                       /* a value table: its first 8 bytes, then the values as digits */
        Radix q; const uint32_t w = m->stored > 8 && m->raw > 8 ? v5f_r32(z) : 0;
        if (!width_ok(w) || radix_open(&q, z + 8, m->stored - 8) || q.n != (m->raw - 8) / w || (m->raw - 8) % w) FAIL("bad compressed model");
        if (!(d = (uint8_t *)malloc(m->raw))) FAIL("out of memory");
        memcpy(d, z, 8);
        if (radix_read(&q, z + 8, m->stored - 8, d + 8, w)) FAIL("bad compressed model");
        free(z); z = NULL;
    } else if (m->packing) {
        if (!(d = (uint8_t *)malloc(m->raw ? m->raw : 1))) FAIL("out of memory");
        v5f_Model *e = m->earlier ? model(f, m->earlier - 1, err, errlen) : NULL;
        if (m->earlier && !e) goto bad;
        if (e && ZSTD_isError(ZSTD_DCtx_refPrefix(f->dctx, e->data, e->raw))) FAIL("bad compressed model");
        size_t got = ZSTD_decompressDCtx(f->dctx, d, m->raw, z, m->stored);
        if (ZSTD_isError(got) || got != m->raw) FAIL("bad compressed model");
        free(z); z = NULL;
    } else { d = z; z = NULL; }
    if (m->kind == V5M_VALUES) {
        uint64_t w = m->raw >= 8 ? v5f_r32(d) : 0, n = m->raw >= 8 ? v5f_r32(d + 4) : 0;
        if (!w || !n || w > MAX_CHUNK || w * n != m->raw - 8) FAIL("bad value table");
    } else if (m->kind == V5M_ZDICT) {
        if (!(m->dd = ZSTD_createDDict(d, m->raw))) FAIL("bad trained dictionary");
    } else if (m->kind == V5M_TENSOR) {
        GSRVTInfo in;
        if (gsrvt_open_memory(d, m->raw, &m->tensor) != GSRVT_OK || gsrvt_get_info(m->tensor, &in) != GSRVT_OK || in.seq_len != 1 || in.num_super_blocks > 1u << 20) { gsrvt_close(m->tensor); m->tensor = NULL; FAIL("bad shared codebook"); }
    } else if (m->kind == V5M_ATOMS) {
        if (v5o_atoms_open(d, m->raw, MAX_MODEL, &m->atoms)) FAIL("bad atoms");
    } else if (m->kind == V5M_WAVE) {
        if (v5o_wave_open(d, m->raw, MAX_REG, &m->wave)) { v5o_wave_close(&m->wave); FAIL("bad spectrum table"); }
    } else if (m->kind == V5M_WORDS) {
        if (v5w_open(d, m->raw, &m->words)) FAIL("bad vocabulary");
    } else if (m->kind == V5M_SIZES) {
        if (v5o_sizes_open(d, m->raw, &m->sizes)) FAIL("bad size table");
    } else {                                                     /* 256 rows of 256 frequencies, each row sums to 4096 or 0 */
        if (m->raw != 131072) FAIL("bad context table");
        pair = (uint32_t *)malloc(65536 * 4); slot = (uint8_t *)calloc(256, 4096);
        if (!pair || !slot) FAIL("out of memory");
        for (uint32_t c = 0; c < 256; c++) {
            uint32_t s = 0;
            for (uint32_t k = 0; k < 256; k++) {
                uint32_t q = v5f_r16(d + 2 * (256 * c + k));
                if (q > 4096 - s) FAIL("bad context table");
                pair[256 * c + k] = q | s << 16;
                if (q) memset(slot + 4096 * c + s, (int)k, q);
                s += q;
            }
            if (s && s != 4096) FAIL("bad context table");
        }
        m->pair = pair; m->slot = slot; pair = NULL; slot = NULL;
    }
    m->data = d;
    return m;
bad:
    free(z); free(d); free(pair); free(slot);
    return NULL;
}

/* ------------------------------------------------------------------ entropy coders: static rANS, 12 bit frequencies, 4 states in turn, 16 bit words */

/* The method is that of J. Duda, with the states in turn. A value and the new state come out of the same look into the table, in one step: every step makes a value and changes its state, always.
 * No step asks whether the one before made a value, none waits for a state to be full enough, and no value is kept for a later step. Only the words read depend on the state. Keep it so. */
#define ANS_LOW (1u << 16)
#define ANS_WORD(s) { const uint32_t few_ = (s) < ANS_LOW; (s) = (s) << (16 * few_) | (v5f_r16(w) & (0u - few_)); w += 2 * few_; }
#define ANS_LAST(s) if ((s) < ANS_LOW) { if (w == end) return -1; (s) = (s) << 16 | v5f_r16(w); w += 2; }
static inline int ans_open(const uint8_t *p, uint64_t len, uint32_t x[4]) {
    if (len < 16 || len % 2) return -1;
    for (int k = 0; k < 4; k++) if ((x[k] = v5f_r32(p + 4 * k)) < ANS_LOW) return -1;
    return 0;
}
/* the same chances everywhere. slot, 4096 entries: value | (frequency - 1) << 8 | how far into its range << 20 */
static inline int ans_run(const uint8_t *p, uint64_t len, const uint32_t *slot, uint8_t *out, uint64_t n) {
    uint32_t x[4];
    if (ans_open(p, len, x)) return -1;
    const uint8_t *w = p + 16, *end = p + len; uint32_t x0 = x[0], x1 = x[1], x2 = x[2], x3 = x[3]; uint64_t i = 0;
#define ANS_TAKE(s, k) { const uint32_t e_ = slot[(s) & 4095]; out[i + (k)] = (uint8_t)e_; (s) = ((e_ >> 8 & 4095) + 1) * ((s) >> 12) + (e_ >> 20); }
    for (; n - i >= 4 && end - w >= 8; i += 4) {                     /* four values at once, then the words for all four */
        ANS_TAKE(x0, 0) ANS_TAKE(x1, 1) ANS_TAKE(x2, 2) ANS_TAKE(x3, 3)
        ANS_WORD(x0) ANS_WORD(x1) ANS_WORD(x2) ANS_WORD(x3)
    }
    x[0] = x0; x[1] = x1; x[2] = x2; x[3] = x3;
    for (; i < n; i++) { ANS_TAKE(x[i & 3], 0) ANS_LAST(x[i & 3]) }
#undef ANS_TAKE
    return w == end && x[0] == ANS_LOW && x[1] == ANS_LOW && x[2] == ANS_LOW && x[3] == ANS_LOW ? 0 : -1;
}
/* the chances of a value depend on the byte before it. slot: 4096 values per byte before; pair, 256 per byte before: frequency | start of its range << 16. A byte that the table does not have
 * has frequency 0: the steps go on, and the stream is refused at the end */
static inline int ans_run_after(const uint8_t *p, uint64_t len, const uint32_t *pair, const uint8_t *slot, uint8_t *out, uint64_t n) {
    uint32_t x[4], prev = 0, bad = 0;
    if (ans_open(p, len, x)) return -1;
    const uint8_t *w = p + 16, *end = p + len; uint64_t i = 0;
#define ANS_TAKE(s) { const uint32_t low_ = (s) & 4095, v_ = slot[4096 * prev + low_], e_ = pair[256 * prev + v_]; (s) = (e_ & 65535) * ((s) >> 12) + low_ - (e_ >> 16); bad |= (e_ & 65535) == 0; out[i] = (uint8_t)v_; prev = v_; }
    for (; i < n && end - w >= 2; i++) { ANS_TAKE(x[i & 3]) ANS_WORD(x[i & 3]) }
    for (; i < n; i++) { ANS_TAKE(x[i & 3]) ANS_LAST(x[i & 3]) }
#undef ANS_TAKE
    return !bad && w == end && x[0] == ANS_LOW && x[1] == ANS_LOW && x[2] == ANS_LOW && x[3] == ANS_LOW ? 0 : -1;
}
#undef ANS_WORD
#undef ANS_LAST
static inline int64_t ans_make(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, const uint8_t *freq, int ctx) {
    uint32_t x[4] = {ANS_LOW, ANS_LOW, ANS_LOW, ANS_LOW};
    uint16_t *cum = (uint16_t *)malloc(65536 * 2);
    size_t at = cap;
    if (!cum || cap < 16) { free(cum); return -1; }
    for (uint32_t c = 0; c < (ctx ? 256u : 1u); c++) for (uint32_t k = 0, s = 0; k < 256; k++) { cum[256 * c + k] = (uint16_t)s; s += v5f_r16(freq + 2 * (256 * c + k)); }
    for (size_t i = n; i--;) {
        uint32_t c = ctx && i ? src[i - 1] : 0, e = 256 * c + src[i], q = v5f_r16(freq + 2 * e), s = x[i & 3];
        if (!q || at < 18) { free(cum); return -1; }
        if (s >= (uint64_t)q << 20) { at -= 2; wn(dst + at, s & 0xFFFF, 2); s >>= 16; }
        x[i & 3] = ((s / q) << 12) + s % q + cum[e];
    }
    free(cum);
    memmove(dst + 16, dst + at, cap - at);
    for (int k = 0; k < 4; k++) wn(dst + 4 * k, x[k], 4);
    return (int64_t)(16 + cap - at);
}
/* frequencies that sum to 4096 (or 0), every symbol that occurs gets at least 1 */
static inline void norm(const uint32_t *cnt, uint8_t *freq) {
    uint64_t total = 0; uint32_t sum = 0, best = 0, q[256];
    for (int k = 0; k < 256; k++) total += cnt[k];
    for (int k = 0; k < 256; k++) {
        q[k] = total && cnt[k] ? (uint32_t)((uint64_t)cnt[k] * 4096 / total) : 0;
        if (cnt[k] && !q[k]) q[k] = 1;
        sum += q[k];
        if (q[k] > q[best]) best = (uint32_t)k;
    }
    while (total && sum > 4096) { best = 0; for (uint32_t k = 1; k < 256; k++) if (q[k] > q[best]) best = k; q[best]--; sum--; }
    if (total) q[best] += 4096 - sum;
    for (int k = 0; k < 256; k++) wn(freq + 2 * k, q[k], 2);
}
int64_t v5_ans(uint8_t *dst, size_t cap, const uint8_t *src, size_t n) {
    uint32_t cnt[256] = {0}; uint8_t freq[512];
    if (!n || n > MAX_REG || cap < 36 + 512) return -1;
    vk()->count(cnt, src, n);
    norm(cnt, freq);
    memset(dst, 0, 36); wn(dst, n, 4);
    size_t at = 36;
    for (int k = 0; k < 256; k++) if (v5f_r16(freq + 2 * k)) { dst[4 + k / 8] |= (uint8_t)(1 << (k % 8)); memcpy(dst + at, freq + 2 * k, 2); at += 2; }
    int64_t got = ans_make(dst + at, cap - at, src, n, freq, 0);
    return got < 0 ? -1 : (int64_t)at + got;
}
void v5_markov_table(const uint8_t *src, size_t n, uint32_t *counts) { for (size_t i = 0; i < n; i++) counts[256u * (i ? src[i - 1] : 0) + src[i]]++; }
void v5_markov_norm(const uint32_t *counts, uint8_t *table) { for (int c = 0; c < 256; c++) norm(counts + 256 * c, table + 512 * c); }
int64_t v5_markov(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, const uint8_t *table) {
    if (!n || n > MAX_REG || cap < 4) return -1;
    wn(dst, n, 4);
    int64_t got = ans_make(dst + 4, cap - 4, src, n, table, 1);
    return got < 0 ? -1 : 4 + got;
}

/* ------------------------------------------------------------------ prediction: near = elements of one pixel, far = elements of one line or frame */

static inline uint64_t guess(const uint8_t *x, uint64_t i, int mode, uint32_t near, uint32_t far, uint32_t w) {
    uint64_t a = i >= near ? rn(x + (i - near) * w, w) : 0;
    if (mode == 1) return a;
    uint64_t b = i >= far ? rn(x + (i - far) * w, w) : 0;
    if (mode == 2) return b;
    uint64_t d = i >= (uint64_t)near + far ? rn(x + (i - near - far) * w, w) : 0, m = w == 8 ? ~0ull : (1ull << (8 * w)) - 1;
    if (mode == 4) return d >= (a > b ? a : b) ? (a < b ? a : b) : d <= (a < b ? a : b) ? (a > b ? a : b) : a + b - d;
    uint64_t pa = b > d ? b - d : d - b, pb = a > d ? a - d : d - a, s = (a + b - d) & m, pc = s > d ? s - d : d - s;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : d;
}
/* one loop per width without branches on the values; w is the width, x + or - the guess. The first near + far elements miss a neighbour */
#define PRED_LOOPS(T, S) \
static inline T paeth##S(T a, T b, T d) { \
    T s = (T)(a + b - d), pa = (T)(b > d ? b - d : d - b), pb = (T)(a > d ? a - d : d - a), pc = (T)(s > d ? s - d : d - s); \
    T q = (T)-(T)(pb <= pc), z = (T)-(T)((pa <= pb) & (pa <= pc)), e = (T)(d ^ ((b ^ d) & q)); \
    return (T)(e ^ ((a ^ e) & z)); \
} \
static inline T middle##S(T a, T b, T d) { T lo = a < b ? a : b, hi = a < b ? b : a, s = (T)(a + b - d); s = d >= hi ? lo : s; return d <= lo ? hi : s; } \
static inline T at##S(const uint8_t *x, uint64_t i) { T v; memcpy(&v, x + i * sizeof v, sizeof v); return v; } \
static void predict##S(uint8_t *x, uint64_t i, uint64_t n, int mode, uint64_t near, uint64_t far) { \
    if (mode < 3) for (uint64_t s = mode == 1 ? near : far; i < n; i++) { T v = (T)(at##S(x, i) + at##S(x, i - s)); memcpy(x + i * sizeof v, &v, sizeof v); } \
    else if (mode == 4) for (; i < n; i++) { T v = (T)(at##S(x, i) + middle##S(at##S(x, i - near), at##S(x, i - far), at##S(x, i - near - far))); memcpy(x + i * sizeof v, &v, sizeof v); } \
    else for (; i < n; i++) { T v = (T)(at##S(x, i) + paeth##S(at##S(x, i - near), at##S(x, i - far), at##S(x, i - near - far))); memcpy(x + i * sizeof v, &v, sizeof v); } \
} \
static void unpredict##S(uint8_t *o, const uint8_t *x, uint64_t i, uint64_t n, int mode, uint64_t near, uint64_t far) { \
    if (mode < 3) for (uint64_t s = mode == 1 ? near : far; i < n; i++) { T v = (T)(at##S(x, i) - at##S(x, i - s)); memcpy(o + i * sizeof v, &v, sizeof v); } \
    else if (mode == 4) for (; i < n; i++) { T v = (T)(at##S(x, i) - middle##S(at##S(x, i - near), at##S(x, i - far), at##S(x, i - near - far))); memcpy(o + i * sizeof v, &v, sizeof v); } \
    else for (; i < n; i++) { T v = (T)(at##S(x, i) - paeth##S(at##S(x, i - near), at##S(x, i - far), at##S(x, i - near - far))); memcpy(o + i * sizeof v, &v, sizeof v); } \
}
PRED_LOOPS(uint8_t, 8)
PRED_LOOPS(uint16_t, 16)
PRED_LOOPS(uint32_t, 32)
PRED_LOOPS(uint64_t, 64)

#ifdef __SSE2__
static inline __m128i pixel(const uint8_t *p, __m128i z) { uint32_t v; memcpy(&v, p, 4); return _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)v), z); }
static inline __m128i v5f_away(__m128i a, __m128i b) { return _mm_max_epi16(_mm_sub_epi16(a, b), _mm_sub_epi16(b, a)); }
/* bytes, 3 or 4 of one pixel at once; the same result as the plain loop. Stops 4 bytes before the end */
static inline uint64_t paeth_pixels(uint8_t *x, uint64_t i, uint64_t n, uint32_t near, uint32_t far) {
    const __m128i z = _mm_setzero_si128(), low = _mm_set1_epi16(255);
    __m128i a = pixel(x + i - near, z), d = pixel(x + i - near - far, z);
    for (; i + 4 <= n && far >= near + 4; i += near) {
        __m128i b = pixel(x + i - far, z), s = _mm_and_si128(_mm_sub_epi16(_mm_add_epi16(a, b), d), low), pa = v5f_away(b, d), pb = v5f_away(a, d), pc = v5f_away(s, d);
        __m128i q = _mm_cmpgt_epi16(pb, pc), g = _mm_or_si128(_mm_and_si128(q, d), _mm_andnot_si128(q, b)), no = _mm_or_si128(_mm_cmpgt_epi16(pa, pb), _mm_cmpgt_epi16(pa, pc));
        g = _mm_or_si128(_mm_and_si128(no, g), _mm_andnot_si128(no, a));
        a = _mm_and_si128(_mm_add_epi16(pixel(x + i, z), g), low); d = b;
        uint32_t v = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(a, a));
        memcpy(x + i, &v, near);
    }
    return i;
}
#endif
#ifdef __SSE2__
static inline uint64_t middle_pixels(uint8_t *x, uint64_t i, uint64_t n, uint32_t near, uint32_t far) {
    const __m128i z = _mm_setzero_si128(), low = _mm_set1_epi16(255);
    __m128i a = pixel(x + i - near, z), d = pixel(x + i - near - far, z);
    for (; i + 4 <= n && far >= near + 4; i += near) {
        __m128i b = pixel(x + i - far, z), g = _mm_max_epi16(_mm_min_epi16(a, b), _mm_min_epi16(_mm_max_epi16(a, b), _mm_sub_epi16(_mm_add_epi16(a, b), d)));
        a = _mm_and_si128(_mm_add_epi16(pixel(x + i, z), g), low); d = b;
        uint32_t v = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(a, a));
        memcpy(x + i, &v, near);
    }
    return i;
}
#endif
static inline void predict(uint8_t *x, uint64_t n, int mode, uint32_t near, uint32_t far, uint32_t w) {
    uint64_t k = (uint64_t)near + far < n ? (uint64_t)near + far : n;
    for (uint64_t i = 0; i < k; i++) wn(x + i * w, rn(x + i * w, w) + guess(x, i, mode, near, far, w), w);
    if (w <= 2 && mode >= 3 && (near == 3 || near == 4) && k < n) k = vk()->pixels(x, k, n, mode, near, far, w);
#ifdef __SSE2__
    if (w == 1 && mode == 3 && (near == 3 || near == 4) && k < n) k = paeth_pixels(x, k, n, near, far);
#endif
#ifdef __SSE2__
    if (w == 1 && mode == 4 && (near == 3 || near == 4) && k < n) k = middle_pixels(x, k, n, near, far);
#endif
    if (w == 1) predict8(x, k, n, mode, near, far);
    else if (w == 2) predict16(x, k, n, mode, near, far);
    else if (w == 4) predict32(x, k, n, mode, near, far);
    else predict64(x, k, n, mode, near, far);
}
int v5_unpredict(uint8_t *out, const uint8_t *src, uint64_t n, int mode, uint32_t near, uint32_t far, uint32_t w) {
    if (mode < 1 || mode > 4 || !near || !far || !width_ok(w)) return -1;
    uint64_t k = (uint64_t)near + far < n ? (uint64_t)near + far : n;
    for (uint64_t i = 0; i < k; i++) wn(out + i * w, rn(src + i * w, w) - guess(src, i, mode, near, far, w), w);
    if (w == 1) unpredict8(out, src, k, n, mode, near, far);
    else if (w == 2) unpredict16(out, src, k, n, mode, near, far);
    else if (w == 4) unpredict32(out, src, k, n, mode, near, far);
    else unpredict64(out, src, k, n, mode, near, far);
    return 0;
}

/* ------------------------------------------------------------------ running a program */

/* memory for one step: the smallest block that waits and is large enough, or a new one. Builds that look for reads and writes behind a block get a new one always */
static inline uint8_t *step_take(V5File *f, uint64_t n, uint64_t *cap) {
#if !defined(__SANITIZE_ADDRESS__) && !defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION) && !defined(VCOL_LOG_LEAKS)
    int best = -1;
    for (int k = 0; k < SPARES; k++) if (f->spare[k].p && f->spare[k].cap >= n && (best < 0 || f->spare[k].cap < f->spare[best].cap)) best = k;
    if (best >= 0) { uint8_t *p = f->spare[best].p; *cap = f->spare[best].cap; f->spare[best].p = NULL; f->spare[best].cap = 0; return p; }
#else
    (void)f;
#endif
    *cap = n ? n : 1;
    return (uint8_t *)malloc(*cap);
}
static inline void step_give(V5File *f, uint8_t *p, uint64_t cap) {      /* a larger block takes the place of the smallest */
#if !defined(__SANITIZE_ADDRESS__) && !defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION) && !defined(VCOL_LOG_LEAKS)
    int least = 0;
    for (int k = 1; k < SPARES; k++) if (f->spare[k].cap < f->spare[least].cap) least = k;
    if (p && cap <= SPARE_MOST && cap > f->spare[least].cap) { free(f->spare[least].p); f->spare[least].p = p; f->spare[least].cap = cap; return; }
#else
    (void)f; (void)cap;
#endif
    free(p);
}
typedef struct { const uint8_t *p; uint8_t *own; uint64_t n, cap; uint8_t rep, one, lent; } Reg;      /* rep: these bytes repeat for the whole chunk. lent: own is the output */

#define BY_WIDTH(w, name, ...) do { if ((w) == 1) name##8(__VA_ARGS__); else if ((w) == 2) name##16(__VA_ARGS__); else if ((w) == 4) name##32(__VA_ARGS__); else name##64(__VA_ARGS__); } while (0)

/* o[j] = t[a[j]]; 0 when a number is not below cnt */
#define TABLE_LOOP(A, T) { A top = 0; for (uint64_t j = 0; j < k; j++) { A id; memcpy(&id, a + j * sizeof id, sizeof id); top = id > top ? id : top; } \
    if (k && top >= cnt) return 0; \
    for (uint64_t j = 0; j < k; j++) { A id; memcpy(&id, a + j * sizeof id, sizeof id); memcpy(o + j * sizeof(T), t + id * sizeof(T), sizeof(T)); } return 1; }
#define TABLE_LOOPS(T, S) static int dict##S(uint8_t *o, const uint8_t *a, uint64_t k, unsigned b, const uint8_t *t, uint32_t cnt) { if (b == 1) TABLE_LOOP(uint8_t, T) if (b == 2) TABLE_LOOP(uint16_t, T) TABLE_LOOP(uint32_t, T) }
TABLE_LOOPS(uint8_t, 8)
TABLE_LOOPS(uint16_t, 16)
TABLE_LOOPS(uint32_t, 32)
TABLE_LOOPS(uint64_t, 64)
static inline uint64_t count_of(uint64_t n, uint32_t w) { return n % w ? UINT64_MAX : n / w; }

static void card_plan(V5File *f, const uint8_t *g, uint64_t bytes, uint8_t *want, const uint8_t *uses, CardPlan *q);      /* card.c */
static int card_take(V5File *f, const CardPlan *q, const Reg *r, uint64_t bytes);

/* CARD_NO: the card cannot have this chunk after all; again without it */
static int run(V5File *f, const uint8_t *g, uint32_t col, const uint8_t *body, uint64_t len, uint32_t first, int has_first, uint64_t rows, uint64_t width,
               uint8_t *out, char *err, size_t errlen) {
    unsigned n = g[0], ns = g[1], ng = g[2], lw = g[3], stream = 0;
    uint64_t pos[257], head = 4ull * ng + (has_first ? 4 : 0) + (uint64_t)lw * ns, work = 0;
    uint8_t need[256] = {0}, want[MAX_STEPS] = {0}, checked[256] = {0}, uses[256] = {0}, direct[256] = {0};
    Reg r[256];
    int rc = -1;
    memset(r, 0, sizeof r);
    if (head > len) FAIL("bad chunk");
    if (has_first && v5f_r32(body + 4 * ng) != first) FAIL("a chunk starts at the wrong row");
    pos[0] = head;
    for (unsigned k = 0; k < ns; k++) {
        uint64_t l = rn(body + 4ull * ng + (has_first ? 4 : 0) + (uint64_t)lw * k, lw);
        if (l > len - pos[k]) FAIL("bad stream length");
        pos[k + 1] = pos[k] + l;
    }
    if (!zero(body + pos[ns], len - pos[ns]) || len - pos[ns] > 63) FAIL("bad chunk length");
    for (unsigned i = n, st = ns; i--;) {                        /* only the steps that lead to this column */
        Ins x = ins_at(g, i);
        if (x.op == V5_LOAD) st--;
        want[i] = x.op == V5_EMIT ? x.arg == col : need[x.out];
        if (!want[i]) continue;
        if (x.op == V5_LOAD) {                                   /* the group of this stream, checked once */
            unsigned k = ng;
            while (g[4 + --k] > st) {}
            if (!checked[k] && !SUMS_OFF) {
                unsigned last = k + 1 < ng ? g[5 + k] : ns;
                uint32_t c = crc_of(crc_of(0, body + 4 * ng, head - 4 * ng), body + pos[g[4 + k]], pos[last] - pos[g[4 + k]]);
                if (c != v5f_r32(body + 4 * k)) FAIL("chunk CRC mismatch");
                checked[k] = 1;
            }
            continue;
        }
#define NEED(q) do { need[q] = 1; if (uses[q] < 2) uses[q]++; } while (0)
        if (x.op == V5_PLANES || x.op == V5_COPY) for (unsigned k = 0; k < (x.op == V5_COPY ? 4u : x.b); k++) NEED(x.a + k);
        else if (x.op != V5_CONST) NEED(x.a);
        if (x.op == V5_ADD || x.op == V5_DELTA || x.op == V5_RUNS || x.op == V5_SPARSE || x.op == V5_ATOMS || x.op == V5_PATCH || x.op == V5_PATCHIN || x.op == V5_JOIN || x.op == V5_MOTION || x.op == V5_FILTER || x.op == V5_TIMES || x.op == V5_FIRST) NEED(x.b);
        if (x.op == V5_PATCHIN) NEED(x.b + 1);
#undef NEED
        if (x.op == V5_EMIT) direct[x.a] = 1;                    /* only EMIT reads it: it is made in the output itself, and so is what a prediction starts from */
        else if (direct[x.out] && uses[x.out] == 1 && (x.op == V5_PREDICT || x.op == V5_GREEN)) direct[x.a] = 1;
    }
    CardPlan later = {0};
    if (f->card && f->card->on) card_plan(f, g, rows * width, want, uses, &later);      /* the steps left to the card are no longer wanted here */
    for (unsigned i = 0; i < n; i++) {
        Ins x = ins_at(g, i);
        unsigned st = stream;
        if (x.op == V5_LOAD) stream++;
        if (!want[i]) continue;
        Reg *o = &r[x.out], *a = &r[x.a], *b = &r[x.b];
        uint64_t size = 0;
#define ROOM(bytes) do { \
            size = (bytes); \
            if (size > MAX_REG || (work += size) > MAX_WORK) FAIL("a chunk is larger than the size limit"); \
            o->lent = direct[x.out] && uses[x.out] == 1 && size == rows * width; \
            if (!(o->own = o->lent ? out : step_take(f, size, &o->cap))) FAIL("out of memory"); \
            o->p = o->own; o->n = size; \
        } while (0)
#define PLAIN(q) if ((q)->rep) FAIL("a decoder instruction needs a full register")
        switch (x.op) {
        case V5_LOAD: o->p = body + pos[st]; o->n = pos[st + 1] - pos[st]; break;
        case V5_CONST: o->one = (uint8_t)x.arg; o->p = &o->one; o->n = 1; o->rep = 1; break;
        case V5_SPLAT: PLAIN(a); if (!a->n) FAIL("an empty repeated value"); o->p = a->p; o->n = a->n; o->rep = 1; break;
        case V5_ZSTD: {
            PLAIN(a);
            unsigned long long raw = ZSTD_getFrameContentSize(a->p, a->n);
            if (raw == ZSTD_CONTENTSIZE_ERROR || raw == ZSTD_CONTENTSIZE_UNKNOWN) FAIL("bad compressed stream");
            ROOM(raw);
            v5f_Model *m = x.arg ? model(f, x.arg - 1, err, errlen) : NULL;
            if (x.arg && !m) goto bad;
            size_t got = m ? ZSTD_decompress_usingDDict(f->dctx, o->own, raw, a->p, a->n, m->dd) : ZSTD_decompressDCtx(f->dctx, o->own, raw, a->p, a->n);
            if (ZSTD_isError(got) || got != raw) FAIL("bad compressed stream");
            break;
        }
        case V5_PLANES: {
            uint64_t m = 0; int all = 1;
            for (unsigned k = 0; k < x.b; k++) {
                if (a[k].rep) { if (a[k].n != 1) FAIL("bad digit plane"); }
                else { if (!all && a[k].n != m) FAIL("digit planes of different lengths"); m = a[k].n; all = 0; }
            }
            if (all) m = 1;
            ROOM(m * x.b);
            const uint8_t *from[256]; uint32_t same = 0;
            for (unsigned k = 0; k < x.b; k++) { from[k] = a[k].p; if (a[k].rep) same |= 1u << k; }
            vk()->planes(o->own, from, same, m, x.b);
            o->rep = (uint8_t)all;
            break;
        }
        case V5_ADD: {
            uint32_t w = x.arg; uint64_t m = count_of(a->n, w);
            if (m == UINT64_MAX || b->n != w) FAIL("bad addition");
            uint64_t c = rn(b->p, w);
            ROOM(a->n); o->rep = a->rep;
            vk()->add(o->own, a->p, m, w, c);
            break;
        }
        case V5_DELTA: {
            uint32_t w = x.arg & 255, dw = x.arg >> 8 & 255, zig = x.arg >> 16; uint64_t m = count_of(b->n, dw);
            PLAIN(a); PLAIN(b);
            if (m == UINT64_MAX || a->n != w) FAIL("bad differences");
            ROOM((m + 1) * w);
            vk()->sums(o->own, b->p, m, rn(a->p, w), w, dw, zig != 0);
            break;
        }
        case V5_DICT: {
            v5f_Model *m = model(f, x.arg, err, errlen);
            if (!m) goto bad;
            uint32_t w = v5f_r32(m->data), cnt = v5f_r32(m->data + 4); uint64_t k = count_of(a->n, x.b);
            if (k == UINT64_MAX || k > MAX_REG) FAIL("bad table indices");
            ROOM(k * w); o->rep = a->rep;
            if (width_ok(w)) {
                if (!(w == 1 ? dict8 : w == 2 ? dict16 : w == 4 ? dict32 : dict64)(o->own, a->p, k, x.b, m->data + 8, cnt)) FAIL("a table index is out of range");
            } else for (uint64_t j = 0; j < k; j++) {
                uint64_t id = rn(a->p + j * x.b, x.b);
                if (id >= cnt) FAIL("a table index is out of range");
                memcpy(o->own + j * w, m->data + 8 + id * w, w);
            }
            break;
        }
        case V5_RUNS: {
            uint32_t w = x.arg & 255, l = x.arg >> 8; uint64_t m = count_of(a->n, w), k = count_of(b->n, l), total = 0;
            PLAIN(a); PLAIN(b);
            if (m == UINT64_MAX || m != k) FAIL("bad runs");
            if ((total = vk()->total(b->p, m, l)) > MAX_REG) FAIL("a chunk is larger than the size limit");
            ROOM(total * w);
            vk()->runs(o->own, o->own + total * w, a->p, b->p, m, w, l);
            break;
        }
        case V5_BITS: {                                          /* byte 0: unused bits at the end */
            uint32_t w = x.arg; unsigned bits = x.b;
            PLAIN(a);
            if (!a->n || a->n > MAX_REG || a->p[0] > 7 || (a->n == 1 && a->p[0])) FAIL("bad packed numbers");
            uint64_t all = 8 * (a->n - 1) - a->p[0], m = all / bits, at = 0;
            if (all % bits) FAIL("bad packed numbers");
            ROOM(m * w);
            const uint8_t *s = a->p + 1, *end = a->p + a->n;
            uint64_t fast = m > 80 ? (m - 80) / 8 * 8 : 0;       /* the last numbers are read without looking behind the end */
            vk()->bits(o->own, s, fast, bits, w);
            at = fast * bits;
            for (uint64_t j = fast; j < m; j++, at += bits) {
                const uint8_t *q = s + at / 8; unsigned sh = at % 8, have = (unsigned)(end - q > 8 ? 8 : end - q);
                uint64_t v = rn(q, have) >> sh;
                if (sh + bits > 64) v |= (uint64_t)q[8] << (64 - sh);
                wn(o->own + j * w, bits == 64 ? v : v & ((1ull << bits) - 1), w);
            }
            break;
        }
        case V5_ANS: {
            PLAIN(a);
            uint32_t slot[4096], s = 0; uint64_t at = 36;
            if (a->n < 36) FAIL("bad ANS stream");
            for (unsigned k = 0; k < 256; k++) {
                if (!(a->p[4 + k / 8] >> (k % 8) & 1)) continue;
                if (at + 2 > a->n) FAIL("bad ANS stream");
                uint32_t q = v5f_r16(a->p + at); at += 2;
                if (!q || q > 4096 - s) FAIL("bad ANS table");
                for (uint32_t j = 0; j < q; j++) slot[s + j] = k | (q - 1) << 8 | j << 20;
                s += q;
            }
            if (s != 4096) FAIL("bad ANS table");
            ROOM(v5f_r32(a->p));
            if (ans_run(a->p + at, a->n - at, slot, o->own, size)) FAIL("bad ANS stream");
            break;
        }
        case V5_MARKOV: {
            PLAIN(a);
            v5f_Model *m = model(f, x.arg, err, errlen);
            if (!m) goto bad;
            if (a->n < 4) FAIL("bad Markov stream");
            ROOM(v5f_r32(a->p));
            if (ans_run_after(a->p + 4, a->n - 4, m->pair, m->slot, o->own, size)) FAIL("bad Markov stream");
            break;
        }
        case V5_PREDICT: {
            uint32_t w = x.arg & 255;
            PLAIN(a);
            if (a->n % w) FAIL("bad prediction");
            ROOM(a->n);
            if (size && o->own != a->p) memcpy(o->own, a->p, size);
            predict(o->own, size / w, x.b & 15, x.b >> 4, x.arg >> 8, w);
            break;
        }
        case V5_SPARSE: {                                        /* gap zeros, a value, gap zeros, a value ..., gap zeros */
            uint32_t w = x.arg & 255, l = x.arg >> 8; uint64_t m = count_of(a->n, w), k = count_of(b->n, l), total = m, at = 0;
            PLAIN(a); PLAIN(b);
            if (m == UINT64_MAX || k != m + 1) FAIL("bad sparse values");
            if ((total += vk()->total(b->p, k, l)) > MAX_REG) FAIL("a chunk is larger than the size limit");
            ROOM(total * w);
            memset(o->own, 0, size);
#define SPARSE(T) for (uint64_t j = 0; j < m; j++, at += w) { T v; at += len_at(b->p, j, l) * w; memcpy(&v, a->p + j * w, w); memcpy(o->own + at, &v, w); }
            if (w == 1) SPARSE(uint8_t) else if (w == 2) SPARSE(uint16_t) else if (w == 4) SPARSE(uint32_t) else SPARSE(uint64_t)
#undef SPARSE
            break;
        }
        case V5_COPY: {
            const uint8_t *q[4]; uint64_t len4[4]; unsigned w3[3] = {x.arg & 255, x.arg >> 8 & 255, x.arg >> 16};
            for (unsigned k = 0; k < 4; k++) { PLAIN(a + k); q[k] = a[k].p; len4[k] = a[k].n; }
            int64_t total = v5o_copy_size(q, len4, w3, MAX_REG);
            if (total < 0) FAIL("bad copies");
            ROOM((uint64_t)total);
            if (v5o_copy(q, len4, w3, o->own, size)) FAIL("bad copies");
            break;
        }
        case V5_HUFFMAN: case V5_RANGE:
            PLAIN(a);
            if (a->n < 5) FAIL("bad entropy coded stream");
            ROOM(v5f_r32(a->p));
            if (x.op == V5_HUFFMAN ? v5o_huffman(a->p + 4, a->n - 4, o->own, size) : v5o_range(a->p + 4, a->n - 4, x.arg, o->own, size)) FAIL("bad entropy coded stream");
            break;
        case V5_LZMA:
            PLAIN(a);
            if (a->n < 5) FAIL("bad LZMA stream");
            ROOM(v5f_r32(a->p));
            if (v5o_lzma(a->p + 4, a->n - 4, x.arg, o->own, size)) FAIL("bad LZMA stream");
            break;
        case V5_TEXT:
            PLAIN(a);
            if (a->n < 8) FAIL("bad text stream");
            ROOM(v5f_r32(a->p));
            if (v5o_text(a->p + 4, a->n - 4, x.arg, o->own, size)) FAIL("bad text stream");
            break;
        case V5_ATOMS: {
            v5f_Model *m = model(f, x.arg, err, errlen);
            if (!m) goto bad;
            uint64_t t = m->atoms.terms, k = a->n / (t * m->atoms.idw);
            PLAIN(a); PLAIN(b);
            if (a->n != k * t * m->atoms.idw || b->n != k * t * 4 || k > MAX_REG / 4 / m->atoms.size) FAIL("bad atoms");
            ROOM(k * 4 * m->atoms.size);
            if (v5o_atoms(&m->atoms, a->p, b->p, k, o->own)) FAIL("bad atoms");
            break;
        }
        case V5_PATCH: {                                         /* base + step x delta, modulo 2^bits */
            uint32_t w = x.arg & 255, dw = x.arg >> 8 & 255; uint64_t step = x.arg >> 16, m = count_of(a->n, w);
            PLAIN(a); PLAIN(b);
            if (m == UINT64_MAX || b->n != m * dw) FAIL("bad patch");
            ROOM(a->n);
            vk()->patch(o->own, a->p, b->p, m, w, dw, step);
            break;
        }
        case V5_TIMES: {                                         /* two columns multiplied, modulo 2^bits */
            uint32_t w = x.arg & 255, bw = x.arg >> 8; uint64_t m = count_of(a->n, w);
            PLAIN(a); PLAIN(b);
            if (m == UINT64_MAX || b->n != m * bw) FAIL("bad product");
            ROOM(a->n);
            vk()->times(o->own, a->p, b->p, m, w, bw);
            break;
        }
        case V5_RADIX: {
            Radix q;
            PLAIN(a);
            if (radix_open(&q, a->p, a->n)) FAIL("bad digits");
            ROOM(q.n * x.arg);
            if (radix_read(&q, a->p, a->n, o->own, x.arg)) FAIL("bad digits");
            break;
        }
        case V5_FIRST: {                                         /* numbers given in the order of first appearance. b: the next new one; then a bit for every row, set where it is new, and a has the others alone */
            const uint32_t w = x.arg; const uint64_t old = count_of(a->n, w);
            PLAIN(a); PLAIN(b);
            if (old == UINT64_MAX || b->n < w) FAIL("bad new numbers");
            const uint64_t next = rn(b->p, w), nf = b->n - w; const uint8_t *f1 = b->p + w, *x1 = a->p;
            if (!nf) {                                           /* no bits: 0 is a new one, else a number + 1 */
                ROOM(a->n);
                uint8_t *o1 = o->own;
#define FIRST(T) { T now = (T)next; for (uint64_t j = 0; j < old; j++) { T v; memcpy(&v, x1 + j * sizeof v, sizeof v); const T is = v == 0; v = (T)(v - 1 + is * (T)(now + 1)); now = (T)(now + is); memcpy(o1 + j * sizeof v, &v, sizeof v); } }
                if (w == 1) FIRST(uint8_t) else if (w == 2) FIRST(uint16_t) else if (w == 4) FIRST(uint32_t) else FIRST(uint64_t)
#undef FIRST
                break;
            }
            uint64_t news = 0;
            if (nf > MAX_REG) FAIL("bad new numbers");
            for (uint64_t j = 0; j < nf; j++) news += (uint64_t)__builtin_popcount(f1[j]);
            const uint64_t m = old + news;
            if (!f1[nf - 1] || 8 * nf - (uint64_t)(__builtin_clz(f1[nf - 1]) - 24) > m) FAIL("bad new numbers");      /* the last bit set belongs to a row */
            ROOM(m * w);
            uint8_t *o1 = o->own;                                /* names of their own: a write of bytes could change what a pointer in memory points to */
#define FIRST(T) { T now = (T)next; uint64_t j = 0, q = 0; \
                for (; j < nf && q + 8 <= old; j++) for (unsigned k = 0, bits = f1[j]; k < 8; k++, bits >>= 1) { \
                    T v; memcpy(&v, x1 + q * sizeof v, sizeof v); const T is = (T)(bits & 1); v = (T)(v ^ ((v ^ now) & (T)-is)); now = (T)(now + is); q += !is; memcpy(o1 + (8 * j + k) * sizeof v, &v, sizeof v); } \
                for (j *= 8; j < m && j < 8 * nf; j++) { T v; if (f1[j / 8] >> (j % 8) & 1) { v = now; now = (T)(now + 1); } else memcpy(&v, x1 + q++ * sizeof v, sizeof v); memcpy(o1 + j * sizeof v, &v, sizeof v); } \
                if (j < m) memcpy(o1 + j * sizeof(T), x1 + q * sizeof(T), (m - j) * sizeof(T)); }
            if (w == 1) FIRST(uint8_t) else if (w == 2) FIRST(uint16_t) else if (w == 4) FIRST(uint32_t) else FIRST(uint64_t)
#undef FIRST
            break;
        }
        case V5_WAVE: {
            v5f_Model *m = model(f, x.arg, err, errlen);
            if (!m) goto bad;
            PLAIN(a);
            uint64_t k = a->n / 2 / m->wave.coefs;
            if (a->n != 2 * k * m->wave.coefs || k > MAX_REG / 4 / m->wave.bytes) FAIL("bad spectrum");
            ROOM(k * m->wave.bytes);
            if (v5o_wave(&m->wave, a->p, k, o->own)) FAIL("bad spectrum");
            break;
        }
        case V5_PATCHIN: {                                       /* exact values at rising positions */
            uint32_t w = x.arg; uint64_t m = count_of(a->n, w), k = count_of(b->n, 4), next = 0;
            PLAIN(a); PLAIN(b); PLAIN(b + 1);
            if (m == UINT64_MAX || k == UINT64_MAX || b[1].n != k * w) FAIL("bad exact values");
            ROOM(a->n);
            if (size) memcpy(o->own, a->p, size);
            for (uint64_t j = 0; j < k; j++) { uint64_t at = v5f_r32(b->p + 4 * j); if (at < next || at >= m) FAIL("bad exact values"); memcpy(o->own + at * w, b[1].p + j * w, w); next = at + 1; }
            break;
        }
        case V5_TOKENS: {                                        /* numbers of vocabulary entries -> their text */
            v5f_Model *m = model(f, x.arg, err, errlen);
            if (!m) goto bad;
            PLAIN(a);
            uint64_t k = count_of(a->n, x.b); int64_t bytes = k == UINT64_MAX ? -1 : v5w_size(&m->words, a->p, k, x.b, MAX_REG);
            if (bytes < 0) FAIL("bad tokens");
            ROOM((uint64_t)bytes);
            v5w_text(&m->words, a->p, k, x.b, o->own, size);
            break;
        }
        case V5_SYMBOLS: {
            v5f_Model *m = model(f, x.arg, err, errlen);
            if (!m) goto bad;
            PLAIN(a);
            if (a->n < 36) FAIL("bad symbol stream");
            ROOM(2ull * v5f_r32(a->p));
            if (v5w_symbols(&m->words, a->p + 4, a->n - 4, o->own, size / 2)) FAIL("bad symbol stream");
            break;
        }
        case V5_SIZES: {                                         /* differences, each with the chances for the sizes around it */
            v5f_Model *m = model(f, x.arg, err, errlen);
            if (!m) goto bad;
            PLAIN(a);
            if (a->n < 20) FAIL("bad stream of differences");
            ROOM((uint64_t)m->sizes.width * v5f_r32(a->p));
            if (v5o_sizes(&m->sizes, a->p + 4, a->n - 4, o->own, size / m->sizes.width)) FAIL("bad stream of differences");
            break;
        }
        case V5_FILTER:
            PLAIN(a); PLAIN(b);
            ROOM(a->n);
            if (v5o_filter(o->own, a->p, a->n, b->p, b->n, x.arg)) FAIL("bad filter");
            break;
        case V5_GREEN:
            PLAIN(a);
            ROOM(a->n);
            if (size && o->own != a->p) memcpy(o->own, a->p, size);
            if (v5o_green(o->own, size, x.arg)) FAIL("bad colours");
            break;
        case V5_JOIN:
            PLAIN(a); PLAIN(b);
            ROOM(a->n + b->n);
            if (a->n) memcpy(o->own, a->p, a->n);
            if (b->n) memcpy(o->own + a->n, b->p, b->n);
            break;
        case V5_MOTION: {                                        /* blocks of the frame before, moved, plus the differences */
            PLAIN(a); PLAIN(b);
            ROOM(a->n);
            if (v5o_motion(o->own, a->p, a->n, b->p, b->n, x.arg)) FAIL("bad motion");
            break;
        }
        case V5_SCALE: {                                         /* i8 integers / 10^b as f8 or f4 */
            static const double p10[19] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18};
            uint64_t m = count_of(a->n, 8);
            if (m == UINT64_MAX) FAIL("bad scaled numbers");
            ROOM(m * x.arg); o->rep = a->rep;
            const double by = p10[x.b];
            vk()->scale(o->own, a->p, m, by, x.arg);
            break;
        }
        case V5_GSRVQ: {
            PLAIN(a);
            GSRVTReader *t = NULL; GSRVTInfo in;
            uint64_t bytes = rows * width;
            ROOM(bytes);
            v5f_Model *m = x.arg ? model(f, x.arg - 1, err, errlen) : NULL;
            if (x.arg && !m) goto bad;
            int ok = (m ? (t = m->tensor) != NULL : gsrvt_open_memory(a->p, a->n, &t) == GSRVT_OK) && gsrvt_get_info(t, &in) == GSRVT_OK && in.seq_len == 1;
            uint64_t items = 1, isz = elem_size(f->cols[col].c.elem);
            for (unsigned k = 0; ok && k < in.rank; k++) { if (in.shape[k] && items > MAX_REG / in.shape[k]) ok = 0; else items *= in.shape[k]; }
            static const uint8_t code[12] = {0x61, 0, 0x62, 0x63, 0x40, 0x41, 0x42, 0x43, 0x50, 0x51, 0x52, 0x53};
            ok = ok && in.dtype < 12 && code[in.dtype] == f->cols[col].c.elem && items * isz == bytes && (m ? gsrvt_read_payload(t, a->p, a->n, o->own, bytes) : gsrvt_read_step(t, 0, o->own, bytes)) == GSRVT_OK;
            if (t && !m) gsrvt_close(t);
            if (!ok) FAIL("bad tensor archive");
            break;
        }
        case V5_EMIT: {
            uint64_t total = rows * width;
            if (later.steps) { rc = card_take(f, &later, r, total); goto bad; }
            if (a->rep) {
                if (!a->n || width % a->n) FAIL("a repeated value does not fit its column");
                if (a->n == 1) memset(out, a->p[0], total);
                else for (uint64_t at = 0; at < total; at += a->n) memcpy(out + at, a->p, a->n);
            } else {
                if (a->n != total) FAIL("a chunk has the wrong number of rows");
                if (total && a->p != out) memcpy(out, a->p, total);
            }
            rc = 0;
            goto bad;
        }
        }
    }
    fail(err, errlen, "a chunk does not give its column");
bad:
    for (unsigned k = 0; k < 256; k++) if (!r[k].lent && r[k].own) step_give(f, r[k].own, r[k].cap);
    return rc;
#undef ROOM
#undef PLAIN
}

/* ------------------------------------------------------------------ partitions and chunks */

static inline uint64_t node_size(const v5f_Part *p) { return 8 + 256ull * (p->ow + (p->flags & 1u)); }
static inline uint64_t nodes_at(uint64_t chunks, unsigned level) { for (unsigned k = 1; k < level; k++) chunks = (chunks + 255) / 256; return chunks; }

/* reads the level tables, the row map and the chunk table of a partition (they lie before its blobs) and checks them */
static inline int load_tables(V5File *f, v5f_Part *p, char *err, size_t errlen) {
    if (p->tables) return 0;
    uint8_t *t = (uint8_t *)malloc(p->blobs ? p->blobs : 1);
    uint32_t *cut = NULL;
    if (!t) FAIL("out of memory");
    if (src_read(f, p->off, p->blobs, t)) FAIL("%s", cannot(f));
    uint64_t unit = 1ull << p->su, at = 0, total = p->len - p->blobs;
    for (uint32_t q = 0; q < p->nchunks; q++) {                 /* ends rise and stay inside the block */
        uint32_t j = q & 255, n = p->nchunks - (q - j) < 256 ? p->nchunks - (q - j) : 256;
        const uint8_t *nd = t + p->table + (q >> 8) * node_size(p);
        if (!j && r64(nd) != at) FAIL("bad chunk table");
        uint64_t end = r64(nd) + rn(nd + 8 + j * p->ow, p->ow) * unit;
        if (end <= at || end > total || ((p->flags & 1) && nd[8 + (uint64_t)n * p->ow + j] >= p->nprog)) FAIL("bad chunk table");
        at = end;
    }
    if (up(at, 64) != total) FAIL("bad chunk table");
    if (p->flags & 2) {                                          /* row map: the chunk number rises by 0 or 1 from grain to grain */
        uint64_t ng = (p->rows + (1ull << p->grain) - 1) >> p->grain, next = 0;
        if (!(cut = (uint32_t *)malloc((p->nchunks + 1ull) * 4))) FAIL("out of memory");
        for (uint64_t i = 0; i < up(ng, 256); i++) {
            const uint8_t *m = t + p->rowmap + (i >> 8) * 260;
            if (i >= ng) { if (m[4 + (i & 255)]) FAIL("bad row map"); continue; }
            uint64_t q = (uint64_t)v5f_r32(m) + m[4 + (i & 255)];
            if (!(i & 255) && m[4]) FAIL("bad row map");
            if (q == next && q < p->nchunks) cut[next++] = (uint32_t)(i << p->grain);
            else if (q + 1 != next) FAIL("bad row map");
        }
        if (next != p->nchunks) FAIL("bad row map");
        cut[next] = (uint32_t)p->rows;
    }
    p->tables = t; p->cut = cut;
    return 0;
bad:
    free(t); free(cut);
    return -1;
}

static inline uint64_t v5_readahead_max(void) {
    uint64_t avail = v9_avail_mem(), cap = avail / 32;
    if (cap < (64ull << 10)) cap = 64ull << 10;
    if (cap > (16ull << 20)) cap = 16ull << 20;
    uint64_t lim = v9_get_default_limit();
    if (lim && lim / 8 < cap) cap = lim / 8 < (64ull << 10) ? (64ull << 10) : lim / 8;
    return cap;
}
static inline void v5_ra_update(V5File *f, uint64_t off, uint64_t n) {
    const uint64_t ra_min = 64ull << 10;
    if (f->ra_win < ra_min) f->ra_win = 256ull << 10;
    if (f->ra_last_end && off >= f->ra_last_end && off - f->ra_last_end <= 65536ull) {
        if (f->ra_seq < UINT32_MAX) f->ra_seq++;
        if (f->ra_seq >= 2) {
            uint64_t mx = v5_readahead_max();
            if (f->ra_win < mx) f->ra_win = f->ra_win > mx / 2 ? mx : f->ra_win * 2;
        }
    } else {
        f->ra_seq = 0;
        f->ra_win = f->ra_win / 2 < ra_min ? ra_min : f->ra_win / 2;
        if (f->ra_cap > f->ra_win * 2) {
            free(f->ra_buf); f->ra_buf = NULL; f->ra_cap = 0; f->ra_len = 0;
        }
    }
    if ((++f->ra_ops & 15u) == 0) {
        uint64_t mx = v5_readahead_max();
        if (f->ra_win > mx) {
            f->ra_win = mx;
            if (f->ra_cap > f->ra_win * 2) {
                free(f->ra_buf); f->ra_buf = NULL; f->ra_cap = 0; f->ra_len = 0;
            }
        }
    }
    f->ra_last_end = off + n;
}
static inline int v5_stream_read(V5File *f, uint64_t off, uint64_t n, uint8_t *out) {
    if (off > f->len || n > f->len - off) return -1;
    if (f->ra_len && off >= f->ra_off && off - f->ra_off <= f->ra_len && n <= f->ra_len - (off - f->ra_off)) {
        if (n) memcpy(out, f->ra_buf + (off - f->ra_off), (size_t)n);
        return 0;
    }
    if (f->ra_seq >= 2 && n < f->ra_win) {
        uint64_t want = f->len - off < f->ra_win ? f->len - off : f->ra_win;
        if (want < n) want = n;
        if (f->ra_cap < want) {
            uint8_t *nb = (uint8_t *)realloc(f->ra_buf, (size_t)want);
            if (nb) { f->ra_buf = nb; f->ra_cap = want; }
        }
        if (f->ra_buf && f->ra_cap >= want) {
            if (src_read(f, off, want, f->ra_buf) == 0) {
                f->ra_off = off; f->ra_len = want;
                if (n) memcpy(out, f->ra_buf, (size_t)n);
                return 0;
            }
            f->ra_len = 0;
        }
    }
    return src_read(f, off, n, out);
}

/* decodes the chunk of column c that holds row (of its space) into c->data. A large chunk that starts at row and has no more than `most` rows
   goes straight to `to`: then *direct is its number of rows */
static inline int load_chunk(V5File *f, uint32_t col, uint64_t row, uint8_t *to, uint64_t most, uint64_t *direct, char *err, size_t errlen) {
    v5f_Col *c = &f->cols[col];
    if (c->n && row >= c->first && row - c->first < c->n) return 0;
    unsigned keep = !c->n || c->cap > KEEP_BYTES ? 0 : KEEP_ALL / (c->cap + 1) + 1;      /* many small chunks or a few large ones */
    if (keep > KEEP) keep = KEEP;
    if (!c->old && keep && !(c->old = (struct Old *)calloc(KEEP, sizeof *c->old))) RFAIL("out of memory");
    for (unsigned k = 0; c->old && k <= KEEP; k++) {             /* found among the old ones, or nowhere: then the oldest gives its place */
        if (k == KEEP && !keep) break;
        unsigned j = k < KEEP ? k : c->turn % keep;
        if (k < KEEP && !(c->old[j].n && row >= c->old[j].first && row - c->old[j].first < c->old[j].n)) continue;
        uint8_t *d = c->data; uint64_t cap = c->cap, first = c->first, n = c->n;
        c->data = c->old[j].data; c->cap = c->old[j].cap; c->first = c->old[j].first; c->n = c->old[j].n;
        c->old[j].data = d; c->old[j].cap = cap; c->old[j].first = first; c->old[j].n = n;
        if (k < KEEP) return 0;
        c->turn = j + 1;
    }
    uint32_t lo = 0, hi = c->c.parts;
    while (hi - lo > 1) { uint32_t m = (lo + hi) / 2; if (f->parts[c->plist[m]].first <= row) lo = m; else hi = m; }
    v5f_Part *p = &f->parts[c->plist[lo]];
    if (load_tables(f, p, err, errlen)) return -1;
    uint64_t x = row - p->first, q, first, end;
    if (p->flags & 2) {
        const uint8_t *m = p->tables + p->rowmap + (x >> p->grain >> 8) * 260;
        q = v5f_r32(m) + m[4 + ((x >> p->grain) & 255)]; first = p->cut[q]; end = p->cut[q + 1];
    } else { q = x >> p->chunk; first = q << p->chunk; end = first + (1ull << p->chunk); if (end > p->rows) end = p->rows; }
    uint64_t rows = end - first, bytes = rows * c->c.width;
    if (rows > MAX_CHUNK || bytes > MAX_CHUNK || bytes > v9_get_default_limit()) RFAIL("a chunk is larger than the size limit");
    uint32_t j = q & 255, n = p->nchunks - (uint32_t)(q - j) < 256 ? p->nchunks - (uint32_t)(q - j) : 256;
    const uint8_t *nd = p->tables + p->table + (q >> 8) * node_size(p);
    uint64_t a = j ? rn(nd + 8 + (j - 1) * p->ow, p->ow) << p->su : 0, b = rn(nd + 8 + j * p->ow, p->ow) << p->su;
    unsigned prog = p->flags & 1 ? nd[8 + (uint64_t)n * p->ow + j] : 0;
    if (b - a > MAX_REG) RFAIL("a chunk is larger than the size limit");
    int straight = bytes >= STRAIGHT && rows <= most && row == p->first + first;
    if (!straight) c->n = 0;
    if (!straight && (c->cap < bytes || !c->data)) {
        uint8_t *d = (uint8_t *)realloc(c->data, bytes ? bytes : 1);
        if (!d) RFAIL("out of memory");
        c->data = d; c->cap = bytes;
    }
    uint64_t where = p->off + p->blobs + r64(nd) + a;
    if (!f->blob || f->blob_at != where || f->blob_len != b - a) {
        uint64_t clen = b - a;
        f->blob = NULL; f->blob_at = where; f->blob_len = clen;
        VLOG_COUNT(VCOL_COUNT_BYTES_READ, clen);
        v5_ra_update(f, where, clen);
        if (f->map) {
            if (where > f->len || clen > f->len - where) RFAIL("cannot read the file");
            if (f->ra_seq >= 2 && where + clen > f->ra_advised_end) {
                uint64_t adv = f->len - where < f->ra_win ? f->len - where : f->ra_win;
                v9_willneed((uint8_t *)(f->mem + where), (size_t)adv);
                f->ra_advised_end = where + adv;
            }
            f->reads++; f->read_bytes += clen;
            f->blob = f->mem + where;
        } else if (f->mem) {
            if (where > f->len || clen > f->len - where) RFAIL("cannot read the file");
            f->reads++; f->read_bytes += clen;
            f->blob = f->mem + where;
        } else {
            if (!f->blob_own || f->blob_cap < clen) {
                free(f->blob_own); f->blob_cap = 0;
                if (!(f->blob_own = (uint8_t *)malloc(clen ? clen : 1))) RFAIL("out of memory");
                f->blob_cap = clen;
            }
            if (v5_stream_read(f, where, clen, f->blob_own)) RFAIL("%s", cannot(f));
            f->blob = f->blob_own;
        }
    }
    if (f->card) f->card->on = straight;
    int rc = run(f, p->prog[prog], col, f->blob, b - a, (uint32_t)first, (p->flags & 2) != 0, rows, c->c.width, straight ? to : c->data, err, errlen);
    if (rc == CARD_NO) { f->card->on = 0; rc = run(f, p->prog[prog], col, f->blob, b - a, (uint32_t)first, (p->flags & 2) != 0, rows, c->c.width, to, err, errlen); }
    if (rc) return -1;
    VLOG_COUNT(VCOL_COUNT_CHUNKS_DECODED, 1);
    if (straight) { *direct = rows; return 0; }
    c->first = p->first + first; c->n = rows;
    return 0;
}

static V5File *v5_borrow(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen);
/* ---- pieces of a read on several threads. A handle keeps state while it decodes, so each piece borrows one; more are opened on the same bytes when they are needed, and stay */
#define PAR_PIECE (1ull << 19)                              /* bytes a piece should have at least */
typedef int (*ParDo)(V5File *f, uint64_t k, void *ctx, char *err, size_t errlen);
typedef struct { V5File *f; ParDo what; void *ctx; pthread_mutex_t lock; V5File **idle; uint32_t nidle, made; uint64_t bad; char err[200]; } ParRun;
static void par_piece(uint64_t k, void *p) {
    ParRun *q = (ParRun *)p;
    char e[200] = "";
    pthread_mutex_lock(&q->lock);
    V5File *g = q->nidle ? q->idle[--q->nidle] : NULL;
    const int stop = q->bad < k;
    pthread_mutex_unlock(&q->lock);
    if (stop) { pthread_mutex_lock(&q->lock); if (g) q->idle[q->nidle++] = g; pthread_mutex_unlock(&q->lock); return; }
    int rc = 0;
    if (!g) { g = v5_borrow(q->f->mem, q->f->len, q->f->profile | V5_KNOWS, e, sizeof e); rc = g ? 0 : -1; }
    const int made = g != NULL;
    if (!rc) rc = q->what(g, k, q->ctx, e, sizeof e);
    pthread_mutex_lock(&q->lock);
    if (made) q->idle[q->nidle++] = g;
    if (rc && k < q->bad) { q->bad = k; memcpy(q->err, e, sizeof q->err); }      /* the first piece that fails speaks, whichever thread was faster */
    pthread_mutex_unlock(&q->lock);
}
static inline int par_threads(const V5File *f) { return !f->mem || f->has_io ? 1 : threads_for(0); }      /* that pieces of this file can use */
/* what(handle, k, ctx) for all n pieces on t threads. The first error in their order is reported */
static inline int par_run(V5File *f, int t, uint64_t n, ParDo what, void *ctx, char *err, size_t errlen) {
    if (t > 1 && f->nkin < (uint32_t)THREADS_MOST) {
        V5File **q = (V5File **)realloc(f->kin, THREADS_MOST * sizeof *q);
        if (q) f->kin = q; else t = 1;
    }
    if (t <= 1 || n <= 1) { for (uint64_t k = 0; k < n; k++) if (what(f, k, ctx, err, errlen)) return -1; return 0; }
    V5File *idle[THREADS_MOST + 1];
    ParRun q = {.f = f, .what = what, .ctx = ctx, .lock = PTHREAD_MUTEX_INITIALIZER, .idle = idle, .bad = UINT64_MAX};
    for (uint32_t k = 0; k < f->nkin; k++) idle[q.nidle++] = f->kin[k];
    idle[q.nidle++] = f;
    w5_map(t, n, par_piece, &q);
    pthread_mutex_destroy(&q.lock);
    uint32_t m = 0;
    for (uint32_t k = 0; k < q.nidle; k++) if (idle[k] != f) { f->kin[m++] = idle[k]; f->reads += idle[k]->reads; f->read_bytes += idle[k]->read_bytes; idle[k]->reads = idle[k]->read_bytes = 0; }
    f->nkin = m;
    return q.bad == UINT64_MAX ? 0 : fail(err, errlen, "%s", q.err);
}
static int chunk_rows(V5File *f, uint32_t col, uint64_t r, uint64_t m, uint64_t w, uint8_t *out, char *err, size_t errlen) {      /* on this thread */
    v5f_Col *c = &f->cols[col];
    while (m) {
        uint64_t direct = 0;
        if (load_chunk(f, col, r, out, m, &direct, err, errlen)) return -1;
        if (direct) { out += direct * w; r += direct; m -= direct; continue; }
        uint64_t at = r - c->first, take = c->n - at < m ? c->n - at : m;
        if (w == 1 && take == 1) *out = c->data[at]; else memcpy(out, c->data + at * w, take * w);
        out += take * w; r += take; m -= take;
    }
    return 0;
}
typedef struct { uint32_t col; uint64_t start, count, step, w; uint8_t *out; } ParRead;
static int par_read_piece(V5File *f, uint64_t k, void *p, char *err, size_t errlen) {
    const ParRead *j = (const ParRead *)p;
    uint64_t a = k ? (j->start / j->step + k) * j->step : j->start, b = (j->start / j->step + k + 1) * j->step;
    if (b > j->start + j->count) b = j->start + j->count;
    return a >= b ? 0 : chunk_rows(f, j->col, a, b - a, j->w, j->out + (a - j->start) * j->w, err, errlen);
}
/* one long range of a column, in pieces on all threads. 1: not worth it or not possible here */
static inline int par_read(V5File *f, uint32_t col, uint64_t start, uint64_t count, uint64_t w, uint8_t *out, char *err, size_t errlen) {
    if (count < 2 || count < 2 * PAR_PIECE / w) return 1;
    const int t = par_threads(f);
    if (t < 2) return 1;
    const v5f_Part *p = &f->parts[f->cols[col].plist[0]];           /* pieces end where chunks do, or a chunk is unpacked twice */
    uint64_t step = p->flags & 2 || p->chunk > 40 ? 1 : 1ull << p->chunk;
    uint64_t many = PAR_PIECE / w / step + 1;
    if (count / (step * many) > 8ull * (uint64_t)t) many = count / (8ull * (uint64_t)t) / step + 1;
    step *= many;
    ParRead j = {col, start, count, step, w, out};
    const uint64_t n = (start + count - 1) / step - start / step + 1;
    return n < 2 ? 1 : par_run(f, t, n, par_read_piece, &j, err, errlen);
}
/* a column in runs (SPEC 19.19): the runs that these rows touch, then their places in parts, each place read once */
typedef struct { uint64_t from, n; } RunPlace;
static int run_place_cmp(const void *a, const void *b) { const RunPlace *x = (const RunPlace *)a, *y = (const RunPlace *)b; return x->from != y->from ? (x->from > y->from) - (x->from < y->from) : (x->n < y->n) - (x->n > y->n); }
static uint64_t *run_numbers(V5File *f, uint32_t col, char *err, size_t errlen) {
    const V5Col *c = &f->cols[col].c;
    const uint64_t zero = 0, n = c->rows, w = c->width;
    uint64_t *o = (uint64_t *)malloc(n * 8 + 8);
    if (!o) { fail(err, errlen, "out of memory"); return NULL; }
    if (n && v5_read(f, col, &zero, &n, 1, (uint8_t *)o, n * w, err, errlen)) { free(o); return NULL; }
    if (w == 4) for (uint64_t k = n; k--;) { uint32_t v; memcpy(&v, (uint8_t *)o + 4 * k, 4); o[k] = v; }
    return o;
}
static int runs_load(V5File *f, uint32_t col, char *err, size_t errlen) {
    v5f_Col *c = &f->cols[col];
    if (c->run) return 0;
    uint32_t kid[3] = {V5_NONE, V5_NONE, V5_NONE};
    for (uint32_t i = col + 1; i < f->nc; i++) if (f->cols[i].c.parent == col) { const int z = f->cols[i].c.role == 32 ? 0 : f->cols[i].c.role == 37 ? 1 : f->cols[i].c.role == 33 ? 2 : 3; if (z < 3) kid[z] = i; }
    if (kid[0] == V5_NONE || kid[1] == V5_NONE || kid[2] == V5_NONE) RFAIL("the column has no rows of its own");
    const V5Col *p = &f->cols[kid[0]].c, *a = &f->cols[kid[1]].c, *b = &f->cols[kid[2]].c;
    const uint64_t n = a->rows;
    if (!n || b->rows != n || p->width != c->c.width || !p->parts || !a->parts || !b->parts || (a->elem != 0x52 && a->elem != 0x53) || (b->elem != 0x52 && b->elem != 0x53) || a->rank || b->rank) RFAIL("bad runs of a column");
    uint64_t *x = run_numbers(f, kid[1], err, errlen), *y = x ? run_numbers(f, kid[2], err, errlen) : NULL;
    if (!y) { free(x); return -1; }
    int ok = !x[0];
    for (uint64_t k = 0; ok && k < n; k++) { const uint64_t e = k + 1 < n ? x[k + 1] : c->c.rows; ok = e > x[k] && e <= c->c.rows && y[k] <= p->rows && e - x[k] <= p->rows - y[k]; }
    if (!ok) { free(x); free(y); RFAIL("bad runs of a column"); }
    c->run = x; c->ref = y; c->nrun = n; c->parts_col = kid[0];
    return 0;
}
static int run_rows(V5File *f, uint32_t col, const uint64_t *start, const uint64_t *count, uint64_t n, uint8_t *out, uint64_t out_len, char *err, size_t errlen) {
    if (runs_load(f, col, err, errlen)) return -1;
    const v5f_Col *q = &f->cols[col];
    const uint64_t w = q->c.width, rows = q->c.rows;
    uint64_t m = 0, cap = n + 16, u = 0, sum = 0;
    int rc = -1;
    RunPlace *want = (RunPlace *)malloc(cap * sizeof *want), *s = NULL;
    uint64_t *at_ = NULL; uint8_t *got = NULL;
    for (uint64_t j = 0; want && j < n; j++) {
        uint64_t at = start[j], left = count[j], lo = 0, hi = q->nrun;
        if (at > rows || left > rows - at) { fail(err, errlen, "rows out of range"); goto done; }
        if (left > out_len / w) { fail(err, errlen, "the output is too small"); goto done; }
        out_len -= left * w;
        while (hi - lo > 1) { const uint64_t mid = lo + (hi - lo) / 2; if (q->run[mid] <= at) lo = mid; else hi = mid; }
        for (; left; lo++) {
            const uint64_t end = lo + 1 < q->nrun ? q->run[lo + 1] : rows, take = end - at < left ? end - at : left;
            if (m == cap) { RunPlace *z = (RunPlace *)realloc(want, 2 * cap * sizeof *z); if (!z) goto memory; want = z; cap *= 2; }
            want[m++] = (RunPlace){q->ref[lo] + (at - q->run[lo]), take};
            at += take; left -= take;
        }
    }
    if (m == 1) { rc = v5_read(f, q->parts_col, &want[0].from, &want[0].n, 1, out, want[0].n * w, err, errlen); goto done; }
    s = want ? (RunPlace *)malloc((m + 1) * sizeof *s) : NULL;
    if (!s) goto memory;
    memcpy(s, want, m * sizeof *s);
    qsort(s, m, sizeof *s, run_place_cmp);
    for (uint64_t k = 0; k < m; k++) {
        if (u && s[k].from <= s[u - 1].from + s[u - 1].n) { const uint64_t e = s[k].from + s[k].n, had = s[u - 1].from + s[u - 1].n; if (e > had) s[u - 1].n = e - s[u - 1].from; }
        else s[u++] = s[k];
    }
    if (!(at_ = (uint64_t *)malloc((3 * u + 1) * 8))) goto memory;
    for (uint64_t k = 0; k < u; k++) { at_[k] = s[k].from; at_[u + k] = s[k].n; at_[2 * u + k] = sum; sum += s[k].n; }
    if (!(got = (uint8_t *)malloc(sum * w + 8))) goto memory;
    if (v5_read(f, q->parts_col, at_, at_ + u, u, got, sum * w, err, errlen)) goto done;
    for (uint64_t k = 0; k < m; k++) {
        uint64_t lo = 0, hi = u;
        while (hi - lo > 1) { const uint64_t mid = lo + (hi - lo) / 2; if (at_[mid] <= want[k].from) lo = mid; else hi = mid; }
        memcpy(out, got + (at_[2 * u + lo] + want[k].from - at_[lo]) * w, want[k].n * w);
        out += want[k].n * w;
    }
    rc = 0;
    goto done;
memory:
    fail(err, errlen, "out of memory");
done:
    free(want); free(s); free(at_); free(got);
    return rc;
}
int v5_read(V5File *f, uint32_t col, const uint64_t *start, const uint64_t *count, uint64_t n, uint8_t *out, uint64_t out_len, char *err, size_t errlen) {
    if (col >= f->nc) RFAIL("no such column");
    v5f_Col *c = &f->cols[col];
    uint64_t w = c->c.width, rows = c->c.rows;
    if (w && rows && !c->c.parts) return run_rows(f, col, start, count, n, out, out_len, err, errlen);
    if (!w) RFAIL("the column has no rows of its own");
    for (uint64_t k = 0; k < n; k++) {
        uint64_t r = start[k], m = count[k];
        if (r > rows || m > rows - r) RFAIL("rows out of range");
        if (m > out_len / w) RFAIL("the output is too small");
        out_len -= m * w;
        int par = par_read(f, col, r, m, w, out, err, errlen);
        if (par < 0) return -1;
        if (!par) { out += m * w; continue; }
        if (chunk_rows(f, col, r, m, w, out, err, errlen)) return -1;
        out += m * w;
    }
    return out_len ? fail(err, errlen, "the output is too large") : 0;
}

/* where the items of a row lie: the end before it and its own end */
static inline int span_of(V5File *f, uint32_t ends, uint64_t row, uint64_t most, uint64_t *at, uint64_t *n, char *err, size_t errlen) {
    uint8_t b[16]; uint64_t first = row ? row - 1 : 0, two = row ? 2 : 1;
    if (ends >= f->nc || f->cols[ends].c.width != 8) RFAIL("bad ends column");
    if (v5_read(f, ends, &first, &two, 1, b, 8 * two, err, errlen)) return -1;
    uint64_t a = row ? r64(b) : 0, e = r64(b + 8 * (two - 1));
    if (a > e || e > most) RFAIL("bad ends column");
    *at = a; *n = e - a;
    return 0;
}
/* the values of one row of several lists, in one call. Each takes 4 numbers (V5_NONE: not there): ends of the list, then for texts their index and their ends, then the column
   of the values. out, per list: how many u32, for texts their lengths u32 each, the values. -> bytes, -1 on error, -2 when cap is too small */
int64_t v5_lists(V5File *f, const uint32_t *what, uint32_t n, uint64_t row, uint8_t *out, uint64_t cap, char *err, size_t errlen) {
    uint64_t o = 0;
    for (uint32_t k = 0; k < n; k++, what += 4) {
        uint32_t ends = what[0], index = what[1], tends = what[2], units = what[3];
        uint64_t at = row, m = 1;
        if (units >= f->nc || (tends != V5_NONE && tends >= f->nc) || (index != V5_NONE && (index >= f->nc || tends == V5_NONE))) { fail(err, errlen, "no such column"); return -1; }
        const V5Col *u = &f->cols[units].c, *first = index != V5_NONE ? &f->cols[index].c : tends != V5_NONE ? &f->cols[tends].c : u;
        if (ends != V5_NONE && span_of(f, ends, row, first->rows, &at, &m, err, errlen)) return -1;
        if (cap - o < 4) return -2;
        if (m > (cap - o - 4) / 4) return -2;
        wn(out + o, m, 4); o += 4;
        if (tends == V5_NONE) {
            if (!u->width || m > (cap - o) / u->width) return -2;
            if (m && v5_read(f, units, &at, &m, 1, out + o, m * u->width, err, errlen)) return -1;
            o += m * u->width;
            continue;
        }
        uint8_t *len = out + o; o += 4 * m;
        if (u->width != 1) { fail(err, errlen, "bad text column"); return -1; }
        for (uint64_t j = 0; j < m; j++) {
            uint64_t id = at + j, one = 1, a = 0, l = 0; uint8_t b[8] = {0};
            if (index != V5_NONE) {
                if (first->width > 4) { fail(err, errlen, "bad index column"); return -1; }
                if (v5_read(f, index, &id, &one, 1, b, first->width, err, errlen)) return -1;
                id = v5f_r32(b);
                if (id >= f->cols[tends].c.rows) { fail(err, errlen, "an index is out of range"); return -1; }
            }
            if (span_of(f, tends, id, u->rows, &a, &l, err, errlen)) return -1;
            if (l > cap - o) return -2;
            wn(len + 4 * j, l, 4);
            if (l && v5_read(f, units, &a, &l, 1, out + o, l, err, errlen)) return -1;
            o += l;
        }
    }
    return (int64_t)o;
}

/* ------------------------------------------------------------------ open */

static inline uint32_t v5f_widen(uint64_t v, unsigned w) {                   /* the stored dtype code -> code, or 0 */
    if (w == 1) return (uint32_t)v;
    if (w == 2) return v & 0x0FF0 ? 0 : (uint32_t)((v >> 12) << 4 | (v & 15));
    if (v >> 32) return 0;
    if (v >= 0xC0004000u && v <= 0xC0004012u) return (uint32_t)v;
    return v & 0x0FFFFFF0 ? 0 : (uint32_t)((v >> 28) << 4 | (v & 15));
}

/* part 5: "PTH5", nodes, events, bytes of names; 16 bytes per node, 32 per event, the names in the order of their use */
/* the table of a file with a table list that has this id, or NULL */
static const V5Table *tab_with(const V5File *f, uint32_t id) {
    uint32_t a = 0, z = f->ntab;
    while (a < z) { const uint32_t m = a + (z - a) / 2; if (f->tabs[m].id < id) a = m + 1; else z = m; }
    return a < f->ntab && f->tabs[a].id == id ? &f->tabs[a] : NULL;
}
static inline int check_tree(V5File *f, const uint8_t *p, uint64_t len, char *err, size_t errlen) {
    uint64_t n = len < 16 ? 0 : v5f_r32(p + 4), e = len < 16 ? 0 : v5f_r32(p + 8), heap = len < 16 ? 0 : v5f_r32(p + 12), at = 0, found = 0, want = 0;
    if (len < 16 || memcmp(p, "PTH5", 4) || len != 16 + 16 * n + 32 * e + heap) RFAIL("bad path tree");
    uint32_t *root = (uint32_t *)malloc(4 * n + 4); uint8_t *seen = (uint8_t *)calloc(f->nc, 1);
    int ok = root && seen;
    for (uint64_t k = 0; ok && k < n; k++) {
        const uint8_t *x = p + 16 + 16 * k; uint32_t up = v5f_r32(x), col = v5f_r32(x + 4), nl = v5f_r16(x + 12); uint8_t kind = x[14];
        ok = kind <= 2 && !x[15] && v5f_r32(x + 8) == at && (kind == 1) == (nl != 0) && (kind == 0 ? up == V5_NONE : up < k && p[16 + 16 * (uint64_t)up + 14] != 2) && (kind == 1 ? col == V5_NONE : col < f->nc && !seen[col]);
        if (!ok) break;
        at += nl;
        root[k] = kind ? root[up] : col;
        if (kind == 1) continue;
        const V5Col *c = &f->cols[col].c;
        seen[col] = 1;
        ok = kind ? c->role == 6 && c->parent == root[k] : c->dtype == 0xEA || c->dtype == 0xEB;
        found += kind == 2;
    }
    for (uint32_t i = 0; i < f->nc; i++) want += f->cols[i].c.role == 6;
    ok = ok && found == want;
    for (uint64_t k = 0, last = 1; ok && k < e; k++) {
        const uint8_t *x = p + 16 + 16 * n + 32 * k;
        ok = v5f_r32(x) >= last && x[4] >= 1 && x[4] <= 3 && (f->ntab ? tab_with(f, (uint32_t)rn(x + 5, 3)) != NULL : zero(x + 5, 3)) && v5f_r32(x + 24) == at && v5f_r32(x + 28);
        last = v5f_r32(x); at += v5f_r32(x + 28);
    }
    free(root); free(seen);
    if (!ok || at != heap) RFAIL("bad path tree");
    return 0;
}
/* part 6: "XTN5", records, bytes of names and data, 0; 24 bytes per record, then name and data of every record */
static inline int check_records(V5File *f, const uint8_t *p, uint64_t len, int knows, char *err, size_t errlen) {
    uint64_t n = len < 16 ? 0 : v5f_r32(p + 4), at = 0;
    if (len < 16 || memcmp(p, "XTN5", 4) || !n || v5f_r32(p + 12) || len != 16 + 24 * n + (uint64_t)v5f_r32(p + 8)) RFAIL("bad extension records");
    const uint8_t *heap = p + 16 + 24 * n;
    for (uint64_t k = 0; k < n; k++) {
        const uint8_t *x = p + 16 + 24 * k; uint32_t col = v5f_r32(x), flags = v5f_r32(x + 4), nl = v5f_r32(x + 12), dl = v5f_r32(x + 20);
        const int of_table = f->ntab && flags & 4;                    /* a record for a whole table: its id stands in place of the column. A file with a table list has no records for the file */
        if (of_table ? !tab_with(f, col) : col == V5_NONE ? f->ntab != 0 : col >= f->nc || f->cols[col].c.parent != V5_NONE || f->cols[col].c.role) RFAIL("bad extension records");
        if ((flags & ~(of_table ? 4u : 0u)) > 3 || !nl || nl > 255 || v5f_r32(x + 8) != at || v5f_r32(x + 16) != at + nl || at + nl + dl > v5f_r32(p + 8)) RFAIL("bad extension records");
        if (flags & 1 && !knows) RFAIL("the file needs the extension \"%.*s\", which this reader does not know", (int)nl, (const char *)heap + at);
        at += (uint64_t)nl + dl;
    }
    if (at != v5f_r32(p + 8)) RFAIL("bad extension records");
    return 0;
}

/* a partition id or a version id that is whole and of this kind (vcol.h) */
static int hdr_id_ok(const uint8_t id[VCOL_PART_ID_LEN], int kind) { return id[24] == kind && id[25] == 1 && (SUMS_OFF || crc_of(0, id, 28) == v5f_r32(id + 28)); }

static __thread const uint8_t *hdr_lax;                              /* hdr_mend: this prefix (and block) instead of the damaged one of the file; what it says about the content is not compared */
/* The prefix, whose digest is right, against the image behind it. NULL, or what is wrong */
static const char *hdr_judge(const V5File *f, const uint8_t *all) {
    uint8_t bits[VCOL_TYPES_LEN];
    const uint8_t *b = f->fixed;
    if (hdr_grows(all) && hdr_size_wrong(all, 0)) return "bad header: a file that grows gives no size";
    if (hdr_vague(all)) {
        if (!zero(all + VCOL_OFF_ROWS, 16) || !zero(all + VCOL_OFF_META_SHA, 64) || (hdr_enc(all) && !zero(all + VCOL_OFF_TYPES, VCOL_TYPES_LEN))) return "bad header: values that do not belong there";
    } else {
        if (hdr_g64(all + VCOL_OFF_ROWS) != f->rows) return "bad header: the number of rows";
        if (memcmp(all + VCOL_OFF_META_SHA, b + VCOL_B_META_SHA, 32) || memcmp(all + VCOL_OFF_DATA_SHA, b + VCOL_B_DATA_SHA, 32)) return "bad header: the digests of prefix and image differ";
    }
    if (hdr_enc(all)) return NULL;
    memset(bits, 0, sizeof bits);
    uint64_t seen = 0;
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5Col *c = &f->cols[i].c;
        hdr_type_col(bits, c->role, c->dtype, c->extra_len - 4u * c->rank);
        seen += c->parent == V5_NONE && !c->role;
    }
    if (!hdr_types_in(bits, all + VCOL_OFF_TYPES)) return "a type is in the file that its header does not name";
    return !hdr_vague(all) && hdr_g64(all + VCOL_OFF_COLS) != seen ? "bad header: the number of columns" : NULL;
}

/* The table list (tl, whole in the header, ids of tw bytes) and the names of the tables at the start of metadata part 1. SPEC 19.2.3. The row spaces are known already.
 * *used: how many bytes of the part the names take */
static int read_tables(V5File *f, const uint8_t *tl, unsigned tw, const uint8_t *nm, uint64_t len, uint64_t *used, char *err, size_t errlen) {
    const uint32_t n = v5f_r32(tl + 4), next = v5f_r32(tl + 8);
    uint64_t at = 4, rows = 0;
    uint32_t first = 0, roots = 0;
    const uint8_t *x = tl + 12;
    if (!(f->tabs = (V5Table *)calloc(n, sizeof *f->tabs)) || !(f->tab_of = (uint32_t *)malloc(4ull * f->ns))) RFAIL("out of memory");
    if (len < 8 || memcmp(nm, "TNM5", 4)) RFAIL("bad table names");
    f->ntab = n; f->tab_next = next;
    W5Map names; w5map_init(&names);
    const char *bad = NULL;
    for (uint32_t k = 0; k < n && !bad; k++, x += tw + 20) {
        V5Table *t = &f->tabs[k];
        int added = 1;
        t->id = (uint32_t)rn(x, tw); t->name_len = v5f_r16(x + tw); t->content = x[tw + 2]; t->space = v5f_r32(x + tw + 4); t->ncols = v5f_r32(x + tw + 8); t->rows = r64(x + tw + 12);
        t->cluster = t->order = V5_NONE; t->first = first;
        if ((k && t->id <= t[-1].id) || t->id >= next || t->id > V5_TABLES_MOST || x[tw + 3] || t->content > 3) { bad = "bad table list"; break; }
        if (!t->ncols || t->ncols > f->nc - first) { bad = "a table without columns, or with more than there are"; break; }
        while (roots < f->ns && v5f_r32(f->spaces + 24ull * roots + 4) != V5_NONE) roots++;      /* the tables have the spaces that nothing stands above, one each and in their order */
        if (roots == f->ns || t->space != roots || r64(f->spaces + 24ull * roots + 8) != t->rows) { bad = "a table without its row space"; break; }
        roots++; first += t->ncols; rows += t->rows;
        if (!t->name_len || t->name_len > V5_TABLE_NAME || at + tw + t->name_len + 4 > len || rn(nm + at, tw) != t->id) { bad = "bad table names"; break; }
        t->name = nm + at + tw; at += tw + t->name_len;
        for (uint32_t q = 0; q < t->name_len; q++) if (t->name[q] < 32 || t->name[q] == 127) bad = "bad table names";
        w5map_put(&names, t->name, t->name_len, &added);
        if (!added) bad = "two tables have the same name";
    }
    w5map_free(&names);
    if (bad) RFAIL("%s", bad);
    if (first != f->nc || rows != f->rows || rows > 1ull << 48) RFAIL("the table list does not have every column and row");
    if (memcmp(nm + at, "tnm5", 4)) RFAIL("bad table names");
    *used = at + 4;
    for (uint32_t s = 0, q = 0; s < f->ns; s++) { const uint32_t up_s = v5f_r32(f->spaces + 24ull * s + 4); if (up_s != V5_NONE) f->tab_of[s] = f->tab_of[up_s]; else if (q == n) RFAIL("a row space without a table"); else f->tab_of[s] = q++; }
    return 0;
}

static inline V5File *open_common(V5File *f, int profile, char *err, size_t errlen) {
    uint8_t ft[FOOT], dg[32];
    int knows = profile > 0 && profile & V5_KNOWS;
    if (knows) profile &= ~V5_KNOWS;
    if (profile > 0 && profile & V5_UNIFORM) { f->uniform = 1; profile &= ~V5_UNIFORM; }
    f->profile = profile; f->cluster = f->order = V5_NONE; f->ra_win = 256ull << 10;
    uint64_t len = f->len;
    if (profile < 0 || profile > 2) FAIL("profile must be 0, 1 or 2");
    if (len < VCOL_HDR_LEAST + FOOT || src_read(f, len - FOOT, FOOT, ft)) FAIL("truncated file");
    if (memcmp(ft + 64, "FLCVFCLV", 8) || memcmp(ft, "VCLF", 4)) FAIL("bad footer");
    if (!SUMS_OFF && crc_of(0, ft, 60) != v5f_r32(ft + 60)) FAIL("footer CRC mismatch");
    if ((v5f_r16(ft + 4) != 5 && v5f_r16(ft + 4) != 6) || v5f_r16(ft + 6)) FAIL("not a version 5 or 6 file");
    f->ver = ft[4];
    uint64_t hlen = r64(ft + 16), dstart = r64(ft + 24), dend = r64(ft + 32), moff = r64(ft + 40), mlen = r64(ft + 48);
    if (r64(ft + 8) != len || hlen % 8 || hlen < VCOL_HDR_LEAST || hlen > MAX_HEAD || dstart < hlen + FOOT || dstart % 64 || dstart - hlen - FOOT > MAX_META || dend != moff || dend < dstart || moff % 8 ||
        moff > len - FOOT || mlen != len - FOOT - moff || mlen < 40 || mlen % 8 || mlen > MAX_META) FAIL("bad extents");
    f->hlen = hlen; f->dstart = dstart; f->moff = moff; f->mlen = mlen;
    f->head = (uint8_t *)malloc(dstart); f->master = (uint8_t *)malloc(mlen); f->dctx = dctx_take();
    if (!f->head || !f->master || !f->dctx) FAIL("out of memory");
    if (src_read(f, 0, dstart, f->head) || src_read(f, moff, mlen, f->master)) FAIL("%s", cannot(f));
    if (hdr_lax) memcpy(f->head, hdr_lax, vcol_hdr_at(hdr_lax));
    const uint8_t *all = f->head, *m = f->master;
    { const char *no = vcol_hdr_wrong(all); if (no) FAIL("%s", no); }
    if (hdr_enc(all) == VCOL_F_ENC_ALL) FAIL("the file is encrypted");
    if (all[VCOL_OFF_FLAGS] & (VCOL_F_DB | VCOL_F_LOG)) FAIL("bad header: a database file or a log has no image at its start");
    const uint32_t more = vcol_hdr_more(all);
    if (more && (f->base || hlen < VCOL_HDR_LEAST + more)) FAIL("bad header");      /* only the image at the start of a file is that of a partition file or of a version */
    { const char *no = hdr_ident_wrong(all); if (no) FAIL("%s", no); }
    if (vcol_hdr_placed(all) && !hdr_id_ok(all + vcol_hdr_id_at(all), VCOL_KIND_IMAGE)) FAIL("damaged partition id or version id");
    f->fixed = all + vcol_hdr_at(all);
    if (r64(f->fixed + VCOL_B_LEN) != len || r64(f->fixed + VCOL_B_HLEN) != hlen) FAIL("bad header");
    const uint32_t before = vcol_hdr_at(all) - (192 - VCOL_B_BODY);
    const uint8_t *h = all + before;                              /* the fixed body begins at h + 192 and the tables at h + FIXED_HDR; hlen counts from the start of the image */
    const uint64_t hl = hlen - before;
    if (memcmp(h + hl, ft, FOOT) != 0) FAIL("leading footer mismatch");
    for (int k = 0; !SUMS_OFF && !hdr_lax; k++) {                    /* who changes the prefix writes it in one go, but does not wait for readers: what was half of it is read again */
        hdr_digest(all, hdr_short(all) ? vcol_hdr_at(all) : hlen, dg);
        if (!memcmp(dg, all + VCOL_OFF_HDR_SHA, 32)) break;
        if (k == 20 || f->owned || f->base) FAIL("header digest mismatch");
        if (k) v9_sleep_ms(1);
        if (src_read(f, 0, VCOL_HDR_PREFIX_LEN, f->head)) FAIL("%s", cannot(f));
        const char *no = vcol_hdr_wrong(all);
        if (no || vcol_hdr_more(all) != more || hdr_enc(all) == VCOL_F_ENC_ALL) FAIL("%s", no ? no : "header digest mismatch");
    }
    if (!SUMS_OFF) {
        v9_sha256(m, mlen, dg); if (memcmp(dg, h + 312, 32) || crc_of(0, m, mlen) != v5f_r32(ft + 56)) FAIL("master digest mismatch");
        v9_sha256(h + hl + FOOT, dstart - hlen - FOOT, dg); if (memcmp(dg, h + 280, 32)) FAIL("metadata digest mismatch");
    }
    uint64_t nc = r64(h + 192);
    f->rows = r64(h + 200); f->content = h[210];
    unsigned magic = h[208], iw = 1u << (magic >> 2 & 3), nw = 1u << (magic >> 4 & 3), dw = 1u << (magic >> 6), pw = 1u << (h[209] & 3), e = iw + nw + dw;
    uint64_t cb = v5f_r32(h + 212), pb = v5f_r32(h + 216), np = v5f_r32(h + 220);
    if (!nc || nc > (1u << 20) || (magic & 3) != 2 || h[209] >> 2 || h[210] > 3 || h[211] < 1 || h[211] > 9 || h[225] != 0x5C || h[224] || h[261] > 1 || h[262] > (h[261] ? 2 : 0) || h[263] || r64(h + 264) != hlen || r64(h + 272) != dstart - hlen - FOOT) FAIL("bad header");
    const uint8_t *tl = h + FIXED_HDR;                            /* the table list, tb bytes, in front of the column table */
    const unsigned tw = h[261] ? 1u << h[262] : 0;                /* bytes of a table id */
    uint64_t tb = 0;
    if (h[261]) {
        if (hl - FIXED_HDR < 16 || memcmp(tl, "TTB5", 4) || !v5f_r32(tl + 4) || v5f_r32(tl + 4) > nc || f->content) FAIL("bad table list");
        tb = 16 + (uint64_t)v5f_r32(tl + 4) * (tw + 20);
        if (tb > hl - FIXED_HDR || memcmp(tl + tb - 4, "ttb5", 4)) FAIL("bad table list");
    }
    e += tw;
    const uint64_t rest_h = hl - FIXED_HDR - tb;
    if (cb != nc * e + 8 || np > nc * 65536 || cb > rest_h || nc > rest_h - cb || pb < 8 || pb > rest_h - cb - nc) FAIL("bad header");
    const uint8_t *ct = tl + tb, *stg = ct + cb, *pt = stg + nc, *pend = pt + pb;
    if (memcmp(ct, "CTB5", 4) || memcmp(ct + cb - 4, "ctb5", 4) || memcmp(pt, "PTB5", 4) || memcmp(pend - 4, "ptb5", 4)) FAIL("bad table markers");
    if (hl != up((uint64_t)(pend - h), 8) || !zero(pend, (uint64_t)(h + hl - pend))) FAIL("bad header length");
    f->nc = (uint32_t)nc;
    if (!(f->cols = (v5f_Col *)calloc(nc, sizeof *f->cols))) FAIL("out of memory");

    /* metadata (immediately after the leading footer at hlen) */
    const uint8_t *md = h + hl + FOOT; uint64_t ml = dstart - hlen - FOOT, pos;
    if (ml < 16 || memcmp(md, "META", 4) || v5f_r16(md + 4) != 2 || v5f_r32(md + 12)) FAIL("bad metadata");
    uint32_t nparts = v5f_r16(md + 6), last = 0; const uint8_t *part[7] = {0}; uint64_t plen[7] = {0};
    if (nparts < 3 || nparts > 6 || (pos = 16 + 32ull * nparts) > ml) FAIL("bad metadata");
    if (!SUMS_OFF && crc_of(crc_of(0, md, 8), md + 16, pos - 16) != v5f_r32(md + 8)) FAIL("metadata CRC mismatch");
    for (uint32_t k = 0; k < nparts; k++) {
        const uint8_t *d = md + 16 + 32 * k; uint32_t id = v5f_r32(d); uint64_t o = r64(d + 8), l = r64(d + 16);
        if (id <= last || id > 6 || v5f_r32(d + 4) || v5f_r32(d + 28) || o != pos || l > ml - o) FAIL("bad metadata directory");
        if (!SUMS_OFF && crc_of(0, md + o, l) != v5f_r32(d + 24)) FAIL("metadata CRC mismatch");
        part[id] = md + o; plen[id] = l; last = id;
        pos = up(o + l, 8);
        if (pos > ml || !zero(md + o + l, pos - o - l)) FAIL("bad metadata padding");
    }
    if (!part[1] || !part[2] || !part[3] || ml - pos > 63 || !zero(md + pos, ml - pos)) FAIL("missing or unknown metadata part");
    if (plen[3] % 24 || !plen[3] || plen[3] / 24 > nc) FAIL("bad row spaces");
    f->spaces = part[3]; f->ns = (uint32_t)(plen[3] / 24);
    for (uint32_t s = 0; s < f->ns; s++) {
        const uint8_t *x = part[3] + 24ull * s; uint32_t parent = v5f_r32(x + 4), ends = v5f_r32(x + 16);
        if (v5f_r32(x) != s || v5f_r32(x + 20) || (parent == V5_NONE ? (s && !tb) || (!tb && r64(x + 8) != f->rows) || ends != V5_NONE : parent >= s) || (ends != V5_NONE && ends >= nc) || r64(x + 8) > (1ull << 48)) FAIL("bad row space");
    }
    const uint8_t *nm = part[1], *ne = nm + plen[1];
    if (tb) {
        uint64_t used_n = 0;
        if (read_tables(f, tl, tw, nm, plen[1], &used_n, err, errlen)) goto bad;
        nm += used_n;
    }
    if (ne - nm < 8 || memcmp(nm, "CNM5", 4) || memcmp(ne - 4, "cnm5", 4)) FAIL("bad names");
    nm += 4; ne -= 4;
    if (plen[2] < 40 * nc) FAIL("bad column metadata");
    uint8_t any = 0;
    for (uint32_t i = 0; i < nc; i++) {
        V5Col *c = &f->cols[i].c; const uint8_t *t = ct + 4 + (uint64_t)i * e + tw, *x = part[2] + 40ull * i;
        uint64_t l = rn(t + iw, nw);
        c->dtype = v5f_widen(rn(t + iw + nw, dw), dw);
        if (rn(t, iw) != i || !dtype_ok(c->dtype) || !l || l > 65535 || (uint64_t)(ne - nm) < iw + l || rn(nm, iw) != i) FAIL("bad column entry");
        c->name = nm + iw; c->name_len = (uint32_t)l; nm += iw + l;
        c->parent = v5f_r32(x + 4); c->space = v5f_r32(x + 8); c->elem = v5f_r32(x + 12); c->role = x[16]; c->rank = x[17]; c->quality = x[18]; c->order = x[19];
        uint32_t qt = v5f_r32(x + 20); memcpy(&c->target, &qt, 4);
        c->nulls = r64(x + 24); c->stages = stg[i]; any |= stg[i];
        uint64_t xo = v5f_r32(x + 32), xl = v5f_r32(x + 36);
        if (v5f_r32(x) != i || (c->parent != V5_NONE && c->parent >= i) || c->space >= f->ns || (c->elem && !elem_size(c->elem)) || (c->role > 33 && c->role != 37 && (c->role < 47 || c->role > 80)) || c->rank > 8 || c->quality > 5 || c->order > 2 ||
            xo > plen[2] || xl > plen[2] - xo || (xl && xo < 40 * nc) || xl < 4ull * c->rank) FAIL("bad column metadata of column %u", i);
        if ((c->dtype == 0x90 || c->dtype == 0x99 || c->dtype == 0xEA || c->dtype == 0xEB || c->dtype == 0xF1 || c->dtype == 0xF3) && c->elem) FAIL("a text column with numbers of its own");
        c->extra = part[2] + xo; c->extra_len = (uint32_t)xl;
        c->rows = r64(part[3] + 24ull * c->space + 8);
        if (c->nulls > c->rows) FAIL("bad null count");
        if (tb) {                                                 /* it names the table at whose row space its own ends, as the column above it and the ends of its space do */
            const uint32_t q = f->tab_of[c->space], id = (uint32_t)rn(t - tw, tw);
            if (f->tabs[q].id != id || i < f->tabs[q].first || i - f->tabs[q].first >= f->tabs[q].ncols || (c->parent != V5_NONE && c->parent < f->tabs[q].first)) FAIL("column %u is not in the table that it names", i);
        }
        uint64_t w = elem_size(c->elem);
        for (unsigned k = 0; k < c->rank; k++) { uint64_t d = v5f_r32(c->extra + 4 * k); if (w && d && d > (1ull << 40) / w) FAIL("a row is too large"); w *= d; }
        c->width = w;
    }
    for (uint32_t s = 0; tb && s < f->ns; s++) {
        const uint32_t ends = v5f_r32(part[3] + 24ull * s + 16);
        if (ends != V5_NONE && f->tab_of[f->cols[ends].c.space] != f->tab_of[s]) FAIL("bad row space");
    }
    if (nm != ne || any != h[260]) FAIL("bad names or stage flags");
    { const char *no = hdr_lax ? NULL : hdr_judge(f, all); if (no) FAIL("%s", no); }
    if (part[4]) {
        if (tb && (!plen[4] || plen[4] % 8)) FAIL("bad row metadata");
        for (uint64_t k = 0, last_t = 0; tb && k < plen[4]; k += 8) {      /* one entry for every table that is sorted, in the order of the list */
            const uint32_t by = v5f_r32(part[4] + k), o = v5f_r32(part[4] + k + 4);
            if (by >= nc || o >= nc || f->cols[o].c.role != 9 || f->cols[o].c.width != 8) FAIL("bad row metadata");
            const uint32_t q = f->tab_of[f->cols[o].c.space];
            if (q < last_t || f->cols[o].c.space != f->tabs[q].space || f->cols[by].c.space != f->tabs[q].space) FAIL("bad row metadata");
            f->tabs[q].cluster = by; f->tabs[q].order = o; last_t = q + 1ull;
        }
        if (!tb) {
        if (plen[4] != 8) FAIL("bad row metadata");
        f->cluster = v5f_r32(part[4]); f->order = v5f_r32(part[4] + 4);
        if (f->cluster >= nc || f->order >= nc || f->cols[f->order].c.role != 9 || f->cols[f->order].c.width != 8 || f->cols[f->order].c.space) FAIL("bad row metadata");
        }
    }

    if (part[5] && check_tree(f, part[5], plen[5], err, errlen)) goto bad;
    if (part[6] && check_records(f, part[6], plen[6], knows, err, errlen)) goto bad;
    for (int k = 0; k < 2; k++) { f->extra[k] = part[5 + k]; f->extra_len[k] = plen[5 + k]; }

    /* partition table and master table */
    f->np = (uint32_t)np;
    uint64_t nmod = v5f_r32(m + 8);
    if (memcmp(m, "MST5", 4) || v5f_r32(m + 4) != np || nmod > 65536 || mlen != up(32 + 80 * np + 64 * nmod + 4, 8) || memcmp(m + 32 + 80 * np + 64 * nmod, "mst5", 4) ||
        !zero(m + 36 + 80 * np + 64 * nmod, mlen - 36 - 80 * np - 64 * nmod)) FAIL("bad master table");
    f->nm = (uint32_t)nmod;
    if (!(f->parts = (v5f_Part *)calloc(np ? np : 1, sizeof *f->parts)) || !(f->models = (v5f_Model *)calloc(nmod ? nmod : 1, sizeof *f->models)) || !(f->clist = (uint32_t *)malloc(pb * 4 + 4))) FAIL("out of memory");
    const uint8_t *p = pt + 4, *stop = pend - 4; uint64_t nlist = 0, at = dstart, nprogs = 0, refs = 0;
    unsigned most = 1;
    for (uint32_t i = 0; i < np; i++) {
        v5f_Part *q = &f->parts[i]; const uint8_t *x = m + 32 + 80ull * i;
        if ((uint64_t)(stop - p) < pw + 19 + iw || rn(p, pw) != i) FAIL("bad partition entry");
        p += pw; q->first = r64(p); q->rows = r64(p + 8); q->chunk = p[16]; q->grain = p[17]; q->levels = p[18]; p += 19;
        uint64_t n = rn(p, iw); p += iw;
        if (!n) {
            if ((uint64_t)(stop - p) < pw || (n = rn(p, pw)) >= i) FAIL("bad partition entry");
            p += pw; q->cols = f->parts[n].cols; q->ncols = f->parts[n].ncols;
        } else {
            if (n > 255 || (uint64_t)(stop - p) < n * iw) FAIL("bad partition entry");
            q->cols = f->clist + nlist; q->ncols = (uint32_t)n;
            for (uint64_t k = 0; k < n; k++, p += iw) {
                uint32_t c = (uint32_t)rn(p, iw);
                if (c >= nc || (k && (c <= q->cols[k - 1] || f->cols[c].c.space != f->cols[q->cols[0]].c.space))) FAIL("bad partition entry");
                f->clist[nlist++] = c;
            }
        }
        for (uint32_t k = 0; k < q->ncols; k++) f->cols[q->cols[k]].c.parts++;
        refs += q->ncols;
        if (!q->rows || q->rows >= (1ull << 32) || q->chunk > 31 || (q->grain && (q->grain < 8 || q->grain > 16 || q->chunk)) || q->levels < 2 || q->levels > 5) FAIL("bad partition entry");
        q->off = r64(x); q->len = r64(x + 8); q->nchunks = v5f_r32(x + 16); q->ow = x[20] & 15; q->su = x[20] >> 4; q->flags = f->ver > 5 ? x[21] & 7 : x[21]; q->group = f->ver > 5 ? x[21] >> 3 : 0; q->nprog = v5f_r16(x + 22);
        uint64_t lv = v5f_r32(x + 28), rm = v5f_r32(x + 32), ctb = v5f_r32(x + 36);
        q->blobs = r64(x + 40); q->rowmap = rm; q->table = ctb;
        uint64_t grains = (q->rows + (1ull << q->grain) - 1) >> q->grain;
        if (q->off != at || q->len % 64 || q->len > dend - at || !q->nchunks || q->ow < 1 || q->ow > 4 || (q->su && q->su != 6) || q->flags > 7 || (q->group && dig_groups(q->nchunks, q->group - 1u) < 2) || !q->nprog || q->nprog > 256 ||
            !(q->flags & 1) != (q->nprog == 1) || !(q->flags & 2) != !q->grain || (q->grain ? q->nchunks > grains : q->nchunks != ((q->rows - 1) >> q->chunk) + 1)) FAIL("bad partition record");
        unsigned levels = 2;
        while (levels < 5 && nodes_at(q->nchunks, levels) > 1) levels++;
        if (q->levels != levels) FAIL("bad number of levels");
        if (levels > most) most = levels;
        uint64_t sect = 0;
        if (q->flags & 4) { sect = 8 + up(4ull * q->ncols, 8); for (unsigned k = 1; k < levels; k++) sect += 16ull * q->ncols * nodes_at(q->nchunks, k); }
        q->sect = sect;
        uint64_t rml = q->grain ? up((grains + 255) / 256 * 260, 8) : 0, full = q->nchunks / 256, rest = q->nchunks % 256;
        uint64_t tl = full * node_size(q) + (rest ? 8 + rest * (q->ow + (q->flags & 1u)) : 0);
        if (lv || rm != sect || ctb != rm + rml || q->blobs != up(ctb + tl, 64) || q->blobs > q->len) FAIL("bad partition record");
        at += q->len; nprogs += q->nprog;
        if (refs > (1u << 26) || nprogs > (1u << 22)) FAIL("too many partitions");
    }
    if (p != stop || (np ? most : 1) != h[211]) FAIL("bad partition table");
    for (uint32_t i = 0; i < nmod; i++) {
        const uint8_t *x = m + 32 + 80 * np + 64ull * i; v5f_Model *q = &f->models[i];
        q->off = r64(x); q->stored = r64(x + 8); q->raw = r64(x + 16); q->kind = x[24]; q->packing = x[25]; q->sha = x + 32;
        if (q->off != at || q->stored > dend - at || q->raw > MAX_MODEL || !q->raw || (q->kind != V5M_VALUES && q->kind != V5M_ZDICT && q->kind != V5M_MARKOV && q->kind != V5M_TENSOR && q->kind != V5M_ATOMS && q->kind != V5M_WAVE && q->kind != V5M_WORDS && q->kind != V5M_SIZES) || q->packing > 2 || (q->packing == 2 && (q->kind != V5M_VALUES || v5f_r32(x + 28))) || (!q->packing && q->raw != q->stored) || v5f_r16(x + 26) || v5f_r32(x + 28) > i || (v5f_r32(x + 28) && !q->packing)) FAIL("bad model record");
        if ((q->earlier = v5f_r32(x + 28)) && (q->depth = (uint8_t)(f->models[q->earlier - 1].depth + 1)) > 4) FAIL("bad model record");
        if (q->packing && !profile) FAIL("the file uses decoders above this profile");
        at += up(q->stored, 8);
    }
    f->pa_off = r64(m + 16); f->pa_len = r64(m + 24);
    if (f->pa_off != at || f->pa_len != dend - at || f->pa_len > MAX_META) FAIL("bad program area");
    f->pa = (uint8_t *)malloc(f->pa_len ? f->pa_len : 1);
    f->progs = (const uint8_t **)malloc((nprogs + 1) * sizeof *f->progs); f->plists = (uint32_t *)malloc((refs + 1) * 4);
    if (!f->pa || !f->progs || !f->plists) FAIL("out of memory");
    if (src_read(f, f->pa_off, f->pa_len, f->pa)) FAIL("%s", cannot(f));
    if (!SUMS_OFF && crc_of(0, f->pa, f->pa_len) != v5f_r32(m + 12)) FAIL("program CRC mismatch");
    if (!SUMS_OFF && f->ver > 5) { dig_data(f->pa, f->pa_len, h + 312, dg); if (memcmp(dg, f->fixed + VCOL_B_DATA_SHA, 32)) FAIL("data digest mismatch"); }

    /* the partitions of one column touch, do not overlap and cover its rows */
    uint32_t *next = f->plists;
    for (uint32_t i = 0; i < nc; i++) { f->cols[i].plist = next; next += f->cols[i].c.parts; f->cols[i].c.parts = 0; }
    for (uint32_t i = 0; i < np; i++) for (uint32_t k = 0; k < f->parts[i].ncols; k++) { v5f_Col *c = &f->cols[f->parts[i].cols[k]]; c->plist[c->c.parts++] = i; }
    for (uint32_t i = 0; i < nc; i++) {
        v5f_Col *c = &f->cols[i]; uint64_t r = 0;
        for (uint32_t k = 0; k < c->c.parts; k++) { const v5f_Part *q = &f->parts[c->plist[k]]; if (q->first != r || q->rows > c->c.rows - r) FAIL("the partitions of column %u overlap or leave a gap", i); r += q->rows; }
        if (c->c.parts && (r != c->c.rows || !c->c.width)) FAIL("the partitions of column %u do not cover its rows", i);
    }
    uint64_t seen = 0, used = 0;                                  /* program lists: in order of first use, no byte is left over */
    for (uint32_t i = 0; i < np; i++) {
        v5f_Part *q = &f->parts[i]; uint64_t o = v5f_r32(m + 32 + 80ull * i + 24), o2;
        if (o % 8 || o > used || o + up(2ull * q->nprog, 8) > f->pa_len) FAIL("bad program list");
        q->prog = f->progs + seen; o2 = o + up(2ull * q->nprog, 8);
        if (!zero(f->pa + o + 2ull * q->nprog, up(2ull * q->nprog, 8) - 2ull * q->nprog)) FAIL("bad program list");
        for (uint32_t k = 0; k < q->nprog; k++) {
            uint32_t l = v5f_r16(f->pa + o + 2 * k);
            if (l > f->pa_len - o2) FAIL("bad program list");
            if (check_program(f, q, f->pa + o2, l, err, errlen)) goto bad;
            f->progs[seen++] = f->pa + o2; o2 += l;
        }
        if (o == used) used = o2; else if (o2 > used) FAIL("bad program list");
    }
    if (used != f->pa_len) FAIL("bad program area");
    f->reads = f->read_bytes = 0;
    return f;
bad:
    v5_close(f);
    return NULL;
}

/* ---------------------------------------------------------------- Forward Error Correction ("FEC5")
 * Systematic Cauchy Reed-Solomon over GF(2^8) (primitive poly 0x11d) appended at EOF.
 * Zero overhead on healthy reads: readers see [0 .. data_end) directly via w5_fec_logical_end*.
 * Footer (72 bytes at EOF):
 *   0..3   "FEC5"
 *   4..5   version = 1 (u16)
 *   6..7   flags = 0 (u16)
 *   8..15  fec_start (u64, 8-byte aligned)
 *  16..23  data_end (u64, logical end of v5 file or container)
 *  24..31  fec_len (u64, EOF - fec_start)
 *  32..63  fec_sha256[32] (SHA-256 of [fec_start .. EOF - 72))
 *  64..71  "CEFVCEFV"
 */

#define FEC5_FOOTER 72
#define FEC5_HDR_COPY 64
#define FEC5_FTR_COPY 72

static uint8_t fec_gf_exp[512];
static uint8_t fec_gf_log[256];
static pthread_once_t fec_gf_once = PTHREAD_ONCE_INIT;

static void fec_gf_fill(void) {
    uint32_t x = 1;
    for (int i = 0; i < 255; i++) {
        fec_gf_exp[i] = (uint8_t)x;
        fec_gf_log[x] = (uint8_t)i;
        x <<= 1;
        if (x & 0x100u) x ^= 0x11du;
    }
    for (int i = 255; i < 512; i++) fec_gf_exp[i] = fec_gf_exp[i - 255];
    fec_gf_log[0] = 0;
}
static inline void fec_gf_init(void) { pthread_once(&fec_gf_once, fec_gf_fill); }
static inline uint8_t fec_gf_mul(uint8_t a, uint8_t b) {
    if (!a || !b) return 0;
    return fec_gf_exp[(int)fec_gf_log[a] + (int)fec_gf_log[b]];
}
static inline uint8_t fec_gf_inv(uint8_t a) {
    return a ? fec_gf_exp[255 - fec_gf_log[a]] : 0;
}
static inline void fec_xor_mul_row(uint8_t *dst, const uint8_t *src, uint8_t coeff, uint64_t len) {
    if (!coeff) return;
    if (coeff == 1) { for (uint64_t i = 0; i < len; i++) dst[i] ^= src[i]; return; }
    uint8_t tbl[256];
    int lg = fec_gf_log[coeff];
    tbl[0] = 0;
    for (int b = 1; b < 256; b++) tbl[b] = fec_gf_exp[lg + fec_gf_log[b]];
    vk()->correct(dst, src, tbl, len);
}
/* one stripe: jobs 0 to k - 1 hash its pieces, the next m make one row of the correction each and hash it */
typedef struct { const uint8_t *data; uint8_t *rows, *hashes; uint64_t size; uint32_t k; } FecStripe;
static void fec_stripe_job(uint64_t j, void *ctx) {
    const FecStripe *s = (const FecStripe *)ctx;
    if (j < s->k) { v9_sha256(s->data + j * s->size, s->size, s->hashes + 32 * j); return; }
    uint8_t *row = s->rows + (j - s->k) * s->size;
    memset(row, 0, s->size);
    for (uint32_t i = 0; i < s->k; i++) fec_xor_mul_row(row, s->data + (uint64_t)i * s->size, fec_gf_inv((uint8_t)((uint8_t)j ^ (uint8_t)i)), s->size);
    v9_sha256(row, s->size, s->hashes + 32 * j);
}
/* Invert K x K matrix over GF(2^8) in-place using Gauss-Jordan; returns 0 on success, -1 if singular */
static inline int fec_mat_inv(uint8_t *a, uint8_t *inv, uint32_t k) {
    for (uint32_t i = 0; i < k; i++) {
        for (uint32_t j = 0; j < k; j++) inv[i * k + j] = (i == j) ? 1 : 0;
    }
    for (uint32_t col = 0; col < k; col++) {
        uint32_t piv = col;
        while (piv < k && !a[piv * k + col]) piv++;
        if (piv == k) return -1;
        if (piv != col) {
            for (uint32_t j = 0; j < k; j++) {
                uint8_t t = a[col * k + j]; a[col * k + j] = a[piv * k + j]; a[piv * k + j] = t;
                t = inv[col * k + j]; inv[col * k + j] = inv[piv * k + j]; inv[piv * k + j] = t;
            }
        }
        uint8_t iv = fec_gf_inv(a[col * k + col]);
        for (uint32_t j = 0; j < k; j++) {
            a[col * k + j] = fec_gf_mul(a[col * k + j], iv);
            inv[col * k + j] = fec_gf_mul(inv[col * k + j], iv);
        }
        for (uint32_t r = 0; r < k; r++) {
            if (r == col) continue;
            uint8_t f = a[r * k + col];
            if (!f) continue;
            for (uint32_t j = 0; j < k; j++) {
                a[r * k + j] ^= fec_gf_mul(f, a[col * k + j]);
                inv[r * k + j] ^= fec_gf_mul(f, inv[col * k + j]);
            }
        }
    }
    return 0;
}

static inline uint64_t fec_r64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline uint32_t fec_r32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint16_t fec_r16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static inline void fec_w64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static inline void fec_w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static inline void fec_w16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }

static inline int fec_parse_footer(const uint8_t ftr[FEC5_FOOTER], uint64_t file_size, uint64_t *fec_start, uint64_t *data_end, uint64_t *fec_len) {
    if (file_size < FEC5_FOOTER) return 0;
    if (memcmp(ftr, "FEC5", 4) || memcmp(ftr + 64, "CEFVCEFV", 8)) return 0;
    if (fec_r16(ftr + 4) != 1 || fec_r16(ftr + 6) != 0) return 0;
    uint64_t fs = fec_r64(ftr + 8), de = fec_r64(ftr + 16), fl = fec_r64(ftr + 24);
    if (fs % 8 || de > fs || fs > file_size || fl != file_size - fs || fl < 32 + FEC5_FOOTER) return 0;
    if (fec_start) *fec_start = fs;
    if (data_end) *data_end = de;
    if (fec_len) *fec_len = fl;
    return 1;
}
static inline uint64_t w5_fec_logical_end_buf(const uint8_t *buf, uint64_t size) {
    uint64_t fs, de, fl;
    if (buf && size >= FEC5_FOOTER && fec_parse_footer(buf + size - FEC5_FOOTER, size, &fs, &de, &fl)) return de;
    return size;
}
static inline uint64_t w5_fec_logical_end_fd(int fd, uint64_t size) {
    if (size < FEC5_FOOTER) return size;
    uint8_t ftr[FEC5_FOOTER];
    if (v9_pread(fd, ftr, FEC5_FOOTER, size - FEC5_FOOTER) != FEC5_FOOTER) return size;
    uint64_t fs, de, fl;
    if (fec_parse_footer(ftr, size, &fs, &de, &fl)) return de;
    return size;
}
/* A sealed file (utils/seal/seal.h): content | seal area | FEC5. The area ends with the block SEL5, whose last 24 bytes are: length of the area u64, CRC-32 u32, length of SEL5 u32,
 * "5LES5LES". Readers step over it; nothing is proven here. end: without the correction block */
#define SEAL5_TAIL 24
#define SEAL5_HEAD 56
static inline uint64_t seal5_tail(const uint8_t t[SEAL5_TAIL], uint64_t end, uint64_t *area) {      /* -> length of SEL5, 0: no seal ends here */
    const uint64_t a = fec_r64(t), n = fec_r32(t + 12);
    if (memcmp(t + 16, "5LES5LES", 8) || a % 8 || n % 8 || n < 304 || n > 262144 || a < n || a >= end) return 0;
    *area = a;
    return n;
}
static inline int seal5_head(const uint8_t h[SEAL5_HEAD], uint64_t content) { return !memcmp(h, "SEL5\1\0", 6) && !memcmp(h + 8, "vcol-seal-v1\0\0\0", 16) && fec_r64(h + 48) == content; }
static inline uint64_t w5_seal_start_buf(const uint8_t *buf, uint64_t end) {      /* -> where the content ends: end when there is no seal */
    uint64_t area = 0, n = buf && end >= 304 ? seal5_tail(buf + end - SEAL5_TAIL, end, &area) : 0;
    return n && seal5_head(buf + end - n, end - area) ? end - area : end;
}
static inline uint64_t w5_seal_start_fd(int fd, uint64_t end) {
    uint8_t t[SEAL5_TAIL], h[SEAL5_HEAD];
    uint64_t area = 0;
    if (end < 304 || v9_pread(fd, t, sizeof t, end - sizeof t) != (int64_t)sizeof t) return end;
    const uint64_t n = seal5_tail(t, end, &area);
    return n && v9_pread(fd, h, sizeof h, end - n) == (int64_t)sizeof h && seal5_head(h, end - area) ? end - area : end;
}
/* 1: its structure is hidden (level 2): what stands in the content is encrypted, and nothing of it is a header or a salt */
static inline int seal5_hides_fd(int fd, uint64_t end) {
    uint8_t t[SEAL5_TAIL], h[SEAL5_HEAD];
    uint64_t area = 0;
    const uint64_t n = end >= 304 && v9_pread(fd, t, sizeof t, end - sizeof t) == (int64_t)sizeof t ? seal5_tail(t, end, &area) : 0;
    return n && v9_pread(fd, h, sizeof h, end - n) == (int64_t)sizeof h && seal5_head(h, end - area) && (h[25] & 1);      /* byte 17 of the statement */
}
static inline uint64_t w5_content_end_fd(int fd, uint64_t size) { return w5_seal_start_fd(fd, w5_fec_logical_end_fd(fd, size)); }      /* without both */
static inline uint64_t w5_content_end_buf(const uint8_t *buf, uint64_t size) { return w5_seal_start_buf(buf, w5_fec_logical_end_buf(buf, size)); }
/* Where the repair bytes of header, metadata and data are, as the prefix says it (start and size of each, from the start of the file): the three parts touch, and the last one ends with the file.
 * fs: start of the block, base: of its parity, per: parity of one stripe, cap: content of one stripe, n stripes. meta, data: where metadata and data begin. Two of them in one stripe: the later one
 * has the parity. meta 0: the structure is hidden, so nothing is said about it, and all parity counts as that of the data */
static void fec_points(uint64_t fs, uint64_t base, uint64_t per, uint64_t cap, uint64_t n, uint64_t size, uint64_t meta, uint64_t data, uint64_t o[6]) {
    uint64_t a = meta ? meta / cap : 0, b = meta ? data / cap : 0;
    if (a >= n) a = n - 1;
    if (b >= n) b = n - 1;
    if (b < a) b = a;
    o[0] = fs; o[1] = base + a * per - fs; o[2] = base + a * per; o[3] = (b - a) * per; o[4] = base + b * per; o[5] = size - o[4];
}
/* files with a list: where it begins, and what stands behind it */
static uint64_t hdr_list_at(const uint8_t *h) { return vcol_hdr_packed(h) ? VCOL_HDR_FIRST : vcol_hdr_ident(h) ? hdr_g64(h + 464) : hdr_g64(h + 288); }
static uint64_t hdr_list_end(const uint8_t *h) { return vcol_hdr_packed(h) ? VCOL_HDR_FIRST + (vcol_hdr_objects(h, VCOL_SORT_PACKAGE) ? hdr_g64(h + 280) : 0) : hdr_g64(h + (vcol_hdr_ident(h) ? 480 : 304)); }
/* size and places in h as they have to be for the file fd, which has size bytes now. h: what hdr_get gave. 0: done, 1: the block of repair bytes makes no sense, -1: errno */
static int hdr_fit_to(int fd, uint8_t h[HDR_READ], uint64_t size) {
    uint8_t ft[FEC5_FOOTER], hd[32], lf[FOOT];
    uint64_t fs, de, fl, o[6], meta = 0, data = 0;
    memset(h + VCOL_OFF_HDR_ECC, 0, 48); memset(h + VCOL_OFF_SIZE, 0, 8);
    if (hdr_grows(h)) return 0;
    if (size < FEC5_FOOTER) return 1;
    if (hdr_rd(fd, ft, sizeof ft, size - sizeof ft)) return -1;
    if (!fec_parse_footer(ft, size, &fs, &de, &fl)) { hdr_size_put(h, size); return 0; }
    if (hdr_rd(fd, hd, sizeof hd, fs)) return -1;
    const uint64_t k = fec_r16(hd + 6), m = fec_r16(hd + 8), shard = fec_r32(hd + 12), n = fec_r32(hd + 24), cap = k * shard, per = m * shard;
    if (memcmp(hd, "FEC5", 4) || !cap || !m || k + m > 255 || shard % 8 || fec_r64(hd + 16) != de || !de || n != (de - 1) / cap + 1 || n > fl / per) return 1;
    if (vcol_hdr_listed(h)) {                                        /* its list and its contents */
        meta = hdr_list_at(h); data = hdr_list_end(h);
        if (meta != hdr_first(h) || data < meta || data > de) return 1;
    } else if (!hdr_short(h)) {
        meta = hdr_span(h);
        if (!meta || meta + FOOT > de) return 1;
        if (hdr_rd(fd, lf, sizeof lf, meta)) return -1;              /* the footer stands behind the header too: at the end may be a seal or a signature */
        data = fec_r64(lf + 24); meta += FOOT;
        if (data < meta || data > de) return 1;
    }
    fec_points(fs, size - FEC5_FOOTER - n * per, per, cap, n, size, meta, data, o);
    for (int q = 0; q < 6; q++) hdr_p64(h + VCOL_OFF_HDR_ECC + 8 * q, o[q]);
    hdr_p64(h + VCOL_OFF_SIZE, size);
    return 0;
}
/* After something was put behind a file or taken off it (seal, signature, repair bytes): size and places are those of the file as it is. The digest does not cover them. 0, or -1 and errno */
static int hdr_fit(int fd) {
    uint8_t h[HDR_READ], was[VCOL_HDR_PREFIX_LEN];
    V9Stat sb;
    const int is = hdr_get_any(fd, h);
    if (is <= 0) { if (!is) errno = EINVAL; return -1; }
    if (v9_fstat(fd, &sb)) return -1;
    memcpy(was, h, sizeof was);
    const int rc = hdr_fit_to(fd, h, (uint64_t)sb.st_size);
    if (rc) { if (rc > 0) errno = EINVAL; return -1; }
    return !memcmp(was, h, sizeof was) ? 0 : hdr_wr(fd, h, sizeof was, 0) || v9_fsync(fd) ? -1 : 0;
}
/* a whole file, which nobody is changing: the size and the places in its prefix. NULL, or what is wrong. *again: a write may have been in between */
static const char *hdr_file_wrong(int fd, uint64_t size, int *again) {
    uint8_t h[HDR_READ], want[HDR_READ];
    const int is = hdr_get(fd, h);
    *again = 0;
    if (is < 0) return "cannot read the file";
    if (!is) { const char *no = vcol_hdr_wrong(h); return no ? no : "truncated file"; }
    const char *no = hdr_size_wrong(h, size);
    if (no) { *again = 1; return no; }
    memcpy(want, h, sizeof want);
    if (hdr_fit_to(fd, want, size) || memcmp(want, h, VCOL_HDR_PREFIX_LEN)) return "the header does not point to the repair bytes";
    return NULL;
}
/* 1: the header still points to repair bytes that are gone, or gives another size. verify mentions it, hdr_fit puts it right */
int w5_fec_stale(const char *path) {
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    V9Stat sb;
    int again;
    if (fd < 0) return 0;
    const int stale = !v9_fstat(fd, &sb) && hdr_file_wrong(fd, (uint64_t)sb.st_size, &again) != NULL && again;
    v9_close_fd(fd);
    return stale;
}
static inline int fec_write_all(int fd, const void *buf, uint64_t len, uint64_t off) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len) {
        size_t chunk = len > (1u << 28) ? (1u << 28) : (size_t)len;
        int64_t w = v9_pwrite(fd, p, chunk, off);
        if (w <= 0) { if (w < 0 && errno == EINTR) continue; return -1; }
        p += w; off += (uint64_t)w; len -= (uint64_t)w;
    }
    return 0;
}
static inline int fec_read_all(int fd, void *buf, uint64_t len, uint64_t off) {
    uint8_t *p = (uint8_t *)buf;
    while (len) {
        size_t chunk = len > (1u << 28) ? (1u << 28) : (size_t)len;
        int64_t r = v9_pread(fd, p, chunk, off);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; return -1; }
        p += r; off += (uint64_t)r; len -= (uint64_t)r;
    }
    return 0;
}

/* FEC5 Header layout (32 + 64 + 72 + 8 = 176 bytes):
 *   0..3   "FEC5"
 *   4      ver = 1
 *   5      flags: 1 = the file is a partition file or a version, and its salt (bytes 256..287) counts as zero in the digests, the parity and hdr_copy below, so that
 *          a new salt does not make the block wrong. A repair leaves the salt of the file as it is
 *   6..7   k_max (u16)
 *   8..9   m_per_stripe (u16)
 *  10..11  the percentage asked for (u16; 0 in older files)
 *  12..15  shard_size (u32)
 *  16..23  data_end (u64)
 *  24..27  n_stripes (u32)
 *  28..31  reserved2 (u32)
 *  32..95  hdr_copy[64]
 *  96..167 ftr_copy[72]
 * 168..171 hdr_len (u32)
 * 172..175 ftr_len (u32)
 */
#define FEC5_HDR 176
#define FEC5_NO_SALT 1
/* the salt of a stripe that starts at byte 0, n bytes of it, as zero */
static inline void fec_no_salt(uint8_t *p, uint64_t n) { if (n > VCOL_OFF_SALT) memset(p + VCOL_OFF_SALT, 0, n - VCOL_OFF_SALT < VCOL_SALT_LEN ? n - VCOL_OFF_SALT : VCOL_SALT_LEN); }
/* writes a repaired piece, but nothing over the salt */
static int fec_write_beside_salt(int fd, const uint8_t *p, uint64_t n, uint64_t off) {
    const uint64_t a = VCOL_OFF_SALT, z = VCOL_OFF_SALT + VCOL_SALT_LEN, end = off + n;
    if (off < a && fec_write_all(fd, p, (end < a ? end : a) - off, off)) return -1;
    const uint64_t from = off > z ? off : z;
    return end > from ? fec_write_all(fd, p + (from - off), end - from, from) : 0;
}

/* the redundancy a file was given, 0: none */
uint8_t w5_fec_pct(const char *path) {
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return 0;
    V9Stat sb;
    uint8_t f[FEC5_FOOTER], hd[16];
    uint64_t fs, de, fl;
    uint32_t pct = 0;
    if (!v9_fstat(fd, &sb) && (uint64_t)sb.st_size >= FEC5_FOOTER && !fec_read_all(fd, f, FEC5_FOOTER, (uint64_t)sb.st_size - FEC5_FOOTER) && fec_parse_footer(f, (uint64_t)sb.st_size, &fs, &de, &fl) && !fec_read_all(fd, hd, 16, fs) && !memcmp(hd, "FEC5", 4)) {
        uint32_t k = fec_r16(hd + 6), m = fec_r16(hd + 8);
        pct = fec_r16(hd + 10);                                      /* files from before it was written down: worked out from the shards */
        if (!pct && k) pct = m * 100 / k;
        if (pct < 1) pct = 1;
        if (pct > 50) pct = 50;
    }
    v9_close_fd(fd);
    return (uint8_t)pct;
}
/* the repair bytes of a file before it is changed. A stripe in which nothing is changed keeps its hashes and its parity: it is neither read nor coded again. What was damaged in it without anybody
 * noticing is not taken for right that way either */
typedef struct { uint64_t end, dir, par; uint32_t k, m, shard; int salted; uint8_t *b; } FecKept;      /* b: the block without its footer; in it the hashes begin at dir, the parity at par */
static void fec_keep_free(FecKept *q) { if (q) { free(q->b); free(q); } }
static FecKept *fec_keep(const char *path) {                         /* NULL: there are none that are right: then all is coded again */
    uint8_t f[FEC5_FOOTER], sum[32];
    uint64_t fs, de, fl;
    V9Stat sb;
    FecKept *q = (FecKept *)calloc(1, sizeof *q);
    const int fd = q ? v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY) : -1;
    if (fd < 0) { free(q); return NULL; }
    int ok = !v9_fstat(fd, &sb) && (uint64_t)sb.st_size >= FEC5_FOOTER && !fec_read_all(fd, f, sizeof f, (uint64_t)sb.st_size - sizeof f) && fec_parse_footer(f, (uint64_t)sb.st_size, &fs, &de, &fl)
        && de && fl >= FEC5_HDR + FEC5_FOOTER && fl - FEC5_FOOTER <= SIZE_MAX && (q->b = (uint8_t *)malloc((size_t)(fl - FEC5_FOOTER))) != NULL && !fec_read_all(fd, q->b, fl - FEC5_FOOTER, fs);
    v9_close_fd(fd);
    if (ok) { v9_sha256(q->b, fl - FEC5_FOOTER, sum); ok = !memcmp(sum, f + 32, 32) && !memcmp(q->b, "FEC5", 4) && fec_r64(q->b + 16) == de; }
    if (ok) {
        q->k = fec_r16(q->b + 6); q->m = fec_r16(q->b + 8); q->shard = fec_r32(q->b + 12); q->end = de; q->salted = q->b[5] == FEC5_NO_SALT; q->dir = FEC5_HDR;
        const uint64_t cap = (uint64_t)q->k * q->shard, full = cap ? de / cap : 0, rest = cap ? de % cap : 0, room = fl - FEC5_FOOTER - FEC5_HDR, one = 8 + 32ull * (q->k + q->m), par = (uint64_t)q->m * q->shard;
        ok = cap && q->m && q->k + q->m <= 255 && full <= room / (one + par);
        const uint64_t dir = ok ? full * one + (rest ? 8 + 32 * ((rest + q->shard - 1) / q->shard + q->m) : 0) : 0;
        q->par = FEC5_HDR + dir;
        ok = ok && dir + (full + (rest != 0)) * par == room;
    }
    if (ok) return q;
    fec_keep_free(q);
    return NULL;
}
/* q: what fec_keep gave, or NULL. The content is as it was then up to `same`, but for the header, and for stripes with a mark in dirty (NULL: none has one) */
static int fec_add_kept(const char *path, uint8_t fec_pct, const FecKept *q, uint64_t same, const uint8_t *dirty, char *err, size_t errlen);
static int fec_add_held(const char *path, uint8_t fec_pct, char *err, size_t errlen) {
    char *old = NULL;
    FecKept *q = NULL;
    uint8_t *dirty = NULL;
    if (path && vun_before(path, &old) == 1) {                       /* a sealed file that is being changed: its journal knows what was written over, and has its old repair bytes */
        q = fec_keep(old);
        vfi_unmount(old);
        free(old);
    }
    if (q) {
        const uint64_t cap = (uint64_t)q->k * q->shard, n = q->end / cap;
        dirty = (uint8_t *)calloc((size_t)n + 1, 1);
        if (!dirty || vun_dirty(NULL, path, cap, dirty, n)) { fec_keep_free(q); q = NULL; }
    }
    const int rc = fec_add_kept(path, fec_pct, q, UINT64_MAX, dirty, err, errlen);
    fec_keep_free(q);
    free(dirty);
    return rc;
}
static int fec_again(const char *path, uint8_t pct, const FecKept *q, uint64_t same, char *err, size_t errlen) { return q ? fec_add_kept(path, pct, q, same, NULL, err, errlen) : fec_add_held(path, pct, err, errlen); }
static int fec_add_kept(const char *path, uint8_t fec_pct, const FecKept *q, uint64_t same, const uint8_t *dirty, char *err, size_t errlen) {
    if (!path || fec_pct == 0 || fec_pct > 50) { if (err && errlen) snprintf(err, errlen, "fec_pct must be 1..50"); return -1; }
    fec_gf_init();
    int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) { if (err && errlen) snprintf(err, errlen, "%s: %s", path, strerror(errno)); return -1; }
    V9Stat sb;
    if (v9_fstat(fd, &sb) || !V9_ISREG(sb.st_mode)) { v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "not a regular file"); return -1; }
    uint64_t file_size = (uint64_t)sb.st_size;
    uint64_t data_end = w5_fec_logical_end_fd(fd, file_size);
    if (data_end == 0) { v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "empty file"); return -1; }
    if (data_end != file_size) {
        if (v9_ftruncate(fd, data_end)) { v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "truncate failed"); return -1; }
    }

    uint32_t k_max, shard_size;
    if (data_end >= 1048576ull) { k_max = 64; shard_size = 65536; }
    else {
        k_max = data_end < 2048 ? 8 : data_end >= 16384 ? 64 : (uint32_t)(data_end / 256);      /* many small shards: scattered damage hits few of them */
        shard_size = (uint32_t)(((data_end + k_max - 1) / k_max + 7) & ~7ull);
        if (shard_size < 64) shard_size = 64;
    }
    uint32_t m_per = (uint32_t)((k_max * (uint32_t)fec_pct + 99u) / 100u);
    if (m_per < 1) m_per = 1;
    if (k_max + m_per > 255) m_per = 255 - k_max;

    uint64_t stripe_cap = (uint64_t)k_max * (uint64_t)shard_size;
    uint32_t n_stripes = (uint32_t)((data_end + stripe_cap - 1) / stripe_cap);

    uint64_t fec_start = (data_end + 7ull) & ~7ull;
    uint64_t pad = fec_start - data_end;
    uint8_t zero[8] = {0};
    if (pad && fec_write_all(fd, zero, pad, data_end)) { v9_close_fd(fd); return -1; }

    uint8_t hdr[FEC5_HDR] = {0};
    memcpy(hdr, "FEC5", 4);
    hdr[4] = 1; hdr[5] = 0;
    fec_w16(hdr + 6, (uint16_t)k_max);
    fec_w16(hdr + 8, (uint16_t)m_per);
    fec_w16(hdr + 10, fec_pct);
    fec_w32(hdr + 12, shard_size);
    fec_w64(hdr + 16, data_end);
    fec_w32(hdr + 24, n_stripes);
    uint32_t hlen = data_end < FEC5_HDR_COPY ? (uint32_t)data_end : FEC5_HDR_COPY;
    uint32_t flen = data_end < FEC5_FTR_COPY ? (uint32_t)data_end : FEC5_FTR_COPY;
    fec_w32(hdr + 168, hlen);
    fec_w32(hdr + 172, flen);
    if (fec_read_all(fd, hdr + 32, hlen, 0) || fec_read_all(fd, hdr + 96, flen, data_end - flen)) {
        v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "read error"); return -1;
    }
    const int salted = data_end >= VCOL_HDR_FIRST && hlen >= 56 && vcol_hdr_prefix_ok(hdr + 32) && vcol_hdr_stamped(hdr + 32);
    if (salted) { hdr[5] = FEC5_NO_SALT; fec_no_salt(hdr + 32, hlen); }
    if (q && (q->k != k_max || q->m != m_per || q->shard != shard_size || q->salted != salted)) q = NULL;      /* other sizes: other stripes */
    if (q && same > q->end) same = q->end;

    W5Buf fec_buf = {0};
    w5buf_put(&fec_buf, hdr, FEC5_HDR);

    /* Allocate a reusable stripe buffer */
    uint8_t *d_buf = (uint8_t *)w5_alloc((uint64_t)k_max * shard_size);

    /* Reserve space for stripe directory + hashes */
    uint64_t dir_off = fec_buf.n;
    uint64_t total_dir = 0;
    uint64_t total_parity = 0;
    for (uint32_t s = 0; s < n_stripes; s++) {
        uint64_t off = (uint64_t)s * stripe_cap;
        uint64_t sbytes = data_end - off; if (sbytes > stripe_cap) sbytes = stripe_cap;
        uint32_t k = (uint32_t)((sbytes + shard_size - 1) / shard_size);
        if (k < 1) k = 1;
        uint32_t m = m_per;
        if (k + m > 255) m = 255 - k;
        total_dir += 8 + (uint64_t)(k + m) * 32;
        total_parity += (uint64_t)m * shard_size;
    }
    uint8_t *dir = (uint8_t *)w5_zalloc(total_dir);
    uint8_t *par_all = (uint8_t *)w5_alloc(total_parity);
    uint64_t dpos = 0, ppos = 0;

    /* The size and the places of the repair bytes go into the prefix BEFORE the stripes are hashed and encoded: they are in the first one */
    {
        uint8_t h[HDR_READ];
        const int is = hdr_get_any(fd, h), code = is > 0 && vcol_hdr_listed(h);
        int wrong = is < 0;
        if (is > 0 && !hdr_grows(h)) {
            const uint64_t eof = fec_start + FEC5_HDR + total_dir + total_parity + FEC5_FOOTER, per = (uint64_t)m_per * shard_size;
            uint64_t o[6], meta = code ? hdr_list_at(h) : hdr_short(h) ? 0 : hdr_span(h), data = code ? hdr_list_end(h) : 0;
            uint8_t lf[FOOT];
            if (!code && meta && meta + FOOT <= data_end && !hdr_rd(fd, lf, sizeof lf, meta)) { data = fec_r64(lf + 24); meta += FOOT; }
            if (hdr_short(h) || (data >= meta && data <= data_end)) {
                fec_points(fec_start, fec_start + FEC5_HDR + total_dir, per, stripe_cap, n_stripes, eof, meta, data, o);
                for (int q = 0; q < 6; q++) hdr_p64(h + VCOL_OFF_HDR_ECC + 8 * q, o[q]);
                hdr_p64(h + VCOL_OFF_SIZE, eof);
                wrong = hdr_wr(fd, h, VCOL_HDR_PREFIX_LEN, 0) != 0;
            }
        }
        if (wrong) {
            free(d_buf); free(dir); free(par_all); free(fec_buf.p); v9_close_fd(fd);
            if (err && errlen) snprintf(err, errlen, "write error");
            return -1;
        }
    }

    for (uint32_t s = 0; s < n_stripes; s++) {
        uint64_t off = (uint64_t)s * stripe_cap;
        uint64_t sbytes = data_end - off; if (sbytes > stripe_cap) sbytes = stripe_cap;
        uint32_t k = (uint32_t)((sbytes + shard_size - 1) / shard_size);
        if (k < 1) k = 1;
        uint32_t m = m_per;
        if (k + m > 255) m = 255 - k;
        if (q && s && off + stripe_cap <= same && !(dirty && dirty[s])) {      /* the first one has the header, which was written to just now */
            const uint64_t one = 8 + 32ull * (k + m), par = (uint64_t)m * shard_size;
            const uint8_t *had = q->b + q->dir + s * one;
            if (fec_r16(had) == k && fec_r16(had + 2) == m && fec_r32(had + 4) == sbytes) {
                memcpy(dir + dpos, had, one);
                memcpy(par_all + ppos, q->b + q->par + s * par, par);
                dpos += one; ppos += par;
                continue;
            }
        }
        memset(d_buf, 0, (uint64_t)k * shard_size);
        if (fec_read_all(fd, d_buf, sbytes, off)) {
            free(d_buf); free(dir); free(par_all); free(fec_buf.p); v9_close_fd(fd);
            if (err && errlen) snprintf(err, errlen, "read error");
            return -1;
        }
        if (salted && !s) fec_no_salt(d_buf, sbytes);
        fec_w16(dir + dpos, (uint16_t)k);
        fec_w16(dir + dpos + 2, (uint16_t)m);
        fec_w32(dir + dpos + 4, (uint32_t)sbytes);
        dpos += 8;
        FecStripe job = {d_buf, par_all + ppos, dir + dpos, shard_size, k};
        w5_map(sbytes < 1u << 20 ? 1 : threads_for(0), (uint64_t)k + m, fec_stripe_job, &job);
        dpos += 32 * ((uint64_t)k + m);
        ppos += (uint64_t)m * shard_size;
    }
    (void)dir_off;
    free(d_buf);
    w5buf_put(&fec_buf, dir, total_dir);
    w5buf_put(&fec_buf, par_all, total_parity);
    free(dir); free(par_all);

    uint8_t ftr[FEC5_FOOTER] = {0};
    memcpy(ftr, "FEC5", 4);
    fec_w16(ftr + 4, 1);
    fec_w64(ftr + 8, fec_start);
    fec_w64(ftr + 16, data_end);
    fec_w64(ftr + 24, fec_buf.n + FEC5_FOOTER);
    v9_sha256(fec_buf.p, fec_buf.n, ftr + 32);
    memcpy(ftr + 64, "CEFVCEFV", 8);
    w5buf_put(&fec_buf, ftr, FEC5_FOOTER);

    int rc = fec_write_all(fd, fec_buf.p, fec_buf.n, fec_start);
    if (!rc) rc = v9_fsync(fd);
    free(fec_buf.p);
    v9_close_fd(fd);
    if (rc && err && errlen) snprintf(err, errlen, "write error");
    return rc ? -1 : 0;
}

/* fix 0: counts bad shards; 1: repairs; 2: says whether a repair would work, without writing */
static inline int fec_process(const char *path, int fix, uint32_t *out_count, char *err, size_t errlen) {
    if (out_count) *out_count = 0;
    fec_gf_init();
    int fd = v9_open(path, (fix == 1 ? O_RDWR | O_CLOEXEC : O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) { if (err && errlen) snprintf(err, errlen, "%s: %s", path, strerror(errno)); return -1; }
    V9Stat sb;
    if (v9_fstat(fd, &sb) || !V9_ISREG(sb.st_mode)) { v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "not a regular file"); return -1; }
    uint64_t file_size = (uint64_t)sb.st_size;
    if (file_size < FEC5_FOOTER + FEC5_HDR) { v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "no FEC5 block"); return -1; }
    uint8_t ftr[FEC5_FOOTER];
    if (fec_read_all(fd, ftr, FEC5_FOOTER, file_size - FEC5_FOOTER)) { v9_close_fd(fd); return -1; }
    uint64_t fec_start, data_end, fec_len;
    if (!fec_parse_footer(ftr, file_size, &fec_start, &data_end, &fec_len)) {
        v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "no valid FEC5 footer"); return -1;
    }
    uint64_t body_len = fec_len - FEC5_FOOTER;
    uint8_t *fec = (uint8_t *)w5_alloc(body_len);
    if (fec_read_all(fd, fec, body_len, fec_start)) { free(fec); v9_close_fd(fd); return -1; }
    uint8_t dg[32];
    v9_sha256(fec, body_len, dg);
    if (memcmp(dg, ftr + 32, 32)) {
        free(fec); v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "FEC5 metadata hash mismatch"); return -1;
    }
    if (body_len < FEC5_HDR || memcmp(fec, "FEC5", 4) || fec[4] != 1) {
        free(fec); v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "bad FEC5 header"); return -1;
    }
    uint32_t k_max = fec_r16(fec + 6), m_per = fec_r16(fec + 8), shard_size = fec_r32(fec + 12);
    uint64_t h_data_end = fec_r64(fec + 16);
    uint32_t n_stripes = fec_r32(fec + 24);
    const int salted = fec[5] & FEC5_NO_SALT;
    if (h_data_end != data_end || !k_max || !m_per || !shard_size || !n_stripes) {
        free(fec); v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "bad FEC5 parameters"); return -1;
    }

    /* the block may be forged, with a right checksum: the stripes must be exactly those of data_end bytes, or the buffers below are too small for them */
    uint64_t stripe_cap = (uint64_t)k_max * (uint64_t)shard_size;
    if (!data_end || k_max + m_per > 255 || shard_size > body_len || n_stripes != (data_end - 1) / stripe_cap + 1) {
        free(fec); v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "bad FEC5 parameters"); return -1;
    }
    uint64_t dpos = FEC5_HDR, total_parity = 0;
    for (uint32_t s = 0; s < n_stripes; s++) {
        if (dpos + 8 > body_len) { free(fec); v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "truncated FEC5 dir"); return -1; }
        uint32_t k = fec_r16(fec + dpos), m = fec_r16(fec + dpos + 2);
        const uint64_t left = data_end - (uint64_t)s * stripe_cap, sb_ = left < stripe_cap ? left : stripe_cap;
        if (k != (sb_ + shard_size - 1) / shard_size || fec_r32(fec + dpos + 4) != sb_ || k + m > 255 || dpos + 8 + (uint64_t)(k + m) * 32 > body_len) {
            free(fec); v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "bad FEC5 stripe entry"); return -1;
        }
        dpos += 8 + (uint64_t)(k + m) * 32;
        total_parity += (uint64_t)m * shard_size;
    }
    if (dpos + total_parity != body_len) {
        free(fec); v9_close_fd(fd); if (err && errlen) snprintf(err, errlen, "FEC5 size mismatch"); return -1;
    }
    const uint8_t *par_all = fec + dpos;
    dpos = FEC5_HDR;
    uint64_t ppos = 0;
    uint32_t bad_total = 0, fixed_total = 0;

    const uint64_t most = fec_r16(fec + FEC5_HDR);                    /* shards of the first stripe: no other has more. A small file needs no room for k_max of them */
    uint8_t *d_buf = (uint8_t *)w5_alloc(most * shard_size);
    uint8_t *rec_buf = (uint8_t *)w5_alloc(most * shard_size);
    uint8_t *mat = (uint8_t *)w5_alloc((uint64_t)k_max * k_max);
    uint8_t *inv = (uint8_t *)w5_alloc((uint64_t)k_max * k_max);

    for (uint32_t s = 0; s < n_stripes; s++) {
        uint32_t k = fec_r16(fec + dpos), m = fec_r16(fec + dpos + 2), sbytes = fec_r32(fec + dpos + 4);
        const uint8_t *hashes = fec + dpos + 8;
        dpos += 8 + (uint64_t)(k + m) * 32;
        uint64_t off = (uint64_t)s * stripe_cap;
        if (off > data_end || sbytes > data_end - off) {
            free(d_buf); free(rec_buf); free(mat); free(inv); free(fec); v9_close_fd(fd);
            if (err && errlen) snprintf(err, errlen, "FEC5 stripe out of range");
            return -1;
        }
        memset(d_buf, 0, (uint64_t)k * shard_size);
        if (fec_read_all(fd, d_buf, sbytes, off)) {
            free(d_buf); free(rec_buf); free(mat); free(inv); free(fec); v9_close_fd(fd); return -1;
        }
        if (salted && !s) fec_no_salt(d_buf, sbytes);
        uint8_t bad_d[256] = {0}, bad_p[256] = {0};
        uint32_t nbad_d = 0, ngood = 0;
        uint32_t pick_idx[256];
        for (uint32_t j = 0; j < k; j++) {
            uint8_t h[32];
            v9_sha256(d_buf + (uint64_t)j * shard_size, shard_size, h);
            if (memcmp(h, hashes + (uint64_t)j * 32, 32)) { bad_d[j] = 1; nbad_d++; bad_total++; }
            else if (ngood < k) pick_idx[ngood++] = j;
        }
        const uint8_t *sp = par_all + ppos;
        ppos += (uint64_t)m * shard_size;
        for (uint32_t i = 0; i < m; i++) {
            uint8_t h[32];
            v9_sha256(sp + (uint64_t)i * shard_size, shard_size, h);
            if (memcmp(h, hashes + (uint64_t)(k + i) * 32, 32)) { bad_p[i] = 1; bad_total++; }
            else if (ngood < k) pick_idx[ngood++] = k + i;
        }
        if (!nbad_d) continue;
        if (!fix) continue;
        if (ngood < k) {
            if (out_count) *out_count = bad_total;
            free(d_buf); free(rec_buf); free(mat); free(inv); free(fec); v9_close_fd(fd);
            if (err && errlen) snprintf(err, errlen, "unrecoverable: too many corrupted shards in stripe %u", s);
            return -1;
        }
        if (fix == 2) continue;                                      /* enough good shards: this stripe can be repaired */
        /* Build K x K decoding matrix from surviving shards */
        for (uint32_t r = 0; r < k; r++) {
            uint32_t idx = pick_idx[r];
            if (idx < k) {
                memset(mat + (uint64_t)r * k, 0, k);
                mat[(uint64_t)r * k + idx] = 1;
            } else {
                uint8_t xi = (uint8_t)idx;
                for (uint32_t j = 0; j < k; j++) mat[(uint64_t)r * k + j] = fec_gf_inv((uint8_t)(xi ^ (uint8_t)j));
            }
        }
        if (fec_mat_inv(mat, inv, k)) {
            free(d_buf); free(rec_buf); free(mat); free(inv); free(fec); v9_close_fd(fd);
            if (err && errlen) snprintf(err, errlen, "FEC5 matrix inversion failed");
            return -1;
        }
        /* Reconstruct only corrupted data shards */
        for (uint32_t j = 0; j < k; j++) {
            if (!bad_d[j]) continue;
            uint8_t *dst = rec_buf + (uint64_t)j * shard_size;
            memset(dst, 0, shard_size);
            for (uint32_t r = 0; r < k; r++) {
                uint8_t coeff = inv[(uint64_t)j * k + r];
                uint32_t idx = pick_idx[r];
                const uint8_t *src = (idx < k) ? (d_buf + (uint64_t)idx * shard_size) : (sp + (uint64_t)(idx - k) * shard_size);
                fec_xor_mul_row(dst, src, coeff, shard_size);
            }
            uint64_t woff = off + (uint64_t)j * shard_size;
            uint64_t wlen = (woff + shard_size <= off + sbytes) ? shard_size : (off + sbytes - woff);
            if (salted ? fec_write_beside_salt(fd, dst, wlen, woff) : fec_write_all(fd, dst, wlen, woff)) {
                free(d_buf); free(rec_buf); free(mat); free(inv); free(fec); v9_close_fd(fd);
                if (err && errlen) snprintf(err, errlen, "write error");
                return -1;
            }
            fixed_total++;
        }
        (void)bad_p;
    }
    if (fix && fixed_total) v9_fsync(fd);
    free(d_buf); free(rec_buf); free(mat); free(inv); free(fec);
    v9_close_fd(fd);
    if (out_count) *out_count = fix == 1 ? fixed_total : bad_total;
    return 0;
}
int w5_fec_verify(const char *path, uint32_t *bad_shards, char *err, size_t errlen) {
    return fec_process(path, 0, bad_shards, err, errlen);
}
static int fec_repair_held(const char *path, int fix, uint32_t *repaired_shards, char *err, size_t errlen) {
    return fec_process(path, fix ? 1 : 2, repaired_shards, err, errlen);
}

V5File *v5_open(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen) {
    V5File *f = (V5File *)calloc(1, sizeof *f);
    V9Stat st;
    if (!f) { fail(err, errlen, "out of memory"); return NULL; }
    f->fd = v9_open(path, O_RDONLY | O_CLOEXEC);
    if (f->fd < 0 || v9_fstat(f->fd, &st) != 0 || !V9_ISREG(st.st_mode) || st.st_size < 0) { fail(err, errlen, "cannot read %s", path); v5_close(f); return NULL; }
    uint64_t size = (uint64_t)st.st_size;
    if (off == 0 && len == 0) {
        size = w5_fec_logical_end_fd(f->fd, size);
        for (int k = 0; !SUMS_OFF && !hdr_lax; k++) {                /* what was cut off or added is known before anything else is read */
            int again;
            const char *no = hdr_file_wrong(f->fd, (uint64_t)st.st_size, &again);
            if (!no) break;
            if (!again || k == 20) { fail(err, errlen, "%s", no); v5_close(f); return NULL; }
            v9_sleep_ms(1);                                          /* the size of the file and the prefix can be of two moments */
            if (v9_fstat(f->fd, &st)) { fail(err, errlen, "cannot read %s", path); v5_close(f); return NULL; }
            size = w5_fec_logical_end_fd(f->fd, (uint64_t)st.st_size);
        }
        size = w5_seal_start_fd(f->fd, size);
    }
    if (off > size || len > size - off) { fail(err, errlen, "segment outside the file"); v5_close(f); return NULL; }
    f->base = off; f->len = len ? len : size - off;
#ifndef __SANITIZE_ADDRESS__                                    /* a checked build copies every chunk, so that a step that reads past its end is seen */
    if (f->len && !v9_get_no_mmap()) {                           /* no mapping (a special file system): the file is read piece by piece */
        uint64_t skip = off & 0xFFFF;
        if (f->len <= SIZE_MAX - skip && (f->map = v9_mmap_ro(f->fd, off - skip, (size_t)(f->len + skip)))) { f->map_len = f->len + skip; f->mem = (const uint8_t *)f->map + skip; }
    }
#endif
    return open_common(f, profile, err, errlen);
}
/* the prefix of an open file that holds more than one image: its digest, and that it says so. NULL, or what is wrong. Without a lock: a change of it can be under way, so it is looked at again */
static const char *hdr_many_wrong(int fd, int db) {
    uint8_t h[HDR_READ], sum[32];
    for (int k = 0;; k++) {
        const int is = hdr_get(fd, h);
        if (is < 0) return "cannot read the file";
        const char *no = is ? NULL : vcol_hdr_wrong(h);
        if (!is && !no) no = "truncated file";
        if (!no && hdr_enc(h)) no = "the file is encrypted";
        if (!no && !(h[VCOL_OFF_FLAGS] & VCOL_F_DB) != !db) no = db ? "bad header: it does not say that this is a database file" : "bad header: a database file without a database";
        if (!no && vcol_hdr_history(h)) no = hdr_history_wrong(h);
        if (!no) no = hdr_ident_wrong(h);
        if (!no && (!hdr_grows(h) || hdr_size_wrong(h, 0))) no = "bad header: it does not say that the file grows";
        if (!no && !SUMS_OFF && (hdr_sum(fd, h, sum) || memcmp(sum, h + VCOL_OFF_HDR_SHA, 32))) no = "header digest mismatch";
        if (!no || k == 20) return no;
        v9_sleep_ms(1);
    }
}
/* what a file with a damaged prefix was: the bytes of it that can be right, and the rest from what stands behind it. 0, or -1: nothing fits */
static int hdr_guess(const uint8_t h[HDR_READ], uint64_t size, VHead *k) {
    *k = hdr_plain;
    if (vcol_hdr_magic_ok(h)) k->may = h[VCOL_OFF_MAY];
    if (vcol_hdr_prefix_ok(h)) { if (hdr_enc(h)) return -1; k->flags = h[VCOL_OFF_FLAGS]; k->state = h[VCOL_OFF_STATE]; }
    const uint32_t says = vcol_hdr_prefix_ok(h) ? vcol_hdr_more(h) : 0;      /* what it says itself first */
    for (int turn = -1; turn < 3; turn++) {
        static const uint32_t could[3] = {0, VCOL_STAMP_LEN, VCOL_IDENT_LEN};
        if (turn >= 0 && could[turn] == says) continue;
        const uint32_t more = turn < 0 ? says : could[turn], at = VCOL_HDR_PREFIX_LEN + more;
        k->stamped = more == VCOL_STAMP_LEN; k->ident = more == VCOL_IDENT_LEN;
        const uint64_t n = hdr_g64(h + at + VCOL_B_HLEN), len = hdr_g64(h + at + VCOL_B_LEN);
        if (n % 8 || n < VCOL_HDR_LEAST || n > HDR_MOST || len > size || len < n + FOOT) continue;
        const int placed = k->ident && hdr_id_ok(h + VCOL_OFF_PLACE, VCOL_KIND_IMAGE);
        if (k->ident) memcpy(k->uid, h + VCOL_OFF_UID, VCOL_UID_LEN);
        if (placed) memcpy(k->stamp + VCOL_SALT_LEN, h + VCOL_OFF_PLACE, VCOL_PART_ID_LEN);
        else if (!k->stamped) { k->flags &= (uint8_t)~VCOL_F_PARTITION; k->state &= (uint8_t)~(VCOL_S_VERSION | VCOL_S_DIFF); return 0; }
        if (!(k->flags & VCOL_F_PARTITION) && !(k->state & VCOL_S_VERSION)) return -1;      /* one or the other: nobody can say which */
        if (k->stamped) memcpy(k->stamp, h + VCOL_OFF_SALT, VCOL_STAMP_LEN);
        return 0;
    }
    return -1;
}
/* A prefix that was damaged, made again from the image behind it (01, section 7). Only `repair` asks for it, never a reader. grows: something other than repair bytes, a seal or a signature stands behind
 * the first image. The caller has the lock. 1: it was damaged and can be made again, with fix it has been. 0: it is right, or cannot be made. -1 */
static int hdr_mend(const char *path, int grows, int fix, char *err, size_t errlen) {
    uint8_t h[HDR_READ], was[VCOL_HDR_PREFIX_LEN], sum[32];
    char e[200];
    VHead k;
    V9Stat sb;
    const int fd = v9_open(path, ((fix ? O_RDWR : O_RDONLY) | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return fail(err, errlen, "%s: %s", path, strerror(errno));
    int rc = 0;
    const int is = hdr_get(fd, h);
    if (is < 0 || v9_fstat(fd, &sb)) { rc = fail(err, errlen, "%s: %s", path, strerror(errno)); goto out; }
    if ((uint64_t)sb.st_size < VCOL_HDR_LEAST + FOOT || (is && !hdr_sum(fd, h, sum) && !memcmp(sum, h + VCOL_OFF_HDR_SHA, 32))) goto out;
    if (seal5_hides_fd(fd, w5_fec_logical_end_fd(fd, (uint64_t)sb.st_size)) || hdr_guess(h, (uint64_t)sb.st_size, &k)) goto out;
    memcpy(was, h, sizeof was);
    {
        const uint32_t at = hdr_new(h, &k);
        if (hdr_rd(fd, h + at, HDR_READ - at, at)) { rc = fail(err, errlen, "%s: %s", path, strerror(errno)); goto out; }
        hdr_lax = h;
        V5File *f = v5_open(path, 0, hdr_g64(h + at + VCOL_B_LEN), 2, e, sizeof e);
        hdr_lax = NULL;
        if (!f) goto out;
        uint64_t cols = 0;
        for (uint32_t i = 0; i < f->nc; i++) {
            const V5Col *c = &f->cols[i].c;
            hdr_type_col(h + VCOL_OFF_TYPES, c->role, c->dtype, c->extra_len - 4u * c->rank);
            if (c->dtype == 0x90 && !c->role) { hdr_type_set(h + VCOL_OFF_TYPES, VCOL_T_URL); hdr_type_set(h + VCOL_OFF_TYPES, VCOL_T_EMAIL); hdr_type_set(h + VCOL_OFF_TYPES, VCOL_T_PHONE); }      /* perhaps: only their writer knew it */
            cols += c->parent == V5_NONE && !c->role;
        }
        if (grows) {                                                 /* the types of what came later: as they were read, one too many is allowed */
            h[VCOL_OFF_STATE] |= VCOL_S_GROWS;
            if (vcol_hdr_prefix_ok(was)) for (int q = 0; q < VCOL_TYPES_LEN; q++) h[VCOL_OFF_TYPES + q] |= was[VCOL_OFF_TYPES + q];
        } else {
            hdr_p64(h + VCOL_OFF_ROWS, f->rows); hdr_p64(h + VCOL_OFF_COLS, cols);
            memcpy(h + VCOL_OFF_META_SHA, f->fixed + VCOL_B_META_SHA, 32); memcpy(h + VCOL_OFF_DATA_SHA, f->fixed + VCOL_B_DATA_SHA, 32);
        }
        v5_close(f);
    }
    if (hdr_fit_to(fd, h, (uint64_t)sb.st_size)) goto out;
    rc = 1;
    if (fix && hdr_store(fd, h, 0)) { rc = fail(err, errlen, "%s: %s", path, strerror(errno)); if (hdr_wr(fd, was, sizeof was, 0)) {} }
out:
    v9_close_fd(fd);
    return rc;
}
/* an image inside a file that the caller has open and keeps open; all: the whole file in memory, or NULL */
static V5File *v5_open_part(int fd, const uint8_t *all, uint64_t size, uint64_t off, uint64_t len, int profile, char *err, size_t errlen) {
    if (!len || off > size || len > size - off) { fail(err, errlen, "segment outside the file"); return NULL; }
    V5File *f = (V5File *)calloc(1, sizeof *f);
    if (!f) { fail(err, errlen, "out of memory"); return NULL; }
    f->base = off; f->len = len; f->fd = -1;
    if (all) f->mem = all + off;
    else if ((f->fd = v9_dup(fd)) < 0) { fail(err, errlen, "%s", strerror(errno)); v5_close(f); return NULL; }
    return open_common(f, profile, err, errlen);
}
static V5File *v5_borrow(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen) {      /* the bytes stay the caller's */
    V5File *f = (V5File *)calloc(1, sizeof *f);
    if (!f) { fail(err, errlen, "out of memory"); return NULL; }
    f->mem = buf; f->len = len; f->fd = -1;
    return open_common(f, profile, err, errlen);
}
V5File *v5_open_buf(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen) {
    V5File *f = (V5File *)calloc(1, sizeof *f);
    if (!f || !(f->owned = (uint8_t *)malloc(len ? len : 1))) { free(f); fail(err, errlen, "out of memory"); return NULL; }
    if (len) memcpy(f->owned, buf, len);
    f->mem = f->owned; f->len = len; f->fd = -1;
    return open_common(f, profile, err, errlen);
}
V5File *v5_open_io(const W5IO *io, uint64_t off, uint64_t len, int profile, char *err, size_t errlen) {
    if (!io || !io->pread || !io->size) { fail(err, errlen, "invalid virtual IO vtable"); return NULL; }
    uint64_t total = io->size(io->ctx);
    const int out = off > total || len > total - off;
    V5File *f = out ? NULL : (V5File *)calloc(1, sizeof *f);
    if (!f) { if (io->close) io->close(io->ctx); fail(err, errlen, out ? "segment outside virtual IO stream" : "out of memory"); return NULL; }      /* closed whenever it fails, as in open_common */
    f->fd = -1;
    f->io = *io;
    f->has_io = 1;
    f->base = off;
    f->len = len ? len : (total - off);
    return open_common(f, profile, err, errlen);
}

uint32_t v5_model_kind(const V5File *f, uint32_t i) { return i < f->nm ? f->models[i].kind : 0; }
void v5_info(const V5File *f, uint64_t o[8]) { o[0] = f->rows; o[1] = f->nc; o[2] = f->np; o[3] = f->ns; o[4] = f->nm; o[5] = f->content; o[6] = f->cluster; o[7] = f->order; }
uint32_t v5_tables(const V5File *f, const V5Table **out) { if (out) *out = f->tabs; return f->ntab; }
uint32_t v5_table_next(const V5File *f) { return f->tab_next; }
int v5_col(const V5File *f, uint32_t i, V5Col *out) { if (i >= f->nc) return -1; *out = f->cols[i].c; return 0; }
const uint8_t *v5_extra(const V5File *f, uint32_t part, uint64_t *len) {
    if (part < 5 || part > 6 || !f->extra[part - 5]) { *len = 0; return NULL; }
    *len = f->extra_len[part - 5];
    return f->extra[part - 5];
}
int v5_space(const V5File *f, uint32_t i, uint64_t o[3]) {
    if (i >= f->ns) return -1;
    const uint8_t *x = f->spaces + 24ull * i;
    o[0] = v5f_r32(x + 4); o[1] = r64(x + 8); o[2] = v5f_r32(x + 16);
    return 0;
}
int v5_part(V5File *f, uint32_t col, uint32_t k, V5Part *o, char *err, size_t errlen) {
    if (col >= f->nc || k >= f->cols[col].c.parts) RFAIL("no such partition");
    v5f_Part *p = &f->parts[f->cols[col].plist[k]];
    if (load_tables(f, p, err, errlen)) return -1;
    o->first = p->first; o->rows = p->rows; o->level_off = 0; o->chunks = p->nchunks; o->levels = p->levels; o->flags = p->flags; o->grain = p->grain; o->chunk = p->chunk;
    o->ncols = p->ncols; o->tables = p->tables; o->tables_len = p->blobs;
    return 0;
}
void v5_stats(V5File *f, uint64_t o[2], int reset) { o[0] = f->reads; o[1] = f->read_bytes; if (reset) f->reads = f->read_bytes = 0; }
uint64_t v5_readahead_window(const V5File *f) { return f ? f->ra_win : 0; }

/* ------------------------------------------------------------------ verify */

/* order of two 8 byte bounds of an element type: signed, unsigned or float */
static inline int above(uint32_t e, const uint8_t *a, const uint8_t *b) {
    if (e >> 4 == 6) { double x, y; uint64_t u = r64(a), v = r64(b); memcpy(&x, &u, 8); memcpy(&y, &v, 8); return x > y; }
    return e >> 4 == 4 ? (int64_t)r64(a) > (int64_t)r64(b) : r64(a) > r64(b);
}
/* one element widened to 8 bytes; 0 for NaN */
static inline int bound_of(uint32_t e, const uint8_t *p, uint8_t out[8]) {
    unsigned w = elem_size(e); uint64_t v = rn(p, w);
    if (e == 0x62) { uint32_t u = (uint32_t)v; float s; memcpy(&s, &u, 4); if (s != s) return 0; double d = s; memcpy(&v, &d, 8); }
    else if (e == 0x63) { double d; memcpy(&d, &v, 8); if (d != d) return 0; }
    else if (e >> 4 == 4 && w < 8) v = (uint64_t)((int64_t)(v << (64 - 8 * w)) >> (64 - 8 * w));
    wn(out, v, 8);
    return 1;
}
static inline int check_levels(V5File *f, v5f_Part *p, char *err, size_t errlen) {
    const uint8_t *t = p->tables;
    if (t[0] != p->ncols || !zero(t + 1, 7)) RFAIL("bad level table");
    for (uint32_t k = 0; k < p->ncols; k++) {
        uint32_t e = f->cols[p->cols[k]].c.elem;
        if (v5f_r32(t + 8 + 4 * k) != p->cols[k] || e == 0x61 || f->cols[p->cols[k]].c.rank) RFAIL("bad level table");
        uint64_t at = 8 + up(4ull * p->ncols, 8), prev = 0;
        for (unsigned l = p->levels - 1u; l; l--) {              /* every node lies inside the node above it */
            uint64_t n = nodes_at(p->nchunks, l), here = at + 16 * n * k;
            for (uint64_t i = 0; prev && i < n; i++) if (above(e, t + prev + 16 * (i >> 8), t + here + 16 * i) || above(e, t + here + 16 * i + 8, t + prev + 16 * (i >> 8) + 8)) RFAIL("a level table does not cover the level below");
            prev = here; at += 16 * n * p->ncols;
        }
        for (uint32_t q = 0; q < p->nchunks; q++) {
            uint64_t first = p->flags & 2 ? p->cut[q] : (uint64_t)q << p->chunk;
            v5f_Col *c = &f->cols[p->cols[k]];
            if (load_chunk(f, p->cols[k], p->first + first, NULL, 0, NULL, err, errlen)) return -1;
            uint8_t v[8]; unsigned w = elem_size(e);
            for (uint64_t i = 0; i < c->n; i++) if (bound_of(e, c->data + i * w, v) && (above(e, t + prev + 16ull * q, v) || above(e, v, t + prev + 16ull * q + 8))) RFAIL("a value is outside its level table");
        }
    }
    return 0;
}
int v5_integrity(const V5File *f, W5Integrity *out) {
    if (!f || !out || !f->fixed) return -1;
    const uint8_t *h = f->head, *e = h + VCOL_OFF_HDR_ECC;
    memcpy(out->hdr_sha256,  h + VCOL_OFF_HDR_SHA,  32);
    memcpy(out->meta_sha256, f->fixed + VCOL_B_META_SHA, 32);        /* those of the image: they are there also when the file grows */
    memcpy(out->data_sha256, f->fixed + VCOL_B_DATA_SHA, 32);
    out->hdr_ecc_start  = r64(e);      out->hdr_ecc_size  = r64(e + 8);
    out->meta_ecc_start = r64(e + 16); out->meta_ecc_size = r64(e + 24);
    out->data_ecc_start = r64(e + 32); out->data_ecc_size = r64(e + 40);
    return 0;
}

/* the digest of a partition that is in memory. A chunk table that points outside has none */
static int part_digest(const V5File *f, const v5f_Part *p, const uint8_t *b, uint8_t dg[32]) {
    if (f->ver < 6) { v9_sha256(b, p->len, dg); return 0; }
    const DigBlock t = {b, p->len, p->blobs, p->table, node_size(p), p->nchunks, p->ow, p->su, p->group};
    return dig_part(&t, dg);
}
int v5_verify(V5File *f, char *err, size_t errlen) {
    uint8_t dg[32], *b = NULL;
    if (!SUMS_OFF && f->ver < 6) {                               /* version 6: compared at open, from the digests below it */
        Sha ds; sha_init_big(&ds);
        uint64_t pos = f->dstart, end = f->len - FOOT;
        uint8_t buf[65536];
        while (pos < end) {
            uint64_t step = end - pos > sizeof buf ? sizeof buf : end - pos;
            if (src_read(f, pos, step, buf)) { sha_final(&ds, dg); FAIL("cannot read the file"); }
            sha_update(&ds, buf, step);
            pos += step;
        }
        sha_final(&ds, dg);
        if (memcmp(dg, f->fixed + VCOL_B_DATA_SHA, 32)) FAIL("data digest mismatch");
    }
    for (uint32_t i = 0; i < f->np; i++) {
        v5f_Part *p = &f->parts[i];
        if (!(b = (uint8_t *)malloc(p->len))) FAIL("out of memory");
        if (src_read(f, p->off, p->len, b)) FAIL("cannot read the file");
        if (!SUMS_OFF && (part_digest(f, p, b, dg) || memcmp(dg, f->master + 32 + 80ull * i + 48, 32))) FAIL("partition digest mismatch");
        if (load_tables(f, p, err, errlen)) goto bad;
        uint64_t full = p->nchunks / 256, rest = p->nchunks % 256, te = p->table + full * node_size(p) + (rest ? 8 + rest * (p->ow + (p->flags & 1u)) : 0), q = p->nchunks - 1;
        const uint8_t *nd = b + p->table + (q >> 8) * node_size(p); uint64_t end = p->blobs + r64(nd) + (rn(nd + 8 + (q & 255) * p->ow, p->ow) << p->su);
        uint64_t rows = (p->rows + (1ull << p->grain) - 1) >> p->grain, re = p->rowmap + (rows + 255) / 256 * 260;
        if (!zero(b + te, p->blobs - te) || !zero(b + end, p->len - end) || (p->grain && !zero(b + re, p->table - re))) FAIL("non-zero padding");
        if (p->flags & 4 && check_levels(f, p, err, errlen)) goto bad;
        free(b); b = NULL;
        for (uint32_t k = 0; k < p->ncols; k++)
            for (uint64_t r = p->first; r < p->first + p->rows; r = f->cols[p->cols[k]].first + f->cols[p->cols[k]].n) if (load_chunk(f, p->cols[k], r, NULL, 0, NULL, err, errlen)) goto bad;
    }
    for (uint32_t i = 0; i < f->nm; i++) {
        uint8_t pad[8]; uint64_t e = f->models[i].off + f->models[i].stored, n = up(e, 8) - e;
        if (!model(f, i, err, errlen)) goto bad;
        if (src_read(f, e, n, pad) || !zero(pad, n)) FAIL("non-zero padding");
    }
    return 0;
bad:
    free(b);
    return -1;
}

/* ------------------------------------------------------------------ writer helpers */

/* A new context for every few KiB takes longer than packing them: those given back wait here. Only from zstd 1.5 on, where a used one gives the same bytes as a new one,
 * and none that holds more than 4 MiB */
enum { CCTX_SPARES = 32, CCTX_MOST = 4 << 20 };
static ZSTD_CCtx *cctx_spare[CCTX_SPARES];
static inline ZSTD_CCtx *cctx_take(void) {
    for (int k = 0; k < CCTX_SPARES; k++) {
        if (!__atomic_load_n(&cctx_spare[k], __ATOMIC_RELAXED)) continue;
        ZSTD_CCtx *c = __atomic_exchange_n(&cctx_spare[k], (ZSTD_CCtx *)NULL, __ATOMIC_ACQ_REL);
        if (c) return c;
    }
    return ZSTD_createCCtx();
}
static inline void cctx_give(ZSTD_CCtx *c) {
    if (ZSTD_versionNumber() >= 10500 && ZSTD_sizeof_CCtx(c) <= CCTX_MOST && !ZSTD_isError(ZSTD_CCtx_reset(c, ZSTD_reset_session_and_parameters)))
        for (int k = 0; k < CCTX_SPARES; k++) {
            ZSTD_CCtx *none = NULL;
            if (__atomic_compare_exchange_n(&cctx_spare[k], &none, c, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
        }
    ZSTD_freeCCtx(c);
}
int64_t v5_zstd(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, int level, const uint8_t *dict, size_t dl) {
    ZSTD_CCtx *c = cctx_take();
    if (!c) return -1;
    size_t got = dl ? ZSTD_compress_usingDict(c, dst, cap, src, n, dict, dl, level) : ZSTD_compressCCtx(c, dst, cap, src, n, level);
    cctx_give(c);
    return ZSTD_isError(got) ? -1 : (int64_t)got;
}
int64_t v5_train(uint8_t *dict, size_t cap, const uint8_t *samples, const uint64_t *sizes, uint32_t n) {
    size_t *s = (size_t *)malloc((n + 1ull) * sizeof *s);
    ZDICT_fastCover_params_t q; memset(&q, 0, sizeof q);          /* fixed settings: the search of ZDICT_trainFromBuffer over them takes many times as long */
    if (!s) return -1;
    for (uint32_t i = 0; i < n; i++) s[i] = (size_t)sizes[i];
    q.k = 200; q.d = 8; q.f = 18; q.accel = 1; q.splitPoint = 1; q.zParams.compressionLevel = 3;
    size_t got = ZDICT_trainFromBuffer_fastCover(dict, cap, samples, s, n, q);
    free(s);
    return ZDICT_isError(got) ? -1 : (int64_t)got;
}
void v5_free(void *p) { gsrvt_free_buf(p); }
static inline int64_t tensor_try(const uint8_t *data, uint32_t elem, uint32_t rank, const uint64_t *shape, double max_rmse, double aim, int level, uint8_t **out) {
    static const uint8_t code[12] = {0x61, 0, 0x62, 0x63, 0x40, 0x41, 0x42, 0x43, 0x50, 0x51, 0x52, 0x53};
    int dt = 0; uint64_t items = 1; size_t len = 0;
    while (dt < 12 && code[dt] != elem) dt++;
    if (dt == 12 || rank < 1 || rank > 8) return -1;
    for (uint32_t k = 0; k < rank; k++) items *= shape[k];
    GSRVTConfig cfg;
    gsrvt_default_config(&cfg, (uint8_t)dt, (uint8_t)rank, shape);
    cfg.lossless_mode = !(max_rmse > 0);
    cfg.tau_stop = (float)aim;
    cfg.write_stats_tail = 0;                                         /* the tail holds the time the encoding took: files would differ from run to run */
    if (level > 0) cfg.zstd_level = (uint8_t)(level > 19 ? 19 : level);
    *out = NULL;
    uint64_t w = elem_size(elem);
    if (gsrvt_write_memory(data, items * w, 1, (uint8_t)dt, (uint8_t)rank, shape, &cfg, NULL, out, &len) != GSRVT_OK) return -1;
    uint8_t *back = (uint8_t *)malloc(items * w + 1);              /* the error is measured on what a reader gets */
    GSRVTReader *t = NULL;
    double sum = 0;
    int ok = back && gsrvt_open_memory(*out, len, &t) == GSRVT_OK && gsrvt_read_step(t, 0, back, items * w) == GSRVT_OK;
    if (t) gsrvt_close(t);
    for (uint64_t i = 0; ok && i < items; i++) {
        uint8_t x[8], y[8]; double a, b; uint64_t u, v;
        if (!memcmp(data + i * w, back + i * w, w)) continue;
        if (elem == 0x61 || !bound_of(elem, data + i * w, x) || !bound_of(elem, back + i * w, y)) { ok = 0; break; }
        u = r64(x); v = r64(y);
        if (elem >> 4 == 6) { memcpy(&a, &u, 8); memcpy(&b, &v, 8); } else if (elem >> 4 == 4) { a = (double)(int64_t)u; b = (double)(int64_t)v; } else { a = (double)u; b = (double)v; }
        sum += (a - b) * (a - b);
    }
    free(back);
    if (!ok || !(sum <= max_rmse * max_rmse * (double)items)) { gsrvt_free_buf(*out); *out = NULL; return -1; }
    return (int64_t)len;
}
/* shape[0] = rows. The archive keeps the root mean square error within max_rmse (0: bit exact), or -1. The codec aims at an error per patch and may
 * miss the limit of the whole chunk, so stricter aims are tried too */
int64_t v5_tensor(const uint8_t *data, uint32_t elem, uint32_t rank, const uint64_t *shape, double max_rmse, int level, uint8_t **out) {
    int64_t n = -1;
    for (double aim = max_rmse; n < 0 && aim >= max_rmse / 4; aim /= 2) {
        n = tensor_try(data, elem, rank, shape, max_rmse, aim, level, out);
        if (!(max_rmse > 0)) break;
    }
    return n;
}

static inline int keeps(const uint8_t *a, const uint8_t *b, uint64_t items, uint32_t elem, double limit) {
    double sum = 0; unsigned w = elem_size(elem);
    for (uint64_t i = 0; i < items; i++) {
        uint8_t x[8], y[8]; double p, q; uint64_t u, v;
        if (!memcmp(a + i * w, b + i * w, w)) continue;
        if (elem == 0x61 || !bound_of(elem, a + i * w, x) || !bound_of(elem, b + i * w, y)) return 0;
        u = r64(x); v = r64(y);
        if (elem >> 4 == 6) { memcpy(&p, &u, 8); memcpy(&q, &v, 8); } else if (elem >> 4 == 4) { p = (double)(int64_t)u; q = (double)(int64_t)v; } else { p = (double)u; q = (double)v; }
        sum += (p - q) * (p - q);
    }
    return sum <= limit * limit * (double)items;
}
int64_t v5_tensor_set(const uint8_t *data, uint32_t elem, uint32_t rank, const uint64_t *shape, uint32_t chunks, double max_rmse, int level, uint8_t *ok, uint8_t **out) {
    static const uint8_t code[12] = {0x61, 0, 0x62, 0x63, 0x40, 0x41, 0x42, 0x43, 0x50, 0x51, 0x52, 0x53};
    int dt = 0; uint64_t bytes = elem_size(elem); size_t len = 0, n = 0;
    while (dt < 12 && code[dt] != elem) dt++;
    if (dt == 12 || rank < 1 || rank > 8 || !chunks) return -1;
    for (uint32_t k = 0; k < rank; k++) bytes *= shape[k];
    GSRVTConfig cfg;
    gsrvt_default_config(&cfg, (uint8_t)dt, (uint8_t)rank, shape);
    cfg.lossless_mode = !(max_rmse > 0); cfg.tau_stop = (float)max_rmse; cfg.seq_mode = GSRVT_SEQ_NONE; cfg.write_stats_tail = 0;
    if (level > 0) cfg.zstd_level = (uint8_t)(level > 19 ? 19 : level);
    *out = NULL;
    if (gsrvt_write_memory(data, bytes * chunks, chunks, (uint8_t)dt, (uint8_t)rank, shape, &cfg, NULL, out, &len) != GSRVT_OK) return -1;
    uint8_t *head = NULL, *back = (uint8_t *)malloc(bytes + 1); GSRVTReader *t = NULL;
    int good = back && gsrvt_split_head(*out, len, &head, &n) == GSRVT_OK && gsrvt_open_memory(head, n, &t) == GSRVT_OK;
    for (uint32_t k = 0; good && k < chunks; k++) {                /* measured on what a reader gets */
        uint8_t *p = NULL; size_t m = 0;
        ok[k] = gsrvt_split_step(*out, len, k, &p, &m) == GSRVT_OK && gsrvt_read_payload(t, p, m, back, bytes) == GSRVT_OK && keeps(data + k * bytes, back, bytes / elem_size(elem), elem, max_rmse);
        gsrvt_free_buf(p);
    }
    gsrvt_close(t); gsrvt_free_buf(head); free(back);
    if (!good) { gsrvt_free_buf(*out); *out = NULL; return -1; }
    return (int64_t)len;
}
int64_t v5_tensor_part(const uint8_t *archive, uint64_t len, int64_t part, uint8_t **out) {
    size_t n = 0;
    *out = NULL;
    return (part < 0 ? gsrvt_split_head(archive, len, out, &n) : gsrvt_split_step(archive, len, (uint32_t)part, out, &n)) == GSRVT_OK ? (int64_t)n : -1;
}
int64_t v5_tensor_raw(const uint8_t *archive, uint64_t len, uint8_t **out) {
    size_t n = 0;
    *out = NULL;
    return gsrvt_rawify(archive, (size_t)len, out, &n) == GSRVT_OK ? (int64_t)n : -1;
}
int64_t v5_zstd_prefix(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, int level, const uint8_t *prefix, size_t plen) {
    ZSTD_CCtx *c = ZSTD_createCCtx();
    if (!c) return -1;
    ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, level);
    if (n + plen > 1u << 17) ZSTD_CCtx_setParameter(c, ZSTD_c_enableLongDistanceMatching, 1);
    ZSTD_CCtx_refPrefix(c, prefix, plen);
    size_t got = ZSTD_compress2(c, dst, cap, src, n);
    ZSTD_freeCCtx(c);
    return ZSTD_isError(got) ? -1 : (int64_t)got;
}
int64_t v5_pack(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, size_t step, int level, double ns_byte, const double *ns, uint32_t allow, int *code) {
    uint32_t cnt[256] = {0}, used = 0; uint8_t *own = NULL; int64_t best = (int64_t)n;
    if (cap < 3 * n + 2048) return -1;                            /* the best so far, and room for a coder that may grow by half */
    if (step > 1) {
        if (!(own = (uint8_t *)malloc(n + 1))) return -1;
        if (step <= 255) vk()->pick(own, src, n, (uint32_t)step); else for (size_t i = 0; i < n; i++) own[i] = src[i * step];
        src = own;
    }
    vk()->count(cnt, src, n);
    double bits = 0;
    for (int k = 0; k < 256; k++) if (cnt[k]) { used++; bits += cnt[k] * log2((double)n / cnt[k]); }
    *code = V5_LOAD;
    if (n && used == 1 && (allow & 1)) { dst[0] = src[0]; *code = V5_CONST; free(own); return 1; }
    double price = (double)n * ns_byte, size = bits / 8;
    uint8_t *tmp = dst + n + 1024; size_t room = cap - n - 1024;
    if (n) memcpy(dst, src, n);
    if (level >= 0 && n > 16) {
        if (level > 6 && n >= 4096 && v5_repeats(src, n) < n / 1024) level = 1;      /* nothing repeats: a long search would end with the same bytes */
        int64_t z = allow & 8 ? accel_zstd(tmp, room, src, n, level) : -1;
        if (z < 0) z = v5_zstd(tmp, room, src, n, level, NULL, 0);
        if (z > 0 && (double)z * ns_byte + ns[V5_ZSTD] * (double)n < price) { price = (double)z * ns_byte + ns[V5_ZSTD] * (double)n; best = z; *code = V5_ZSTD; memcpy(dst, tmp, (size_t)z); }
        if ((allow & 2) && n >= 512 && used > 1) {                /* only when the statistics promise a gain */
            if ((size + 144) * ns_byte + ns[V5_HUFFMAN] * (double)n < price && (z = v5_huffman(tmp, room, src, n)) > 0 && (double)z * ns_byte + ns[V5_HUFFMAN] * (double)n < price) {
                price = (double)z * ns_byte + ns[V5_HUFFMAN] * (double)n; best = z; *code = V5_HUFFMAN; memcpy(dst, tmp, (size_t)z);
            }
            if ((size + 52 + 2 * used) * ns_byte + ns[V5_ANS] * (double)n < price && (z = v5_ans(tmp, room, src, n)) > 0 && (double)z * ns_byte + ns[V5_ANS] * (double)n < price) { price = (double)z * ns_byte + ns[V5_ANS] * (double)n; best = z; *code = V5_ANS; memcpy(dst, tmp, (size_t)z); }
        }
        if ((allow & 4) && n >= 1024 && *code == V5_ZSTD) {        /* LZ with context modelled literals, where LZ already won: slow to write, so only when asked to optimize */
            uint32_t la;
            if ((z = v5_lzma(tmp, room, src, n, &la)) > 0 && (double)z * ns_byte + ns[V5_LZMA] * (double)n < price) { best = z; *code = V5_LZMA; memcpy(dst, tmp, (size_t)z); }
        }
    }
    free(own);
    return best;
}
#undef MAX_HEAD
#undef MAX_META
#undef MAX_CHUNK
#undef MAX_REG
#undef MAX_WORK
#undef MAX_MODEL
#undef crc_of
#undef FAIL
#undef RFAIL
#undef ANS_LOW
#undef PRED_LOOPS
#undef NUM_LOOPS
#undef WITH
#undef NUM_LOOPS2
#undef BY_WIDTH
#undef TABLE_LOOP
#undef TABLE_LOOPS
#undef NEED
#undef ROOM
#undef PLAIN
