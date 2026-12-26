/* utils/partitions/lookups/gen.c: the numbers that partition files and their lookup file are made of, computed from numbers and bytes alone. Nothing here opens a set,
 * a lookup file or a table; the header hashes of many files are the only thing that reads files. Part of vcol.c, which is to include it before lookups/parser.c; compiled by
 * itself it is empty. lookups.h is to declare what is not static here.
 * STATE: written 2026-12-25; compiled and tested against Python only in a scratch folder; part of vcol.c since 2026-12-25, not compiled there yet, nobody calls it yet.
 *
 * WHAT, by the sections of .dmp/.partitions/vcol partition lookup layout v1.txt
 *     1   partition id (32 bytes at 88 of the file) and set id         ptn_id_put, ptn_id_get, ptn_set_id_new
 *     2   key (header hash | partition id), end hash, CRC of the end   ptn_key, ptn_end_hash, ptn_tail_crc
 *     5   hash table: its size, the width of an index, the first slot   ptn_slot_bits, ptn_index_width, ptn_slot_first, ptn_slots_first
 *    10   formula groups: the shuffle of 0 .. n-1, both ways            ptn_shuffle_init, ptn_shuffle, ptn_unshuffle, ptn_shuffle_many
 *    23   time stamp t1 and salt                                       ptn_stamp_at, ptn_stamp_now, ptn_salt, ptn_salt_core
 *    24   header hash, of one header or of many files                  ptn_header_hash, ptn_header_hash_db, ptn_header_hash_files
 *
 * VECTORS. On x86-64 with AVX2 (asked while the program runs: cpu_can; VCOL_KERNELS=plain or sse2 keeps it off) four at a time: salts, shuffles, first slots.
 *   Before a vector path is used the first time it is compared with the plain one on fixed numbers; one that differs is never used, and the log says so.
 *   The plain salt is compared with the example of section 23 first: when that is wrong, no salt is made at all. So are the constants of the 256 primes.
 *   Header hashes of many files: one file per thread (section 24). SHA-256 itself is that of libcrypto, which uses the SHA instructions of the processor.
 *   Every path gives the same bytes on every processor. All numbers in bytes are little endian, also on a big endian machine. */
#ifndef VCOL_UTILS_INSIDE
typedef int ptn_gen_part_of_vcol_c;
#else

typedef unsigned __int128 pgen_u128;
#define PGEN_GOLD 0x9E3779B97F4A7C15ull
static inline void pgen_put64(uint8_t *p, uint64_t v) { for (int k = 0; k < 8; k++) p[k] = (uint8_t)(v >> 8 * k); }
static inline uint64_t pgen_get64(const uint8_t *p) { uint64_t v = 0; for (int k = 7; k >= 0; k--) v = v << 8 | p[k]; return v; }
static inline void pgen_put_words(uint8_t *p, const uint64_t w[4]) { for (int k = 0; k < 4; k++) pgen_put64(p + 8 * k, w[k]); }

/* ================================================================ 1. partition id */

/* | 0 number u64 | 8 set id 16 | 24 kind u8 | 25 version u8 | 26 flags u16 | 28 CRC-32 of the 28 bytes before | */
typedef struct { uint64_t number; uint8_t set[16]; uint8_t kind, version; uint16_t flags; } PtnId;
enum { PTN_KIND_IMAGE = 1, PTN_KIND_DB = 2 };
enum { PTN_ID_VERSION = 1 };
enum { PTN_ID_MAPS = 1 };                                             /* flags: holds the maps of groups (section 10) */
#define PTN_ID_FLAGS_KNOWN 1u

/* random, once for a dataset or database. Never all zero */
int ptn_set_id_new(uint8_t set[16], char *err, size_t errlen) {
    VU_ERR;
    static const uint8_t zero[16];
    for (int k = 0; k < 4; k++) {
        if (v9_random_bytes(set, 16)) break;
        if (memcmp(set, zero, 16)) return VU_OK;
    }
    memset(set, 0, 16);
    return vu_fail(err, errlen, VU_E_IO, "no random bytes for a set id");
}
int ptn_id_put(const PtnId *d, uint8_t out[32], char *err, size_t errlen) {
    VU_ERR;
    if (d->kind != PTN_KIND_IMAGE && d->kind != PTN_KIND_DB) return vu_fail(err, errlen, VU_E_ARG, "a partition is an image or container (1) or a database file (2)");
    if (d->version != PTN_ID_VERSION) return vu_fail(err, errlen, VU_E_ARG, "partition ids of version %u are not known", d->version);
    if (d->flags & ~PTN_ID_FLAGS_KNOWN) return vu_fail(err, errlen, VU_E_ARG, "flags of a partition id that are not known: 0x%x", d->flags);
    pgen_put64(out, d->number);
    memcpy(out + 8, d->set, 16);
    out[24] = d->kind; out[25] = d->version; out[26] = (uint8_t)d->flags; out[27] = (uint8_t)(d->flags >> 8);
    const uint32_t c = box_crc(out, 28);
    for (int k = 0; k < 4; k++) out[28 + k] = (uint8_t)(c >> 8 * k);
    return VU_OK;
}
/* VU_E_CORRUPT: damaged, or no id at all. VU_E_UNSUPPORTED: of a later version, or with flags that this program does not know */
int ptn_id_get(const uint8_t in[32], PtnId *o, char *err, size_t errlen) {
    VU_ERR;
    memset(o, 0, sizeof *o);
    const uint32_t c = (uint32_t)in[28] | (uint32_t)in[29] << 8 | (uint32_t)in[30] << 16 | (uint32_t)in[31] << 24;
    if (box_crc(in, 28) != c) return vu_fail(err, errlen, VU_E_CORRUPT, "the partition id is damaged: its CRC is wrong");
    const uint16_t flags = (uint16_t)(in[26] | in[27] << 8);
    if (in[25] != PTN_ID_VERSION) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a partition id of version %u: a later program wrote it", in[25]);
    if (in[24] != PTN_KIND_IMAGE && in[24] != PTN_KIND_DB) return vu_fail(err, errlen, VU_E_CORRUPT, "a partition id of kind %u", in[24]);
    if (flags & ~PTN_ID_FLAGS_KNOWN) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a partition id with flags 0x%x: a later program wrote it", flags);
    o->number = pgen_get64(in);
    memcpy(o->set, in + 8, 16);
    o->kind = in[24]; o->version = in[25]; o->flags = flags;
    return VU_OK;
}

/* ================================================================ 2. key, end hash, CRC of the end */

void ptn_key(const uint8_t header_hash[32], const uint8_t id[32], uint8_t key[64]) { memcpy(key, header_hash, 32); memcpy(key + 32, id, 32); }

/* SHA-256 of pieces back to back. The end hash (section 2): one image alone: its last 72 bytes. Container: last 72 bytes | list of the segments | header hash of every image
 * in the list. Database file: trailer | file root | for every table with tiles in it: its list and the header hashes of its images (those with PTN_HASH_NO_SALT). Which
 * bytes these are is the business of the caller, who has the file */
typedef struct { const void *p; uint64_t n; } PtnPiece;
void ptn_end_hash(const PtnPiece *piece, uint32_t n, uint8_t out[32]) {
    Sha s;
    sha_init_big(&s);
    for (uint32_t k = 0; k < n; k++) if (piece[k].n) sha_update(&s, (const uint8_t *)piece[k].p, piece[k].n);
    sha_final(&s, out);
}
uint32_t ptn_tail_crc(const uint8_t last72[72]) { return box_crc(last72, 72); }      /* 'files', offset 120: of the 72 bytes before the logical end */

/* ================================================================ 5. hash table */

/* h: 2^h slots, at most half of them used. At least 2 slots */
uint32_t ptn_slot_bits(uint64_t files) {
    uint32_t h = 1;
    while (h < 62 && (1ull << h) / 2 < files) h++;
    return h;
}
/* the width of a slot: 0 1 2 3 = 1 2 4 8 bytes. A slot holds index + 1, 0 is empty */
uint32_t ptn_index_width(uint64_t files) { return files <= 0xFFull ? 0 : files <= 0xFFFFull ? 1 : files <= 0xFFFFFFFFull ? 2 : 3; }
/* top h bits of number x 0x9E3779B97F4A7C15 mod 2^64. h 0: the one slot there is */
uint64_t ptn_slot_first(uint64_t number, uint32_t h) { return h ? (number * PGEN_GOLD) >> (64 - (h > 63 ? 63 : h)) : 0; }

/* ================================================================ 10. the shuffle of a formula group */

/* h: smallest number >= 1 with 4^h >= n. x = left h bits | right h bits. four rounds (left, right) = (right, left xor (mix(right xor key i) mod 2^h)), again while the result >= n.
 * key i = mix(seed + i). mix = splitmix64: z + 0x9E3779B97F4A7C15, then its two products */
typedef struct { uint64_t n, mask, key[4]; uint32_t h; } PtnShuffle;
static inline uint64_t pgen_mix(uint64_t z) {
    z += PGEN_GOLD;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
int ptn_shuffle_init(PtnShuffle *f, uint64_t seed, uint64_t n, char *err, size_t errlen) {
    VU_ERR;
    memset(f, 0, sizeof *f);
    if (!n) return vu_fail(err, errlen, VU_E_ARG, "a group of no rows has nothing to shuffle");
    uint32_t h = 1;
    while (h < 32 && (1ull << (2 * h)) < n) h++;                      /* 4^32 = 2^64 is above every n */
    f->n = n; f->h = h; f->mask = (1ull << h) - 1;                       /* h <= 32 */
    for (int i = 0; i < 4; i++) f->key[i] = pgen_mix(seed + (uint64_t)i);
    return VU_OK;
}
static inline uint64_t pgen_rounds(const PtnShuffle *f, uint64_t v) {
    uint64_t l = v >> f->h, r = v & f->mask;
    for (int i = 0; i < 4; i++) { const uint64_t t = l ^ (pgen_mix(r ^ f->key[i]) & f->mask); l = r; r = t; }
    return l << f->h | r;
}
static inline uint64_t pgen_rounds_back(const PtnShuffle *f, uint64_t v) {
    uint64_t l = v >> f->h, r = v & f->mask;
    for (int i = 3; i >= 0; i--) { const uint64_t t = r ^ (pgen_mix(l ^ f->key[i]) & f->mask); r = l; l = t; }
    return l << f->h | r;
}
/* place of row x (0 .. n-1), and back. UINT64_MAX: x is not below n */
uint64_t ptn_shuffle(const PtnShuffle *f, uint64_t x) {
    if (x >= f->n) return UINT64_MAX;
    do x = pgen_rounds(f, x); while (x >= f->n);                      /* a mix of 0 .. 4^h - 1: it comes back below n, on average in fewer than 4 turns */
    return x;
}
uint64_t ptn_unshuffle(const PtnShuffle *f, uint64_t y) {
    if (y >= f->n) return UINT64_MAX;
    do y = pgen_rounds_back(f, y); while (y >= f->n);
    return y;
}

/* ================================================================ 23. time stamp and salt */

/* t1, 80 bits, highest field first: year as 4 decimal digits of 4 bits | month 4 | day 5 | day of the week 3, 0 = Sunday | hour 5 | minute 6 | second 6 | ms 10 | us 10 | ns 10 |
 * daylight saving 1, always 0: UTC | leap year 1 | version 3: 1.   out: t1 in 10 bytes, little endian */
int ptn_stamp_at(int64_t sec, uint32_t ns, uint8_t out[10], char *err, size_t errlen) {
    VU_ERR;
    memset(out, 0, 10);
    if (ns > 999999999u) return vu_fail(err, errlen, VU_E_ARG, "more than 999,999,999 nanoseconds");
    const time_t t = (time_t)sec;
    struct tm g;
#ifdef _WIN32
    if ((int64_t)t != sec || gmtime_s(&g, &t)) return vu_fail(err, errlen, VU_E_ARG, "a time that cannot be written as a date");
#else
    if ((int64_t)t != sec || !gmtime_r(&t, &g)) return vu_fail(err, errlen, VU_E_ARG, "a time that cannot be written as a date");
#endif
    const int y = g.tm_year + 1900;
    if (y < 0 || y > 9999) return vu_fail(err, errlen, VU_E_ARG, "the year %d does not fit in four digits", y);
    const int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    pgen_u128 v = (pgen_u128)((y / 1000) << 12 | (y / 100 % 10) << 8 | (y / 10 % 10) << 4 | y % 10);
#define PGEN_FIELD(bits, x) v = v << (bits) | (pgen_u128)(uint64_t)(x)
    PGEN_FIELD(4, g.tm_mon + 1); PGEN_FIELD(5, g.tm_mday); PGEN_FIELD(3, g.tm_wday); PGEN_FIELD(5, g.tm_hour); PGEN_FIELD(6, g.tm_min); PGEN_FIELD(6, g.tm_sec);
    PGEN_FIELD(10, ns / 1000000u); PGEN_FIELD(10, ns / 1000u % 1000u); PGEN_FIELD(10, ns % 1000u); PGEN_FIELD(1, 0); PGEN_FIELD(1, leap); PGEN_FIELD(3, 1);
#undef PGEN_FIELD
    for (int k = 0; k < 10; k++) out[k] = (uint8_t)(v >> 8 * k);
    return VU_OK;
}
int ptn_stamp_now(uint8_t out[10], char *err, size_t errlen) {
    VU_ERR;
    struct timespec t;
    if (clock_gettime(CLOCK_REALTIME, &t)) { memset(out, 0, 10); return VU_SYS("the clock"); }
    return ptn_stamp_at((int64_t)t.tv_sec, (uint32_t)t.tv_nsec, out, err, errlen);
}

/* x1 = rows << 64 | columns.  x = ((x1 q1) mod r1) xor ((x1 r1) mod q1).  a = t1 << 65 | f1 << 1 | 1.  f = a^30.  q2 = f / p3, r2 = f mod p3.
 * s = low(q2) xor rot(r2) xor low(f).  core = low((x + s) xor 2 x s).  salt = core xor 32 random bytes.  low: mod 2^256, rot: the halves of 128 bits change places.
 * p1, p2, p3: three different primes of the 256 below, picked at random for every salt, every set of three as likely as any other (256 choose 3 = 2,763,520 sets).
 *   Of the three, p3 is the largest: then p1 and p2 are below p3, and q1 = p1 p2 / p3 is below p1, so below 2^256. Which two are p1 and p2 does not matter.
 *   q1 = p1 p2 / p3 and r1 = p1 p2 mod p3 are made for each salt, x by long division (r1 can be any number below p3).
 * f, up to 4,350 bits, is never made: r2 = a^30 mod p3 (Montgomery), low(f) by products mod 2^256, low(q2) = (low(f) - r2) / p3 mod 2^256 (p3 is odd).
 * What a prime needs (1 / p mod 2^256, 2^512 mod p, ...) is made from it once, at the first salt, and checked. The example of section 23 has its own three primes */
typedef struct { uint8_t t1[10]; uint64_t size, rows, cols; } PtnSaltIn;

/* the 256 primes of .dmp/.partitions/256_random_256bit_primes_hex.txt, in its order, each of 256 bits: 4 words of 64, lowest first.
 * Fixed for ever: a pick names them by their place here */
static const uint64_t PGEN_PRIMES[256][4] = {
    {0x3d42dee54d78a5efull, 0x491ff05d011ddfd0ull, 0x34488b3f726c80faull, 0xe95a484f411d086bull},      /* 0 */
    {0x7bd850e7e944d01full, 0x5c374ac380fda704ull, 0x195bf7b8253668fbull, 0xebbb0b23a7f47fc2ull},
    {0x2af0a71720ed5e35ull, 0x1304631bc96c6e46ull, 0xe281e456174ebfacull, 0xedd87fee5e371815ull},
    {0x51ad8e83874d0d41ull, 0x14c7ae5de957732aull, 0xfb41eac92505515bull, 0xac05f570ba2e6211ull},
    {0x145e94105f8cc5fdull, 0x6ad34e7c2c70c0a8ull, 0x23caec01a850cb87ull, 0x8b2a7579cf77a131ull},
    {0x1d6fb6ce732130b7ull, 0x585e654e0f57d646ull, 0xfd5eabe4a5c58cf3ull, 0xc5af7f46730fa3e1ull},
    {0x04ee0f05eab5119full, 0x75282dc287a2aad4ull, 0x96e1ef7f18068bc1ull, 0x848f266087a4c463ull},
    {0xfbcedd320f19288bull, 0x9298e3f6f740fe7dull, 0xb9ba2a6d81a1323full, 0xa4139cb0715c30e2ull},
    {0x22bf219e1ca720cfull, 0x920a723bbec359b7ull, 0xbca7668a45b2e616ull, 0xc701a422277fd1a6ull},      /* 8 */
    {0xc67586d36be957a7ull, 0xa6a211a2ce373323ull, 0xffd66e88ac965fd9ull, 0xae9aaa09491def77ull},
    {0x4bdc8e58d313ff65ull, 0xdda4cae6ec05f8f0ull, 0x0d176ce4748de6a7ull, 0xf266bd9008d1a818ull},
    {0xec1227700407fcabull, 0x906e912d7b297a14ull, 0x271d86c2cfd4eefeull, 0xedb1be38aae707a5ull},
    {0x6788b9b19c918237ull, 0x9e44f66cdc472d2bull, 0xaea3d0e7daffc0cdull, 0xdcaa11f8d799bfb7ull},
    {0xdae84a57bba7f585ull, 0xb0ab37aae58631f1ull, 0xc177e4fc97940939ull, 0xd1e8b41ec04c52c1ull},
    {0xc729d322bc9a93f3ull, 0xf9dabc8255356b1aull, 0x13dc487587570316ull, 0xd734e248eff7a36aull},
    {0xcd445cf352ce2c71ull, 0x335201418fe48f23ull, 0xb13ff858f31b07b9ull, 0xee619023dfc6f764ull},
    {0xa9139c858624a237ull, 0xe64b1370ca7871bcull, 0xdffbd5616b3dd395ull, 0x8ce2c716b98fa6c9ull},      /* 16 */
    {0xa3bba2bcf10ca191ull, 0x7cd711b52916a376ull, 0x28d81513f2b81a0full, 0xeafed31916051e5eull},
    {0x05c62b9fc15c2fcbull, 0xaa66cca52b01ecf9ull, 0x2375a0edb5e27debull, 0xf62bb4cc5fcd49d4ull},
    {0x438388adeaf34ffbull, 0x6b14bb538a39e987ull, 0xb5b1807ab92d4183ull, 0xdac546f6a2b346e2ull},
    {0x66516144d35a98a3ull, 0xb807cf80b912d202ull, 0x5694079d22f570d2ull, 0xc0f2db51f266a815ull},
    {0xe2d0c41112f76f4dull, 0x8ce6e937b94e360bull, 0xf9d4f0c407c16d31ull, 0xc24b10f666554bf4ull},
    {0x8d2790044a167845ull, 0x2b566b3659bd28a3ull, 0xd3d51ac6167960f6ull, 0xd97f4a3667df6ef2ull},
    {0x69904d9309ee715full, 0xa5b48b0c95c5f724ull, 0xf874a45c6d9b3fa5ull, 0xa51a98eec537eb92ull},
    {0x2b37ea5db3b5b5c7ull, 0x5825be8985c77a4dull, 0x2c8b07bb8ce7044full, 0x9d25a79a86dd37b2ull},      /* 24 */
    {0xf3da056c4f4282e3ull, 0xf53ccf9972c1f286ull, 0x7b9efd1a919b5900ull, 0xbe42b3a4d782e537ull},
    {0x4ba7cdd0f02392f7ull, 0x1dd115bd4d00a299ull, 0xa9a6a346e30c5eaaull, 0xe9a1d75dac122b69ull},
    {0xaf325a3136247c89ull, 0x6df3c06d5170a7f2ull, 0x24218fb98e8bbd8aull, 0xf34dc210806849b8ull},
    {0x2ee15a0d68d37c63ull, 0x2a3a3478a1121908ull, 0x3b5c47d04340f551ull, 0x8d28eff8239e92a8ull},
    {0xb8f1ec7a77d58155ull, 0x7ee51205aa7bfa73ull, 0xe7f8a665d08bf701ull, 0xb172a2b448390565ull},
    {0x6694ccd3e59acc2dull, 0x9f3d2b61ccd8c0f2ull, 0x65a5d9329e9d1ecaull, 0x908dbad07fc2d594ull},
    {0xc888f2cdf0321b8full, 0xa2d3c841d7e1cb04ull, 0xe6b14f5fea165a8full, 0xed1ccc429a246662ull},
    {0xfb0ab5aa24047801ull, 0x7bd81b7198172da8ull, 0x6aafec8b7b2ee5d6ull, 0xa8235bf6056a96b7ull},      /* 32 */
    {0x98bf4808496ddce9ull, 0xcb78a45b76c171c6ull, 0xce91dd170dc0d904ull, 0x8547f48bd22e25e5ull},
    {0x0b8df44101031113ull, 0xe2b9b1cc713e35e8ull, 0xa625d7cca3f5c9deull, 0xaee96b78e7ec76c4ull},
    {0x473275ae94f2bfb7ull, 0x78ef0bb3652e2a1eull, 0xcdc3026f5755fcd5ull, 0x8a340e2f85c2f419ull},
    {0x39b300fd5c7bcfb7ull, 0x8e1e4794ad9c779aull, 0x0287ce5dd5f539d6ull, 0x819888c8d1c70cf8ull},
    {0xddf6fa10ae327a63ull, 0xfba5dc586c856965ull, 0x808910c84f450fa9ull, 0xf38f7fab7ffae366ull},
    {0x20ed26a2fe1f6e91ull, 0x956e67e369177dadull, 0x0a023ef36cf47489ull, 0x9de85b11b1394514ull},
    {0xafb30f610b9c6e6dull, 0x547e1739e605876dull, 0xf73157d817fe7af2ull, 0xbf4515f7d5ffb465ull},
    {0x9a0853325feb1347ull, 0xb1c7673ac6282687ull, 0xf2aaeb9a48c818a4ull, 0xfbd79b74a7d59670ull},      /* 40 */
    {0xdc9e856f5ebd2727ull, 0x95a6fca71106c78eull, 0xe5980d487c0b8695ull, 0xf866969a086613a0ull},
    {0x2819f8cd39018a73ull, 0x4adabd410b609b0bull, 0x60aba1090e64b43cull, 0xdb53b2c0b224ee17ull},
    {0x7159003062625761ull, 0xb85f2507ea646ac8ull, 0x609ee300b61be6f2ull, 0xb3ea92cbe1e7dcbdull},
    {0x568b9f77e9d6ecc7ull, 0xfd7d8bc316dd3b55ull, 0x9df687766b2d6004ull, 0xa66796787a06d498ull},
    {0x04d8e50aa5de350dull, 0xfef70efe5d52180eull, 0x82a2aadef7044c7cull, 0xc8f2bef22fab912eull},
    {0xf14acb26bb1b5521ull, 0x456e41df899acbd5ull, 0x6ee755fc2269346dull, 0xc5e19f976a03531bull},
    {0x0873fe890348b749ull, 0x4ca935e6defb9af8ull, 0x3dadaf2f0c37bdcfull, 0xf0912bfb8142a55bull},
    {0xc8567ba3674a89e9ull, 0xa09a6d4979f80a97ull, 0x9301851abfd81c5aull, 0x9ed6b04725b1711dull},      /* 48 */
    {0xb8f26d5cd8f62bd7ull, 0x3f15af25bc0324ebull, 0x0ac33ccc61a456d7ull, 0xd493f698363e85c8ull},
    {0x0c97a9aab9876897ull, 0x2f900cc4b7405347ull, 0x30ec87e35d126b9bull, 0xe67e321c1d07bd29ull},
    {0x4ea7f89e3ffb8d59ull, 0x42dd09dfb9a73bdeull, 0x308f344b97c5209bull, 0xee915f8ae451e36full},
    {0x2cfa3cf8dc4b6011ull, 0x9b08918cdc2a609dull, 0xa982b6481b939afbull, 0xd33378ca751c8bdbull},
    {0xb6ebc44534c54f0bull, 0xb5fa1eb6da9973a5ull, 0x6f0c994eb88d92cfull, 0xd643e1d32f89eb90ull},
    {0xf56d0f2414192d79ull, 0x0357523afaff5f59ull, 0x3b918369296e5735ull, 0xa68899e2b8161699ull},
    {0xe3bee64715ca8211ull, 0xe7baafd4ec733742ull, 0xa7aa4636def90b3dull, 0xd7a6da3ef70698f4ull},
    {0x34ac2c7721bff011ull, 0x1a9a289e2d35b11bull, 0x68d6ae49b61761f3ull, 0xdeae88d1c32428f3ull},      /* 56 */
    {0x4114ad8b7d6989c9ull, 0x716fc3d3605b092cull, 0xc661bdcd0920ba17ull, 0xbdd3bde971d80a0bull},
    {0x9933d4da3baf1eb1ull, 0x1d01f0bf4c379154ull, 0x8eec56439d8a9ab6ull, 0x877004b95694ee2bull},
    {0x59f427d48da0b3ebull, 0xdaee63da3838e06dull, 0x6148dca1ed367b58ull, 0xe25fd315a2c7059bull},
    {0xfdfd01d27df21a95ull, 0xd19ab2cc60da70d5ull, 0x09e8c13688748c3dull, 0xdaab151fc2787acaull},
    {0xf95b8e8f4905624dull, 0xf605368e560b3acaull, 0x5e6bb398b78f535aull, 0xc59a01d68f8a1133ull},
    {0xd699fafbfa66af05ull, 0x6bc5a20c4d9d73a6ull, 0x35a433713650ac8bull, 0xaf661b22d1dfc926ull},
    {0x973a3e25981019fbull, 0xf8abfbbf6fe41ce1ull, 0x243e392da14b85bfull, 0xf2a1b7448aafb793ull},
    {0x7f1e6e286553f8a7ull, 0x9119e8519a1dbff5ull, 0xbeeba85de8098428ull, 0xa8a0803b2e8caab8ull},      /* 64 */
    {0xd066ed6efba3d779ull, 0x5c6729bd542dfe70ull, 0x5c09947f2f2279daull, 0xc31b9929d4a81945ull},
    {0xf9e9946adfd3a63bull, 0xb655d33fe6aaf483ull, 0x09bbe5a57f5c6252ull, 0xf6565dc0d840a7caull},
    {0x5be4036b3088740dull, 0x5defe23b845a2227ull, 0xf0a76f3f64be3fdfull, 0x9822ed83c5456615ull},
    {0xe707f92c7783056bull, 0x0973526bf78019a3ull, 0x377ae4c72a38aedeull, 0xa06c41e350be756cull},
    {0x43c5046d68022a19ull, 0xae37ce18d4795981ull, 0xe48f5b898b55283dull, 0xd2ed631ad5362c78ull},
    {0xfa8f3f4dcd6cd6efull, 0xe3a251895d712a19ull, 0xdb8caf8e207cfdc0ull, 0xed7d188de64558adull},
    {0x8d8817df43761e81ull, 0x94309e3d9fd75521ull, 0x13b08c2da6e24ab1ull, 0x86eb0cd33969cf06ull},
    {0x290968c99de3c1abull, 0x6ce53b11ad6dea0aull, 0x6c907a6dd0ff1379ull, 0x958d974474a9e7f4ull},      /* 72 */
    {0x069af296fb8c0a11ull, 0x4f1b33ac937b198bull, 0x16e8df1bf0a815ceull, 0xc5e9fc7ad34426f8ull},
    {0xa97236a200f8d6a5ull, 0xaecb75940310ae3full, 0xa56de006eb370f53ull, 0xfb1e6008317671abull},
    {0x57b6402b61d58359ull, 0xe4ca95088610f8ddull, 0x041853081d62dea4ull, 0x908a161ef04e4b9bull},
    {0x618ab921913b199full, 0xc0fa17c63f93b97aull, 0xa769336e7dcf29d9ull, 0xb5d6cc8d8bc86f75ull},
    {0x4519971dec87c739ull, 0x442c8f2aa0f85c0aull, 0xa92d87a96f17b17full, 0xde08f3819ad27865ull},
    {0x0fd955890e30da23ull, 0x13ee1442b2396ae5ull, 0xf6f252064a2396a1ull, 0x911a6a86667c7570ull},
    {0x4cdac71c009cea4bull, 0xcdaecc80b5480632ull, 0x1884de7947c00841ull, 0xe0c7c38064c7c8adull},
    {0x956f205f910bccd7ull, 0x759e63a2ddb7baf1ull, 0x87a11236bcac2a77ull, 0xb43f79514688e42aull},      /* 80 */
    {0x7007257ce0d704ffull, 0xa569524d55c0f6beull, 0xe29603685f0537afull, 0x9f3d0e5da831e8edull},
    {0xf244a5454dcd4f79ull, 0xa456beacb824b1feull, 0x5cb5daf2d71ef605ull, 0xf059e9cb0b18cc13ull},
    {0x23ed9d903b8121f5ull, 0xebf8668e181a43b5ull, 0xd36cc847de240b19ull, 0xeda053c52e10e602ull},
    {0xad007e5fc12c4b8dull, 0x423398e13ce8d070ull, 0xd52a75e5283421c9ull, 0xd8c9601fea4e6223ull},
    {0x562c42823dc8a961ull, 0x861ed63f2c39add7ull, 0xfeb0d7d70ab0884aull, 0xfdeee6f4ab997c2full},
    {0x3bf9323a46355f7dull, 0x7ae30a3e3e752726ull, 0x9df3b33a21f484eaull, 0xe1597c7168c4c3b9ull},
    {0xcccea266ae357413ull, 0x5a9473834b803b59ull, 0x2c2c4843f5ef0385ull, 0x8109739847665a0bull},
    {0xb6be50209685ef2bull, 0xc25537af2c9db806ull, 0x9b007a11ce3eb21dull, 0xc9c0b6a73217aa0aull},      /* 88 */
    {0x332716fb4f0cb0f7ull, 0xe1efcbb620b8fd8bull, 0x3031805cc610112eull, 0xf3bc29de11f1ba8eull},
    {0xe087ab7561c87f01ull, 0x1cfb20ef58a0d083ull, 0xfba486aeb324953dull, 0xc48e2256018813b4ull},
    {0x7893648cb03059f7ull, 0x8be231e83eb79038ull, 0x2a647a4e28e16518ull, 0xe7c5944b48c5eb1cull},
    {0x2b088e261cbfc8b7ull, 0x339419fd7484efe5ull, 0x9c30ca3bfdafe77aull, 0x90c6fb7de7d04aa9ull},
    {0x03abcf7e03a4bcb1ull, 0xe6277df3c2c9ec85ull, 0x615889419d47ca18ull, 0xade33a11ab100d3cull},
    {0xef3452036e55ce4bull, 0x6407cca26a84fecfull, 0x833b1582691396caull, 0xe49e301941cc4ee3ull},
    {0x846aaebc9836b4dbull, 0x1eda81800496faf6ull, 0x7757c66b9ced0824ull, 0xc2caae52588bf624ull},
    {0xc1bfd458f5d0b5c7ull, 0x7b69dcb0d404b0b6ull, 0xa7ff5108514d0f56ull, 0xe46c5e666e2d5757ull},      /* 96 */
    {0x64686bb7ae41e711ull, 0x530d459ca5842f5eull, 0x3ad1b418757f55ebull, 0xd68dfbb48e93f36dull},
    {0x89e77ef053466765ull, 0x2b197de0d29ce531ull, 0x0d3c11b0535b4070ull, 0xda3044bd75e96ff0ull},
    {0xf901aa013af69169ull, 0x1c103081b242379dull, 0x13174f302b2f64c7ull, 0xa740428842e6f98dull},
    {0x3133bd79a0921259ull, 0xe2d33e74afc5d9c2ull, 0xcabe7e174d19b5ccull, 0x9809be5c05905250ull},
    {0x46c7c69891c7560bull, 0xffc7f497e1cb4feaull, 0x307bd0a9d9bda0a9ull, 0xc7d332a9a4f2ee3full},
    {0xdb08f8d164c3cb0full, 0xe0ee4b806a8ab0afull, 0x1ebda1f701a785b0ull, 0xdb9c680d058b347bull},
    {0x6748e3a74f3a8997ull, 0xd34c1aa61ed1be5dull, 0x73e40dcd20cdbf4aull, 0xca1e0085c5177f81ull},
    {0x4aba65a57b917e25ull, 0xb67444fea7d0d73full, 0x8e13f766dabb5424ull, 0x859f7b8acadad03aull},      /* 104 */
    {0xb5425973570788adull, 0x1680d8d1ff15d668ull, 0x54bbee8b58ed016cull, 0xf2336ed69b9230bcull},
    {0xd77c7ad8ad50e9a9ull, 0x6630640bf4a39f72ull, 0x5c7c13da5b9ca172ull, 0xc336e6c41475750full},
    {0xbe6d5c2c74bdf007ull, 0xcc3bab70f2c9959aull, 0x9a7ef69b4ecfceefull, 0x8bf8decb245b4834ull},
    {0xbc0126572433d313ull, 0xcbc8d679d9cd47e1ull, 0x5259fcf4f539ee5dull, 0xc8f744f9e4fda8d1ull},
    {0x2bd8bcabd1ebf7bfull, 0xa4a25d03aa335fd8ull, 0x991312fb691116fdull, 0xdac2559b58628f10ull},
    {0x13e1bdebb016b79full, 0x67780861a4cfcf15ull, 0xb0d0af80ddf2ce05ull, 0xbc8ca0abcd6bef8full},
    {0x9ba9328d195b1b4bull, 0xbffcdfe75f01f6a5ull, 0xbe70f7e6efd48ebaull, 0xa27b837c3f871bdaull},
    {0x41c954e424cd87f7ull, 0x597b5108da907f74ull, 0x598c3200048f0f1full, 0xeaf194704809f191ull},      /* 112 */
    {0x11911b056e3bf42dull, 0xd807561cd868747eull, 0x1fed4ca5faadcf27ull, 0x8821b2fd58f50005ull},
    {0x20083f495ee56a5bull, 0xe6b4622132cdb7e2ull, 0xd9edf504377615fbull, 0xcbc372347c71d4d4ull},
    {0x985ae5766d85a419ull, 0x2b94f6b8f519bbabull, 0x24e0cfd616bc8c18ull, 0xf0dae7d2d863ab69ull},
    {0xfe50b1b251f19e0full, 0x2004daafd0d6ca4dull, 0x0e6912b3ae7a4ef8ull, 0xa37037a87b1d77a3ull},
    {0x7a38b76cf597219bull, 0xacfe780a2a035b12ull, 0xc5b156b05c87d9bbull, 0xe360ddcd2649b295ull},
    {0x395da501f5a9aee7ull, 0x30179e384ea7399full, 0xa9be841ae0e5745dull, 0xc5ebeadd7fd07875ull},
    {0x0a3b59bf2601f51bull, 0xf4e5a7036b63b48eull, 0xc6fdbd7a6b3a3107ull, 0x9cdca1e5be5e5018ull},
    {0xb973467f9c5cb421ull, 0x62decaba64ee73aaull, 0xe85ba87f0230051full, 0xbc9d0430d24f9193ull},      /* 120 */
    {0x351e4b6353820bfbull, 0x0980fcec972ed5deull, 0x91f014ca22427c79ull, 0x89a9db58e993fb16ull},
    {0x2c30e8ab570b02c3ull, 0xcadad38cd180e25dull, 0xc186060c1d5d167aull, 0x90c66b42c10f3df5ull},
    {0xfff354258a5ad3d7ull, 0x63018b7bbf611a10ull, 0x773a14d2525e5d64ull, 0x889c39c4bd5c288eull},
    {0xc7f2caa1da0241c5ull, 0x313fcffa3b1eb071ull, 0x67cee9dc4bf460e0ull, 0xabe748d189d5c20aull},
    {0xfe71f298d636a631ull, 0xe72524e636d374aaull, 0xb9aefff7bf1f3f60ull, 0xfb7724ba826b354full},
    {0xd11b0ddbe8eabeadull, 0xafdaa809c91e0ebdull, 0x8196930fe58ffc7full, 0x96767b61b6ea498full},
    {0xc942186b7beed303ull, 0xcaf2c14e668ff53aull, 0x09d7d3c3d5aff096ull, 0xe5347f8a27733953ull},
    {0xf5dd7d00bc2f188dull, 0xe364deb7e24d0a25ull, 0xcc961501a66b3d50ull, 0xb65b47869452f02eull},      /* 128 */
    {0xca8faad73b694783ull, 0xb647537601561d7dull, 0xd78de9766fa9277dull, 0x862805ad6d8e39c0ull},
    {0xe996791b124c50cfull, 0x4f65173ac4bcb6c3ull, 0xa280baed9c0b8c1cull, 0x9b0c3e9fb2c949faull},
    {0x6508de1a152e4fefull, 0x0a3e99b32161cd76ull, 0x470092b98f882c28ull, 0xcc97af3970b53570ull},
    {0xec0da091f0152269ull, 0xfbfc211586de0f2aull, 0x1798d85d0ae06145ull, 0xb8ef1d20a92ba86dull},
    {0x93518cfc01fc7bb7ull, 0x4ac20bb5524d9741ull, 0xd03043fd07957561ull, 0x949e455c008705e6ull},
    {0xc8ed6e9b30d57899ull, 0xf7e488c5254ba95aull, 0x185cca74c19103a6ull, 0xda3de7b45cf28d44ull},
    {0xb1302af59bc6e463ull, 0x26bb716556ba7a78ull, 0xae5bf7ae77ffdd39ull, 0xf35f01051a003ca9ull},
    {0x54c33b3c3f13157full, 0x147c38207c26c96cull, 0x288ee983c968742dull, 0xa8ee27be3691a180ull},      /* 136 */
    {0x9f00627a7705da03ull, 0xa1ae1b7417b37268ull, 0xc93971cebff68cbbull, 0x9442d10c76dbcd0cull},
    {0x2754d77620de2069ull, 0x4a28ba4a8e529668ull, 0xebbc7eb308b65732ull, 0xcf39d8032d9d4aceull},
    {0xfd8589b47051a0d7ull, 0x7ad1554f620bf2c9ull, 0x3fdbeeffff10abebull, 0x8879523f86e56111ull},
    {0x10c8e210d9295aa9ull, 0xadc9cc532cd261a3ull, 0x8c6cae14e0ae7afbull, 0x948d1f75d9bc4dc3ull},
    {0xc6347254a266a7ddull, 0xc69ec8de8654199dull, 0x63151d7c3cb3dc6aull, 0xece173870fa7f693ull},
    {0x80a9ac31ad4bad01ull, 0x8b9481c24ae9ee7dull, 0x63a2b62be9455025ull, 0xffb176e3d909d229ull},
    {0x12857c32c5cac5a1ull, 0x8a397753b0f64d74ull, 0x431b1e08b23002ffull, 0xf68b10b275f15a01ull},
    {0x7bfe65bb3e173227ull, 0x09f04e32e0539a48ull, 0x0430d1891c7b8ed4ull, 0xd9ea73aba71749dcull},      /* 144 */
    {0x36c2474aac5c5e9dull, 0x315eabf4d07a6587ull, 0x0e8decb099ba01caull, 0xb95a1c60acd5a027ull},
    {0xf8702f35fddb6a73ull, 0xeeb054bf8eaef1ddull, 0xee9f3ac34df129e5ull, 0xe5bd802c25d2809cull},
    {0x6b2d567771075eb5ull, 0x3d1d9bc1e0cb6eedull, 0xd15cbd6cc834f815ull, 0xe074c3714bad37edull},
    {0x7325d21d26b391a1ull, 0x11c448d724c0304full, 0x0338bbda5d413a03ull, 0xe3546ca4c608d161ull},
    {0xfd3f04207357a141ull, 0xf333c32f77a9a911ull, 0x5eb2a7bf4ec2edc3ull, 0xb95d5247a1762f75ull},
    {0x43d5efebcfc15483ull, 0x12d658e95ff70a94ull, 0xaaac02300a824ecdull, 0x963f99190024815bull},
    {0x900d75dfe11c7e8bull, 0xbffd76ddbee4fd15ull, 0xd8f15d3f9f3c39c4ull, 0xd0c131035463c128ull},
    {0x315a935f79c7eee1ull, 0x8c6ee470a98fb603ull, 0xf46a3e513a68fad5ull, 0xee3f40246deda27cull},      /* 152 */
    {0x9b6411773a4393b7ull, 0x7adda261130dc97aull, 0x0df669c0bae3fc32ull, 0xee927a76502f5a0dull},
    {0xd89f5eca50bfe79bull, 0xfc33c67e17065169ull, 0x408ba780445fb010ull, 0xd86aad95e3c65098ull},
    {0xf97cc6de626384e7ull, 0x6f0d3dd87e402422ull, 0x1c2aec27f732c63aull, 0xc5ca3aa19342fa7cull},
    {0xbb24483f8b7f6be1ull, 0xc93a900e0d34858cull, 0x43269e581caf82ddull, 0xcf2c9ed4c5a9ab50ull},
    {0x48355eeabd55fa9bull, 0x0781ffa0c96f6a2eull, 0x736b77f331ad8bcaull, 0xdbb2a49b6ee450e2ull},
    {0x90e7bf3581cb9765ull, 0x1e35149f621c7316ull, 0x2e5df2533eed5c03ull, 0xff9d975aae37b782ull},
    {0x7f0aaa115a035cf3ull, 0xc038a30c8037e182ull, 0x2eca6091de37e136ull, 0x8240e6ab081477c6ull},
    {0x80fc295a1e42a1c5ull, 0x51a78896fcb9ec50ull, 0x72b654007c2ddd9full, 0xa363a1840775075cull},      /* 160 */
    {0x24e51ff919b97875ull, 0xf9dc37196cb0f53bull, 0x46ad30cc9ad940f9ull, 0x9e0842094d57e2f8ull},
    {0xde9c7f08f2f6b74full, 0xccd667be7f94ece3ull, 0x0a968d68473f9d64ull, 0xf845969afb12c0cbull},
    {0x3dc41692b851047bull, 0xfaf9bc63fc893461ull, 0xa9370cb10d430288ull, 0xa2812576570e6234ull},
    {0x1cec3743947f7e3dull, 0xa5f2d3a03b2af080ull, 0x1979db3b664f69a6ull, 0xf25aa4070f766f4bull},
    {0x0e093474195847d3ull, 0xf8198a38fe0641dbull, 0xbe760973f7a975e1ull, 0xe9aeb0687187ca9aull},
    {0x74457d5b94d31db3ull, 0xbae9b65df0f9539dull, 0xc94b2036cbece642ull, 0xc64fc224468ebff4ull},
    {0x1d07b4786a2c134full, 0x6e40e122f1435aa1ull, 0xd22d014cc7b63ebaull, 0x8b450680f73714b2ull},
    {0x60dc73c5c39703f3ull, 0xd85fead4cf01804full, 0x2cb37241858985beull, 0xecf3f42ed1a6cf4bull},      /* 168 */
    {0xbabb1407c9f37c11ull, 0xb14d4f68aa4362a4ull, 0xe714bfe1126b6a00ull, 0xc1e359f47077d4abull},
    {0xa8a8a031abbf88e3ull, 0x4a404c6726a3da66ull, 0xbc83be9793ee30ecull, 0x8ae917b918d529caull},
    {0x5e50e19fa1f39a23ull, 0xf9cf4777d1091301ull, 0xe022a88fd766c695ull, 0xbe9bd409b3e35e75ull},
    {0xb58929df3358a00bull, 0x980f439dd9f87c8aull, 0xf45094ab136af81full, 0xf288d655217bb622ull},
    {0xdf9aea03cdb73e79ull, 0xb08bbfb3a763ffecull, 0xb1a017ae9fecff6bull, 0x92920672f66f5d34ull},
    {0x60c8ea325f880d27ull, 0x5d3e538fd3474049ull, 0x96420bc517d60c74ull, 0xda2ff4758796e554ull},
    {0x2d0cbf4de51552ffull, 0xd9b2ed0c39964c64ull, 0x232c77757bdf935bull, 0x9fb9dc4b7d75510eull},
    {0x6a73cceda7e3bfa9ull, 0x8cf23ecbc9619e9eull, 0xb8ee3c8031f9f78eull, 0xdaa86d0876a20e82ull},      /* 176 */
    {0xa64d1bbdc992a64full, 0xacf2a7b56f0f85c3ull, 0x14dd1bb67ea69d86ull, 0xf1b153656fb05dd9ull},
    {0xec4c7b300175e675ull, 0xafe67801211218a2ull, 0x1605c3b8a480e602ull, 0x8f45046e164247fbull},
    {0x58a468a58ed57cbfull, 0xd66dbea1bcc87b09ull, 0x674a615001a30098ull, 0xf50d86b8e90a222cull},
    {0xf72e8814a9f0fadbull, 0x73254ea1b3721e07ull, 0x695e6c4147b2f41bull, 0xc8e94586d8ccce7eull},
    {0x8a703d56bb83eda7ull, 0xb221721b1f9605d1ull, 0x131432e9cddfdb0eull, 0xd5af72bdb8474e9aull},
    {0x2c35bfbbed248dc1ull, 0x378e39716ccf1379ull, 0x8ffde03bdebd18e3ull, 0x9e453eb5bf0aae99ull},
    {0x69702f96cca4e649ull, 0x1d2f1ee627720ba9ull, 0x0ca28e30a0f65c21ull, 0xf674ff07d75dd626ull},
    {0xe58de721dbe8d77dull, 0x1360d148db6433f6ull, 0x87f69a02630812f5ull, 0xdd2ac7a9192ca8e5ull},      /* 184 */
    {0xfbc393454f2e1c35ull, 0x2f0e31e7073d8b1cull, 0xed3ae9bec9a70c66ull, 0xae6174b60d1c19d0ull},
    {0x2e996d1354a6ca6dull, 0x45e40dc6050533d7ull, 0x9790de5e7ebc51f9ull, 0xec46da554893eb59ull},
    {0x9c0992c59786897full, 0x145e45824e2732b8ull, 0xcdb9965d4e135009ull, 0xa488536748d449e0ull},
    {0x7c90ca70fbbd9903ull, 0xe3b2137dc92c19b1ull, 0x84944beab2b40c02ull, 0xd1bb4a95603db676ull},
    {0xa4d6cd9fbaf5209dull, 0x717224b48b810901ull, 0x5d1ecf08ec08208full, 0xc2b46e775661e9afull},
    {0x8af3b6b0e73483dfull, 0x8140c2c1d5eb3e43ull, 0xe38055a9faceaf5aull, 0xd0d39cb60d29528eull},
    {0x668a97e15b883bf1ull, 0xfc6dd929297b5d3full, 0xcd938abc128e2843ull, 0xceca96f3c54f1f2bull},
    {0x745a76cb1d09fe2full, 0x32ff9b275da644b9ull, 0x24418e9cbe451936ull, 0xda62439e4a472429ull},      /* 192 */
    {0x885f3bfca85bb93dull, 0xeabb541e14bfa57bull, 0xe22df069cdacf688ull, 0xc5f7f41cdd3ee17full},
    {0xf5d54a21ef5cbbc9ull, 0xbb410871b5b7c0d4ull, 0x0443b98bfca70a8bull, 0xa0e19e7175d8377eull},
    {0x0d8ca50dd71d4127ull, 0xb5e3ce724a2a93d1ull, 0xa67a1e1689fb1315ull, 0xb0f204c5c36e48f0ull},
    {0x5797e775cd20b813ull, 0x1a165b812081ab17ull, 0x2104f7991e55930aull, 0xfe1fece8211450cdull},
    {0x7fb43df9d983fb43ull, 0xebb8eeff5a2271d2ull, 0x6a0393c1b5bd5860ull, 0xc95cd922bc892460ull},
    {0x5bdf3ff018cfddf5ull, 0xdb4f5ee17254d524ull, 0xffce052d09c95cf3ull, 0xd6f184c8b43d3dfbull},
    {0xe3b5ecead6e01c51ull, 0x44fbe85c4060e788ull, 0x8d5dd3294e329a97ull, 0xffc94e9987054e62ull},
    {0xb0e538f85549b885ull, 0xf0b013aa9090d373ull, 0x9c50b630f411b90cull, 0xeec6ef95a21484abull},      /* 200 */
    {0x4c67edf00b209505ull, 0x3efa3d0ec78d9b0full, 0xac9707e0c6a3f12full, 0xadbd41cd78676874ull},
    {0xc6e07d50ac6a59d9ull, 0x51b5d07b070f4393ull, 0x825ac28774252db5ull, 0xeb50d3a4c8a83fafull},
    {0xebed928b30521005ull, 0x16fa56f5a853d335ull, 0xde1ac0efd0805bdcull, 0x911539e7e7b064f6ull},
    {0x8ec0108a1156e3edull, 0xddb6cbaf85a086dfull, 0x0013740f19ba5688ull, 0xa6823e01e1130de4ull},
    {0xf57399ca7362bbedull, 0x158398e160dc0766ull, 0xc11a8bdf2014e941ull, 0xa9d6728c1bb498d0ull},
    {0x50bb769ceac81563ull, 0x44277712b5aaad14ull, 0x7c0368d50887fc47ull, 0xabd98d62f222e38dull},
    {0x72ad12dc34c4b079ull, 0xac76b9f105d4dcaeull, 0x5cdaffa4553ce327ull, 0xefe7a2ab24f79089ull},
    {0xbdfe6797189dee89ull, 0x0987e27a67a80385ull, 0x864d1b2259e2e74bull, 0xb0a462e8a2e0f9e8ull},      /* 208 */
    {0xf4c15541462df025ull, 0x0206d20935c060cfull, 0xbc330a9189756116ull, 0x9f53d7efd6a47462ull},
    {0xcec2a8661d30565full, 0x66d2693d56305500ull, 0x10986975b055afd8ull, 0xcf2d59456287784cull},
    {0x138ad534a171af63ull, 0x816cd2d173302d37ull, 0xa29449368be5ace9ull, 0xad1a56b308fdde5full},
    {0x1ea3f8d7f3b0db07ull, 0xaac43430d5ce3e81ull, 0x1528aacea5a17b8dull, 0xef0f9f024247b6e2ull},
    {0xb4153e1eff423e69ull, 0xfcce9bdf7c26f1cfull, 0x88f3f885b9ebd876ull, 0xbdd35b56af37dca0ull},
    {0xf6863787e4e526bfull, 0x2a793f1dfd89ec96ull, 0xc64ec31eb6b5fe90ull, 0x88631b417a816ef7ull},
    {0x48590197d7532f0bull, 0x3df5e347b47b8cf8ull, 0xa0a8a9e8f9ade5b9ull, 0x93c2593826a69522ull},
    {0xd53a8e294354729bull, 0xd67b2825a89212c7ull, 0x7ed8c434898c79b5ull, 0xa50627233943ae1aull},      /* 216 */
    {0x94db9d39249ce3f3ull, 0x18cc5d1879456c69ull, 0xe4ba21dae066103bull, 0x9cec48174ad3b5a7ull},
    {0x9d62e886de5661fdull, 0x82c8002f217b06b3ull, 0x5d6e9e91df92f032ull, 0xab05f47e332b8d31ull},
    {0xd517a0aaa670ca85ull, 0x8563bad461939332ull, 0xc08d7e6a4fb688c4ull, 0xcec2e03c5ecf75eaull},
    {0x50b49a61ec936125ull, 0x8a638594faa04715ull, 0x74dac0a7fe812189ull, 0xa913f3b034ad9cd6ull},
    {0x290c6067f1ca68c3ull, 0x1aa34569c91f85fbull, 0x677d7c5ec2475a76ull, 0x8bcfc89ed8227a35ull},
    {0x23d2e8e336cb8833ull, 0x8f46a22e7bbe91a1ull, 0xcd15fd1dc99face5ull, 0xf75a2bc1e4cccccdull},
    {0x3a097af561467d5bull, 0xb8e227feb993237cull, 0xc9aa4994e6f98b4aull, 0xa31c33b74a847f0eull},
    {0xc38d980c932d1441ull, 0x536215e9caaefdd3ull, 0x944bff7726fbbe37ull, 0xfd69da5f9fb39475ull},      /* 224 */
    {0xf64eb7b27919b1bdull, 0x4922d5f7a3e12fedull, 0xaaa12d07cb2537bfull, 0xf609c0e668813a96ull},
    {0xdacce16c8f6536fbull, 0x881a9f1342e470bfull, 0x134ce0d3953e8593ull, 0x9b4aa9685debf5f0ull},
    {0x0e0bad134d425be7ull, 0x31ffce6c1e44d006ull, 0xd88d975a87d245b7ull, 0x822b963b7251c09bull},
    {0x75d42c71e5637e71ull, 0x407bbf772735b0c2ull, 0x46bf369853771c9bull, 0xfd75215bda1d4fdaull},
    {0x9994d132707f05e9ull, 0x09e53156a93a1a4full, 0xb1dd79e129fedf08ull, 0xff66f851073dc2f7ull},
    {0x7b6569285cc34931ull, 0x247ba44ab99696c3ull, 0x4b623e5ad348cd04ull, 0xcd5dbb58423e6e01ull},
    {0x999de481ae87f0f3ull, 0x66de8bfd3a806728ull, 0x6d25b341b3968da1ull, 0xa5a3911eae6f87c3ull},
    {0x6b3037f797e268b1ull, 0x194351cd914c288aull, 0x0cca3a326d20bd7bull, 0x9e2312e8f6377a05ull},      /* 232 */
    {0xc05cd1aa64cd428bull, 0xb93c8ad79b0f7a68ull, 0x145fa084c8038a59ull, 0xb604079562d59170ull},
    {0x8cfce531148b9265ull, 0x3924fef487f322e0ull, 0x830d11d421a4188aull, 0x8ce9fe20ea44cd15ull},
    {0x4efc261a669b4881ull, 0x1b93b85c24a934eaull, 0xbb0c5827451ef669ull, 0xe3ce4b7af64dab1full},
    {0x35ce203a15413e3bull, 0x02fbc11436a9a5b8ull, 0x2e86e1ee3bd2eb63ull, 0xeb285bb095cc4e5eull},
    {0x9fa21f3b4ea71f81ull, 0x9e0d61242a171123ull, 0x88850a03f1e221ebull, 0xd388a8c0bf7e09a7ull},
    {0x7aaa951fb4ff8429ull, 0xec6479d32f4f153cull, 0x71d55e0f45dd3b34ull, 0xba371b8082053153ull},
    {0x2d3f88358b53b491ull, 0xe54cfe90f2ba7a07ull, 0xd8c7d781289c7647ull, 0x95bd8b10eae78ddcull},
    {0x3c8f083c98c0932dull, 0xdb30ffc3bca1405bull, 0xcd75297987944d42ull, 0x9749c3159ce30b70ull},      /* 240 */
    {0x170e9535f66356bdull, 0x8113f980630c2725ull, 0xa969cb13244853d1ull, 0xa3e8f1a139d1c591ull},
    {0xa48b1e3031dd9cd1ull, 0xbe325a0155d5f898ull, 0x2904827bfc975ef9ull, 0xf8487a7fca3b6d71ull},
    {0x8fcb13067a1d753dull, 0x97d84c439b90b3f4ull, 0xeb3e56470bdd81bdull, 0xdc508a8ce607b731ull},
    {0x747f295c925d76ebull, 0xa0cc578f0d78c65cull, 0x71946bbef980bb6bull, 0xc49d1ebcf8c8d2f5ull},
    {0xb8f108b1aa84db5dull, 0xbb0869f5ad49ba44ull, 0x380079d01f644e16ull, 0x8441018ee6fcec9cull},
    {0x14cc608377bf23dfull, 0x36ee63c4ea3083aeull, 0x0e63a584f627c2d3ull, 0xbabd7a11099c7d56ull},
    {0x1b1d59175d85e791ull, 0x85d796de5188257bull, 0x5302d30085f88ccfull, 0x9f7c1a2f49e3daceull},
    {0xf98526a2496528bdull, 0x3a801d5db380a0dfull, 0xea28eba23e714799ull, 0xe09fd634f68f270cull},      /* 248 */
    {0xabd19010a4d18cc7ull, 0x30f0b336c3487cb6ull, 0xf8abc81033855873ull, 0xcb7da85d3869231cull},
    {0x5f70169f003e1711ull, 0x3955cb5bc035001full, 0xd2b1d9b2d0a7027bull, 0x971e61c127ddad6full},
    {0x9725a31005881053ull, 0x284257cd20f38c26ull, 0x2d8869701bdbc8d7ull, 0xa4afb600f3eb9a2eull},
    {0xb5aec484113092afull, 0x9953a4e851ec952bull, 0x23d52b044ef96626ull, 0xbfd9613c418b7d4dull},
    {0x3fe3eec6f202c409ull, 0xf8288aa45ff0ad48ull, 0x1e2ccb72e48bd839ull, 0xaf52b28f60ccd39aull},
    {0xb521bc1b7b8c61c1ull, 0x2ec6ffeb679c174aull, 0x5ff0e90892362e68ull, 0xd18ece065032ae33ull},
    {0xda8956af1f8ab84dull, 0x1f8235d6126e5c6eull, 0x85e52d99c1bed9d5ull, 0xbe4bdf6622138faaull},
};
/* p1, p2, p3 of the example of section 23 (not among the 256) */
static const uint64_t PGEN_EX_P[3][4] = {
    {0x11f2d44dcc35e835ull, 0xeeb89ff1bf8e51aaull, 0xe5d9fe8180c2b5f1ull, 0x9789819f8902dafcull},
    {0xcc4793d795850e21ull, 0xb6104b84e4907d49ull, 0xf4c18226aed23b0full, 0xa4946d15b17dd255ull},
    {0x44d82a531289bafbull, 0x044f1574f037afc6ull, 0x16ac4191a26aa0aeull, 0xc2b38755cd37880eull},
};

/* ---- 256 bits in 4 words of 64, lowest first */
typedef struct {
    uint64_t p[4], inv[4], c[4], r2[4], n0;                          /* inv: 1 / p mod 2^256. c: 2^(256 x 30) mod p. r2: 2^512 mod p. n0: -1 / p mod 2^64 */
#ifdef VK_X86
    uint32_t vp[10], vc[10], vinv[10], vn0;                           /* for AVX2, limbs of 28 bits: p, 2^(280 x 30) mod p, 1 / p mod 2^256, -1 / p mod 2^28 */
#endif
} PgenPrime;
typedef struct { const PgenPrime *p3; uint64_t q1[4], r1[4]; } PgenTrio;      /* the three primes of one salt */

static inline void pgen_mul(const uint64_t *a, int n, const uint64_t *b, int m, uint64_t *o) {      /* o: n + m words */
    memset(o, 0, 8 * (size_t)(n + m));
    for (int i = 0; i < n; i++) {
        uint64_t c = 0;
        for (int j = 0; j < m; j++) { const pgen_u128 t = (pgen_u128)a[i] * b[j] + o[i + j] + c; o[i + j] = (uint64_t)t; c = (uint64_t)(t >> 64); }
        o[i + m] = c;
    }
}
static inline void pgen_lo4(const uint64_t *a, const uint64_t *b, uint64_t *o) {      /* a b mod 2^256; o may be a or b */
    uint64_t r[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; i++) {
        uint64_t c = 0;
        for (int j = 0; i + j < 4; j++) { const pgen_u128 t = (pgen_u128)a[i] * b[j] + r[i + j] + c; r[i + j] = (uint64_t)t; c = (uint64_t)(t >> 64); }
    }
    memcpy(o, r, 32);
}
static inline uint64_t pgen_sub(uint64_t *o, const uint64_t *a, const uint64_t *b, int n) {      /* o = a - b, -> the borrow. o may be a or b */
    uint64_t c = 0;
    for (int i = 0; i < n; i++) { const pgen_u128 t = (pgen_u128)a[i] - b[i] - c; o[i] = (uint64_t)t; c = (uint64_t)(t >> 64) & 1; }
    return c;
}
static inline void pgen_csub(uint64_t *a, const uint64_t *m, int n) {      /* a - m when a >= m. n <= 5 */
    uint64_t t[5];
    const uint64_t b = pgen_sub(t, a, m, n);
    for (int i = 0; i < n; i++) a[i] = b ? a[i] : t[i];
}
static inline int pgen_cmp4(const uint64_t *a, const uint64_t *b) {
    for (int i = 3; i >= 0; i--) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}
static inline uint64_t pgen_bits(const uint64_t *a, int n, int at) {  /* 28 bits of a (n words) from bit `at` */
    const int w = at / 64, s = at % 64;
    uint64_t v = w < n ? a[w] >> s : 0;
    if (s > 36 && w + 1 < n) v |= a[w + 1] << (64 - s);
    return v & ((1u << 28) - 1);
}
/* a b / 2^256 mod p, a and b below p */
static inline void pgen_mont(const PgenPrime *P, const uint64_t *a, const uint64_t *b, uint64_t *o) {
    uint64_t t[6] = {0, 0, 0, 0, 0, 0}, p[5];
    for (int i = 0; i < 4; i++) {
        uint64_t c = 0;
        pgen_u128 z;
        for (int j = 0; j < 4; j++) { z = (pgen_u128)a[i] * b[j] + t[j] + c; t[j] = (uint64_t)z; c = (uint64_t)(z >> 64); }
        z = (pgen_u128)t[4] + c; t[4] = (uint64_t)z; t[5] = (uint64_t)(z >> 64);
        const uint64_t m = t[0] * P->n0;
        z = (pgen_u128)m * P->p[0] + t[0]; c = (uint64_t)(z >> 64);
        for (int j = 1; j < 4; j++) { z = (pgen_u128)m * P->p[j] + t[j] + c; t[j - 1] = (uint64_t)z; c = (uint64_t)(z >> 64); }
        z = (pgen_u128)t[4] + c; t[3] = (uint64_t)z; t[4] = t[5] + (uint64_t)(z >> 64);
    }
    memcpy(p, P->p, 32); p[4] = 0;
    pgen_csub(t, p, 5);
    memcpy(o, t, 32);
}
/* u mod v: u of m words (m <= 8), v of 4 words. Knuth's long division (algorithm D), digits of 64 bits. v 0: r 0 (never: q1 and r1 are not 0) */
static void pgen_mod(const uint64_t *u, int m, const uint64_t v[4], uint64_t r[4]) {
    uint64_t vn[4], un[9];
    int n = 4;
    while (n > 0 && !v[n - 1]) n--;
    while (m > 0 && !u[m - 1]) m--;
    memset(r, 0, 32);
    if (!n) return;
    if (m < n) { memcpy(r, u, 8 * (size_t)m); return; }
    if (n == 1) {
        pgen_u128 k = 0;
        for (int i = m - 1; i >= 0; i--) k = (k << 64 | u[i]) % v[0];
        r[0] = (uint64_t)k;
        return;
    }
    const int s = __builtin_clzll(v[n - 1]);                          /* shifted so that the top bit of v is 1 */
    for (int i = n - 1; i > 0; i--) vn[i] = v[i] << s | (s ? v[i - 1] >> (64 - s) : 0);
    vn[0] = v[0] << s;
    un[m] = s ? u[m - 1] >> (64 - s) : 0;
    for (int i = m - 1; i > 0; i--) un[i] = u[i] << s | (s ? u[i - 1] >> (64 - s) : 0);
    un[0] = u[0] << s;
    for (int j = m - n; j >= 0; j--) {
        const pgen_u128 top = (pgen_u128)un[j + n] << 64 | un[j + n - 1];
        pgen_u128 qh = top / vn[n - 1], rh = top - qh * vn[n - 1];          /* one division, not two */
        while (qh >> 64 || qh * vn[n - 2] > (rh << 64 | un[j + n - 2])) {      /* at most two steps; rh < 2^64 whenever it is looked at */
            qh--; rh += vn[n - 1];
            if (rh >> 64) break;
        }
        uint64_t borrow = 0, carry = 0;
        for (int i = 0; i < n; i++) {                                 /* un[j ..] -= qh vn */
            const pgen_u128 p = qh * vn[i] + carry;
            carry = (uint64_t)(p >> 64);
            const pgen_u128 t = (pgen_u128)un[i + j] - (uint64_t)p - borrow;
            un[i + j] = (uint64_t)t; borrow = (uint64_t)(t >> 64) & 1;
        }
        const pgen_u128 t = (pgen_u128)un[j + n] - carry - borrow;
        un[j + n] = (uint64_t)t;
        if ((uint64_t)(t >> 64) & 1) {                                /* qh was one too large: vn back once */
            uint64_t c = 0;
            for (int i = 0; i < n; i++) { const pgen_u128 z = (pgen_u128)un[i + j] + vn[i] + c; un[i + j] = (uint64_t)z; c = (uint64_t)(z >> 64); }
            un[j + n] += c;
        }
    }
    for (int i = 0; i < n; i++) r[i] = un[i] >> s | (s ? un[i + 1] << (64 - s) : 0);      /* un[n] is 0 now */
}
/* what a prime needs, made from it alone. -1: not odd, not of 256 bits, or a check fails */
static int pgen_prime_make(const uint64_t p[4], PgenPrime *o) {
    static const uint64_t zero[4] = {0, 0, 0, 0}, one[4] = {1, 0, 0, 0}, two[4] = {2, 0, 0, 0};
    uint64_t x[4], t[4], r[4], d[4], e3[4], e5[4], e9[4], e17[4];
    memset(o, 0, sizeof *o);
    if (!(p[3] >> 63) || !(p[0] & 1)) return -1;
    memcpy(o->p, p, 32);
    memcpy(x, p, 32);                                                 /* 1 / p, right in its lowest 3 bits: p p = 1 mod 8 */
    for (int k = 0; k < 7; k++) { pgen_lo4(p, x, t); pgen_sub(t, two, t, 4); pgen_lo4(x, t, x); }      /* Newton: x (2 - p x), the right bits double: 384 */
    memcpy(o->inv, x, 32);
    o->n0 = 0 - x[0];
    pgen_sub(r, zero, p, 4);                                          /* 2^256 - p = 2^256 mod p, as p > 2^255 */
    memcpy(x, r, 32);
    for (int k = 0; k < 256; k++) {                                   /* 2^512 mod p: doubled 256 times, below p each time */
        const uint64_t top = x[3] >> 63;
        for (int i = 3; i > 0; i--) x[i] = x[i] << 1 | x[i - 1] >> 63;
        x[0] <<= 1;
        const uint64_t b = pgen_sub(d, x, p, 4);
        if (top || !b) memcpy(x, d, 32);
    }
    memcpy(o->r2, x, 32);
    /* R = 2^256. mont(R^a, R^b) = R^(a + b - 1): R^3, R^5, R^9, R^17, R^25, R^29, R^30 */
    pgen_mont(o, o->r2, o->r2, e3); pgen_mont(o, e3, e3, e5); pgen_mont(o, e5, e5, e9); pgen_mont(o, e9, e9, e17);
    pgen_mont(o, e17, e9, t); pgen_mont(o, t, e5, t); pgen_mont(o, t, o->r2, o->c);
    pgen_lo4(p, o->inv, t);
    if (memcmp(t, one, 32)) return -1;                                /* p / p = 1 */
    pgen_mont(o, o->r2, one, t);
    if (memcmp(t, r, 32)) return -1;                                  /* 2^512 / 2^256 = 2^256 mod p */
#ifdef VK_X86
    static const uint64_t t208[4] = {0, 0, 0, 1ull << 16};            /* 2^208 */
    pgen_mont(o, e17, e17, t); pgen_mont(o, t, t208, x);              /* R^33, then R^32 2^208 = 2^8400 = (2^280)^30 */
    for (int k = 0; k < 10; k++) { o->vp[k] = (uint32_t)pgen_bits(p, 4, 28 * k); o->vc[k] = (uint32_t)pgen_bits(x, 4, 28 * k); o->vinv[k] = (uint32_t)pgen_bits(o->inv, 4, 28 * k); }
    o->vn0 = (uint32_t)(o->n0 & ((1u << 28) - 1));
#endif
    return 0;
}
/* q1 and r1 of three primes, p1 < p2 < p3 */
static void pgen_trio(const PgenPrime *a, const PgenPrime *b, const PgenPrime *c, PgenTrio *t) {
    uint64_t m[4], ab[8];
    t->p3 = c;
    pgen_mont(c, a->p, b->p, m);                                      /* p1 p2 / 2^256 mod p3 */
    pgen_mont(c, m, c->r2, t->r1);                                    /* p1 p2 mod p3 */
    pgen_mul(a->p, 4, b->p, 4, ab);
    pgen_sub(m, ab, t->r1, 4);                                        /* p1 p2 - r1, mod 2^256 */
    pgen_lo4(m, c->inv, t->q1);                                       /* / p3: it divides, and q1 < 2^256 */
}
/* the trio of a pick of three places of a table of 256; -1: two places the same */
static int pgen_trio_of(const PgenPrime *table, const uint8_t pick[3], PgenTrio *t) {
    if (pick[0] == pick[1] || pick[0] == pick[2] || pick[1] == pick[2]) return -1;
    const PgenPrime *s[3] = {&table[pick[0]], &table[pick[1]], &table[pick[2]]}, *z;
#define PGEN_ORDER(i, j) if (pgen_cmp4(s[i]->p, s[j]->p) > 0) { z = s[i]; s[i] = s[j]; s[j] = z; }
    PGEN_ORDER(0, 1) PGEN_ORDER(1, 2) PGEN_ORDER(0, 1)
#undef PGEN_ORDER
    pgen_trio(s[0], s[1], s[2], t);
    return 0;
}
/* the last line of the formula, for both paths: core = low((x + s) xor 2 x s) */
static inline void pgen_finish(const uint64_t x[4], const uint64_t s[4], uint64_t core[4]) {
    uint64_t m[4], c = 0;
    pgen_lo4(x, s, m);
    for (int k = 0; k < 4; k++) {
        const pgen_u128 z = (pgen_u128)x[k] + s[k] + c;
        c = (uint64_t)(z >> 64);
        core[k] = (uint64_t)z ^ (m[k] << 1 | (k ? m[k - 1] >> 63 : 0));
    }
}
/* one input as 5 words: t1 low 64, t1 high 16, f1, rows, columns */
static inline void pgen_words(const PtnSaltIn *in, uint64_t w[5]) {
    w[0] = pgen_get64(in->t1); w[1] = (uint64_t)in->t1[8] | (uint64_t)in->t1[9] << 8;
    w[2] = in->size; w[3] = in->rows; w[4] = in->cols;
}
static inline void pgen_a(const uint64_t w[5], uint64_t a[4]) { a[0] = w[2] << 1 | 1; a[1] = w[2] >> 63 | w[0] << 1; a[2] = w[0] >> 63 | w[1] << 1; a[3] = 0; }      /* t1 << 65 | f1 << 1 | 1 */
/* x = ((x1 q1) mod r1) xor ((x1 r1) mod q1), x1 = rows << 64 | columns */
static void pgen_x(const PgenTrio *T, const uint64_t w[5], uint64_t x[4]) {
    const uint64_t x1[2] = {w[4], w[3]};
    uint64_t u[6], b[4], c[4];
    pgen_mul(x1, 2, T->q1, 4, u); pgen_mod(u, 6, T->r1, b);
    pgen_mul(x1, 2, T->r1, 4, u); pgen_mod(u, 6, T->q1, c);
    for (int k = 0; k < 4; k++) x[k] = b[k] ^ c[k];
}
static void pgen_core1(const PgenTrio *T, const uint64_t w[5], uint64_t core[4]) {
    const PgenPrime *P = T->p3;
    uint64_t a[4], b[4], c[4], l[4], r[4], d[4], q[4], s[4], x[4];
    pgen_a(w, a);
    /* low(f) = a^30 mod 2^256: a^2, a^3, a^6, a^12, a^15, a^30 */
    pgen_lo4(a, a, b); pgen_lo4(b, a, c); pgen_lo4(c, c, b); pgen_lo4(b, b, b); pgen_lo4(b, c, b); pgen_lo4(b, b, l);
    /* r2 = a^30 mod p3, the same steps with Montgomery products: a^30 / 2^(256 x 29), then times 2^(256 x 30) / 2^256 */
    pgen_mont(P, a, a, b); pgen_mont(P, b, a, c); pgen_mont(P, c, c, b); pgen_mont(P, b, b, b); pgen_mont(P, b, c, b); pgen_mont(P, b, b, b); pgen_mont(P, b, P->c, r);
    pgen_sub(d, l, r, 4);
    pgen_lo4(d, P->inv, q);                                           /* low(q2) */
    for (int k = 0; k < 4; k++) s[k] = q[k] ^ r[(k + 2) & 3] ^ l[k];
    pgen_x(T, w, x);
    pgen_finish(x, s, core);
}

/* ================================================================ AVX2: four at a time, numbers of 10 limbs of 28 bits in lanes of 64 */
#ifdef VK_X86
static inline void pgen_from_limbs(const uint64_t e[10][4], int lane, uint64_t o[4]) {      /* 10 limbs -> 4 words, mod 2^256 */
    o[0] = e[0][lane] | e[1][lane] << 28 | e[2][lane] << 56;
    o[1] = e[2][lane] >> 8 | e[3][lane] << 20 | e[4][lane] << 48;
    o[2] = e[4][lane] >> 16 | e[5][lane] << 12 | e[6][lane] << 40;
    o[3] = e[6][lane] >> 24 | e[7][lane] << 4 | e[8][lane] << 32 | e[9][lane] << 60;
}

#ifdef __clang__
#pragma clang attribute push(__attribute__((target("avx2"))), apply_to = function)
#else
#pragma GCC push_options
#pragma GCC target("avx2")
#endif
typedef __m256i PgenV;
#define PGEN_MK _mm256_set1_epi64x((1 << 28) - 1)
static inline PgenV pgen_k(uint64_t x) { return _mm256_set1_epi64x((long long)x); }
static inline void pgen_vcarry(PgenV *a, int n) {                     /* every limb below 2^28 again; what goes out of the top is dropped */
    PgenV c = _mm256_setzero_si256();
    for (int i = 0; i < n; i++) { const PgenV v = _mm256_add_epi64(a[i], c); c = _mm256_srli_epi64(v, 28); a[i] = _mm256_and_si256(v, PGEN_MK); }
}
/* the lowest `keep` limbs of a b. Limbs below 2^28: a column of up to 12 products stays below 2^60 */
static inline void pgen_vmul(const PgenV *a, int n, const PgenV *b, int m, PgenV *o, int keep) {
    PgenV t[24];
    for (int i = 0; i < keep; i++) t[i] = _mm256_setzero_si256();
    for (int i = 0; i < n; i++) for (int j = 0; j < m && i + j < keep; j++) t[i + j] = _mm256_add_epi64(t[i + j], _mm256_mul_epu32(a[i], b[j]));
    pgen_vcarry(t, keep);
    memcpy(o, t, (size_t)keep * sizeof *t);
}
static inline void pgen_vsub(PgenV *o, const PgenV *a, const PgenV *b, int n, PgenV *neg) {      /* o = a - b; *neg: all ones in a lane where a < b */
    PgenV c = _mm256_setzero_si256();
    for (int i = 0; i < n; i++) {
        const PgenV t = _mm256_add_epi64(_mm256_sub_epi64(a[i], b[i]), c);
        c = _mm256_cmpgt_epi64(_mm256_setzero_si256(), t);
        o[i] = _mm256_and_si256(t, PGEN_MK);
    }
    *neg = c;
}
static inline void pgen_vcsub(PgenV *a, const PgenV *m, int n) {      /* a - m in the lanes where a >= m. n <= 12 */
    PgenV t[12], g;
    pgen_vsub(t, a, m, n, &g);
    for (int i = 0; i < n; i++) a[i] = _mm256_or_si256(_mm256_and_si256(g, a[i]), _mm256_andnot_si256(g, t[i]));
}
/* a b / 2^280 mod p (10 limbs), p and n0 = -1 / p mod 2^28 of each lane. Columns: up to 20 products and a carry, below 2^61 */
static inline void pgen_vmont(const PgenV *a, const PgenV *b, const PgenV *p, PgenV n0, PgenV *o) {
    PgenV t[21];
    for (int i = 0; i < 21; i++) t[i] = _mm256_setzero_si256();
    for (int i = 0; i < 10; i++) {
        for (int j = 0; j < 10; j++) t[i + j] = _mm256_add_epi64(t[i + j], _mm256_mul_epu32(a[i], b[j]));
        const PgenV m = _mm256_and_si256(_mm256_mul_epu32(t[i], n0), PGEN_MK);      /* the low 32 bits of t[i] are enough: 2^28 divides 2^32 */
        for (int j = 0; j < 10; j++) t[i + j] = _mm256_add_epi64(t[i + j], _mm256_mul_epu32(m, p[j]));
        t[i + 1] = _mm256_add_epi64(t[i + 1], _mm256_srli_epi64(t[i], 28));      /* t[i] is 0 mod 2^28 now */
    }
    pgen_vcarry(t + 10, 10);                                          /* below 2 p < 2^257: nothing goes out of the top */
    memcpy(o, t + 10, 10 * sizeof *t);
}
static inline void pgen_vstore(const PgenV *v, uint64_t e[10][4]) { for (int k = 0; k < 10; k++) _mm256_storeu_si256((__m256i *)(void *)e[k], v[k]); }
static inline PgenV pgen_vload(const uint64_t e[4]) { return _mm256_loadu_si256((const __m256i *)(const void *)e); }
/* four cores, each with its own three primes. The powers and r2 are done here; x (long division) and the last line by the plain code, lane by lane */
static void pgen_core4(const PgenTrio *const T[4], const uint64_t w[4][5], uint64_t core[4][4]) {
    uint64_t ua[10][4], up[10][4], uc[10][4], ui[10][4], un[4], el[10][4], er[10][4], eq[10][4];
    for (int lane = 0; lane < 4; lane++) {
        const PgenPrime *P = T[lane]->p3;
        uint64_t a[4];
        pgen_a(w[lane], a);
        for (int k = 0; k < 10; k++) { ua[k][lane] = pgen_bits(a, 4, 28 * k); up[k][lane] = P->vp[k]; uc[k][lane] = P->vc[k]; ui[k][lane] = P->vinv[k]; }
        un[lane] = P->vn0;
    }
    PgenV A[10], b[10], c[10], l[10], r[10], d[10], q[10], g, p[10], C[10], iv[10];
    for (int k = 0; k < 10; k++) { A[k] = pgen_vload(ua[k]); p[k] = pgen_vload(up[k]); C[k] = pgen_vload(uc[k]); iv[k] = pgen_vload(ui[k]); }
    const PgenV n0 = pgen_vload(un);
    /* low(f): a^2, a^3, a^6, a^12, a^15, a^30, the lowest 280 bits */
    pgen_vmul(A, 10, A, 10, b, 10); pgen_vmul(b, 10, A, 10, c, 10); pgen_vmul(c, 10, c, 10, b, 10);
    pgen_vmul(b, 10, b, 10, b, 10); pgen_vmul(b, 10, c, 10, b, 10); pgen_vmul(b, 10, b, 10, l, 10);
    /* r2, the same steps with Montgomery products of 2^280 */
    pgen_vmont(A, A, p, n0, b); pgen_vmont(b, A, p, n0, c); pgen_vmont(c, c, p, n0, b); pgen_vmont(b, b, p, n0, b); pgen_vmont(b, c, p, n0, b); pgen_vmont(b, b, p, n0, b);
    pgen_vmont(b, C, p, n0, r);
    pgen_vcsub(r, p, 10);                                             /* below p now */
    pgen_vsub(d, l, r, 10, &g);
    pgen_vmul(d, 10, iv, 10, q, 10);                                  /* low(q2) in its lowest 256 bits */
    pgen_vstore(l, el); pgen_vstore(r, er); pgen_vstore(q, eq);
    for (int lane = 0; lane < 4; lane++) {
        uint64_t L[4], Rr[4], Qq[4], x[4], s[4];
        pgen_from_limbs(el, lane, L); pgen_from_limbs(er, lane, Rr); pgen_from_limbs(eq, lane, Qq);
        for (int k = 0; k < 4; k++) s[k] = Qq[k] ^ Rr[(k + 2) & 3] ^ L[k];
        pgen_x(T[lane], w[lane], x);
        pgen_finish(x, s, core[lane]);
    }
}

/* ---- 64-bit products mod 2^64, which AVX2 does not have: from three of 32 bits */
static inline PgenV pgen_vmul64(PgenV a, PgenV c) {
    const PgenV lo = _mm256_mul_epu32(a, c);
    const PgenV cross = _mm256_add_epi64(_mm256_mul_epu32(_mm256_srli_epi64(a, 32), c), _mm256_mul_epu32(a, _mm256_srli_epi64(c, 32)));
    return _mm256_add_epi64(lo, _mm256_slli_epi64(cross, 32));
}
static void pgen_slots4(const uint64_t *num, uint64_t n, uint32_t h, uint64_t *out) {      /* n: a multiple of 4. h 1 .. 63 */
    const PgenV g = pgen_k(PGEN_GOLD);
    const __m128i sh = _mm_cvtsi32_si128((int)(64 - h));
    for (uint64_t k = 0; k < n; k += 4) _mm256_storeu_si256((__m256i *)(void *)(out + k), _mm256_srl_epi64(pgen_vmul64(_mm256_loadu_si256((const __m256i *)(const void *)(num + k)), g), sh));
}
static inline PgenV pgen_vmix(PgenV z) {
    z = _mm256_add_epi64(z, pgen_k(PGEN_GOLD));
    z = pgen_vmul64(_mm256_xor_si256(z, _mm256_srli_epi64(z, 30)), pgen_k(0xBF58476D1CE4E5B9ull));
    z = pgen_vmul64(_mm256_xor_si256(z, _mm256_srli_epi64(z, 27)), pgen_k(0x94D049BB133111EBull));
    return _mm256_xor_si256(z, _mm256_srli_epi64(z, 31));
}
/* four at a time; every input below n (the caller has looked). back: unshuffle */
static void pgen_shuffle4(const PtnShuffle *f, const uint64_t *in, uint64_t n, uint64_t *out, int back) {      /* n: a multiple of 4 */
    const __m128i sh = _mm_cvtsi32_si128((int)f->h);
    const PgenV mask = pgen_k(f->mask), top = pgen_k(1ull << 63), lim = _mm256_xor_si256(pgen_k(f->n), top);
    PgenV key[4];
    for (int i = 0; i < 4; i++) key[i] = pgen_k(f->key[i]);
    for (uint64_t k = 0; k < n; k += 4) {
        PgenV v = _mm256_loadu_si256((const __m256i *)(const void *)(in + k)), res = _mm256_setzero_si256(), todo = _mm256_set1_epi64x(-1);
        do {
            PgenV l = _mm256_srl_epi64(v, sh), r = _mm256_and_si256(v, mask);
            if (!back) for (int i = 0; i < 4; i++) { const PgenV t = _mm256_xor_si256(l, _mm256_and_si256(pgen_vmix(_mm256_xor_si256(r, key[i])), mask)); l = r; r = t; }
            else for (int i = 3; i >= 0; i--) { const PgenV t = _mm256_xor_si256(r, _mm256_and_si256(pgen_vmix(_mm256_xor_si256(l, key[i])), mask)); r = l; l = t; }
            v = _mm256_or_si256(_mm256_sll_epi64(l, sh), r);
            const PgenV ok = _mm256_and_si256(_mm256_cmpgt_epi64(lim, _mm256_xor_si256(v, top)), todo);      /* v < n, without sign */
            res = _mm256_blendv_epi8(res, v, ok);
            todo = _mm256_andnot_si256(ok, todo);
        } while (!_mm256_testz_si256(todo, todo));                    /* a lane that is done goes on with the others, and is not looked at any more */
        _mm256_storeu_si256((__m256i *)(void *)(out + k), res);
    }
}
#undef PGEN_MK
#ifdef __clang__
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif
#endif

/* ================================================================ which path, and whether it is right */

static int pgen_vec;                                                  /* bits: 2 slots, 4 shuffles: the AVX2 path gives what the plain one gives */
static pthread_once_t pgen_once = PTHREAD_ONCE_INIT;
static int pgen_salt_ok;                                              /* 1: the primes are made and checked, and the plain salt gives the example of section 23 */
static int pgen_salt_vec;                                             /* 1: AVX2 salts are those of the plain code */
static pthread_once_t pgen_salt_once = PTHREAD_ONCE_INIT;
static PgenPrime pgen_prime[256], pgen_ex_prime[3];

/* the example of section 23: 2026-12-25 12:34:56.123456789 UTC (a Friday), 1,000,000 bytes, 5,000 rows, 12 columns, the three primes of the section */
static const uint8_t PGEN_EX_T1[10] = {0xa1, 0x62, 0xe4, 0xf6, 0xc0, 0x45, 0xd6, 0xcc, 0x26, 0x20};
static const uint64_t PGEN_EX_CORE[4] = {0x0f29b67c35947ecaull, 0x6e97bb9e64025a84ull, 0xfc4e17044e3070a1ull, 0x1ad7e96c02d250edull};
#define PGEN_EX_SEC 1798202096

static void pgen_salt_check(void) {
    uint8_t t[10];
    char e[200];
    uint64_t w[5], core[4];
    int made = 1;
    for (int k = 0; k < 256; k++) made &= !pgen_prime_make(PGEN_PRIMES[k], &pgen_prime[k]);
    for (int k = 0; k < 3; k++) made &= !pgen_prime_make(PGEN_EX_P[k], &pgen_ex_prime[k]);
    if (!made) { VCOL_LOG_ERROR(VCOL_SUB_UTILS, "partition salts: what a prime needs comes out wrong on this machine, no salt is made"); return; }
    PtnSaltIn ex;
    PgenTrio et;
    memcpy(ex.t1, PGEN_EX_T1, 10); ex.size = 1000000; ex.rows = 5000; ex.cols = 12;
    pgen_words(&ex, w);
    pgen_trio(&pgen_ex_prime[0], &pgen_ex_prime[1], &pgen_ex_prime[2], &et);
    pgen_core1(&et, w, core);
    const int stamp = !ptn_stamp_at(PGEN_EX_SEC, 123456789u, t, e, sizeof e) && !memcmp(t, PGEN_EX_T1, 10);
    pgen_salt_ok = !memcmp(core, PGEN_EX_CORE, sizeof core);
    if (!pgen_salt_ok) VCOL_LOG_ERROR(VCOL_SUB_UTILS, "partition salts: the formula does not give the example of the layout on this machine, no salt is made");
    if (!stamp) VCOL_LOG_ERROR(VCOL_SUB_UTILS, "partition salts: the time stamp of the example comes out wrong on this machine");
    pgen_salt_ok &= stamp;
#ifdef VK_X86
    const char *kind = vk()->name;
    if (!pgen_salt_ok || !cpu_can(CPU_AVX2) || !kind || !strcmp(kind, "plain") || !strcmp(kind, "sse2")) return;
    /* the example, numbers at their largest, at 0, and mixed ones; each lane its own primes */
    uint64_t in[8][5], a[8][4], b[8][4];
    PgenTrio tr[8];
    const PgenTrio *tp[8];
    memcpy(in[0], w, sizeof w);
    tr[0] = et;
    for (int k = 1; k < 8; k++) {
        const uint64_t z = pgen_mix((uint64_t)k * 77);
        in[k][0] = k == 1 ? ~0ull : k == 2 ? 0 : pgen_mix(z);
        in[k][1] = k == 1 ? 0xFFFFu : k == 2 ? 0 : z & 0xFFFFu;
        in[k][2] = k == 1 ? ~0ull : k == 2 ? 0 : pgen_mix(z + 1) >> (k * 7);
        in[k][3] = k == 1 ? ~0ull : k == 2 ? 0 : pgen_mix(z + 2) >> (k * 5);
        in[k][4] = k == 1 ? ~0ull : k == 2 ? 0 : pgen_mix(z + 3) >> (k * 3);
        const uint8_t pick[3] = {(uint8_t)(k == 1 ? 255 : z), (uint8_t)(k == 1 ? 254 : z >> 8 == (z & 255) ? (z >> 8) + 1 : z >> 8), (uint8_t)(k == 1 ? 0 : 100 + k)};
        if (pgen_trio_of(pgen_prime, pick, &tr[k])) pgen_trio(&pgen_prime[k], &pgen_prime[k + 8], &pgen_prime[k + 16], &tr[k]);
    }
    for (int k = 0; k < 8; k++) { tp[k] = &tr[k]; pgen_core1(&tr[k], in[k], a[k]); }
    pgen_core4(tp, (const uint64_t (*)[5])in, b); pgen_core4(tp + 4, (const uint64_t (*)[5])(in + 4), b + 4);
    if (!memcmp(a, b, sizeof a)) pgen_salt_vec = 1;
    else VCOL_LOG_ERROR(VCOL_SUB_UTILS, "partition salts: AVX2 gives other numbers than the plain code, it is not used");
#endif
}
static inline void pgen_salt_ready(void) { pthread_once(&pgen_salt_once, pgen_salt_check); }

static void pgen_check(void) {
#ifdef VK_X86
    char e[200];
    const char *kind = vk()->name;
    if (!cpu_can(CPU_AVX2) || !kind || !strcmp(kind, "plain") || !strcmp(kind, "sse2")) return;
    /* first slots */
    uint64_t num[8], s1[8], s2[8];
    for (int k = 0; k < 8; k++) num[k] = k < 2 ? (uint64_t)k * ~0ull : pgen_mix((uint64_t)k);
    int same = 1;
    for (uint32_t h = 1; h <= 63 && same; h += 31) { pgen_slots4(num, 8, h, s2); for (int k = 0; k < 8; k++) { s1[k] = ptn_slot_first(num[k], h); same &= s1[k] == s2[k]; } }
    if (same) pgen_vec |= 2;
    else VCOL_LOG_ERROR(VCOL_SUB_UTILS, "partition slots: AVX2 gives other slots than the plain code, it is not used");
    /* shuffles, both ways, at 1, a small n and one near 2^64 */
    static const uint64_t ns[3] = {1, 1000003, 0xFFFFFFFFFFFFFFC5ull};
    same = 1;
    for (int z = 0; z < 3 && same; z++) {
        PtnShuffle f;
        uint64_t x[8], y1[8], y2[8], u[8];
        if (ptn_shuffle_init(&f, 0x5EEDull + (uint64_t)z, ns[z], e, sizeof e)) { same = 0; break; }
        for (int k = 0; k < 8; k++) x[k] = pgen_mix((uint64_t)(k + 8 * z)) % ns[z];
        pgen_shuffle4(&f, x, 8, y2, 0);
        for (int k = 0; k < 8; k++) { y1[k] = ptn_shuffle(&f, x[k]); same &= y1[k] == y2[k]; }
        pgen_shuffle4(&f, y1, 8, u, 1);
        for (int k = 0; k < 8; k++) same &= u[k] == x[k] && ptn_unshuffle(&f, y1[k]) == x[k];
    }
    if (same) pgen_vec |= 4;
    else VCOL_LOG_ERROR(VCOL_SUB_UTILS, "partition shuffles: AVX2 gives other places than the plain code, it is not used");
#endif
}
static inline int pgen_ready(void) { pthread_once(&pgen_once, pgen_check); return pgen_vec; }

/* ================================================================ batches */

/* the first slots of many numbers. h: as ptn_slot_first */
void ptn_slots_first(const uint64_t *number, uint64_t n, uint32_t h, uint64_t *out) {
    uint64_t k = 0;
#ifdef VK_X86
    if (h >= 1 && h <= 63 && (pgen_ready() & 2)) { k = n / 4 * 4; pgen_slots4(number, k, h, out); }
#endif
    for (; k < n; k++) out[k] = ptn_slot_first(number[k], h);
}
/* places of many rows (back: rows of many places). VU_E_ARG: one of them is not below n; out is undefined then */
int ptn_shuffle_many(const PtnShuffle *f, const uint64_t *in, uint64_t n, uint64_t *out, int back, char *err, size_t errlen) {
    VU_ERR;
    for (uint64_t k = 0; k < n; k++) if (in[k] >= f->n) return vu_fail(err, errlen, VU_E_ARG, "row %llu of the group is not below %llu", (unsigned long long)in[k], (unsigned long long)f->n);
    uint64_t k = 0;
#ifdef VK_X86
    if (pgen_ready() & 4) { k = n / 4 * 4; pgen_shuffle4(f, in, k, out, back); }
#endif
    for (; k < n; k++) out[k] = back ? ptn_unshuffle(f, in[k]) : ptn_shuffle(f, in[k]);
    return VU_OK;
}
/* the formula alone, without random bytes: for checks, never for a file. pick[k]: the places of the three primes of salt k in the table (any order).
 * VU_E_ARG: two places of a pick the same */
int ptn_salt_core(const PtnSaltIn *in, const uint8_t (*pick)[3], uint64_t n, uint8_t (*out)[32], char *err, size_t errlen) {
    VU_ERR;
    pgen_salt_ready();
    if (!pgen_salt_ok) return vu_fail(err, errlen, VU_E_OTHER, "the salt formula is computed wrongly on this machine: a fault of the build, no salt is made");
    for (uint64_t k = 0; k < n; k++)
        if (pick[k][0] == pick[k][1] || pick[k][0] == pick[k][2] || pick[k][1] == pick[k][2]) return vu_fail(err, errlen, VU_E_ARG, "salt %llu: its three primes are not three different ones", (unsigned long long)k);
    uint64_t k = 0;
#ifdef VK_X86
    if (pgen_salt_vec)
        for (; k + 4 <= n; k += 4) {
            uint64_t w[4][5], c[4][4];
            PgenTrio t[4];
            const PgenTrio *tp[4] = {&t[0], &t[1], &t[2], &t[3]};
            for (int lane = 0; lane < 4; lane++) { pgen_trio_of(pgen_prime, pick[k + (uint64_t)lane], &t[lane]); pgen_words(&in[k + (uint64_t)lane], w[lane]); }
            pgen_core4(tp, (const uint64_t (*)[5])w, c);
            for (int lane = 0; lane < 4; lane++) pgen_put_words(out[k + (uint64_t)lane], c[lane]);
        }
#endif
    for (; k < n; k++) {
        uint64_t w[5], c[4];
        PgenTrio t;
        pgen_trio_of(pgen_prime, pick[k], &t);
        pgen_words(&in[k], w);
        pgen_core1(&t, w, c);
        pgen_put_words(out[k], c);
    }
    return VU_OK;
}
static int pgen_random(uint8_t *p, uint64_t n, char *err, size_t errlen) {      /* in pieces: on some systems one call gives at most 256 bytes */
    for (uint64_t at = 0; at < n;) {
        const uint64_t m = n - at < 256 ? n - at : 256;
        if (v9_random_bytes(p + at, (size_t)m)) return vu_fail(err, errlen, VU_E_IO, "no random bytes for a salt");
        at += m;
    }
    return VU_OK;
}
/* three different places of 0 .. 255: the first three different bytes, so every set of three is as likely as any other. 16 bytes nearly always hold them; more when not */
static int pgen_pick(const uint8_t pool[16], uint8_t pick[3], char *err, size_t errlen) {
    uint8_t more[16];
    const uint8_t *b = pool;
    int got = 0;
    for (int round = 0;; round++) {
        for (int i = 0; i < 16 && got < 3; i++)
            if (!(got > 0 && b[i] == pick[0]) && !(got > 1 && b[i] == pick[1])) pick[got++] = b[i];
        if (got == 3) return VU_OK;
        if (round == 8) return vu_fail(err, errlen, VU_E_IO, "the random bytes of the system repeat themselves: no salt");
        const int rc = pgen_random(more, sizeof more, err, errlen);
        if (rc) return rc;
        b = more;
    }
}
/* salts for new files or rotations: three primes picked at random, the formula, and 32 random bytes of the operating system over each.
 * pick: NULL, or where the three places of each salt go. No random bytes: an error, out (and pick) all zero, never a weaker salt */
int ptn_salt(const PtnSaltIn *in, uint64_t n, uint8_t (*out)[32], uint8_t (*pick)[3], char *err, size_t errlen) {
    VU_ERR;
    if (!n) return VU_OK;
    if (n > SIZE_MAX / 48) return vu_fail(err, errlen, VU_E_LIMIT, "too many salts at once");
    uint8_t *rnd = (uint8_t *)box_xmalloc((size_t)n * 48);            /* 32 for the salt, 16 for the pick */
    uint8_t (*pk)[3] = pick ? pick : (uint8_t (*)[3])box_xmalloc((size_t)n * 3);
    int rc = pgen_random(rnd, n * 48, err, errlen);
    for (uint64_t k = 0; k < n && !rc; k++) rc = pgen_pick(rnd + 48 * k + 32, pk[k], err, errlen);
    if (!rc) rc = ptn_salt_core(in, (const uint8_t (*)[3])pk, n, out, err, errlen);
    if (!rc) for (uint64_t k = 0; k < n; k++) for (int b = 0; b < 32; b++) out[k][b] ^= rnd[48 * k + (uint64_t)b];
    if (rc) { memset(out, 0, (size_t)n * 32); memset(pk, 0, (size_t)n * 3); }
    memset(rnd, 0, (size_t)n * 48);
    free(rnd);
    if (!pick) free(pk);
    return rc;
}

/* ================================================================ 24. header hash */

/* hash = SHA-256( header with the three distances to the repair bytes as zero | its length H as u64 ). The salt (56 .. 87) is in it.
 * PTN_HASH_NO_SALT: the salt as zero too, for the end hash of a database file (section 2) */
enum { PTN_HASH_NO_SALT = 1 };
#define PGEN_OFF_SALT 56
#define PGEN_OFF_HLEN 248                                             /* VCOL_OFF_HLEN, 64 bytes further */
#define PGEN_HEAD_LEAST 256                                           /* up to the length and the first 8 bytes behind it */
#define PGEN_HEAD_MOST (256ull << 20)
static const uint32_t pgen_holes[3] = {VCOL_OFF_HDR_ECC + 64, VCOL_OFF_META_ECC + 64, VCOL_OFF_DATA_ECC + 64};      /* 152, 192, 232: 8 bytes each */

int ptn_header_hash(const uint8_t *h, uint64_t n, int flags, uint8_t out[32], char *err, size_t errlen) {
    VU_ERR;
    memset(out, 0, 32);
    if (n < PGEN_HEAD_LEAST || n % 8 || n > PGEN_HEAD_MOST) return vu_fail(err, errlen, VU_E_CORRUPT, "a header of %llu bytes", (unsigned long long)n);
    if (memcmp(h, VCOL_HDR_MAGIC, sizeof VCOL_HDR_MAGIC - 1) || h[50] != 1) return vu_fail(err, errlen, VU_E_CORRUPT, "not the header of a partition file");
    if (pgen_get64(h + PGEN_OFF_HLEN) != n) return vu_fail(err, errlen, VU_E_CORRUPT, "the header says it is %llu bytes long, not %llu", (unsigned long long)pgen_get64(h + PGEN_OFF_HLEN), (unsigned long long)n);
    static const uint8_t zero[32];
    uint8_t len[8];
    Sha s;
    sha_init_big(&s);
    sha_update(&s, h, PGEN_OFF_SALT);
    sha_update(&s, flags & PTN_HASH_NO_SALT ? zero : h + PGEN_OFF_SALT, 32);
    uint64_t at = PGEN_OFF_SALT + 32;
    for (int k = 0; k < 3; k++) { sha_update(&s, h + at, pgen_holes[k] - at); sha_update(&s, zero, 8); at = pgen_holes[k] + 8; }
    sha_update(&s, h + at, n - at);
    pgen_put64(len, n);
    sha_update(&s, len, 8);
    sha_final(&s, out);
    return VU_OK;
}
/* database file (kind 2): SHA-256 of its 128 fixed bytes, the 16 bytes file id of its root, and the length 144 as u64. It has no repair bytes */
void ptn_header_hash_db(const uint8_t fixed[128], const uint8_t root_id[16], int flags, uint8_t out[32]) {
    static const uint8_t zero[32];
    uint8_t len[8];
    Sha s;
    sha_init_big(&s);
    sha_update(&s, fixed, PGEN_OFF_SALT);
    sha_update(&s, flags & PTN_HASH_NO_SALT ? zero : fixed + PGEN_OFF_SALT, 32);
    sha_update(&s, fixed + PGEN_OFF_SALT + 32, 128 - PGEN_OFF_SALT - 32);
    sha_update(&s, root_id, 16);
    pgen_put64(len, 144);
    sha_update(&s, len, 8);
    sha_final(&s, out);
}

/* many files: path in; rc, hash, id (the 32 bytes at 88), size of the file and of its header out. Each file has its own rc (VU_E_UNSUPPORTED for a database file: its root
 * is read by the code of databases, then ptn_header_hash_db). One file per thread: min(files / 16, processors, 8) threads, fewer than 16 files on this one */
typedef struct { const char *path; int rc; uint8_t hash[32], id[32]; uint64_t size, hlen; } PtnHashJob;
typedef struct { PtnHashJob *job; int flags; uint8_t *buf[8]; uint64_t cap[8]; } PgenFiles;

static int pgen_read(int fd, uint8_t *p, uint64_t n, uint64_t at) {   /* 0, or -1 with errno; 0 bytes too early: EIO */
    errno = 0;
    if (!fec_read_all(fd, p, n, at)) return 0;
    if (!errno) errno = EIO;
    return -1;
}
static void pgen_one(void *arg, uint32_t part, int hand) {
    PgenFiles *g = (PgenFiles *)arg;
    PtnHashJob *j = &g->job[part];
    char err[300];
    const size_t errlen = sizeof err;
    uint8_t head[PGEN_HEAD_LEAST];
    PtnId id;
    V9Stat st;
    int fd = v9_open(j->path, (O_RDONLY | O_CLOEXEC) | O_BINARY), rc = VU_OK;
    memset(j->hash, 0, 32); memset(j->id, 0, 32); j->size = j->hlen = 0;
    if (fd < 0) { j->rc = vu_classify(errno, NULL); return; }
    if (v9_fstat(fd, &st)) rc = vu_classify(errno, NULL);
    else if ((j->size = (uint64_t)st.st_size) < PGEN_HEAD_LEAST) rc = VU_E_CORRUPT;
    else if (pgen_read(fd, head, PGEN_HEAD_LEAST, 0)) rc = vu_classify(errno, NULL);
    else if (!ptn_id_get(head + 88, &id, err, errlen) && id.kind == PTN_KIND_DB) { memcpy(j->id, head + 88, 32); rc = VU_E_UNSUPPORTED; }      /* its first bytes are not those of an image */
    else if (memcmp(head, VCOL_HDR_MAGIC, sizeof VCOL_HDR_MAGIC - 1) || head[50] != 1) rc = VU_E_CORRUPT;      /* no partition file */
    else {
        const uint64_t n = pgen_get64(head + PGEN_OFF_HLEN);
        memcpy(j->id, head + 88, 32);
        if (n < PGEN_HEAD_LEAST || n % 8 || n > PGEN_HEAD_MOST || n > j->size) rc = VU_E_CORRUPT;
        else {
            if (g->cap[hand] < n) { free(g->buf[hand]); g->buf[hand] = (uint8_t *)box_xmalloc((size_t)n); g->cap[hand] = n; }
            uint8_t *b = g->buf[hand];
            memcpy(b, head, PGEN_HEAD_LEAST);
            if (pgen_read(fd, b + PGEN_HEAD_LEAST, n - PGEN_HEAD_LEAST, PGEN_HEAD_LEAST)) rc = vu_classify(errno, NULL);
            else if (!(rc = ptn_header_hash(b, n, g->flags, j->hash, err, errlen))) j->hlen = n;
        }
    }
    v9_close_fd(fd);
    j->rc = rc;
}
/* VU_OK: every job has its own rc (none: nothing to do). VU_E_ARG: jobs without their array */
int ptn_header_hash_files(PtnHashJob *job, uint32_t n, int flags, char *err, size_t errlen) {
    VU_ERR;
    if (n && !job) return vu_fail(err, errlen, VU_E_ARG, "no files");
    PgenFiles g;
    memset(&g, 0, sizeof g);
    g.job = job; g.flags = flags;
    long cores = v9_ncpus();
    uint32_t t = n < 16 ? 1 : n / 16;
    if ((long)t > cores) t = (uint32_t)(cores < 1 ? 1 : cores);
    if (t > 8) t = 8;
    if (t == 1) for (uint32_t k = 0; k < n; k++) pgen_one(&g, k, 0);
    else spread_work((int)t, n, pgen_one, &g);
    for (int k = 0; k < 8; k++) free(g.buf[k]);
    return VU_OK;
}

#undef PGEN_GOLD
#undef PGEN_EX_SEC
#undef PGEN_OFF_SALT
#undef PGEN_OFF_HLEN
#undef PGEN_HEAD_LEAST
#undef PGEN_HEAD_MOST
#endif
