/* VCL9 reader. See SPEC.md. Every size and offset read from the file is validated before it is used. */
#include "v9os.h"
#include "vcol9_read.h"

#include <math.h>
#include <stdarg.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <zlib.h>
#ifdef VCOL_STATIC_ZSTD                          /* Windows wheels: libzstd is linked in (there is no system copy to load) */
#include <zstd.h>
#endif

#ifdef VCOL_FUZZ_SKIP_CRC
#define SUMS_OFF 1       /* fuzz builds only: let mutated bytes reach the decoders */
#else
#define SUMS_OFF 0
#endif
#define BLOCK 65536u
#define FOOT 72u
#define HDR_FIXED 87u
#define SPEC_ROWS 16u            /* special-values table (footer version 3): 2-byte magic + 34-byte bitmap, SPEC section 16 */
#define SPEC_LEN 36u
#define REC 40u
#define EXTREC 48u
#define MAX_NAME 65535u

enum { P_PLAIN = 0, P_CONST = 3, P_DELTA = 4, P_BITS = 5, P_DBITS = 6, P_SPARSE = 7 };
enum { ENC_DICT = 0x20, ENC_BSS = 0x10 };
enum { MAX_UNITS = 10, MAX_SCALE = 6 };

static void errf(char *err, size_t n, const char *fmt, ...) {
    if (!err || !n) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}
#define FAIL(...) do { errf(err, errlen, __VA_ARGS__); goto fail; } while (0)

static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
/* little-endian hosts only: the format is little-endian and values are copied as they are */

/* ------------------------------------------------------------------ SHA-256 */
typedef struct { uint32_t h[8]; uint8_t buf[64]; uint64_t len; size_t fill; } Sha;
static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(Sha *s, const uint8_t *p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
static void sha_init(Sha *s) {
    static const uint32_t i0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, i0, sizeof i0); s->len = 0; s->fill = 0;
}
static void sha_update(Sha *s, const uint8_t *p, uint64_t n) {
    s->len += n;
    while (n) {
        size_t take = 64 - s->fill; if (take > n) take = (size_t)n;
        memcpy(s->buf + s->fill, p, take); s->fill += take; p += take; n -= take;
        if (s->fill == 64) { sha_block(s, s->buf); s->fill = 0; }
    }
}
static void sha_final(Sha *s, uint8_t out[32]) {
    uint64_t bits = s->len * 8; uint8_t pad = 0x80;
    sha_update(s, &pad, 1);
    pad = 0;
    while (s->fill != 56) sha_update(s, &pad, 1);
    uint8_t lb[8]; for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_update(s, lb, 8);
    for (int i = 0; i < 8; i++) { out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16); out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i]; }
}
static void sha256(const uint8_t *p, uint64_t n, uint8_t out[32]) { Sha s; sha_init(&s); sha_update(&s, p, n); sha_final(&s, out); }

static uint32_t crc32_of(const uint8_t *p, uint64_t n) {
    uint32_t c = (uint32_t)crc32(0L, Z_NULL, 0);
    while (n) { uInt k = n > (1u << 30) ? (1u << 30) : (uInt)n; c = (uint32_t)crc32(c, p, k); p += k; n -= k; }
    return c;
}

/* ------------------------------------------------------------------ libzstd via dlopen */
static struct {
    void *h;
    size_t (*dec)(void *, size_t, const void *, size_t);
    unsigned (*is_err)(size_t);
    size_t (*bound)(size_t);
    void *(*cnew)(void);
    size_t (*cfree)(void *);
    size_t (*ccomp)(void *, void *, size_t, const void *, size_t, int);
    size_t (*setp)(void *, int, int);
    size_t (*comp2)(void *, void *, size_t, const void *, size_t);
    size_t (*frame_size)(const void *, size_t);                    /* ZSTD_findFrameCompressedSize */
    unsigned long long (*content_size)(const void *, size_t);     /* ZSTD_getFrameContentSize */
} Z;
static pthread_once_t zstd_once = PTHREAD_ONCE_INIT;
static void zstd_init(void) {
#ifdef VCOL_STATIC_ZSTD
    Z.h = (void *)&Z;
    *(void **)&Z.dec = (void *)ZSTD_decompress;
    *(void **)&Z.is_err = (void *)ZSTD_isError;
    *(void **)&Z.bound = (void *)ZSTD_compressBound;
    *(void **)&Z.cnew = (void *)ZSTD_createCCtx;
    *(void **)&Z.cfree = (void *)ZSTD_freeCCtx;
    *(void **)&Z.ccomp = (void *)ZSTD_compressCCtx;
    *(void **)&Z.setp = (void *)ZSTD_CCtx_setParameter;
    *(void **)&Z.comp2 = (void *)ZSTD_compress2;
    *(void **)&Z.frame_size = (void *)ZSTD_findFrameCompressedSize;
    *(void **)&Z.content_size = (void *)ZSTD_getFrameContentSize;
#else
    {
        /* libzstd.so (Linux), libzstd.dylib (macOS), libzstd.dll or zstd.dll (Windows) */
        static const char *const names[] = {V9_ZSTD_NAMES};
        /* VCOL_ZSTD_LIBRARY pins one library (an absolute path): nothing else is tried. Otherwise the fixed system directories come first (root-owned, so the
         * choice does not depend on the search path), and only then the bare names, which the dynamic loader resolves through its own search path. */
        const char *pin = getenv("VCOL_ZSTD_LIBRARY");
        if (pin && *pin) Z.h = v9_dlopen(pin);
        else {
#ifdef V9_ZSTD_SYSTEM_PATHS
            static const char *const fixed[] = {V9_ZSTD_SYSTEM_PATHS};
            for (size_t k = 0; !Z.h && k < sizeof fixed / sizeof fixed[0]; k++) Z.h = v9_dlopen(fixed[k]);
#endif
            for (size_t k = 0; !Z.h && k < sizeof names / sizeof names[0]; k++) Z.h = v9_dlopen(names[k]);
        }
        /* macOS: Homebrew (Apple silicon, Intel) and MacPorts install outside the default dlopen search path */
        static const char *const extra[] = {"/opt/homebrew/lib/libzstd.1.dylib", "/opt/homebrew/lib/libzstd.dylib", "/usr/local/lib/libzstd.1.dylib",
                                            "/usr/local/lib/libzstd.dylib", "/opt/local/lib/libzstd.1.dylib", "/opt/local/lib/libzstd.dylib"};
#ifndef _WIN32
        for (size_t k = 0; !Z.h && !(pin && *pin) && k < sizeof extra / sizeof extra[0]; k++) Z.h = v9_dlopen(extra[k]);
#else
        (void)extra;
#endif
        if (Z.h) {
            *(void **)&Z.dec = v9_dlsym(Z.h, "ZSTD_decompress");
            *(void **)&Z.is_err = v9_dlsym(Z.h, "ZSTD_isError");
            if (!Z.dec || !Z.is_err) Z.h = NULL;
            *(void **)&Z.bound = v9_dlsym(Z.h, "ZSTD_compressBound");      /* optional: only the writer needs these */
            *(void **)&Z.cnew = v9_dlsym(Z.h, "ZSTD_createCCtx");
            *(void **)&Z.cfree = v9_dlsym(Z.h, "ZSTD_freeCCtx");
            *(void **)&Z.ccomp = v9_dlsym(Z.h, "ZSTD_compressCCtx");
            *(void **)&Z.setp = v9_dlsym(Z.h, "ZSTD_CCtx_setParameter");      /* optional: multithreaded compression of big blobs */
            *(void **)&Z.comp2 = v9_dlsym(Z.h, "ZSTD_compress2");
            *(void **)&Z.frame_size = v9_dlsym(Z.h, "ZSTD_findFrameCompressedSize");      /* optional: parallel decoding of a table written as several frames */
            *(void **)&Z.content_size = v9_dlsym(Z.h, "ZSTD_getFrameContentSize");
        }
    }
#endif
}
static int zstd_load(char *err, size_t errlen) {
    pthread_once(&zstd_once, zstd_init);                        /* threads may open files at the same time */
    if (!Z.h) { errf(err, errlen, "this file needs zstd but libzstd could not be loaded"); return -1; }
    return 0;
}

/* ------------------------------------------------------------------ process-wide defaults for files from untrusted sources
 * limit: the cap on any single decoded column or result of every file opened afterwards (default 4 GiB; environment VCOL_LIMIT_MB at first use).
 * no_mmap: open files by reading them into private memory instead of mapping them (environment VCOL_NO_MMAP=1). A mapped file that another process
 * truncates raises SIGBUS in the reader, and one that is modified after its checksums were verified is read in its new state; a private copy has neither
 * problem, at the price of memory equal to the file. */
static uint64_t g_limit = 1ull << 32;
static int g_no_mmap;
static pthread_once_t env_once = PTHREAD_ONCE_INIT;
static void env_init(void) {
    const char *e = getenv("VCOL_LIMIT_MB");
    if (e && *e) { char *end; unsigned long long mb = strtoull(e, &end, 10); if (*end == 0 && mb > 0 && mb < (1ull << 40)) __atomic_store_n(&g_limit, mb << 20, __ATOMIC_RELAXED); }
    e = getenv("VCOL_NO_MMAP");
    if (e && *e && *e != '0') __atomic_store_n(&g_no_mmap, 1, __ATOMIC_RELAXED);
}
static uint64_t default_limit(void) { pthread_once(&env_once, env_init); return __atomic_load_n(&g_limit, __ATOMIC_RELAXED); }
static int default_no_mmap(void) { pthread_once(&env_once, env_init); return __atomic_load_n(&g_no_mmap, __ATOMIC_RELAXED); }
void v9_set_default_limit(uint64_t max_column_bytes) { pthread_once(&env_once, env_init); __atomic_store_n(&g_limit, max_column_bytes ? max_column_bytes : 1ull << 32, __ATOMIC_RELAXED); }
uint64_t v9_get_default_limit(void) { return default_limit(); }
void v9_set_no_mmap(int on) { pthread_once(&env_once, env_init); __atomic_store_n(&g_no_mmap, on != 0, __ATOMIC_RELAXED); }
int v9_get_no_mmap(void) { return default_no_mmap(); }

/* ------------------------------------------------------------------ model */
typedef struct { uint8_t *scratch; uint8_t *tmp; } Ctx;      /* per-thread buffers: BLOCK + 64 bytes each */

typedef struct {
    uint64_t off;           /* absolute file offset of the stream */
    uint64_t *starts;       /* nb + 1 cumulative block offsets */
    const uint8_t *crcs;    /* nb u32 */
    uint64_t n;             /* values in the stream */
    uint32_t nb, bv;
    uint8_t isz, pack, bss, bits;
    uint8_t defv[8];        /* sparse streams: the default value (special-values row `sp_code`) */
    uint8_t sp_code;
    uint8_t crc1[4];        /* inline CRC of a single-block stream */
    uint8_t *ok;            /* nb flags (reference counted, see flags_new): block CRC already verified (the file is mapped read-only and segments are immutable) */
} Stream;

typedef struct {
    const uint8_t *name; uint32_t name_len;
    uint8_t dtype, isz, isf, issigned;
    uint8_t is_dec, dec_scale;   /* dtype code 12 (decimal64, format revision 2): read as i8; the column's flags byte is the number of decimal places */
    uint8_t enc, itemw;
    uint32_t dn;
    Stream l0, d;
    int has_l0, has_d, isdict, isconst;
    const uint8_t *zmin, *zmax;   /* nb i8 or f8 each (zone maps), NULL for single-block streams */
    const uint8_t *fk;            /* first key of each dictionary block, or NULL */
    int zone_float;
    /* extension */
    int kind; int32_t param; uint32_t valid; uint32_t count; uint64_t b_off, b_len, raw_len; uint32_t b_crc; int has_ext;
    uint8_t *tcache;              /* verified, decompressed string table (text columns), filled on first use */
    /* block filter (optional ext record of kind 6): fmode 0 none, 1 exact bitmap of the ids of each block, 2 Bloom filter of the keys */
    uint8_t fmode; uint32_t fbits; const uint8_t *fdata;
    uint64_t f_off, f_len; uint32_t f_crc; int f_has;
    const uint8_t *cnts; uint32_t cnt_w, cnt_n; uint64_t c_off, c_len; uint32_t c_crc; int c_has;   /* optional record kind 8: rows per dictionary value (u4 or u8 each) */
    uint64_t k_off, k_len; uint32_t k_crc; int k_has;   /* optional record kind 9 (on the permutation column): name of the clustering key */
    const uint8_t *hblob; uint32_t h_w, h_n; uint64_t h_off, h_len; uint32_t h_crc; int h_has;   /* optional record kind 11: equi-width histogram (first key, last key, counts) */
    const uint8_t *umin, *umax; uint32_t ug_size, ug_n; uint64_t u_off, u_len; uint32_t u_crc; int u_has;   /* optional record kind 10: zone maps of groups of ug_size blocks */
    int sorted;                   /* optional record kind 7: the stored values never decrease along the rows (checked by v9_verify) */
    uint8_t *dcache;              /* decoded dictionary values, filled on first use by take / fetch (not verified: v9_verify checks the dictionary) */
} Col;

struct XForm { const uint8_t *name, *src; uint32_t name_len, src_len, src_col; uint8_t op; int64_t param; };
struct V9File {
    const uint8_t *buf; uint64_t len; int flags;
    void *map; uint64_t map_len;      /* mapped file (v9_open_path / v9_open_range) ... */
    void *heap;                        /* ... or a private copy of it (no-mmap mode) */
    uint64_t ncols, nrows, hlen, dend, moff, mlen;
    Col *cols; uint32_t nc;
    struct XForm *xf; uint32_t nxf;     /* virtual columns (transform table, revision 2) */
    uint64_t max_bytes;     /* cap on any single decoded column (decompression-bomb guard) */
    Ctx ctx;                /* default context used by the single-threaded entry points */
    pthread_mutex_t tmu;    /* guards the string-table caches */
    uint64_t (*ospan)[2]; uint32_t nospan;   /* byte ranges of optional records this reader does not know (the padding check must treat them as owned) */
};

static const uint8_t DT_ISZ[12] = {0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8, 2};         /* code 11 (f2, revision 2) is the last that is stored as itself; 12 is read as 4 (i8) */
static int dt_float(int d) { return d == 9 || d == 10 || d == 11; }
/* IEEE 754 binary16 to double (exact) and back (only when the value is representable) */
static double h2d(uint16_t h) {
    int e = (h >> 10) & 31, m = h & 1023;
    double v = e == 0 ? ldexp((double)m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexp((double)(m | 1024), e - 25);
    return (h >> 15) ? -v : v;
}
static int d2h_exact(double d, uint16_t *out) {
    if (isnan(d)) return 0;
    uint16_t s = (uint16_t)(signbit(d) ? 0x8000 : 0);
    double a = fabs(d);
    if (isinf(a)) { *out = (uint16_t)(s | 0x7C00); return 1; }
    if (a == 0) { *out = s; return 1; }
    int e; double fr = frexp(a, &e);                      /* a = fr * 2^e, fr in [0.5, 1) */
    int be = e - 1;                                        /* a = 1.xxx * 2^be */
    if (be < -24 || be > 15) return 0;
    double q = be >= -14 ? ldexp(a, 10 - be) : ldexp(a, 24);       /* the integer that the 10 (or fewer) mantissa bits hold */
    (void)fr;
    if (q != floor(q)) return 0;
    uint16_t h = be >= -14 ? (uint16_t)(((be + 15) << 10) | ((int)q & 1023)) : (uint16_t)q;
    *out = (uint16_t)(s | h);
    return 1;
}
static int flt_exact(int dtype, double td) {         /* can this value be stored in a column of this float type at all? */
    if (dtype == 9) return (double)(float)td == td;
    if (dtype == 11) { uint16_t h; return d2h_exact(td, &h); }
    return 1;
}
static int dt_signed(int d) { return d >= 1 && d <= 4; }

/* Special-values table (SPEC section 16): rows 0 NULL, 1 NaN, 2 +Inf, 3 -Inf, 4 Zero, 5 None, 6 NIL, 7 Undefined, 8 NA, 9 NaT, 10 One, 11 -One, 12 to 15 reserved.
 * Writes the stored bytes of a row for a column of this dtype (decimal: scaled integers) and returns 0, or -1 when the row has no value there. */
static int sv_bytes(int code, int dtype, int is_dec, uint8_t *out) {
    memset(out, 0, 8);
    int fl = dt_float(dtype), isz = DT_ISZ[dtype];
    if (code == 4) return 0;
    if (code == 9) { if (dtype != 4 || is_dec) return -1; out[7] = 0x80; return 0; }
    if (is_dec) return -1;
    if (code == 10 || code == 11) {
        if (code == 11 && !fl && !dt_signed(dtype)) return -1;
        if (!fl) { int64_t v = code == 10 ? 1 : -1; memcpy(out, &v, 8); return 0; }
    } else if (code < 1 || code > 3 || !fl) return -1;
    uint64_t b;
    if (dtype == 9) b = code == 1 ? 0x7FC00000u : code == 2 ? 0x7F800000u : code == 3 ? 0xFF800000u : code == 10 ? 0x3F800000u : 0xBF800000u;
    else if (dtype == 11) b = code == 1 ? 0x7E00u : code == 2 ? 0x7C00u : code == 3 ? 0xFC00u : code == 10 ? 0x3C00u : 0xBC00u;
    else b = code == 1 ? 0x7FF8000000000000ull : code == 2 ? 0x7FF0000000000000ull : code == 3 ? 0xFFF0000000000000ull : code == 10 ? 0x3FF0000000000000ull : 0xBFF0000000000000ull;
    memcpy(out, &b, (size_t)isz);
    return 0;
}

static int in_range(uint64_t off, uint64_t n, uint64_t total) { return off <= total && n <= total - off; }
static uint64_t ceil_div(uint64_t a, uint64_t b) { return a / b + (a % b != 0); }
static uint64_t pad8(uint64_t n) { return (n + 7) & ~7ull; }
static uint32_t id_width(uint64_t dn) { return dn <= 256 ? 1 : dn <= 65536 ? 2 : 4; }

/* Block-CRC flags: one array per stream, shared by every handle of the same file that is warmed together. A 16-byte header in front holds the reference count. */
static uint8_t *flags_new(size_t n) {
    uint8_t *m = (uint8_t *)calloc(1, 16 + n + 1);
    if (!m) return NULL;
    *(int *)m = 1;
    return m + 16;
}
static void flags_ref(uint8_t *f) { if (f) __atomic_add_fetch((int *)(f - 16), 1, __ATOMIC_RELAXED); }
static void flags_unref(uint8_t *f) {
    if (f && __atomic_sub_fetch((int *)(f - 16), 1, __ATOMIC_ACQ_REL) == 0) free(f - 16);
}

static uint64_t fmix(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

/* Could `key` be in block b? (False positives only.) The key is the dictionary id of a dictionary column, otherwise the value: an integer
 * as int64, a float as the bits of its double with -0.0 turned into +0.0. */
static int filter_has(const Col *c, uint32_t b, uint64_t key) {
    const uint8_t *f = c->fdata + (uint64_t)b * (c->fbits / 8);
    if (c->fmode == 1) return key < c->fbits && ((f[key >> 3] >> (key & 7)) & 1);
    uint64_t h = fmix(key);
    uint32_t h1 = (uint32_t)h, h2 = (uint32_t)(h >> 32) | 1u;
    for (uint32_t j = 0; j < 3; j++) { uint32_t bit = (h1 + j * h2) & (c->fbits - 1); if (!((f[bit >> 3] >> (bit & 7)) & 1)) return 0; }
    return 1;
}

static void free_streams(Col *c) {
    free(c->l0.starts); free(c->d.starts); c->l0.starts = c->d.starts = NULL;
    flags_unref(c->l0.ok); flags_unref(c->d.ok); c->l0.ok = c->d.ok = NULL;
}

void v9_close(V9File *f) {
    if (!f) return;
    for (uint32_t i = 0; i < f->nc; i++) { free_streams(&f->cols[i]); free(f->cols[i].tcache); free(f->cols[i].dcache); }
    pthread_mutex_destroy(&f->tmu);
    free(f->cols); free(f->ctx.scratch); free(f->ctx.tmp); free(f->ospan); free(f->xf);
    if (f->map) v9_munmap(f->map, f->map_len);
    free(f->heap);
    free(f);
}

uint64_t v9_nrows(const V9File *f) { return f->nrows; }
uint32_t v9_ncols(const V9File *f) { return f->nc; }
const char *v9_col_name(const V9File *f, uint32_t i, uint32_t *len) { if (len) *len = f->cols[i].name_len; return (const char *)f->cols[i].name; }
int v9_col_dtype(const V9File *f, uint32_t i) { return f->cols[i].dtype; }
int v9_col_itemsize(const V9File *f, uint32_t i) { return f->cols[i].isz; }
int v9_col_kind(const V9File *f, uint32_t i) { return f->cols[i].kind; }
int32_t v9_col_param(const V9File *f, uint32_t i) { return f->cols[i].param; }
uint32_t v9_col_valid(const V9File *f, uint32_t i) { return f->cols[i].valid; }
/* The histogram of a column (optional record kind 11): first and last key, buckets, their counts (nb values of w bytes, little endian). 0, or -1 when there is none. */
int v9_hist(const V9File *f, uint32_t i, uint64_t *k0, uint64_t *k1, uint32_t *nb, const uint8_t **counts, uint32_t *w) {
    if (i >= f->nc || !f->cols[i].h_has) return -1;
    const Col *c = &f->cols[i];
    *k0 = rd64(c->hblob); *k1 = rd64(c->hblob + 8); *nb = c->h_n; *counts = c->hblob + 16; *w = c->h_w;
    return 0;
}
uint32_t v9_nxform(const V9File *f) { return f->nxf; }
/* Virtual column k (format revision 2): its name, the transform (1 year, 2 month, 3 day, 4 hour, 5 weekday, 6 bucket), the stored column it is computed from and the step. */
int v9_xform(const V9File *f, uint32_t k, const uint8_t **name, uint32_t *name_len, int *op, uint32_t *src_col, int64_t *param) {
    if (k >= f->nxf) return -1;
    *name = f->xf[k].name; *name_len = f->xf[k].name_len; *op = f->xf[k].op; *src_col = f->xf[k].src_col; *param = f->xf[k].param;
    return 0;
}
int v9_col_scale(const V9File *f, uint32_t i) { return f->cols[i].is_dec ? (int)f->cols[i].dec_scale : -1; }     /* decimal places of a decimal column, else -1 */
uint32_t v9_col_count(const V9File *f, uint32_t i) { return f->cols[i].count; }

/* A string table may be stored as several independent zstd frames back to back (the writer does that for tables of 8 MiB or more, 4 MiB of content per
 * frame). One ZSTD_decompress call decodes them in order; this decodes the frames on up to 8 threads when every frame declares its size. */
typedef struct { uint8_t *dst; const uint8_t *src; size_t dlen, slen; } ZFrame;
typedef struct { ZFrame *fr; size_t n, next, bad; pthread_mutex_t mu; } ZJob;
static void *zframe_worker(void *a) {
    ZJob *J = a;
    for (;;) {
        pthread_mutex_lock(&J->mu);
        size_t i = J->next++;
        pthread_mutex_unlock(&J->mu);
        if (i >= J->n) return NULL;
        size_t got = Z.dec(J->fr[i].dst, J->fr[i].dlen, J->fr[i].src, J->fr[i].slen);
        if (Z.is_err(got) || got != J->fr[i].dlen) { pthread_mutex_lock(&J->mu); J->bad = 1; pthread_mutex_unlock(&J->mu); }
    }
}
static int zdec_table(uint8_t *dst, size_t rawlen, const uint8_t *src, size_t blen) {
    if (rawlen >= (8u << 20) && Z.frame_size && Z.content_size) {
        size_t nf = 0, cap = 16, pos = 0, tot = 0;
        ZFrame *fr = (ZFrame *)malloc(cap * sizeof *fr);
        int ok = fr != NULL;
        while (ok && pos < blen) {
            size_t fs = Z.frame_size(src + pos, blen - pos);
            unsigned long long cs = Z.content_size(src + pos, fs);
            if (Z.is_err(fs) || fs == 0 || cs >= (unsigned long long)-2 || tot + cs > rawlen) { ok = 0; break; }
            if (nf == cap) { ZFrame *g = (ZFrame *)realloc(fr, cap * 2 * sizeof *fr); if (!g) { ok = 0; break; } fr = g; cap *= 2; }
            fr[nf].dst = dst + tot; fr[nf].src = src + pos; fr[nf].dlen = (size_t)cs; fr[nf].slen = fs;
            nf++; tot += (size_t)cs; pos += fs;
        }
        if (ok && nf > 1 && tot == rawlen) {
            ZJob J = {fr, nf, 0, 0, PTHREAD_MUTEX_INITIALIZER};
            pthread_t th[8];
            size_t nt = nf < 8 ? nf : 8, started = 0;
            for (size_t t = 1; t < nt; t++) if (pthread_create(&th[started], NULL, zframe_worker, &J) == 0) started++;
            zframe_worker(&J);
            for (size_t t = 0; t < started; t++) pthread_join(th[t], NULL);
            int bad = (int)J.bad;
            free(fr);
            return bad ? -1 : 0;
        }
        free(fr);
    }
    size_t got = Z.dec(dst, rawlen, src, blen);
    return (Z.is_err(got) || got != rawlen) ? -1 : 0;
}

/* used by vcol9v4.c: decompress exactly rawlen bytes (the size is known from the file's tables, never taken from the frame) */
int v9z_decompress(uint8_t *dst, size_t rawlen, const uint8_t *src, size_t blen) { return zstd_load(NULL, 0) ? -1 : zdec_table(dst, rawlen, src, blen); }

int v9_ext_blob(V9File *f, uint32_t col, uint8_t **out, uint64_t *len, char *err, size_t errlen) {
    *out = NULL; *len = 0;
    if (col >= f->nc || !f->cols[col].has_ext || f->cols[col].kind != V9_TEXT) { errf(err, errlen, "column has no extension blob"); return -1; }
    Col *c = &f->cols[col];
    const uint8_t *src = f->buf + f->hlen + c->b_off;
    if (!SUMS_OFF && !(f->flags & V9_SKIP_CRC) && crc32_of(src, c->b_len) != c->b_crc) { errf(err, errlen, "extension blob CRC mismatch"); return -1; }
    if (c->raw_len > f->max_bytes) { errf(err, errlen, "extension blob exceeds the size limit"); return -1; }
    uint8_t *raw = (uint8_t *)malloc((size_t)c->raw_len + 1);
    if (!raw) { errf(err, errlen, "out of memory"); return -1; }
    if (c->b_len == c->raw_len) memcpy(raw, src, (size_t)c->raw_len);
    else {
        if (zstd_load(err, errlen) != 0) { free(raw); return -1; }
        if (zdec_table(raw, (size_t)c->raw_len, src, (size_t)c->b_len) != 0) { errf(err, errlen, "corrupt string table"); free(raw); return -1; }
    }
    *out = raw; *len = c->raw_len;
    return 0;
}
int64_t v9_find_col(const V9File *f, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].name_len == len && memcmp(f->cols[i].name, name, len) == 0) return i;
    return -1;
}
void v9_free(void *p) { free(p); }
/* ---- internals shared with the writer (vcol9_write.c) ---- */
int v9z_have_compress(void) { return zstd_load(NULL, 0) == 0 && Z.bound && Z.cnew && Z.cfree && Z.ccomp; }
void *v9z_cctx_new(void) { return v9z_have_compress() ? Z.cnew() : NULL; }
void v9z_cctx_free(void *c) { if (c && Z.cfree) Z.cfree(c); }
size_t v9z_bound(size_t n) { return v9z_have_compress() ? Z.bound(n) : n + n / 128 + 1024; }   /* may be the first call into libzstd */
/* compressed size of src at `level`, or -1 */
int64_t v9z_compress(void *cctx, void *dst, size_t cap, const void *src, size_t n, int level) {
    size_t r = Z.ccomp(cctx, dst, cap, src, n, level);
    return Z.is_err(r) ? -1 : (int64_t)r;
}
/* one frame compressed on `workers` zstd threads (a fresh context is used); falls back to one thread when libzstd has no multithreading */
int64_t v9z_compress_mt(void *dst, size_t cap, const void *src, size_t n, int level, int workers) {
    if (workers > 1 && Z.setp && Z.comp2 && Z.cnew && Z.cfree) {
        void *c = Z.cnew();
        if (c) {
            size_t a = Z.setp(c, 100 /* ZSTD_c_compressionLevel */, level), b = Z.setp(c, 400 /* ZSTD_c_nbWorkers */, workers);
            if (!Z.is_err(a) && !Z.is_err(b)) {
                size_t r = Z.comp2(c, dst, cap, src, n);
                Z.cfree(c);
                return Z.is_err(r) ? -1 : (int64_t)r;
            }
            Z.cfree(c);
        }
    }
    void *c = Z.cnew ? Z.cnew() : NULL;
    if (!c) return -1;
    int64_t r = v9z_compress(c, dst, cap, src, n, level);
    Z.cfree(c);
    return r;
}
void v9_sha256(const uint8_t *p, uint64_t n, uint8_t out[32]) { sha256(p, n, out); }
int v9_have_zstd(void) { return zstd_load(NULL, 0) == 0; }
void v9_set_limit(V9File *f, uint64_t max_column_bytes) { f->max_bytes = max_column_bytes; }


static int valid_utf8(const uint8_t *s, uint64_t n) {
    uint64_t i = 0;
    while (i < n) {
        while (i + 8 <= n) { uint64_t w; memcpy(&w, s + i, 8); if (w & 0x8080808080808080ull) break; i += 8; }
        if (i >= n) break;
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        int k; uint32_t cp;
        if (c >= 0xC2 && c <= 0xDF) { k = 1; cp = c & 0x1F; }
        else if (c >= 0xE0 && c <= 0xEF) { k = 2; cp = c & 0x0F; }
        else if (c >= 0xF0 && c <= 0xF4) { k = 3; cp = c & 0x07; }
        else return 0;
        if (i + k >= n + 0 && i + k > n - 1) return 0;
        for (int j = 1; j <= k; j++) { if ((s[i + j] & 0xC0) != 0x80) return 0; cp = (cp << 6) | (s[i + j] & 0x3F); }
        if ((k == 2 && cp < 0x800) || (k == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        i += k + 1;
    }
    return 1;
}

/* Builds a Stream and checks its geometry against the data region. `sizes`/`crcs` point into the master. */
static int make_stream(V9File *f, Stream *S, uint64_t off, uint64_t len, uint64_t n, uint32_t nb, uint32_t isz,
                       int pack, int bss, int bits, const uint8_t *sizes, int sw, const uint8_t *crcs, uint32_t single_len,
                       uint32_t single_crc, char *err, size_t errlen) {
    S->bv = BLOCK / isz; S->isz = (uint8_t)isz; S->pack = (uint8_t)pack; S->bss = (uint8_t)bss; S->bits = (uint8_t)bits; S->n = n; S->nb = nb; S->off = off;
    if (nb != ceil_div(n, S->bv)) { errf(err, errlen, "block count does not match the value count"); return -1; }
    if (!in_range(off, len, f->dend) || off < f->hlen) { errf(err, errlen, "stream lies outside the data region"); return -1; }
    S->starts = (uint64_t *)malloc((size_t)(nb + 1) * 8);
    if (!S->starts) { errf(err, errlen, "out of memory"); return -1; }
    S->starts[0] = 0;
    S->ok = flags_new((size_t)nb);
    if (!S->ok) { errf(err, errlen, "out of memory"); return -1; }
    for (uint32_t b = 0; b < nb; b++) {
        uint64_t s = sizes ? (sw == 2 ? rd16(sizes + 2 * (uint64_t)b) : rd32(sizes + 4 * (uint64_t)b)) : single_len;
        if (s == 0 || s > len - S->starts[b]) { errf(err, errlen, "bad block size"); return -1; }
        S->starts[b + 1] = S->starts[b] + s;
    }
    if (S->starts[nb] != len) { errf(err, errlen, "block sizes do not add up to the stream length"); return -1; }
    if (crcs) S->crcs = crcs;
    else { memcpy(S->crc1, &single_crc, 4); S->crcs = S->crc1; }
    return 0;
}

static uint64_t payload_len(const Stream *S, uint64_t cnt) {
    if (S->pack == P_PLAIN) return cnt * S->isz;
    if (S->pack == P_DELTA) return 8 + cnt * S->isz;
    return 8 + (cnt * S->bits + 7) / 8;
}

/* used by vcol9v4.c (profile 0): 1 when no stream, dictionary or text table of the file is compressed */
int v9_all_raw(const V9File *f) {
    for (uint32_t i = 0; i < f->nc; i++) {
        const Col *c = &f->cols[i];
        for (int d = 0; d < 2; d++) {
            const Stream *S = d ? &c->d : &c->l0;
            if (!(d ? c->has_d : c->has_l0)) continue;
            for (uint32_t b = 0; b < S->nb; b++) {
                uint64_t cnt = S->n - (uint64_t)b * S->bv;
                if (cnt > S->bv) cnt = S->bv;
                if (S->pack == P_SPARSE || S->starts[b + 1] - S->starts[b] != payload_len(S, cnt)) return 0;
            }
        }
        if (c->has_ext && c->kind == V9_TEXT && c->b_len != c->raw_len) return 0;
    }
    return 1;
}
static inline void put_le(uint8_t *dst, uint64_t v, int isz) {
    switch (isz) {
    case 1: dst[0] = (uint8_t)v; break;
    case 2: { uint16_t t = (uint16_t)v; memcpy(dst, &t, 2); break; }
    case 4: { uint32_t t = (uint32_t)v; memcpy(dst, &t, 4); break; }
    default: memcpy(dst, &v, 8); break;
    }
}

/* out[j] = dict[ids[j]] for j < cnt; returns 0, or -1 when an id is out of range. Specialised on id width and value size. */
static int gather(uint8_t *out, const uint8_t *dict, uint64_t dn, const uint8_t *ids, int idw, int isz, uint64_t cnt) {
    uint64_t bad = 0;
#define G(IDT, VT) for (uint64_t j = 0; j < cnt; j++) { IDT id; memcpy(&id, ids + j * sizeof(IDT), sizeof(IDT)); bad |= (uint64_t)(id >= dn); \
        VT v; memcpy(&v, dict + (id < dn ? id : 0) * sizeof(VT), sizeof(VT)); memcpy(out + j * sizeof(VT), &v, sizeof(VT)); } break;
#define BYVAL(IDT) switch (isz) { case 1: G(IDT, uint8_t) case 2: G(IDT, uint16_t) case 4: G(IDT, uint32_t) default: G(IDT, uint64_t) }
    switch (idw) { case 1: BYVAL(uint8_t) break; case 2: BYVAL(uint16_t) break; default: BYVAL(uint32_t) break; }
#undef BYVAL
#undef G
    return bad ? -1 : 0;
}

/* Verifies the CRC of block b once per open file (see Stream.ok). */
static int blk_check(V9File *f, const Stream *S, uint32_t b, char *err, size_t errlen) {
    if (SUMS_OFF || (f->flags & V9_SKIP_CRC) || __atomic_load_n(&S->ok[b], __ATOMIC_RELAXED)) return 0;
    const uint8_t *src = f->buf + S->off + S->starts[b];
    if (crc32_of(src, S->starts[b + 1] - S->starts[b]) != rd32(S->crcs + 4 * (uint64_t)b)) { errf(err, errlen, "block %u CRC mismatch", b); return -1; }
    __atomic_store_n(&S->ok[b], 1, __ATOMIC_RELAXED);
    return 0;
}

/* Sparse block (pack 7): a u32 payload length, then the payload, stored raw when its length is the payload length, else as one zstd frame.
 * Payload: u32 w = k | (byte-split << 30) with k the number of exceptions; k low bytes of the gaps, then k high bytes (position = previous position + 1 + gap, the
 * first previous being -1); then the k exception values, in plain order or, with the flag (item size above 1), as byte planes. Or w = 0xFFFFFFFF followed by all
 * the values (written when that is not larger). An exception never equals the default value (bit for bit). */
static inline uint32_t sp_gap(const uint8_t *p, uint32_t k, uint32_t i) { return (uint32_t)p[4 + i] | ((uint32_t)p[4 + k + i] << 8); }
static inline void sp_val(const uint8_t *p, uint32_t k, uint32_t i, int isz, int split, uint8_t *out) {
    const uint8_t *vp = p + 4 + 2 * (uint64_t)k;
    if (!split) memcpy(out, vp + (uint64_t)i * (uint64_t)isz, (size_t)isz);
    else for (int b = 0; b < isz; b++) out[b] = vp[(uint64_t)b * k + i];
}
static int sparse_payload(Ctx *x, const Stream *S, const uint8_t *src, uint64_t slen, uint64_t cnt, const uint8_t **pl, uint64_t *cntp, uint64_t *plenp, char *err, size_t errlen) {
    if (slen < 5) { errf(err, errlen, "bad sparse block"); return -1; }
    uint64_t plen = rd32(src), isz = S->isz;
    if (plen < 4 || plen > 4 + cnt * isz) { errf(err, errlen, "bad sparse block length"); return -1; }
    const uint8_t *body = src + 4, *p;
    uint64_t blen = slen - 4;
    if (blen == plen) p = body;
    else {
        if (blen > plen || zstd_load(err, errlen) != 0) { if (blen > plen) errf(err, errlen, "bad sparse block length"); return -1; }
        size_t got = Z.dec(x->scratch, (size_t)plen, body, (size_t)blen);
        if (Z.is_err(got) || got != plen) { errf(err, errlen, "corrupt zstd block"); return -1; }
        p = x->scratch;
    }
    uint32_t w = rd32(p), k = w & 0x3FFFFFFFu;
    int split = (w >> 30) & 1;
    if (w == 0xFFFFFFFFu) { if (plen != 4 + cnt * isz) { errf(err, errlen, "bad sparse block"); return -1; } }
    else {
        if ((w >> 31) || k > cnt || (split && isz == 1) || plen != 4 + (uint64_t)k * (2 + isz)) { errf(err, errlen, "bad sparse block"); return -1; }
        uint64_t pos = 0;
        for (uint32_t i = 0; i < k; i++) {
            uint8_t v[8];
            pos += (uint64_t)sp_gap(p, k, i) + 1;
            sp_val(p, k, i, (int)isz, split, v);
            if (pos > cnt || memcmp(v, S->defv, (size_t)isz) == 0) { errf(err, errlen, "bad sparse block"); return -1; }
        }
    }
    *pl = p; *cntp = cnt; *plenp = plen;
    return 0;
}

/* Returns the verified, decompressed payload of block b (points into the file for stored-raw blocks, else into x->scratch). */
static int blk_payload(V9File *f, Ctx *x, const Stream *S, uint32_t b, const uint8_t **pl, uint64_t *cntp, uint64_t *plenp, char *err, size_t errlen) {
    const uint8_t *src = f->buf + S->off + S->starts[b];
    uint64_t slen = S->starts[b + 1] - S->starts[b];
    uint64_t cnt = S->n - (uint64_t)b * S->bv; if (cnt > S->bv) cnt = S->bv;
    if (blk_check(f, S, b, err, errlen) != 0) return -1;
    if (S->pack == P_SPARSE) return sparse_payload(x, S, src, slen, cnt, pl, cntp, plenp, err, errlen);
    uint64_t plen = payload_len(S, cnt);
    if (plen > BLOCK + 8) { errf(err, errlen, "block too large"); return -1; }
    if (slen == plen) *pl = src;
    else {
        if (zstd_load(err, errlen) != 0) return -1;
        size_t got = Z.dec(x->scratch, (size_t)plen, src, (size_t)slen);
        if (Z.is_err(got) || got != plen) { errf(err, errlen, "corrupt zstd block"); return -1; }
        *pl = x->scratch;
    }
    *cntp = cnt; *plenp = plen;
    return 0;
}

/* Expands a payload into native little-endian values (cnt * isz bytes). */
static void blk_unpack(const Stream *S, const uint8_t *pl, uint64_t cnt, uint8_t *out) {
    int isz = S->isz;
    if (S->pack == P_SPARSE) {
        uint32_t w = rd32(pl), k = w & 0x3FFFFFFFu;
        if (w == 0xFFFFFFFFu) { memcpy(out, pl + 4, (size_t)(cnt * (uint64_t)isz)); return; }
        for (uint64_t j = 0; j < cnt; j++) memcpy(out + j * (uint64_t)isz, S->defv, (size_t)isz);
        uint64_t pos = 0;
        for (uint32_t i = 0; i < k; i++) { pos += (uint64_t)sp_gap(pl, k, i) + 1; sp_val(pl, k, i, isz, (w >> 30) & 1, out + (pos - 1) * (uint64_t)isz); }
        return;
    }
    uint64_t plen = payload_len(S, cnt);
    if (S->pack == P_PLAIN) {
        if (!S->bss || isz == 1) memcpy(out, pl, (size_t)plen);
        else if (isz == 4) {
            uint64_t j = 0;
#ifdef __SSE2__
            for (; j + 16 <= cnt; j += 16) {                       /* 16 values per step: byte planes -> interleaved values */
                __m128i p0 = _mm_loadu_si128((const __m128i *)(pl + j)), p1 = _mm_loadu_si128((const __m128i *)(pl + cnt + j));
                __m128i p2 = _mm_loadu_si128((const __m128i *)(pl + 2 * cnt + j)), p3 = _mm_loadu_si128((const __m128i *)(pl + 3 * cnt + j));
                __m128i a0 = _mm_unpacklo_epi8(p0, p1), a1 = _mm_unpackhi_epi8(p0, p1), b0 = _mm_unpacklo_epi8(p2, p3), b1 = _mm_unpackhi_epi8(p2, p3);
                _mm_storeu_si128((__m128i *)(out + 4 * j), _mm_unpacklo_epi16(a0, b0));
                _mm_storeu_si128((__m128i *)(out + 4 * j + 16), _mm_unpackhi_epi16(a0, b0));
                _mm_storeu_si128((__m128i *)(out + 4 * j + 32), _mm_unpacklo_epi16(a1, b1));
                _mm_storeu_si128((__m128i *)(out + 4 * j + 48), _mm_unpackhi_epi16(a1, b1));
            }
#endif
            for (; j < cnt; j++) { out[4 * j] = pl[j]; out[4 * j + 1] = pl[cnt + j]; out[4 * j + 2] = pl[2 * cnt + j]; out[4 * j + 3] = pl[3 * cnt + j]; }
        }
        else if (isz == 8) {
            uint64_t j = 0;
#ifdef __SSE2__
            for (; j + 16 <= cnt; j += 16) {
                __m128i P[8];
                for (int k = 0; k < 8; k++) P[k] = _mm_loadu_si128((const __m128i *)(pl + (uint64_t)k * cnt + j));
                __m128i q01l = _mm_unpacklo_epi8(P[0], P[1]), q01h = _mm_unpackhi_epi8(P[0], P[1]), q23l = _mm_unpacklo_epi8(P[2], P[3]), q23h = _mm_unpackhi_epi8(P[2], P[3]);
                __m128i q45l = _mm_unpacklo_epi8(P[4], P[5]), q45h = _mm_unpackhi_epi8(P[4], P[5]), q67l = _mm_unpacklo_epi8(P[6], P[7]), q67h = _mm_unpackhi_epi8(P[6], P[7]);
                __m128i x[4], y[4];                                  /* 4-byte items of values 0-3, 4-7, 8-11, 12-15 from planes 0-3 (x) and 4-7 (y) */
                x[0] = _mm_unpacklo_epi16(q01l, q23l); x[1] = _mm_unpackhi_epi16(q01l, q23l); x[2] = _mm_unpacklo_epi16(q01h, q23h); x[3] = _mm_unpackhi_epi16(q01h, q23h);
                y[0] = _mm_unpacklo_epi16(q45l, q67l); y[1] = _mm_unpackhi_epi16(q45l, q67l); y[2] = _mm_unpacklo_epi16(q45h, q67h); y[3] = _mm_unpackhi_epi16(q45h, q67h);
                for (int g = 0; g < 4; g++) {
                    _mm_storeu_si128((__m128i *)(out + 8 * j + 32 * g), _mm_unpacklo_epi32(x[g], y[g]));
                    _mm_storeu_si128((__m128i *)(out + 8 * j + 32 * g + 16), _mm_unpackhi_epi32(x[g], y[g]));
                }
            }
#endif
            for (; j < cnt; j++) for (int k = 0; k < 8; k++) out[8 * j + k] = pl[(uint64_t)k * cnt + j];
        }
        else for (uint64_t j = 0; j < cnt; j++) for (int k = 0; k < isz; k++) out[j * isz + k] = pl[(uint64_t)k * cnt + j];
        return;
    }
    uint64_t first = rd64(pl);
    const uint8_t *d = pl + 8;
    if (S->pack == P_DELTA) {
        uint64_t acc = first;
        for (uint64_t j = 0; j < cnt; j++) {
            uint64_t u = 0;
            for (int k = 0; k < isz; k++) u |= (uint64_t)(S->bss ? d[(uint64_t)k * cnt + j] : d[j * isz + k]) << (8 * k);
            if (isz < 8) { uint64_t sign = 1ull << (8 * isz - 1); u = (u ^ sign) - sign; }      /* sign-extend */
            acc += u;
            put_le(out + j * isz, acc, isz);
        }
        return;
    }
    int bits = S->bits;
    uint64_t acc = first;
    uint64_t mask = bits == 64 ? ~0ull : ((1ull << bits) - 1), plen_d = plen - 8;
    for (uint64_t j = 0; j < cnt; j++) {
        uint64_t bit = j * (uint64_t)bits, v;
        uint64_t byte = bit >> 3;
        if (bits <= 56 && byte + 8 <= plen_d) { v = (rd64(d + byte) >> (bit & 7)) & mask; }
        else { v = 0; for (int k = 0; k < bits; k++, bit++) v |= (uint64_t)((d[bit >> 3] >> (bit & 7)) & 1) << k; }
        if (S->pack == P_BITS) put_le(out + j * isz, first + v, isz);
        else { uint64_t dd = (v >> 1) ^ (0 - (v & 1)); acc += dd; put_le(out + j * isz, acc, isz); }
    }
}

/* Decodes block b of S into out (cnt * isz bytes). */
static int blk_decode(V9File *f, Ctx *x, const Stream *S, uint32_t b, uint8_t *out, char *err, size_t errlen) {
    const uint8_t *pl; uint64_t cnt, plen;
    if (blk_payload(f, x, S, b, &pl, &cnt, &plen, err, errlen) != 0) return -1;
    blk_unpack(S, pl, cnt, out);
    return 0;
}

/* Pointer to the native values of block b: in place when the payload is plain and not byte-split (stored-raw blocks are never copied). */
static int blk_values(V9File *f, Ctx *x, const Stream *S, uint32_t b, const uint8_t **vals, uint64_t *cntp, char *err, size_t errlen) {
    const uint8_t *pl; uint64_t plen;
    if (blk_payload(f, x, S, b, &pl, cntp, &plen, err, errlen) != 0) return -1;
    if (S->pack == P_PLAIN && (!S->bss || S->isz == 1)) { *vals = pl; return 0; }
    blk_unpack(S, pl, *cntp, x->tmp);
    *vals = x->tmp;
    return 0;
}

/* One value of a block without expanding the block: plain, byte-split and bit-packed payloads. Returns 0 for delta payloads (decode the block instead). */
static inline int blk_point(const Stream *S, const uint8_t *pl, uint64_t cnt, uint64_t j, uint8_t *out) {
    int isz = S->isz;
    if (S->pack == P_PLAIN) {
        if (!S->bss || isz == 1) { memcpy(out, pl + j * isz, (size_t)isz); return 1; }
        for (int k = 0; k < isz; k++) out[k] = pl[(uint64_t)k * cnt + j];
        return 1;
    }
    if (S->pack != P_BITS) return 0;
    int bits = S->bits;
    uint64_t first = rd64(pl), mask = bits == 64 ? ~0ull : ((1ull << bits) - 1), v, bit = j * (uint64_t)bits, byte = bit >> 3;
    const uint8_t *d = pl + 8;
    uint64_t plen_d = (cnt * (uint64_t)bits + 7) / 8;
    if (bits <= 56 && byte + 8 <= plen_d) v = (rd64(d + byte) >> (bit & 7)) & mask;
    else { v = 0; for (int k = 0; k < bits; k++, bit++) v |= (uint64_t)((d[bit >> 3] >> (bit & 7)) & 1) << k; }
    put_le(out, first + v, isz);
    return 1;
}

static int64_t ld_int(const uint8_t *p, int dtype) {
    switch (dtype) {
    case 1: return (int8_t)p[0]; case 2: { int16_t v; memcpy(&v, p, 2); return v; } case 3: { int32_t v; memcpy(&v, p, 4); return v; }
    case 4: { int64_t v; memcpy(&v, p, 8); return v; } case 5: return p[0]; case 6: return rd16(p); case 7: return rd32(p);
    default: return (int64_t)rd64(p);
    }
}
static double ld_flt(const uint8_t *p, int dtype) { if (dtype == 9) { float v; memcpy(&v, p, 4); return v; } if (dtype == 11) return h2d(rd16(p)); double v; memcpy(&v, p, 8); return v; }

/* ------------------------------------------------------------------ open */
static int check_col_ext(V9File *f, char *err, size_t errlen) {
    for (uint32_t i = 0; i < f->nc; i++) {
        Col *c = &f->cols[i];
        if (!c->has_ext) continue;                              /* reserved names are checked below */
        switch (c->kind) {
        case V9_PLAIN: if (c->b_len || c->count || c->raw_len || c->param) FAIL("bad plain extension record"); break;
        case V9_TEXT:
            if (c->dtype != 5 && c->dtype != 6 && c->dtype != 7) FAIL("text column must hold unsigned ids");
            if (c->count == 0 || c->b_len == 0 || c->raw_len < 4ull * (c->count + 1ull) || c->param) FAIL("bad text extension record");
            break;
        case V9_DATETIME: if (c->dtype != 4 || c->param < 0 || c->param >= MAX_UNITS || c->b_len || c->count || c->valid != V9_NO_COL) FAIL("bad datetime column"); break;
        case V9_SCALED: if (c->dtype != 4 || c->param < 0 || c->param > MAX_SCALE || c->b_len || c->count) FAIL("bad scaled column"); break;
        case V9_BOOL: if (c->dtype != 5 || c->b_len || c->count || c->param) FAIL("bad bool column"); break;
        case V9_PERM:
            if (c->dtype != 7 || c->name_len != 5 || memcmp(c->name, "\0perm", 5) != 0 || c->valid != V9_NO_COL || c->b_len || c->count || c->param) FAIL("bad row permutation column");
            break;
        default: FAIL("unknown column kind %d", c->kind);
        }
        if (c->kind != V9_TEXT && (c->b_len || c->raw_len)) FAIL("unexpected blob");
        if (c->is_dec && c->kind != V9_PLAIN) FAIL("bad decimal column");                /* a decimal column has no datetime, scaled, text, bool or permutation meaning on top */
        if (c->valid != V9_NO_COL) {
            Col *v = &f->cols[c->valid];
            if (v->dtype != 5 || v->name_len != c->name_len + 7 || memcmp(v->name, "\0valid:", 7) != 0 || memcmp(v->name + 7, c->name, c->name_len) != 0) FAIL("bad validity column");
            if (v->has_ext) FAIL("validity column cannot carry an extension record");
        }
    }
    /* reserved names: each hidden column is the permutation, or the validity column of exactly one record */
    for (uint32_t i = 0; i < f->nc; i++) {
        Col *c = &f->cols[i];
        if (c->name[0] != 0 || (c->has_ext && c->kind == V9_PERM)) continue;
        if (c->name_len > 7 && memcmp(c->name, "\0merge:", 7) == 0) {          /* merged-key column (SPEC section 17): a plain u8 column, referenced by nothing */
            if (c->dtype != 8 || c->has_ext) FAIL("bad merged-key column");
            continue;
        }
        uint32_t refs = 0;
        for (uint32_t j = 0; j < f->nc; j++) if (f->cols[j].has_ext && f->cols[j].valid == i) refs++;
        if (refs != 1) FAIL("reserved column %u is not referenced exactly once", i);
    }
    {
        uint32_t perms = 0;
        for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].has_ext && f->cols[i].kind == V9_PERM) perms++;
        if (perms > 1) FAIL("more than one row permutation");
    }
    return 0;
fail:
    return -1;
}

V9File *v9_open_buf(const uint8_t *buf, uint64_t len, int flags, char *err, size_t errlen) {
    V9File *f = (V9File *)calloc(1, sizeof *f);
    if (f) pthread_mutex_init(&f->tmu, NULL);
    if (!f) { errf(err, errlen, "out of memory"); return NULL; }
    f->buf = buf; f->len = len; f->flags = flags; f->max_bytes = default_limit();
    if (len < 56 + 32 + FOOT) FAIL("truncated file");
    const uint8_t *ft = buf + len - FOOT;
    if (memcmp(ft + 64, "FLCVFCLV", 8) != 0 || memcmp(ft, "VCLF", 4) != 0) FAIL("bad footer");
    if (!SUMS_OFF && crc32_of(ft, 60) != rd32(ft + 60)) FAIL("footer CRC mismatch");
    unsigned fver = rd16(ft + 4);                                /* 1; 2 when the file uses a revision-2 feature (SPEC section 14); 3 = revision 4 (special-values table, SPEC section 16) */
    if (fver < 1 || fver > 3 || rd16(ft + 6) != 0) FAIL("unsupported footer version");
    uint64_t fsize = rd64(ft + 8), hlen = rd64(ft + 16), dstart = rd64(ft + 24), dend = rd64(ft + 32), moff = rd64(ft + 40), mlen = rd64(ft + 48);
    if (fsize != len) FAIL("file size mismatch (truncated or extended)");
    if (hlen % 8 || dstart != hlen || dend != moff || moff % 8 || mlen > len || moff > len || moff + mlen + FOOT != len || hlen > dend || hlen < 56 + 32) FAIL("bad extents");
    const uint8_t *master = buf + moff;
    if (!SUMS_OFF && crc32_of(master, mlen) != rd32(ft + 56)) FAIL("master lookup CRC mismatch");
    if (memcmp(buf, "VCL9", 4) != 0) FAIL("bad magic");
    static const uint8_t hfl[3][4] = {{0, 0x10, 0, 0}, {0, 0x20, 0, 0}, {0, 0x30, 0, 0}};
    if (memcmp(buf + 4, hfl[fver - 1], 4) != 0) FAIL("unsupported header flags");
    if (rd64(buf + 8) != len || rd64(buf + 16) != hlen) FAIL("header disagrees with footer");
    uint8_t dg[32];
    sha256(buf + 56, hlen - 56, dg);
    if (!SUMS_OFF && memcmp(dg, buf + 24, 32) != 0) FAIL("header checksum mismatch");
    f->ncols = rd64(buf + 56); f->nrows = rd64(buf + 64);
    if (f->ncols == 0 || f->ncols > 0xFFFFFFFEull || f->nrows == 0) FAIL("empty table");
    uint8_t col_flag = buf[72], part_flag = buf[73];
    if ((col_flag & 3) != 1 || (col_flag >> 4) || (part_flag > 3) || buf[74] != 0) FAIL("bad header flags");
    uint32_t nlw = 1u << ((col_flag >> 2) & 3), cw = 1u << part_flag;
    uint32_t csz = rd32(buf + 75), psz = rd32(buf + 79), xsz = rd32(buf + 83);
    if (xsz != 0 && fver < 2) FAIL("transform table in a version 1 file");
    uint64_t q = HDR_FIXED;
    const uint8_t *spec = NULL;                                 /* special-values table: magic (extra rows, 0x5C) and a 34-byte bitmap, 1 = row in use */
    if (fver >= 3) {
        if (!in_range(q, SPEC_LEN, hlen)) FAIL("header too short");
        spec = buf + q;
        if (spec[1] != 0x5C) FAIL("bad special-values magic");
        unsigned rows = SPEC_ROWS + spec[0];
        for (unsigned r = 0; r < 272; r++) if (((spec[2 + r / 8] >> (r % 8)) & 1) && (r >= rows || r >= 12)) FAIL("special-values row %u is not defined", r);
        q += SPEC_LEN;
    }
    if (!in_range(q, 8ull + csz, hlen) || memcmp(buf + q, "CTAB", 4) || memcmp(buf + q + 4 + csz, "ctab", 4)) FAIL("bad column table markers");
    const uint8_t *coltab = buf + q + 4;
    uint64_t q2 = q + 8 + csz;
    if (!in_range(q2, 8ull + psz, hlen) || memcmp(buf + q2, "PTAB", 4) || memcmp(buf + q2 + 4 + psz, "ptab", 4)) FAIL("bad partition table markers");
    const uint8_t *parttab = buf + q2 + 4;
    uint64_t qm = q2 + 8 + psz;
    const uint8_t *xtab = NULL;
    if (xsz) {                                                  /* transform table: virtual columns */
        if (!in_range(qm, 8ull + xsz, hlen) || memcmp(buf + qm, "XTAB", 4) || memcmp(buf + qm + 4 + xsz, "xtab", 4)) FAIL("bad transform table markers");
        xtab = buf + qm + 4;
        qm += 8ull + xsz;
    }
    if (!in_range(qm, 32, hlen)) FAIL("header too short");
    sha256(master, mlen, dg);
    if (!SUMS_OFF && memcmp(dg, buf + qm, 32) != 0) FAIL("master lookup checksum mismatch");
    for (uint64_t i = qm + 32; i < hlen; i++) if (buf[i]) FAIL("non-zero header padding");
    if (f->ncols * 40ull > mlen) FAIL("master too short");
    f->nc = (uint32_t)f->ncols;
    f->cols = (Col *)calloc(f->nc, sizeof(Col));
    f->ctx.scratch = (uint8_t *)malloc(BLOCK + 64);
    f->ctx.tmp = (uint8_t *)malloc(BLOCK + 64);
    if (!f->cols || !f->ctx.scratch || !f->ctx.tmp) FAIL("out of memory");
    f->hlen = hlen; f->dend = dend; f->moff = moff; f->mlen = mlen;

    /* column table */
    uint64_t off = 0;
    uint32_t used = 0;                                          /* special-values rows in use: NULL when a validity column exists, the default of every sparse column */
    for (uint32_t i = 0; i < f->nc; i++) {
        Col *c = &f->cols[i];
        if (off + nlw + 2 > csz) FAIL("column table overruns its size");
        uint64_t ln = 0; for (uint32_t k = 0; k < nlw; k++) ln |= (uint64_t)coltab[off + k] << (8 * k);
        uint8_t dt = coltab[off + nlw], fl = coltab[off + nlw + 1];
        if (dt < 1 || dt > (fver >= 2 ? 12 : 10) || (dt == 12 ? fl > 18 : fl != 0)) FAIL("bad column entry %u", i);
        if (ln == 0 || ln > MAX_NAME || off + nlw + 2 + ln > csz) FAIL("bad column name length");
        c->name = coltab + off + nlw + 2; c->name_len = (uint32_t)ln;
        if (!valid_utf8(c->name, ln)) FAIL("column name is not UTF-8");
        for (uint32_t j = 0; j < i; j++) if (f->cols[j].name_len == ln && memcmp(f->cols[j].name, c->name, ln) == 0) FAIL("duplicate column name");
        if (ln >= 7 && memcmp(c->name, "\0valid:", 7) == 0) used |= 1u;
        if (dt == 12) { c->is_dec = 1; c->dec_scale = fl; dt = 4; }      /* decimal64: eight bytes, signed, with a scale */
        c->dtype = dt; c->isz = DT_ISZ[dt]; c->isf = (uint8_t)dt_float(dt); c->issigned = (uint8_t)dt_signed(dt);
        c->valid = V9_NO_COL;
        off += nlw + 2 + ln;
    }
    if (off != csz) FAIL("column table size mismatch");

    /* master header and extension */
    if (memcmp(master, "MLKP", 4) != 0 || rd32(master + 4) != f->nc || rd32(master + 12) != 0) FAIL("bad master header");
    uint32_t ext_off = rd32(master + 8);
    if (ext_off) {
        if (ext_off % 8 || !in_range(ext_off, 8, mlen) || memcmp(master + ext_off, "XTBL", 4) != 0) FAIL("bad extension section");
        uint32_t nrec = rd32(master + ext_off + 4);
        if (nrec > 6ull * f->nc || ext_off + 8ull + (uint64_t)nrec * EXTREC != mlen) FAIL("extension size mismatch");
        for (uint32_t k = 0; k < nrec; k++) {
            const uint8_t *r = master + ext_off + 8 + (uint64_t)k * EXTREC;
            uint32_t ci = rd32(r), vi = rd32(r + 12);
            int optional = r[5] == 1;                           /* bit 0: a reader that does not know the kind skips the record */
            if (ci >= f->nc || (!optional && f->cols[ci].has_ext) || (vi != V9_NO_COL && vi >= f->nc) || vi == ci) FAIL("bad extension record");
            if ((r[5] & ~1) || rd16(r + 6) != 0 || rd32(r + 44) != 0) FAIL("reserved extension bytes are not zero");
            uint64_t bo = rd64(r + 20), bl = rd64(r + 28);
            if (bo % 8 || !in_range(bo, bl, dend - hlen)) FAIL("extension blob outside the data region");
            Col *c = &f->cols[ci];
            if (optional) {
                if (r[4] == 7) {                                /* sorted column: no blob, nothing else set */
                    if (c->sorted || vi != V9_NO_COL || bl || bo || rd32(r + 8) || rd32(r + 16) || rd32(r + 36) || rd32(r + 40)) FAIL("bad sorted-column record");
                    c->sorted = 1;
                    continue;
                }
                if (r[4] == 10) {                               /* upper-level zone maps */
                    uint32_t g = rd32(r + 8), cn = rd32(r + 16);
                    if (c->u_has || vi != V9_NO_COL || g < 2 || g > 65536 || cn == 0 || bl != 16ull * cn || rd32(r + 40) != bl) FAIL("bad upper zone record");
                    c->u_has = 1; c->ug_size = g; c->ug_n = cn; c->u_off = bo; c->u_len = bl; c->u_crc = rd32(r + 36);
                    continue;
                }
                if (r[4] == 11) {                               /* histogram */
                    uint32_t w = rd32(r + 8), cn = rd32(r + 16);
                    if (c->h_has || vi != V9_NO_COL || (w != 4 && w != 8) || cn < 2 || cn > 4096 || bl != 16ull + (uint64_t)cn * w || rd32(r + 40) != bl) FAIL("bad histogram record");
                    c->h_has = 1; c->h_w = w; c->h_n = cn; c->h_off = bo; c->h_len = bl; c->h_crc = rd32(r + 36);
                    continue;
                }
                if (r[4] == 9) {                                /* name of the clustering key */
                    if (c->k_has || vi != V9_NO_COL || bl == 0 || bl > 65535 || rd32(r + 40) != bl || rd32(r + 8) || rd32(r + 16)) FAIL("bad clustering-key record");
                    c->k_has = 1; c->k_off = bo; c->k_len = bl; c->k_crc = rd32(r + 36);
                    continue;
                }
                if (r[4] == 8) {                                /* rows per dictionary value */
                    uint32_t w = rd32(r + 8), cn = rd32(r + 16);
                    if (c->c_has || vi != V9_NO_COL || (w != 4 && w != 8) || bl != (uint64_t)cn * w || rd32(r + 40) != bl) FAIL("bad value-count record");
                    c->c_has = 1; c->cnt_w = w; c->c_off = bo; c->c_len = bl; c->c_crc = rd32(r + 36); c->cnt_n = cn;
                    continue;
                }
                if (r[4] != 6) {                                /* unknown optional kind: skipped, but its blob is not padding */
                    if (bl) {
                        uint64_t (*g)[2] = (uint64_t (*)[2])realloc(f->ospan, ((size_t)f->nospan + 1) * sizeof *g);
                        if (!g) FAIL("out of memory");
                        f->ospan = g;
                        g[f->nospan][0] = hlen + bo; g[f->nospan][1] = hlen + bo + bl; f->nospan++;
                    }
                    continue;
                }
                uint32_t pm = rd32(r + 8), bits = rd32(r + 16);
                if (c->f_has || vi != V9_NO_COL || rd32(r + 40) != bl || (pm >> 16) || (pm & 255) < 1 || (pm & 255) > 2) FAIL("bad block filter record");
                c->f_has = 1; c->fmode = (uint8_t)(pm & 255); c->fbits = bits; c->f_off = bo; c->f_len = bl; c->f_crc = rd32(r + 36);
                if (c->fmode == 1 ? (pm >> 8) != 0 : (pm >> 8) != 3) FAIL("bad block filter record");
                continue;
            }
            c->has_ext = 1; c->kind = r[4]; c->param = (int32_t)rd32(r + 8); c->valid = vi; c->count = rd32(r + 16);
            c->b_off = bo; c->b_len = bl; c->b_crc = rd32(r + 36); c->raw_len = rd32(r + 40);
        }
    }
    uint64_t tab_end = ext_off ? ext_off : mlen;

    /* partition table + master records */
    uint64_t poff = 0, mo = 16;
    uint64_t min_arrays = 0, first_aoff = 0; int any_long = 0;
    for (uint32_t i = 0; i < f->nc; i++) {
        Col *c = &f->cols[i];
        if (poff + 2ull * cw + 11 > psz) FAIL("partition table overruns its size");
        uint64_t nc_ = 0, ci_ = 0;
        for (uint32_t k = 0; k < cw; k++) { nc_ |= (uint64_t)parttab[poff + k] << (8 * k); ci_ |= (uint64_t)parttab[poff + cw + k] << (8 * k); }
        const uint8_t *pe = parttab + poff + 2 * cw;
        uint8_t kind = pe[0], enc = pe[1], codec = pe[2], blkflag = pe[3], itemw_t = pe[4], levels = pe[5], lw = pe[6];
        uint32_t vpb = rd32(pe + 7);
        poff += 2ull * cw + 11;
        int pack = enc & 15;
        if (nc_ != 1 || ci_ != i || kind != 0 || levels != 1 || codec != 255 || (enc & 0xC0) || (pack != 0 && pack != 3 && pack != 4 && pack != 5 && pack != 6 && pack != 7)) FAIL("unsupported partition entry %u", i);
        if (pack == 7) {                                        /* sparse: no dictionary, no byte-split; level_width = the default's row of the special-values table */
            if (fver < 3 || (enc & 0x30) || lw < 1 || lw > 11 || sv_bytes(lw, c->dtype, c->is_dec, c->l0.defv) != 0) FAIL("bad sparse column %u", i);
            c->l0.sp_code = lw; used |= 1u << lw;
        } else if (lw != 0) FAIL("unsupported partition entry %u", i);
        if (!(blkflag == 0 || blkflag == 16)) FAIL("bad block flag");
        c->enc = enc; c->isdict = (enc & ENC_DICT) != 0; c->isconst = pack == P_CONST;
        int bss = (enc & ENC_BSS) != 0;
        if (c->isconst && (!c->isdict || bss)) FAIL("constant columns must be dictionary-only");
        if (bss && pack != P_PLAIN && pack != P_DELTA) FAIL("byte-split is only valid with plain or delta packing");
        if (!c->isdict && pack != P_PLAIN && pack != P_SPARSE && (c->isf || pack == P_CONST)) FAIL("integer packing on a non-integer column");
        if (mo + REC > tab_end) FAIL("master records overrun the table");
        const uint8_t *r = master + mo;
        uint8_t rflags = r[0], dt = r[1], itemw = r[2], sw = r[3];
        uint32_t s_off = rd32(r + 4), s_len = rd32(r + 8), d_off = rd32(r + 12), d_len = rd32(r + 16), dn = rd32(r + 20), s_crc = rd32(r + 24), d_crc = rd32(r + 28), hist = rd32(r + 32);
        uint8_t denc = r[36], dbits = r[37];
        if (r[38] || r[39]) FAIL("reserved master bytes are not zero");
        mo += REC;
        if (dt != c->dtype || itemw != itemw_t || hist != 0 || (rflags & ~(1 | 2 | 4 | 16)) || !(rflags & 16) || (sw != 2 && sw != 4)) FAIL("master record %u is inconsistent", i);
        int is_long = rflags & 1;
        c->itemw = itemw; c->dn = dn;
        uint32_t idw = c->isdict ? id_width(dn) : c->isz;
        uint32_t selem = c->isconst ? c->isz : idw;            /* element size of the main stream */
        if (vpb != BLOCK / selem) FAIL("values per block does not match the stream");
        if (c->isdict) {
            if (dn == 0) FAIL("empty dictionary");
            if (c->isconst && dn != 1) FAIL("constant column needs exactly one dictionary value");
            if (!c->isconst && dn > f->nrows) FAIL("dictionary larger than the table");
        } else if (dn || d_off || d_len || d_crc || denc || dbits) FAIL("dictionary fields set on a column without dictionary");
        c->has_l0 = !c->isconst; c->has_d = c->isdict;
        if (c->has_l0) {
            int bits_ok = (pack == P_BITS || pack == P_DBITS);
            if (bits_ok ? (itemw < 1 || itemw > 64) : itemw != selem) FAIL("bad item width");
        } else if (itemw != 0 || s_off || s_len || s_crc) FAIL("constant column with stream fields");
        if (c->isconst && itemw != 0) FAIL("bad item width");
        if (c->has_d) {
            int dp = denc & 15;
            if ((denc & ~(ENC_BSS | 15)) || (dp != P_PLAIN && dp != P_DELTA && dp != P_BITS && dp != P_DBITS)) FAIL("bad dictionary encoding");
            if (((denc & ENC_BSS) && dp != P_PLAIN && dp != P_DELTA) || (dp != P_PLAIN && c->isf)) FAIL("bad dictionary encoding");
            if ((dp == P_BITS || dp == P_DBITS) ? (dbits < 1 || dbits > 64) : dbits != 0) FAIL("bad dictionary bit width");
        }
        uint64_t nb = 0, nd = 0;
        const uint8_t *sz = NULL, *cr = NULL, *dsz = NULL, *dcr = NULL;
        if (is_long) {
            if (((rflags & 2) != 0) != c->has_l0 || ((rflags & 4) != 0) != c->has_d) FAIL("record rflags do not match the column");
            if (c->isconst) FAIL("constant column in long form");
            if (mo + REC > tab_end) FAIL("master records overrun the table");
            const uint8_t *lr = master + mo;
            mo += REC;
            nb = rd32(lr); uint64_t aoff = rd32(lr + 4); nd = rd32(lr + 36);
            if (rd32(lr + 8) || rd32(lr + 12) || rd32(lr + 16) || rd32(lr + 20) || rd32(lr + 24) || rd32(lr + 28) || rd32(lr + 32)) FAIL("reserved long-record fields are not zero");
            if (s_crc || d_crc) FAIL("long-form record with inline CRC");
            if (!c->has_l0 || nb == 0) FAIL("bad block count");
            if (c->has_d ? nd == 0 : nd != 0) FAIL("bad dictionary block count");
            uint64_t a = aoff;
            if (aoff % 8 || aoff > tab_end) FAIL("bad arrays offset");
            if (aoff < min_arrays) FAIL("arrays overlap");
            if (!any_long) first_aoff = aoff;
            any_long = 1;
            uint64_t z8 = 8;
            #define TAKE(ptr, esz, cnt) do { uint64_t nbytes = (uint64_t)(esz) * (cnt); if (!in_range(a, nbytes, tab_end)) FAIL("arrays overrun the master"); ptr = master + a; a += pad8(nbytes); } while (0)
            TAKE(sz, sw, nb); TAKE(cr, 4, nb); TAKE(c->zmin, z8, nb); TAKE(c->zmax, z8, nb);
            c->zone_float = c->isf && !c->isdict;
            if (c->has_d) { TAKE(dsz, sw, nd); TAKE(dcr, 4, nd); TAKE(c->fk, z8, nd); }
            #undef TAKE
            min_arrays = a;
        } else {
            if (rflags & 6) FAIL("record rflags do not match the column");
            nb = c->has_l0 ? 1 : 0; nd = c->has_d ? 1 : 0;
        }
        if (c->has_l0) {
            if (!is_long && f->nrows > BLOCK / selem) FAIL("single-block record for a multi-block stream");
            if (make_stream(f, &c->l0, hlen + (uint64_t)s_off * 8, s_len, f->nrows, (uint32_t)nb, selem, pack, bss, (pack == P_BITS || pack == P_DBITS) ? itemw : 0,
                            sz, sw, cr, s_len, s_crc, err, errlen) != 0) goto fail;
        }
        if (c->has_d) {
            int dp = denc & 15;
            if (!is_long && dn > BLOCK / c->isz) FAIL("single-block dictionary is too large");
            if (make_stream(f, &c->d, hlen + (uint64_t)d_off * 8, d_len, dn, (uint32_t)nd, c->isz, dp, (denc & ENC_BSS) != 0, dbits, dsz, sw, dcr, d_len, d_crc, err, errlen) != 0) goto fail;
        }
    }
    if (poff != psz) FAIL("partition table size mismatch");
    if (spec) {                                                 /* the bitmap says exactly which rows the file uses */
        uint32_t have = (uint32_t)spec[2] | ((uint32_t)spec[3] << 8);
        if (have != used) FAIL("special-values table does not match the columns");
    }
    if (mo > tab_end) FAIL("master overrun");
    if (any_long ? (first_aoff != mo || min_arrays != tab_end) : mo != tab_end) FAIL("master has unexplained bytes");
    for (uint32_t i = 0; i < f->nc; i++) {                  /* block filters: shape, then CRC (they are small and read on every equality scan) */
        Col *c = &f->cols[i];
        if (c->sorted && (!c->has_l0 || c->l0.nb < 2 || !c->zmin)) FAIL("sorted column with fewer than two blocks");
        if (c->u_has) {                                          /* every group's bounds must be the extremes of its blocks' bounds, or a block could be skipped wrongly */
            if (!c->zmin || !c->has_l0 || c->ug_n != (uint32_t)((c->l0.nb + c->ug_size - 1ull) / c->ug_size)) FAIL("upper zone map does not match the blocks");
            const uint8_t *u = f->buf + hlen + c->u_off;
            if (!SUMS_OFF && !(f->flags & V9_SKIP_CRC) && crc32_of(u, c->u_len) != c->u_crc) FAIL("upper zone CRC mismatch");
            c->umin = u; c->umax = u + 8ull * c->ug_n;
            for (uint32_t g = 0; g < c->ug_n; g++) {
                uint64_t b0 = (uint64_t)g * c->ug_size, b1 = b0 + c->ug_size < c->l0.nb ? b0 + c->ug_size : c->l0.nb;
                for (int hi = 0; hi < 2; hi++) {
                    const uint8_t *z = hi ? c->zmax : c->zmin, *ub = (hi ? c->umax : c->umin) + 8ull * g;
                    if (c->zone_float) {
                        double best, got;
                        memcpy(&best, z + 8 * b0, 8); memcpy(&got, ub, 8);
                        if (isnan(best) || isnan(got)) FAIL("NaN in a zone map");
                        for (uint64_t b = b0 + 1; b < b1; b++) { double v; memcpy(&v, z + 8 * b, 8); if (isnan(v)) FAIL("NaN in a zone map"); if (hi ? v > best : v < best) best = v; }
                        if (best != got) FAIL("upper zone map is not the extreme of its blocks");
                    } else {
                        int64_t best, got;
                        memcpy(&best, z + 8 * b0, 8); memcpy(&got, ub, 8);
                        for (uint64_t b = b0 + 1; b < b1; b++) { int64_t v; memcpy(&v, z + 8 * b, 8); if (hi ? v > best : v < best) best = v; }
                        if (best != got) FAIL("upper zone map is not the extreme of its blocks");
                    }
                }
            }
        }
        if (c->k_has) {
            if (!c->has_ext || c->kind != V9_PERM) FAIL("clustering key on a column that is not the row permutation");
            const uint8_t *nm = f->buf + hlen + c->k_off;
            if (!SUMS_OFF && !(f->flags & V9_SKIP_CRC) && crc32_of(nm, c->k_len) != c->k_crc) FAIL("clustering-key CRC mismatch");
            int found = 0;
            for (uint32_t j = 0; j < f->nc; j++) if (f->cols[j].name_len == c->k_len && memcmp(f->cols[j].name, nm, c->k_len) == 0 && f->cols[j].name[0] != 0) found = 1;
            if (!found) FAIL("clustering key is not a column");
        }
        if (c->h_has) {
            if (c->isdict || c->isconst || c->name[0] == 0 || c->valid != V9_NO_COL || (c->has_ext && c->kind != V9_DATETIME && c->kind != V9_SCALED)) FAIL("histogram on a column that cannot have one");
            c->hblob = f->buf + hlen + c->h_off;
            if (!SUMS_OFF && !(f->flags & V9_SKIP_CRC) && crc32_of(c->hblob, c->h_len) != c->h_crc) FAIL("histogram CRC mismatch");
            uint64_t k0 = rd64(c->hblob), k1 = rd64(c->hblob + 8), tot = 0;
            if (c->isf) { double a0, a1; memcpy(&a0, &k0, 8); memcpy(&a1, &k1, 8); if (!(a0 < a1) || !((a1 - a0) - (a1 - a0) == 0)) FAIL("histogram bounds are out of order"); }
            else if ((int64_t)k0 > (int64_t)k1) FAIL("histogram bounds are out of order");
            for (uint32_t j = 0; j < c->h_n; j++) tot += c->h_w == 4 ? rd32(c->hblob + 16 + 4ull * j) : rd64(c->hblob + 16 + 8ull * j);
            if (tot != f->nrows) FAIL("histogram counts do not add up to the row count");
        }
        if (c->c_has) {
            if (!c->isdict || c->isconst || c->cnt_n != c->dn) FAIL("value counts on a column without a matching dictionary");
            c->cnts = f->buf + hlen + c->c_off;
            if (!SUMS_OFF && !(f->flags & V9_SKIP_CRC) && crc32_of(c->cnts, c->c_len) != c->c_crc) FAIL("value-count CRC mismatch");
            uint64_t tot = 0;
            for (uint32_t j = 0; j < c->dn; j++) tot += c->cnt_w == 4 ? rd32(c->cnts + 4ull * j) : rd64(c->cnts + 8ull * j);
            if (tot != f->nrows) FAIL("value counts do not add up to the row count");
        }
        if (!c->f_has) continue;
        if (!c->has_l0 || c->l0.nb < 2) FAIL("block filter on a column with fewer than two blocks");
        if (c->fmode == 1) { if (!c->isdict || c->dn > 4096 || c->fbits != ((c->dn + 63) & ~(uint64_t)63)) FAIL("bad block filter size"); }
        else if (c->fbits < 64 || c->fbits > 8192 || (c->fbits & (c->fbits - 1))) FAIL("bad block filter size");
        if (c->f_len != (uint64_t)c->l0.nb * (c->fbits / 8)) FAIL("block filter length does not match the block count");
        c->fdata = f->buf + hlen + c->f_off;
        if (!SUMS_OFF && !(f->flags & V9_SKIP_CRC) && crc32_of(c->fdata, c->f_len) != c->f_crc) FAIL("block filter CRC mismatch");
    }
    if (check_col_ext(f, err, errlen) != 0) goto fail;
    if (xsz) {                                                  /* entries: name_len, op, src_len, param (8), name, src; all validated against the columns */
        uint64_t o = 0;
        f->xf = (struct XForm *)calloc(xsz / (2ull * nlw + 9) + 1, sizeof *f->xf);
        if (!f->xf) FAIL("out of memory");
        while (o < xsz) {
            if (o + 2ull * nlw + 9 > xsz) FAIL("transform table overruns its size");
            uint64_t ln = 0, sl = 0;
            for (uint32_t k = 0; k < nlw; k++) ln |= (uint64_t)xtab[o + k] << (8 * k);
            uint8_t op = xtab[o + nlw];
            for (uint32_t k = 0; k < nlw; k++) sl |= (uint64_t)xtab[o + nlw + 1 + k] << (8 * k);
            int64_t pm; memcpy(&pm, xtab + o + 2 * nlw + 1, 8);
            o += 2ull * nlw + 9;
            if (ln == 0 || ln > MAX_NAME || sl == 0 || sl > MAX_NAME || o + ln + sl > xsz || op < 1 || op > 8 || (op == 6 ? pm < 1 : pm != 0)) FAIL("bad virtual column entry");
            struct XForm *X = &f->xf[f->nxf];
            X->name = xtab + o; X->name_len = (uint32_t)ln; X->src = xtab + o + ln; X->src_len = (uint32_t)sl; X->op = op; X->param = pm;
            o += ln + sl;
            if (memchr(X->name, 0, ln) || !valid_utf8(X->name, ln)) FAIL("bad virtual column name");
            for (uint32_t j = 0; j < f->nc; j++) if (f->cols[j].name_len == ln && memcmp(f->cols[j].name, X->name, ln) == 0) FAIL("a virtual column has the name of a stored column");
            for (uint32_t j = 0; j < f->nxf; j++) if (f->xf[j].name_len == ln && memcmp(f->xf[j].name, X->name, ln) == 0) FAIL("duplicate virtual column name");
            int64_t sc = -1;
            for (uint32_t j = 0; j < f->nc; j++) if (f->cols[j].name_len == sl && memcmp(f->cols[j].name, X->src, sl) == 0 && f->cols[j].name[0] != 0) sc = j;
            if (sc < 0) FAIL("a virtual column reads a column that does not exist");
            const Col *S = &f->cols[sc];
            int ok = op >= 7 ? S->kind == V9_TEXT : op == 6 ? (S->kind == V9_PLAIN && S->dtype >= 1 && S->dtype <= 7 && !S->is_dec) : S->kind == V9_DATETIME;
            if (!ok) FAIL("a virtual column reads a column of the wrong kind");
            X->src_col = (uint32_t)sc;
            f->nxf++;
        }
        if (o != xsz) FAIL("transform table size mismatch");
    }
    return f;
fail:
    v9_close(f);
    return NULL;
}

/* ------------------------------------------------------------------ column decode */
static int dict_load(V9File *f, Ctx *x, Col *c, uint8_t **out, int strict, char *err, size_t errlen) {
    if (c->dn > f->max_bytes / c->isz) { errf(err, errlen, "dictionary exceeds the size limit"); return -1; }       /* each block listed in the master costs the file about 40 bytes and decodes to 64 KiB */
    uint8_t *buf = (uint8_t *)malloc((size_t)c->dn * c->isz + 8);
    if (!buf) { errf(err, errlen, "out of memory"); return -1; }
    for (uint32_t b = 0; b < c->d.nb; b++) if (blk_decode(f, x, &c->d, b, buf + (uint64_t)b * c->d.bv * c->isz, err, errlen) != 0) { free(buf); return -1; }
    if (strict) {
        for (uint64_t j = 0; j < c->dn; j++) {
            const uint8_t *p = buf + j * c->isz;
            if (c->dtype == 8 && (int64_t)rd64(p) < 0) { errf(err, errlen, "uint64 value out of range"); free(buf); return -1; }
            if (j == 0) { if (c->isf && isnan(ld_flt(p, c->dtype))) { errf(err, errlen, "NaN in dictionary"); free(buf); return -1; } continue; }
            const uint8_t *q = p - c->isz;
            int ok = c->isf ? ld_flt(q, c->dtype) < ld_flt(p, c->dtype) : ld_int(q, c->dtype) < ld_int(p, c->dtype);
            if (!ok) { errf(err, errlen, "dictionary is not strictly increasing"); free(buf); return -1; }
        }
    }
    *out = buf;
    return 0;
}

/* The decoded dictionary of a column, kept for the life of the open file so repeated take / fetch calls do not decode it again. */
static int dict_cached(V9File *f, Ctx *x, Col *c, const uint8_t **out, char *err, size_t errlen) {
    int rc = 0;
    pthread_mutex_lock(&f->tmu);
    if (!c->dcache) rc = dict_load(f, x, c, &c->dcache, 0, err, errlen);
    pthread_mutex_unlock(&f->tmu);
    if (rc) return -1;
    *out = c->dcache;
    return 0;
}

static int read_col_impl(V9File *f, Ctx *x, Col *c, uint8_t *out, int strict, char *err, size_t errlen) {
    uint64_t isz = c->isz;
    if (!c->isdict) {
        for (uint32_t b = 0; b < c->l0.nb; b++) if (blk_decode(f, x, &c->l0, b, out + (uint64_t)b * c->l0.bv * isz, err, errlen) != 0) return -1;
        if (strict && c->dtype == 8) for (uint64_t j = 0; j < f->nrows; j++) if ((int64_t)rd64(out + j * 8) < 0) { errf(err, errlen, "uint64 value out of range"); return -1; }
        return 0;
    }
    uint8_t *dict = NULL;
    if (dict_load(f, x, c, &dict, strict, err, errlen) != 0) return -1;
    if (c->isconst) { for (uint64_t j = 0; j < f->nrows; j++) memcpy(out + j * isz, dict, isz); free(dict); return 0; }
    uint32_t idw = c->l0.isz;
    for (uint32_t b = 0; b < c->l0.nb; b++) {
        if (blk_decode(f, x, &c->l0, b, x->tmp, err, errlen) != 0) { free(dict); return -1; }
        uint64_t cnt = f->nrows - (uint64_t)b * c->l0.bv; if (cnt > c->l0.bv) cnt = c->l0.bv;
        uint8_t *o = out + (uint64_t)b * c->l0.bv * isz;
        if (gather(o, dict, c->dn, x->tmp, (int)idw, (int)isz, cnt) != 0) { errf(err, errlen, "dictionary id out of range"); free(dict); return -1; }
    }
    free(dict);
    return 0;
}

int v9_read_column(V9File *f, uint32_t col, void *out, uint64_t out_bytes, char *err, size_t errlen) {
    if (col >= f->nc) { errf(err, errlen, "no such column"); return -1; }
    Col *c = &f->cols[col];
    Ctx *x = &f->ctx;
    if (f->nrows > f->max_bytes / c->isz) { errf(err, errlen, "column exceeds the size limit"); return -1; }
    if (out_bytes != f->nrows * c->isz) { errf(err, errlen, "output buffer must hold exactly nrows * itemsize bytes"); return -1; }
    return read_col_impl(f, x, c, (uint8_t *)out, 0, err, errlen);
}

/* ------------------------------------------------------------------ fetch */
typedef struct {
    Col *c; int edt; uint32_t esz; Stream *S; int match_float; int64_t ti; double td;
    uint8_t *cand; uint64_t est; int always; int never;
    uint64_t want; int raw_ok;     /* raw little-endian bits of the target, usable when equality of bits == equality of values */
    int rng; int64_t rlo, rhi; double dlo, dhi; int lox, hix;   /* range predicate: integer bounds (inclusive) or float bounds with their exclusion flags */
} Plan;

/* The bounds of a range predicate in the domain of the column's values: integers as inclusive int64 limits clamped to the dtype, floats as doubles. */
typedef struct { int never, isf, lox, hix; int64_t lo, hi; double dlo, dhi; } RBounds;

static void rng_bounds(const Col *c, const V9Pred *p, RBounds *r) {
    memset(r, 0, sizeof *r);
    r->isf = c->isf;
    int has_lo = (p->op & V9P_LO) != 0, has_hi = (p->op & V9P_HI) != 0;
    int lox = has_lo && (p->op & V9P_LOX), hix = has_hi && (p->op & V9P_HIX);
    if (c->isf) {
        double l = has_lo ? (p->is_float ? p->d : (double)p->i) : -INFINITY, h = has_hi ? (p->is_float ? p->d2 : (double)p->i2) : INFINITY;
        if (isnan(l) || isnan(h)) { r->never = 1; return; }
        r->dlo = l; r->dhi = h; r->lox = lox; r->hix = hix;
        return;
    }
    int64_t tlo, thi;
    switch (c->dtype) {
    case 1: tlo = -128; thi = 127; break; case 2: tlo = -32768; thi = 32767; break; case 3: tlo = INT32_MIN; thi = INT32_MAX; break;
    case 5: tlo = 0; thi = 255; break; case 6: tlo = 0; thi = 65535; break; case 7: tlo = 0; thi = UINT32_MAX; break;
    case 8: tlo = 0; thi = INT64_MAX; break; default: tlo = INT64_MIN; thi = INT64_MAX;
    }
    int64_t lo = tlo, hi = thi;
    if (has_lo) {
        if (p->is_float) {
            double d = p->d;
            if (isnan(d)) { r->never = 1; return; }
            if (d >= 9.2e18) { r->never = 1; return; }
            if (d > -9.2e18) { double f = lox ? floor(d) + 1.0 : ceil(d); if (f > (double)lo) lo = (int64_t)f; }
        } else if (lox) { if (p->i == INT64_MAX) { r->never = 1; return; } if (p->i + 1 > lo) lo = p->i + 1; }
        else if (p->i > lo) lo = p->i;
    }
    if (has_hi) {
        if (p->is_float) {
            double d = p->d2;
            if (isnan(d)) { r->never = 1; return; }
            if (d <= -9.2e18) { r->never = 1; return; }
            if (d < 9.2e18) { double f = hix ? ceil(d) - 1.0 : floor(d); if (f < (double)hi) hi = (int64_t)f; }
        } else if (hix) { if (p->i2 == INT64_MIN) { r->never = 1; return; } if (p->i2 - 1 < hi) hi = p->i2 - 1; }
        else if (p->i2 < hi) hi = p->i2;
    }
    if (lo > hi) { r->never = 1; return; }
    r->lo = lo; r->hi = hi;
}

/* Index of the first dictionary value that is >= the target (upper = 0) or > the target (upper = 1); dn when there is none. */
static int dict_pos(V9File *f, Ctx *x, Col *c, int64_t ti, double td, int upper, uint64_t *out, char *err, size_t errlen) {
    Stream *D = &c->d;
    uint64_t blk = 0;
    if (c->fk) {                                        /* last block whose first key is <= target */
        uint64_t lo = 0, hi = D->nb;
        while (lo < hi) {
            uint64_t mid = lo + (hi - lo) / 2;
            int le;
            if (c->isf) { double k; memcpy(&k, c->fk + 8 * mid, 8); le = k <= td; }
            else { int64_t k; memcpy(&k, c->fk + 8 * mid, 8); le = k <= ti; }
            if (le) lo = mid + 1; else hi = mid;
        }
        if (lo == 0) { *out = 0; return 0; }
        blk = lo - 1;
    }
    if (blk_decode(f, x, D, (uint32_t)blk, x->tmp, err, errlen) != 0) return -1;
    uint64_t cnt = D->n - blk * D->bv; if (cnt > D->bv) cnt = D->bv;
    uint64_t lo = 0, hi = cnt;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        const uint8_t *q = x->tmp + mid * c->isz;
        int before = c->isf ? (upper ? ld_flt(q, c->dtype) <= td : ld_flt(q, c->dtype) < td) : (upper ? ld_int(q, c->dtype) <= ti : ld_int(q, c->dtype) < ti);
        if (before) lo = mid + 1; else hi = mid;
    }
    *out = blk * D->bv + lo;
    return 0;
}

/* Zone map tests of a range plan: is block b entirely below / above the range? */
static int zone_below(const Col *c, const Plan *pl, uint32_t b) {
    if (c->zone_float && pl->match_float) { double v; memcpy(&v, c->zmax + 8 * (uint64_t)b, 8); return pl->lox ? v <= pl->dlo : v < pl->dlo; }
    int64_t v; memcpy(&v, c->zmax + 8 * (uint64_t)b, 8); return v < pl->rlo;
}
static int zone_above(const Col *c, const Plan *pl, uint32_t b) {
    if (c->zone_float && pl->match_float) { double v; memcpy(&v, c->zmin + 8 * (uint64_t)b, 8); return pl->hix ? v >= pl->dhi : v > pl->dhi; }
    int64_t v; memcpy(&v, c->zmin + 8 * (uint64_t)b, 8); return v > pl->rhi;
}

/* The same two tests on the zone map of group g (optional record kind 10). */
static int ugroup_below(const Col *c, const Plan *pl, uint32_t g) {
    if (c->zone_float && pl->match_float) { double v; memcpy(&v, c->umax + 8 * (uint64_t)g, 8); return pl->lox ? v <= pl->dlo : v < pl->dlo; }
    int64_t v; memcpy(&v, c->umax + 8 * (uint64_t)g, 8); return v < pl->rlo;
}
static int ugroup_above(const Col *c, const Plan *pl, uint32_t g) {
    if (c->zone_float && pl->match_float) { double v; memcpy(&v, c->umin + 8 * (uint64_t)g, 8); return pl->hix ? v >= pl->dhi : v > pl->dhi; }
    int64_t v; memcpy(&v, c->umin + 8 * (uint64_t)g, 8); return v > pl->rhi;
}

static int plan_range(V9File *f, Ctx *x, const V9Pred *p, Plan *pl, char *err, size_t errlen) {
    Col *c = &f->cols[p->col];
    RBounds r;
    rng_bounds(c, p, &r);
    if (r.never) { pl->never = 1; return 0; }
    pl->rng = 1;
    if (c->isconst) {
        const uint8_t *dict = NULL;
        if (dict_cached(f, x, c, &dict, err, errlen) != 0) return -1;
        int in;
        if (c->isf) { double v = ld_flt(dict, c->dtype); in = (r.lox ? v > r.dlo : v >= r.dlo) && (r.hix ? v < r.dhi : v <= r.dhi); }
        else { int64_t v = ld_int(dict, c->dtype); in = v >= r.lo && v <= r.hi; }
        if (in) pl->always = 1; else pl->never = 1;
        return 0;
    }
    pl->S = &c->l0;
    pl->edt = c->isdict ? (c->l0.isz == 1 ? 5 : c->l0.isz == 2 ? 6 : 7) : c->dtype;
    pl->esz = c->l0.isz;
    pl->raw_ok = 0;
    if (c->isdict) {                                    /* the values in range are the ids a .. b-1 of the sorted dictionary */
        uint64_t a = 0, b = c->dn;
        if ((p->op & V9P_LO) && dict_pos(f, x, c, r.lo, r.dlo, c->isf ? r.lox : 0, &a, err, errlen) != 0) return -1;
        if ((p->op & V9P_HI) && dict_pos(f, x, c, r.hi, r.dhi, c->isf ? !r.hix : 1, &b, err, errlen) != 0) return -1;
        if (a >= b) { pl->never = 1; return 0; }
        pl->match_float = 0; pl->rlo = (int64_t)a; pl->rhi = (int64_t)b - 1;
        pl->est = f->nrows / c->dn * (b - a); if (!pl->est) pl->est = 1;
    } else if (c->isf) {
        pl->match_float = 1; pl->dlo = r.dlo; pl->dhi = r.dhi; pl->lox = r.lox; pl->hix = r.hix;
    } else {
        pl->match_float = 0; pl->rlo = r.lo; pl->rhi = r.hi;
    }
    uint32_t nb = c->l0.nb;
    pl->cand = (uint8_t *)malloc(nb ? nb : 1);
    if (!pl->cand) { errf(err, errlen, "out of memory"); return -1; }
    uint64_t kept = 0;
    if (!c->zmin) { memset(pl->cand, 1, nb); kept = nb; }
    else if (c->sorted) {                               /* ascending zone maps: the blocks that can hold a value of the range are one run */
        uint32_t lo = 0, hi = nb;
        while (lo < hi) { uint32_t mid = lo + (hi - lo) / 2; if (zone_below(c, pl, mid)) lo = mid + 1; else hi = mid; }
        uint32_t first = lo;
        hi = nb;
        while (lo < hi) { uint32_t mid = lo + (hi - lo) / 2; if (!zone_above(c, pl, mid)) lo = mid + 1; else hi = mid; }
        memset(pl->cand, 0, nb);
        for (uint32_t b = first; b < lo; b++) pl->cand[b] = 1;
        kept = lo > first ? lo - first : 0;
    } else {
        for (uint32_t b = 0; b < nb; b++) {
            if (c->ug_n && b % c->ug_size == 0 && (ugroup_below(c, pl, b / c->ug_size) || ugroup_above(c, pl, b / c->ug_size))) {      /* a whole group of blocks is out */
                uint32_t e = b + c->ug_size < nb ? b + c->ug_size : nb;
                memset(pl->cand + b, 0, e - b);
                b = e - 1;
                continue;
            }
            int keep = !zone_below(c, pl, b) && !zone_above(c, pl, b); pl->cand[b] = (uint8_t)keep; kept += keep;
        }
    }
    if (!c->isdict) pl->est = kept * c->l0.bv;
    if (kept == 0) pl->never = 1;
    return 0;
}

static int plan_pred(V9File *f, Ctx *x, const V9Pred *p, Plan *pl, char *err, size_t errlen) {
    memset(pl, 0, sizeof *pl);
    if (p->col >= f->nc) { errf(err, errlen, "no such column"); return -1; }
    Col *c = &f->cols[p->col];
    pl->c = c;
    if (p->op & V9P_RANGE) return plan_range(f, x, p, pl, err, errlen);
    int64_t ti = 0; double td = 0;
    if (c->isf) {
        td = p->is_float ? p->d : (double)p->i;
        if (!p->is_float && (int64_t)td != p->i && fabs(td) < 9.2e18) { pl->never = 1; return 0; }
        if (isnan(td)) { pl->never = 1; return 0; }
        if (!flt_exact(c->dtype, td)) { pl->never = 1; return 0; }
        pl->match_float = 1;
    } else {
        if (p->is_float) {
            if (!(fabs(p->d) < 9.2e18) || p->d != floor(p->d)) { pl->never = 1; return 0; }
            ti = (int64_t)p->d;
        } else ti = p->i;
        int64_t lo, hi;
        switch (c->dtype) {
        case 1: lo = -128; hi = 127; break; case 2: lo = -32768; hi = 32767; break; case 3: lo = INT32_MIN; hi = INT32_MAX; break;
        case 5: lo = 0; hi = 255; break; case 6: lo = 0; hi = 65535; break; case 7: lo = 0; hi = UINT32_MAX; break;
        case 8: lo = 0; hi = INT64_MAX; break; default: lo = INT64_MIN; hi = INT64_MAX;
        }
        if (ti < lo || ti > hi) { pl->never = 1; return 0; }
    }
    pl->ti = ti; pl->td = td;
    if (c->isconst) {
        const uint8_t *dict = NULL;
        if (dict_cached(f, x, c, &dict, err, errlen) != 0) return -1;
        int eq = c->isf ? ld_flt(dict, c->dtype) == td : ld_int(dict, c->dtype) == ti;
        if (eq) pl->always = 1; else pl->never = 1;
        return 0;
    }
    pl->S = &c->l0;
    pl->edt = c->isdict ? (c->l0.isz == 1 ? 5 : c->l0.isz == 2 ? 6 : 7) : c->dtype;
    pl->esz = c->l0.isz;
    int use_float_zone = c->zone_float;
    if (c->isdict) {                                    /* translate the value to its dictionary id */
        Stream *D = &c->d;
        uint64_t blk = 0;
        if (c->fk) {                                    /* last block whose first key is <= target */
            uint64_t lo = 0, hi = D->nb;
            while (lo < hi) {
                uint64_t mid = lo + (hi - lo) / 2;
                int le;
                if (c->isf) { double k; memcpy(&k, c->fk + 8 * mid, 8); le = k <= td; }
                else { int64_t k; memcpy(&k, c->fk + 8 * mid, 8); le = k <= ti; }
                if (le) lo = mid + 1; else hi = mid;
            }
            if (lo == 0) { pl->never = 1; return 0; }
            blk = lo - 1;
        }
        if (blk_decode(f, x, D, (uint32_t)blk, x->tmp, err, errlen) != 0) return -1;
        uint64_t cnt = D->n - blk * D->bv; if (cnt > D->bv) cnt = D->bv;
        uint64_t lo = 0, hi = cnt;
        while (lo < hi) {
            uint64_t mid = lo + (hi - lo) / 2;
            const uint8_t *q = x->tmp + mid * c->isz;
            int lt = c->isf ? ld_flt(q, c->dtype) < td : ld_int(q, c->dtype) < ti;
            if (lt) lo = mid + 1; else hi = mid;
        }
        if (lo >= cnt || !(c->isf ? ld_flt(x->tmp + lo * c->isz, c->dtype) == td : ld_int(x->tmp + lo * c->isz, c->dtype) == ti)) { pl->never = 1; return 0; }
        pl->match_float = 0; pl->ti = (int64_t)(blk * D->bv + lo);
        use_float_zone = 0;
        pl->est = f->nrows / c->dn; if (!pl->est) pl->est = 1;
    }
    if (pl->match_float) {
        if (pl->edt == 9) { float v = (float)pl->td; uint32_t u; memcpy(&u, &v, 4); pl->want = u; }
        else if (pl->edt == 11) { uint16_t h = 0; d2h_exact(pl->td, &h); pl->want = h; }
        else memcpy(&pl->want, &pl->td, 8);
        pl->raw_ok = pl->td != 0;                                   /* +0 and -0 are equal values with different bits */
    } else {
        pl->want = pl->esz == 8 ? (uint64_t)pl->ti : ((uint64_t)pl->ti & ((1ull << (8 * pl->esz)) - 1));
        pl->raw_ok = 1;
    }
    pl->cand = (uint8_t *)malloc(c->l0.nb ? c->l0.nb : 1);
    if (!pl->cand) { errf(err, errlen, "out of memory"); return -1; }
    uint64_t kept = 0;
    if (c->sorted && c->zmin) {                         /* the zone maps ascend: the blocks that can hold the value are one run, found by two binary searches */
        uint32_t nb = c->l0.nb, lo = 0, hi = nb;
        int fz = use_float_zone && pl->match_float;
        while (lo < hi) {                               /* first block whose maximum is >= the value */
            uint32_t mid = lo + (hi - lo) / 2;
            int lt;
            if (fz) { double v; memcpy(&v, c->zmax + 8 * (uint64_t)mid, 8); lt = v < pl->td; }
            else { int64_t v; memcpy(&v, c->zmax + 8 * (uint64_t)mid, 8); lt = v < pl->ti; }
            if (lt) lo = mid + 1; else hi = mid;
        }
        uint32_t first = lo;
        hi = nb;
        while (lo < hi) {                               /* first block whose minimum is > the value */
            uint32_t mid = lo + (hi - lo) / 2;
            int le;
            if (fz) { double v; memcpy(&v, c->zmin + 8 * (uint64_t)mid, 8); le = v <= pl->td; }
            else { int64_t v; memcpy(&v, c->zmin + 8 * (uint64_t)mid, 8); le = v <= pl->ti; }
            if (le) lo = mid + 1; else hi = mid;
        }
        memset(pl->cand, 0, nb);
        for (uint32_t b = first; b < lo; b++) pl->cand[b] = 1;
        kept = lo > first ? lo - first : 0;
        if (!c->isdict) pl->est = kept * c->l0.bv;
        if (kept == 0) pl->never = 1;
        return 0;
    }
    for (uint32_t b = 0; b < c->l0.nb; b++) {
        if (c->ug_n && b % c->ug_size == 0) {                   /* upper-level zone map: skip a whole group whose bounds exclude the value */
            uint32_t g = b / c->ug_size;
            int out;
            if (use_float_zone && pl->match_float) { double lo, hi; memcpy(&lo, c->umin + 8 * (uint64_t)g, 8); memcpy(&hi, c->umax + 8 * (uint64_t)g, 8); out = !(lo <= pl->td && pl->td <= hi); }
            else { int64_t lo, hi; memcpy(&lo, c->umin + 8 * (uint64_t)g, 8); memcpy(&hi, c->umax + 8 * (uint64_t)g, 8); out = !(lo <= pl->ti && pl->ti <= hi); }
            if (out) {
                uint32_t e = b + c->ug_size < c->l0.nb ? b + c->ug_size : c->l0.nb;
                memset(pl->cand + b, 0, e - b);
                b = e - 1;
                continue;
            }
        }
        int keep = 1;
        if (c->zmin) {
            if (use_float_zone && pl->match_float) { double lo, hi; memcpy(&lo, c->zmin + 8 * (uint64_t)b, 8); memcpy(&hi, c->zmax + 8 * (uint64_t)b, 8); keep = lo <= pl->td && pl->td <= hi; }
            else { int64_t lo, hi; memcpy(&lo, c->zmin + 8 * (uint64_t)b, 8); memcpy(&hi, c->zmax + 8 * (uint64_t)b, 8); keep = lo <= pl->ti && pl->ti <= hi; }
        }
        if (keep && c->fmode) {
            uint64_t key;
            if (c->isdict) key = (uint64_t)pl->ti;
            else if (pl->match_float) { double d = pl->td == 0 ? 0.0 : pl->td; memcpy(&key, &d, 8); }
            else key = (uint64_t)pl->ti;
            keep = filter_has(c, b, key);
        }
        pl->cand[b] = (uint8_t)keep; kept += keep;
    }
    if (!c->isdict) pl->est = kept * c->l0.bv;
    if (kept == 0) pl->never = 1;
    return 0;
}

static int hit(const Plan *pl, const uint8_t *p) {
    if (pl->rng) {
        if (pl->match_float) { double v = ld_flt(p, pl->edt); return (pl->lox ? v > pl->dlo : v >= pl->dlo) && (pl->hix ? v < pl->dhi : v <= pl->dhi); }
        int64_t v = ld_int(p, pl->edt);
        return v >= pl->rlo && v <= pl->rhi;
    }
    if (pl->raw_ok) { uint64_t u = 0; memcpy(&u, p, pl->esz); return u == pl->want; }
    return pl->match_float ? ld_flt(p, pl->edt) == pl->td : ld_int(p, pl->edt) == pl->ti;
}

/* Threads the reader may use inside one call: up to 8 CPUs, or a per-thread limit set with v9_set_thread_limit (the engine does this so the
 * workers share the machine), or the number in the environment variable VCOL_THREADS (1..8). */
static __thread uint32_t tl_limit;
void v9_set_thread_limit(uint32_t n) { tl_limit = n; }
static uint32_t cpu_threads(void) {
    if (tl_limit) return tl_limit > 8 ? 8 : tl_limit;
    const char *e = getenv("VCOL_THREADS");
    if (e && *e) {
        long n = strtol(e, NULL, 10);
        if (n >= 1) return n > 8 ? 8 : (uint32_t)n;
    }
    long cpus = v9_ncpus();
    return cpus > 8 ? 8 : (uint32_t)cpus;
}

typedef struct { uint64_t *p, n, cap; int oom; } RowBuf;
static void rb_push(RowBuf *r, uint64_t v) {
    if (r->n == r->cap) {
        uint64_t nc = r->cap ? r->cap * 2 : 1024;
        uint64_t *g = (uint64_t *)realloc(r->p, (size_t)nc * 8);
        if (!g) { r->oom = 1; return; }
        r->p = g; r->cap = nc;
    }
    r->p[r->n++] = v;
}

/* Rows of one block whose value equals the target: compares in place, no per-value decode. */
static void scan_values(const Plan *p, const uint8_t *vals, uint64_t cnt, uint64_t base, RowBuf *out) {
    if (p->raw_ok) {
        uint64_t w = p->want;
        switch (p->esz) {
#define SCAN(T) { T t = (T)w; for (uint64_t j = 0; j < cnt; j++) { T v; memcpy(&v, vals + j * sizeof(T), sizeof(T)); if (v == t) rb_push(out, base + j); } } break;
        case 1: SCAN(uint8_t) case 2: SCAN(uint16_t) case 4: SCAN(uint32_t) default: SCAN(uint64_t)
#undef SCAN
        }
        return;
    }
    for (uint64_t j = 0; j < cnt; j++) if (hit(p, vals + j * p->esz)) rb_push(out, base + j);
}

/* Bit-packed block: compares the packed fields with the (target - min) value, never expanding the block. Returns 0 when not applicable. */
static int scan_packed(const Plan *p, const Stream *S, const uint8_t *pl, uint64_t cnt, uint64_t base, RowBuf *out) {
    int bits = S->bits, isz = S->isz;
    if (S->pack != P_BITS || bits >= 8 * isz || bits > 56 || !p->raw_ok || p->match_float) return 0;
    uint64_t first = rd64(pl), m = isz == 8 ? ~0ull : ((1ull << (8 * isz)) - 1);
    uint64_t need = (p->want - first) & m;
    if (need >> bits) return 1;                                    /* the target is outside this block's range */
    const uint8_t *d = pl + 8;
    uint64_t plen_d = (cnt * (uint64_t)bits + 7) / 8, mask = (1ull << bits) - 1;
    for (uint64_t j = 0; j < cnt; j++) {
        uint64_t bit = j * (uint64_t)bits, byte = bit >> 3, v;
        if (byte + 8 <= plen_d) v = (rd64(d + byte) >> (bit & 7)) & mask;
        else { v = 0; for (int k = 0; k < bits; k++, bit++) v |= (uint64_t)((d[bit >> 3] >> (bit & 7)) & 1) << k; }
        if (v == need) rb_push(out, base + j);
    }
    return 1;
}

static int cmp_plan(const void *a, const void *b) {
    const Plan *x = (const Plan *)a, *y = (const Plan *)b;
    return x->est < y->est ? -1 : x->est > y->est;
}

/* First predicate of a fetch: blocks that survive the zone map are scanned by several threads, each over a contiguous run of blocks with its own
 * scratch buffers; the per-thread row lists are joined in block order, so the result is the same as a single-threaded scan. */
typedef struct { V9File *f; const Plan *p; const uint32_t *blks; uint64_t lo, hi; RowBuf rb; int bad; char err[256]; } ScanJob;

static void scan_block(V9File *f, Ctx *x, const Plan *p, uint32_t b, RowBuf *rb, char *err, size_t errlen, int *bad) {
    const Stream *S = p->S;
    const uint8_t *pay, *vals; uint64_t cnt, plen;
    if (S->pack == P_PLAIN && S->bss && S->isz > 1 && p->raw_ok && p->esz == S->isz) {
        /* byte-split block: look for the target's first byte in plane 0 (memchr), then check the other planes of the few candidates; no expansion */
        if (blk_payload(f, x, S, b, &pay, &cnt, &plen, err, errlen) != 0) { *bad = 1; return; }
        uint8_t t[8];
        for (int k = 0; k < S->isz; k++) t[k] = (uint8_t)(p->want >> (8 * k));
        const uint8_t *q = pay, *end = pay + cnt;
        while (q < end && (q = (const uint8_t *)memchr(q, t[0], (size_t)(end - q))) != NULL) {
            uint64_t j = (uint64_t)(q - pay);
            int ok = 1;
            for (int k = 1; k < S->isz && ok; k++) ok = pay[(uint64_t)k * cnt + j] == t[k];
            if (ok) rb_push(rb, (uint64_t)b * S->bv + j);
            q++;
        }
        return;
    }
    if (S->pack == P_SPARSE && p->raw_ok && p->esz == S->isz) {
        /* sparse block: only the exceptions can equal a target other than the default (no block is expanded); the default matches every other position */
        if (blk_payload(f, x, S, b, &pay, &cnt, &plen, err, errlen) != 0) { *bad = 1; return; }
        uint64_t base = (uint64_t)b * S->bv, isz = S->isz;
        uint32_t w = rd32(pay), k = w & 0x3FFFFFFFu;
        if (w == 0xFFFFFFFFu) { scan_values(p, pay + 4, cnt, base, rb); return; }
        uint8_t t[8], v[8];
        put_le(t, p->want, (int)isz);
        int is_def = memcmp(t, S->defv, (size_t)isz) == 0, split = (int)((w >> 30) & 1);
        uint64_t pos = 0, next = 0;                                /* next = first position not yet reported (default target) */
        for (uint32_t i = 0; i < k; i++) {
            pos += (uint64_t)sp_gap(pay, k, i) + 1;                /* 1-based position of exception i */
            if (is_def) { for (uint64_t j = next; j < pos - 1; j++) rb_push(rb, base + j); next = pos; }
            else { sp_val(pay, k, i, (int)isz, split, v); if (memcmp(v, t, (size_t)isz) == 0) rb_push(rb, base + pos - 1); }
        }
        if (is_def) for (uint64_t j = next; j < cnt; j++) rb_push(rb, base + j);
        return;
    }
    if (S->pack == P_BITS) {
        if (blk_payload(f, x, S, b, &pay, &cnt, &plen, err, errlen) != 0) { *bad = 1; return; }
        if (scan_packed(p, S, pay, cnt, (uint64_t)b * S->bv, rb)) return;
    }
    if (blk_values(f, x, S, b, &vals, &cnt, err, errlen) != 0) { *bad = 1; return; }
    scan_values(p, vals, cnt, (uint64_t)b * S->bv, rb);
}

static void *scan_worker(void *arg) {
    ScanJob *J = (ScanJob *)arg;
    Ctx x; x.scratch = (uint8_t *)malloc(BLOCK + 64); x.tmp = (uint8_t *)malloc(BLOCK + 64);
    if (!x.scratch || !x.tmp) { snprintf(J->err, sizeof J->err, "out of memory"); J->bad = 1; }
    for (uint64_t k = J->lo; k < J->hi && !J->bad && !J->rb.oom; k++) scan_block(J->f, &x, J->p, J->blks[k], &J->rb, J->err, sizeof J->err, &J->bad);
    free(x.scratch); free(x.tmp);
    return NULL;
}

#define PAR_SCAN_BLOCKS 6          /* fewer surviving blocks than this are scanned on the calling thread */

int v9_fetch(V9File *f, const V9Pred *preds, uint32_t n, uint64_t **rows, uint64_t *count, char *err, size_t errlen) {
    Ctx *x = &f->ctx;
    Plan *pl = (Plan *)calloc(n ? n : 1, sizeof(Plan));
    uint64_t *cur = NULL, *nxt = NULL, ncur = 0;
    int rc = -1;
    uint32_t m = 0;
    *rows = NULL; *count = 0;
    if (!pl) { errf(err, errlen, "out of memory"); return -1; }
    if (n == 0) { rc = 0; goto done; }
    int never = 0;
    for (uint32_t i = 0; i < n; i++) {
        Plan tmp;
        if (plan_pred(f, x, &preds[i], &tmp, err, errlen) != 0) { free(tmp.cand); goto done_fail; }
        if (tmp.never) never = 1;
        if (tmp.always || tmp.never) { free(tmp.cand); continue; }
        pl[m++] = tmp;
    }
    if (never) { rc = 0; goto done; }
    if (m == 0) {                                             /* every predicate was a constant column that matched */
        if (f->nrows > f->max_bytes / 8) { errf(err, errlen, "result exceeds the size limit"); goto done_fail; }
        cur = (uint64_t *)malloc((size_t)f->nrows * 8);
        if (!cur) { errf(err, errlen, "out of memory"); goto done_fail; }
        for (uint64_t r = 0; r < f->nrows; r++) cur[r] = r;
        ncur = f->nrows; rc = 0; goto done;
    }
    qsort(pl, m, sizeof(Plan), cmp_plan);
    for (uint32_t k = 0; k < m; k++) {
        Plan *p = &pl[k];
        Stream *S = p->S;
        if (k == 0) {
            uint32_t *blks = (uint32_t *)malloc(sizeof(uint32_t) * (S->nb ? S->nb : 1));
            if (!blks) { errf(err, errlen, "out of memory"); goto done_fail; }
            uint64_t nc = 0;
            for (uint32_t b = 0; b < S->nb; b++) if (p->cand[b]) blks[nc++] = b;
            uint32_t nt = nc >= PAR_SCAN_BLOCKS ? cpu_threads() : 1;
            if ((uint64_t)nt > nc / 2) nt = (uint32_t)(nc / 2 > 0 ? nc / 2 : 1);
            ScanJob jobs[8]; pthread_t th[8]; int started[8] = {0};
            for (uint32_t t = 0; t < nt; t++) {
                memset(&jobs[t], 0, sizeof jobs[t]);
                jobs[t].f = f; jobs[t].p = p; jobs[t].blks = blks; jobs[t].lo = nc * t / nt; jobs[t].hi = nc * (t + 1) / nt;
            }
            if (nt == 1) {                                   /* common small case: no threads, the file's own scratch buffers */
                for (uint64_t q = 0; q < nc && !jobs[0].bad && !jobs[0].rb.oom; q++) scan_block(f, x, p, blks[q], &jobs[0].rb, jobs[0].err, sizeof jobs[0].err, &jobs[0].bad);
            } else {
                for (uint32_t t = 1; t < nt; t++) started[t] = pthread_create(&th[t], NULL, scan_worker, &jobs[t]) == 0;
                scan_worker(&jobs[0]);
                for (uint32_t t = 1; t < nt; t++) { if (started[t]) pthread_join(th[t], NULL); else scan_worker(&jobs[t]); }
            }
            free(blks);
            int bad = 0, oom = 0; uint64_t total = 0;
            for (uint32_t t = 0; t < nt; t++) { if (jobs[t].bad && !bad) { bad = 1; memcpy(err, jobs[t].err, errlen < sizeof jobs[t].err ? errlen : sizeof jobs[t].err); if (errlen) err[errlen - 1] = 0; } oom |= jobs[t].rb.oom; total += jobs[t].rb.n; }
            if (bad || oom) {
                for (uint32_t t = 0; t < nt; t++) free(jobs[t].rb.p);
                if (oom && !bad) errf(err, errlen, "out of memory");
                goto done_fail;
            }
            if (nt == 1) { cur = jobs[0].rb.p; ncur = jobs[0].rb.n; }
            else {
                cur = (uint64_t *)malloc((size_t)(total ? total : 1) * 8);
                if (!cur) { for (uint32_t t = 0; t < nt; t++) free(jobs[t].rb.p); errf(err, errlen, "out of memory"); goto done_fail; }
                uint64_t o = 0;
                for (uint32_t t = 0; t < nt; t++) { if (jobs[t].rb.n) memcpy(cur + o, jobs[t].rb.p, (size_t)jobs[t].rb.n * 8); o += jobs[t].rb.n; free(jobs[t].rb.p); }
                ncur = total;
            }
        } else {
            uint64_t w = 0, i = 0;
            nxt = cur;                                       /* filter in place */
            while (i < ncur) {
                uint32_t b = (uint32_t)(cur[i] / S->bv);
                uint64_t e = i;
                while (e < ncur && cur[e] / S->bv == b) e++;
                if (p->cand[b]) {
                    const uint8_t *vals; uint64_t cnt;
                    if (blk_values(f, x, S, b, &vals, &cnt, err, errlen) != 0) goto done_fail;
                    for (uint64_t t = i; t < e; t++) if (hit(p, vals + (cur[t] - (uint64_t)b * S->bv) * p->esz)) cur[w++] = cur[t];
                }
                i = e;
            }
            ncur = w;
        }
        if (ncur == 0) break;
    }
    rc = 0;
    goto done;
done_fail:
    rc = -1;
    free(cur); cur = NULL; ncur = 0;
done:
    for (uint32_t k = 0; k < m; k++) free(pl[k].cand);
    free(pl);
    (void)nxt;
    if (rc == 0) {
        if (ncur == 0) { free(cur); cur = NULL; }
        *rows = cur; *count = ncur;
    }
    return rc;
}

/* The name of the clustering key (not NUL-terminated), or NULL when the file has none. */
const uint8_t *v9_cluster_key(const V9File *f, uint32_t *len) {
    for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].k_has) { *len = (uint32_t)f->cols[i].k_len; return f->buf + f->hlen + f->cols[i].k_off; }
    return NULL;
}

/* Number of rows where all predicates hold. One predicate on a dictionary column that has value counts is answered from the counts (equality: one entry,
 * range: the entries of its ids), without reading a block; anything else counts the rows v9_fetch finds. *exact_fast says which. */
int v9_count(V9File *f, const V9Pred *preds, uint32_t n, uint64_t *count, int *exact_fast, char *err, size_t errlen) {
    *count = 0;
    if (exact_fast) *exact_fast = 0;
    if (n == 1 && preds[0].col < f->nc && f->cols[preds[0].col].cnts) {
        Plan pl;
        if (plan_pred(f, &f->ctx, &preds[0], &pl, err, errlen) != 0) { free(pl.cand); return -1; }
        free(pl.cand);
        const Col *c = &f->cols[preds[0].col];
        if (pl.never) { if (exact_fast) *exact_fast = 1; return 0; }
        if (!pl.always && c->isdict && c->cnts) {
            uint64_t a = pl.rng ? (uint64_t)pl.rlo : (uint64_t)pl.ti, b = pl.rng ? (uint64_t)pl.rhi : (uint64_t)pl.ti, tot = 0;
            if (b >= c->dn) b = c->dn - 1;
            for (uint64_t j = a; j <= b; j++) tot += c->cnt_w == 4 ? rd32(c->cnts + 4 * j) : rd64(c->cnts + 8 * j);
            *count = tot;
            if (exact_fast) *exact_fast = 1;
            return 0;
        }
        if (pl.always) { *count = f->nrows; if (exact_fast) *exact_fast = 1; return 0; }
    }
    if (n == 1 && preds[0].col < f->nc && f->cols[preds[0].col].has_l0 && !f->cols[preds[0].col].isdict && f->cols[preds[0].col].l0.pack == P_SPARSE) {
        /* one equality on a sparse column: the exceptions are counted block by block; the default target is the block's rows minus its exceptions */
        Plan pl;
        if (plan_pred(f, &f->ctx, &preds[0], &pl, err, errlen) != 0) { free(pl.cand); return -1; }
        const Stream *S = pl.S;
        if (!pl.never && !pl.always && !pl.rng && pl.raw_ok && pl.esz == S->isz) {
            uint8_t t[8], v[8];
            put_le(t, pl.want, (int)S->isz);
            int is_def = memcmp(t, S->defv, (size_t)S->isz) == 0;
            uint64_t tot = 0;
            for (uint32_t b = 0; b < S->nb; b++) {
                if (!pl.cand[b]) continue;
                const uint8_t *pay; uint64_t cnt, plen;
                if (blk_payload(f, &f->ctx, S, b, &pay, &cnt, &plen, err, errlen) != 0) { free(pl.cand); return -1; }
                uint32_t w = rd32(pay), k = w & 0x3FFFFFFFu;
                if (w == 0xFFFFFFFFu) { for (uint64_t j = 0; j < cnt; j++) tot += memcmp(pay + 4 + j * S->isz, t, (size_t)S->isz) == 0; continue; }
                if (is_def) { tot += cnt - k; continue; }
                for (uint32_t i = 0; i < k; i++) { sp_val(pay, k, i, (int)S->isz, (int)((w >> 30) & 1), v); tot += memcmp(v, t, (size_t)S->isz) == 0; }
            }
            free(pl.cand);
            *count = tot;
            if (exact_fast) *exact_fast = 1;
            return 0;
        }
        free(pl.cand);
        if (pl.never) return 0;
    }
    uint64_t *rows = NULL, cnt = 0;
    if (v9_fetch(f, preds, n, &rows, &cnt, err, errlen) != 0) return -1;
    v9_free(rows);
    *count = cnt;
    return 0;
}

/* ------------------------------------------------------------------ take (random rows) */
int v9_take(V9File *f, uint32_t col, const uint64_t *rows, uint64_t n, void *out_, uint64_t out_bytes, char *err, size_t errlen) {
    if (col >= f->nc) { errf(err, errlen, "no such column"); return -1; }
    Col *c = &f->cols[col];
    Ctx *x = &f->ctx;
    uint8_t *out = (uint8_t *)out_;
    const uint8_t *dict = NULL;
    uint64_t isz = c->isz;
    if (n > f->max_bytes / isz || out_bytes != n * isz) { errf(err, errlen, "output buffer must hold exactly n * itemsize bytes"); return -1; }
    for (uint64_t i = 0; i < n; i++) if (rows[i] >= f->nrows) { errf(err, errlen, "row out of range"); return -1; }
    if (c->isdict && dict_cached(f, x, c, &dict, err, errlen) != 0) return -1;
    if (c->isconst) { for (uint64_t i = 0; i < n; i++) memcpy(out + i * isz, dict, isz); return 0; }
    const Stream *S = &c->l0;
    uint32_t cur = UINT32_MAX;
    const uint8_t *vals = NULL, *pl = NULL; uint64_t cnt = 0, plen = 0;
    int point = 0;
    for (uint64_t i = 0; i < n; i++) {
        uint32_t b = (uint32_t)(rows[i] / S->bv);
        if (b != cur) {
            if (blk_payload(f, x, S, b, &pl, &cnt, &plen, err, errlen) != 0) return -1;
            point = S->pack == P_PLAIN || S->pack == P_BITS;
            if (!point) { blk_unpack(S, pl, cnt, x->tmp); vals = x->tmp; }
            cur = b;
        }
        uint64_t j = rows[i] - (uint64_t)b * S->bv;
        uint8_t one[8];
        const uint8_t *p;
        if (point) { blk_point(S, pl, cnt, j, one); p = one; }
        else p = vals + j * S->isz;
        if (!c->isdict) { memcpy(out + i * isz, p, isz); continue; }
        uint64_t id = S->isz == 1 ? p[0] : S->isz == 2 ? rd16(p) : rd32(p);
        if (id >= c->dn) { errf(err, errlen, "dictionary id out of range"); return -1; }
        memcpy(out + i * isz, dict + id * isz, isz);
    }
    return 0;
}

/* ------------------------------------------------------------------ parallel multi-column read */
typedef struct { uint32_t col; uint32_t blk; uint32_t kind; } Task;       /* kind 0: a block of a plain column; 1: a block of a column's dictionary; 2: a block of ids to gather */
typedef struct {
    V9File *f; Col **cols; uint8_t **outs; uint8_t **dicts; uint32_t *pend; Task *tasks; uint64_t ntasks, next;
    int failed; char err[256]; pthread_mutex_t mu;
} Par;

static void par_fail(Par *P, const char *err) {
    pthread_mutex_lock(&P->mu);
    if (!P->failed) { P->failed = 1; snprintf(P->err, sizeof P->err, "%s", err); }
    pthread_mutex_unlock(&P->mu);
}

static void *par_worker(void *arg) {
    Par *P = (Par *)arg;
    V9File *f = P->f;
    Ctx x; x.scratch = (uint8_t *)malloc(BLOCK + 64); x.tmp = (uint8_t *)malloc(BLOCK + 64);
    char err[256]; err[0] = 0;
    int bad = !x.scratch || !x.tmp;
    if (bad) snprintf(err, sizeof err, "out of memory");
    for (;;) {
        uint64_t k = __atomic_fetch_add(&P->next, 1, __ATOMIC_RELAXED);
        if (k >= P->ntasks || bad || __atomic_load_n(&P->failed, __ATOMIC_RELAXED)) break;
        uint32_t slot = P->tasks[k].col, b = P->tasks[k].blk;
        Col *c = P->cols[slot];
        uint64_t isz = c->isz;
        if (P->tasks[k].kind == 1) {                                /* a block of the dictionary: decoded into the column's dictionary buffer */
            if (blk_decode(f, &x, &c->d, b, P->dicts[slot] + (uint64_t)b * c->d.bv * isz, err, sizeof err) != 0) { bad = 1; par_fail(P, err); continue; }
            __atomic_fetch_sub(&P->pend[slot], 1, __ATOMIC_RELEASE);
            continue;
        }
        uint8_t *o = P->outs[slot] + (uint64_t)b * c->l0.bv * isz;
        if (!c->isdict) { if (blk_decode(f, &x, &c->l0, b, o, err, sizeof err) != 0) { bad = 1; par_fail(P, err); } continue; }
        if (blk_decode(f, &x, &c->l0, b, x.tmp, err, sizeof err) != 0) { bad = 1; par_fail(P, err); continue; }
        while (__atomic_load_n(&P->pend[slot], __ATOMIC_ACQUIRE) != 0) {     /* the dictionary blocks are all claimed before any id block: this wait is short */
            if (__atomic_load_n(&P->failed, __ATOMIC_RELAXED)) { bad = 1; break; }
            v9_yield();
        }
        if (bad) { snprintf(err, sizeof err, "dictionary could not be decoded"); continue; }
        uint64_t cnt = f->nrows - (uint64_t)b * c->l0.bv; if (cnt > c->l0.bv) cnt = c->l0.bv;
        uint32_t idw = c->l0.isz;
        if (gather(o, P->dicts[slot], c->dn, x.tmp, (int)idw, (int)isz, cnt) != 0) { snprintf(err, sizeof err, "dictionary id out of range"); bad = 1; }
    }
    if (bad) par_fail(P, err);
    free(x.scratch); free(x.tmp);
    return NULL;
}

int v9_read_columns(V9File *f, const uint32_t *cols, uint32_t n, void *const *outs, uint32_t nthreads, char *err, size_t errlen) {
    Par P; memset(&P, 0, sizeof P);
    P.f = f;
    uint64_t total = 0;
    int rc = -1;
    uint32_t nt = 0;
    pthread_t *th = NULL;
    P.cols = (Col **)calloc(n ? n : 1, sizeof(Col *));
    P.outs = (uint8_t **)calloc(n ? n : 1, sizeof(uint8_t *));
    P.dicts = (uint8_t **)calloc(n ? n : 1, sizeof(uint8_t *));
    if (!P.cols || !P.outs || !P.dicts) { errf(err, errlen, "out of memory"); goto done; }
    for (uint32_t i = 0; i < n; i++) {
        if (cols[i] >= f->nc) { errf(err, errlen, "no such column"); goto done; }
        P.cols[i] = &f->cols[cols[i]]; P.outs[i] = (uint8_t *)outs[i];
        if (f->nrows > f->max_bytes / P.cols[i]->isz) { errf(err, errlen, "column exceeds the size limit"); goto done; }
        if (!P.cols[i]->isconst) total += P.cols[i]->l0.nb;
    }
    P.pend = (uint32_t *)calloc(n ? n : 1, sizeof(uint32_t));
    if (!P.pend) { errf(err, errlen, "out of memory"); goto done; }
    for (uint32_t i = 0; i < n; i++) {                        /* a constant column is its single dictionary value (decoded here); the other dictionaries are decoded by the workers */
        Col *c = P.cols[i];
        if (!c->isdict) continue;
        if (c->isconst) {
            if (dict_load(f, &f->ctx, c, &P.dicts[i], 0, err, errlen) != 0) goto done;
            for (uint64_t j = 0; j < f->nrows; j++) memcpy(P.outs[i] + j * c->isz, P.dicts[i], c->isz);
            continue;
        }
        if (c->dn > f->max_bytes / c->isz) { errf(err, errlen, "dictionary exceeds the size limit"); goto done; }
        P.dicts[i] = (uint8_t *)malloc((size_t)c->dn * c->isz + 8);
        if (!P.dicts[i]) { errf(err, errlen, "out of memory"); goto done; }
        P.pend[i] = c->d.nb;
        total += c->d.nb;
    }
    P.tasks = (Task *)malloc((size_t)(total ? total : 1) * sizeof(Task));
    if (!P.tasks) { errf(err, errlen, "out of memory"); goto done; }
    /* order: every dictionary block first, then the plain columns, then the id blocks (by then the dictionaries are done) */
    for (uint32_t i = 0; i < n; i++) if (P.cols[i]->isdict && !P.cols[i]->isconst) for (uint32_t b = 0; b < P.cols[i]->d.nb; b++) P.tasks[P.ntasks++] = (Task){i, b, 1};
    for (uint32_t i = 0; i < n; i++) if (!P.cols[i]->isconst && !P.cols[i]->isdict) for (uint32_t b = 0; b < P.cols[i]->l0.nb; b++) P.tasks[P.ntasks++] = (Task){i, b, 0};
    for (uint32_t i = 0; i < n; i++) if (!P.cols[i]->isconst && P.cols[i]->isdict) for (uint32_t b = 0; b < P.cols[i]->l0.nb; b++) P.tasks[P.ntasks++] = (Task){i, b, 2};
    if (nthreads == 0) nthreads = cpu_threads();
    if (nthreads > P.ntasks) nthreads = (uint32_t)P.ntasks;
    if (nthreads == 0) { rc = 0; goto done; }
    (void)zstd_load(NULL, 0);                                   /* load libzstd once, before any thread needs it */
    pthread_mutex_init(&P.mu, NULL);
    th = (pthread_t *)calloc(nthreads, sizeof(pthread_t));
    if (!th) { errf(err, errlen, "out of memory"); pthread_mutex_destroy(&P.mu); goto done; }
    for (; nt < nthreads; nt++) if (pthread_create(&th[nt], NULL, par_worker, &P) != 0) break;
    if (nt == 0) par_worker(&P), nt = 0;                       /* could not start any thread: do the work here */
    for (uint32_t i = 0; i < nt; i++) pthread_join(th[i], NULL);
    pthread_mutex_destroy(&P.mu);
    if (P.failed) { errf(err, errlen, "%s", P.err); goto done; }
    rc = 0;
done:
    if (P.dicts) for (uint32_t i = 0; i < n; i++) free(P.dicts[i]);
    free(P.cols); free(P.outs); free(P.dicts); free(P.tasks); free(P.pend); free(th);
    return rc;
}

/* ------------------------------------------------------------------ text tables */
/* Checks strings lo..hi-1 of a decompressed string table: offsets, UTF-8, strict byte order (the pair with string lo-1 included). */
static const char *text_check_range(const uint8_t *raw, uint64_t hdr, uint64_t body, uint32_t lo, uint32_t hi) {
    for (uint32_t k = lo; k < hi; k++) {
        uint32_t a = rd32(raw + 4ull * k), b = rd32(raw + 4ull * (k + 1));
        if (b < a || b > body) return "bad string offsets";
        if (!valid_utf8(raw + hdr + a, b - a)) return "string is not UTF-8";
        if (k) {
            uint32_t pa = rd32(raw + 4ull * (k - 1));
            uint64_t l1 = a - pa, l2 = b - a, m = l1 < l2 ? l1 : l2;
            int d = memcmp(raw + hdr + pa, raw + hdr + a, (size_t)m);
            if (d > 0 || (d == 0 && l1 >= l2)) return "strings are not strictly sorted";
        }
    }
    return NULL;
}

typedef struct { const uint8_t *raw; uint64_t hdr, body; uint32_t lo, hi; const char *why; } ChkJob;
static void *chk_worker(void *arg) { ChkJob *j = (ChkJob *)arg; j->why = text_check_range(j->raw, j->hdr, j->body, j->lo, j->hi); return NULL; }

/* Checks a decompressed string table: offsets, UTF-8, strict byte order. Large tables are checked by several threads. */
static int text_check(const uint8_t *raw, uint64_t raw_len, uint32_t count, char *err, size_t errlen) {
    if (raw_len < 4ull * (count + 1ull)) { errf(err, errlen, "string table too short"); return -1; }
    uint64_t hdr = 4ull * (count + 1ull), body = raw_len - hdr;
    if (rd32(raw) != 0 || rd32(raw + 4ull * count) != body) { errf(err, errlen, "bad string offsets"); return -1; }
    uint32_t nt = (raw_len >= (4u << 20) && count >= 4096) ? cpu_threads() : 1;
    if (nt > 1) {
        ChkJob jobs[8]; pthread_t th[8]; int started[8] = {0};
        for (uint32_t t = 0; t < nt; t++) {
            jobs[t] = (ChkJob){raw, hdr, body, (uint32_t)((uint64_t)count * t / nt), (uint32_t)((uint64_t)count * (t + 1) / nt), NULL};
            if (t) started[t] = pthread_create(&th[t], NULL, chk_worker, &jobs[t]) == 0;
        }
        chk_worker(&jobs[0]);
        for (uint32_t t = 1; t < nt; t++) { if (started[t]) pthread_join(th[t], NULL); else chk_worker(&jobs[t]); }
        for (uint32_t t = 0; t < nt; t++) if (jobs[t].why) { errf(err, errlen, "%s", jobs[t].why); return -1; }
        return 0;
    }
    const char *why = text_check_range(raw, hdr, body, 0, count);
    if (why) { errf(err, errlen, "%s", why); return -1; }
    return 0;
}

/* Decodes, checks and caches the string table of a column. The heavy work runs outside the lock, so several columns can be prepared at once. */
static int text_prepare(V9File *f, uint32_t col, char *err, size_t errlen) {
    Col *c = &f->cols[col];
    pthread_mutex_lock(&f->tmu);
    int have = c->tcache != NULL;
    pthread_mutex_unlock(&f->tmu);
    if (have) return 0;
    uint8_t *raw; uint64_t n;
    if (v9_ext_blob(f, col, &raw, &n, err, errlen) != 0) return -1;
    if (text_check(raw, n, c->count, err, errlen) != 0) { free(raw); return -1; }
    pthread_mutex_lock(&f->tmu);
    if (!c->tcache) c->tcache = raw; else free(raw);
    pthread_mutex_unlock(&f->tmu);
    return 0;
}

/* Cached, verified string table of a text column: decoded and checked once per open file; do not free. */
int v9_text_table(V9File *f, uint32_t col, const uint8_t **blob, uint64_t *len, char *err, size_t errlen) {
    *blob = NULL; *len = 0;
    if (col >= f->nc || !f->cols[col].has_ext || f->cols[col].kind != V9_TEXT) { errf(err, errlen, "column has no string table"); return -1; }
    if (text_prepare(f, col, err, errlen) != 0) return -1;
    *blob = f->cols[col].tcache; *len = f->cols[col].raw_len;
    return 0;
}

typedef struct { V9File *f; const uint32_t *cols; uint32_t n, next; int failed; char err[256]; pthread_mutex_t mu; } TabJob;
static void *tab_worker(void *arg) {
    TabJob *J = (TabJob *)arg;
    for (;;) {
        uint32_t k = __atomic_fetch_add(&J->next, 1, __ATOMIC_RELAXED);
        if (k >= J->n || __atomic_load_n(&J->failed, __ATOMIC_RELAXED)) break;
        char err[256]; err[0] = 0;
        if (text_prepare(J->f, J->cols[k], err, sizeof err) != 0) {
            pthread_mutex_lock(&J->mu);
            if (!J->failed) { J->failed = 1; memcpy(J->err, err, sizeof err); }
            pthread_mutex_unlock(&J->mu);
        }
    }
    return NULL;
}

/* Prepares the string tables of several text columns on up to `nthreads` threads (0 = up to 8 CPUs). */
int v9_text_tables(V9File *f, const uint32_t *cols, uint32_t n, uint32_t nthreads, char *err, size_t errlen) {
    for (uint32_t i = 0; i < n; i++)
        if (cols[i] >= f->nc || !f->cols[cols[i]].has_ext || f->cols[cols[i]].kind != V9_TEXT) { errf(err, errlen, "column has no string table"); return -1; }
    if (nthreads == 0) nthreads = cpu_threads();
    if (nthreads > n) nthreads = n;
    TabJob J = {f, cols, n, 0, 0, {0}, PTHREAD_MUTEX_INITIALIZER};
    pthread_t th[8]; uint32_t started = 0;
    if (nthreads > 8) nthreads = 8;
    for (uint32_t t = 1; t < nthreads; t++) if (pthread_create(&th[started], NULL, tab_worker, &J) == 0) started++;
    tab_worker(&J);
    for (uint32_t t = 0; t < started; t++) pthread_join(th[t], NULL);
    if (J.failed) { errf(err, errlen, "%s", J.err); return -1; }
    return 0;
}

/* Binary search of `key` in a text column's string table: 1 found (*idx set), 0 absent, -1 error. */
int v9_text_find(V9File *f, uint32_t col, const uint8_t *key, uint64_t klen, int64_t *idx, char *err, size_t errlen) {
    const uint8_t *raw; uint64_t n;
    if (v9_text_table(f, col, &raw, &n, err, errlen) != 0) return -1;
    uint32_t cnt = f->cols[col].count;
    const uint8_t *body = raw + 4ull * (cnt + 1ull);
    uint64_t lo = 0, hi = cnt;
    while (lo < hi) {
        uint64_t mid = (lo + hi) / 2;
        uint32_t a = rd32(raw + 4 * mid), b = rd32(raw + 4 * (mid + 1));
        uint64_t l = b - a, m = l < klen ? l : klen;
        int d = memcmp(body + a, key, (size_t)m);
        if (d == 0) d = l < klen ? -1 : l > klen;
        if (d < 0) lo = mid + 1; else hi = mid;
    }
    if (lo < cnt) {
        uint32_t a = rd32(raw + 4 * lo), b = rd32(raw + 4 * (lo + 1));
        if (b - a == klen && memcmp(body + a, key, (size_t)klen) == 0) { *idx = (int64_t)lo; return 1; }
    }
    return 0;
}

/* Id of the first string of the table that is >= key (upper = 0) or > key (upper = 1); the number of strings when there is none. */
int v9_text_bound(V9File *f, uint32_t col, const uint8_t *key, uint64_t klen, int upper, uint64_t *idx, char *err, size_t errlen) {
    const uint8_t *raw; uint64_t n;
    if (v9_text_table(f, col, &raw, &n, err, errlen) != 0) return -1;
    uint32_t cnt = f->cols[col].count;
    const uint8_t *body = raw + 4ull * (cnt + 1ull);
    uint64_t lo = 0, hi = cnt;
    while (lo < hi) {
        uint64_t mid = (lo + hi) / 2;
        uint32_t a = rd32(raw + 4 * mid), b = rd32(raw + 4 * (mid + 1));
        uint64_t l = b - a, m = l < klen ? l : klen;
        int d = memcmp(body + a, key, (size_t)m);
        if (d == 0) d = l < klen ? -1 : l > klen;
        if (upper ? d <= 0 : d < 0) lo = mid + 1; else hi = mid;
    }
    *idx = lo;
    return 0;
}

/* ------------------------------------------------------------------ verify */
typedef struct { uint64_t lo, hi; } Span;
static int span_cmp(const void *a, const void *b) { const Span *x = (const Span *)a, *y = (const Span *)b; return x->lo < y->lo ? -1 : x->lo > y->lo; }

static int verify_text(V9File *f, uint32_t ci, char *err, size_t errlen) {
    Col *c = &f->cols[ci];
    uint8_t *raw = NULL;
    const uint8_t *src = f->buf + f->hlen + c->b_off;
    if (!SUMS_OFF && crc32_of(src, c->b_len) != c->b_crc) FAIL("extension blob CRC mismatch");
    if (c->raw_len > f->max_bytes || c->raw_len > (1ull << 32)) FAIL("string table exceeds the size limit");
    if (c->b_len == c->raw_len) { raw = (uint8_t *)malloc((size_t)c->raw_len + 1); if (raw) memcpy(raw, src, (size_t)c->raw_len); }
    else {
        if (zstd_load(err, errlen) != 0) goto fail;
        raw = (uint8_t *)malloc((size_t)c->raw_len);
        if (!raw) FAIL("out of memory");
        if (zdec_table(raw, (size_t)c->raw_len, src, (size_t)c->b_len) != 0) FAIL("corrupt string table");
    }
    if (!raw) FAIL("out of memory");
    if (text_check(raw, c->raw_len, c->count, err, errlen) != 0) goto fail;
    free(raw);
    return 0;
fail:
    free(raw);
    return -1;
}

int v9_verify(V9File *f, char *err, size_t errlen) {
    Ctx *x = &f->ctx;
    int saved = f->flags;
    f->flags &= ~V9_SKIP_CRC;
    uint8_t *buf = NULL, *seen = NULL;
    Span *sp = (Span *)malloc(sizeof(Span) * (9 * (size_t)f->nc + (size_t)f->nospan + 1));
    if (!sp) FAIL("out of memory");
    size_t ns = 0;
    for (uint32_t i = 0; i < f->nc; i++) {
        Col *c = &f->cols[i];
        if (c->has_l0) { sp[ns].lo = c->l0.off; sp[ns++].hi = c->l0.off + c->l0.starts[c->l0.nb]; }
        if (c->has_d) { sp[ns].lo = c->d.off; sp[ns++].hi = c->d.off + c->d.starts[c->d.nb]; }
        if (c->has_ext && c->b_len) { sp[ns].lo = f->hlen + c->b_off; sp[ns++].hi = f->hlen + c->b_off + c->b_len; }
        if (c->f_has) { sp[ns].lo = f->hlen + c->f_off; sp[ns++].hi = f->hlen + c->f_off + c->f_len; }
        if (c->h_has) { sp[ns].lo = f->hlen + c->h_off; sp[ns++].hi = f->hlen + c->h_off + c->h_len; }
        if (c->c_has) { sp[ns].lo = f->hlen + c->c_off; sp[ns++].hi = f->hlen + c->c_off + c->c_len; }
        if (c->k_has) { sp[ns].lo = f->hlen + c->k_off; sp[ns++].hi = f->hlen + c->k_off + c->k_len; }
        if (c->u_has) { sp[ns].lo = f->hlen + c->u_off; sp[ns++].hi = f->hlen + c->u_off + c->u_len; }
    }
    for (uint32_t k = 0; k < f->nospan; k++) { sp[ns].lo = f->ospan[k][0]; sp[ns++].hi = f->ospan[k][1]; }
    qsort(sp, ns, sizeof(Span), span_cmp);
    uint64_t pos = f->hlen;
    for (size_t k = 0; k < ns; k++) {
        if (sp[k].lo < pos) FAIL("overlapping blocks");
        for (uint64_t j = pos; j < sp[k].lo; j++) if (f->buf[j]) FAIL("non-zero padding");
        pos = sp[k].hi;
    }
    for (uint64_t j = pos; j < f->dend; j++) if (f->buf[j]) FAIL("non-zero padding");
    /* One block of every column at a time: memory is one block (at most 512 KiB), the dictionaries and one bit per row for a permutation,
     * whatever the number of rows. */
    uint8_t *is_valid = (uint8_t *)calloc((size_t)f->nc + 1, 1);
    if (!is_valid) FAIL("out of memory");
    for (uint32_t i = 0; i < f->nc; i++) if (f->cols[i].has_ext && f->cols[i].valid != V9_NO_COL) is_valid[f->cols[i].valid] = 1;
    buf = (uint8_t *)malloc(65536 * 8 + 64);
    if (!buf) { free(is_valid); FAIL("out of memory"); }
    for (uint32_t i = 0; i < f->nc; i++) {
        Col *c = &f->cols[i];
        if (c->has_ext && c->kind == V9_TEXT && verify_text(f, i, err, errlen) != 0) { free(is_valid); goto fail; }
        if (c->has_ext && c->kind == V9_PERM) {
            if (f->nrows / 8 > f->max_bytes) { free(is_valid); FAIL("row permutation exceeds the size limit"); }
            seen = (uint8_t *)calloc((size_t)(f->nrows / 8 + 1), 1);
            if (!seen) { free(is_valid); FAIL("out of memory"); }
        }
        uint8_t *dict = NULL;
        if (c->isdict && dict_load(f, x, c, &dict, 1, err, errlen) != 0) { free(is_valid); goto fail; }
        uint64_t isz = c->isz, nblk = c->isconst ? (f->nrows + 8191) / 8192 : c->l0.nb;
        int have_prev = 0; uint64_t prev_id = 0; double prev_d = 0; int64_t prev_i = 0;
        for (uint64_t b = 0; b < nblk; b++) {
            uint64_t cnt, first;
            if (c->isconst) {
                first = b * 8192; cnt = f->nrows - first; if (cnt > 8192) cnt = 8192;
                for (uint64_t j = 0; j < cnt; j++) memcpy(buf + j * isz, dict, isz);
            } else {
                first = b * c->l0.bv; cnt = f->nrows - first; if (cnt > c->l0.bv) cnt = c->l0.bv;
                if (!c->isdict) {
                    if (blk_decode(f, x, &c->l0, (uint32_t)b, buf, err, errlen) != 0) { free(dict); free(is_valid); goto fail; }
                } else {
                    if (blk_decode(f, x, &c->l0, (uint32_t)b, x->tmp, err, errlen) != 0) { free(dict); free(is_valid); goto fail; }
                    if (gather(buf, dict, c->dn, x->tmp, (int)c->l0.isz, (int)isz, cnt) != 0) { errf(err, errlen, "dictionary id out of range"); free(dict); free(is_valid); goto fail; }
                }
            }
            const char *bad = NULL;
            for (uint64_t j = 0; j < cnt && !bad; j++) {
                const uint8_t *p = buf + j * isz;
                if (c->dtype == 8 && (int64_t)rd64(p) < 0) bad = "uint64 value out of range";
                else if (c->has_ext && c->kind == V9_TEXT) {
                    uint64_t id = isz == 1 ? p[0] : isz == 2 ? rd16(p) : rd32(p);
                    if (id >= c->count) bad = "text id out of range";
                } else if (c->has_ext && c->kind == V9_BOOL) { if (p[0] > 1) bad = "bool values must be 0 or 1"; }
                else if (c->has_ext && c->kind == V9_PERM) {
                    uint64_t v = rd32(p);
                    if (v >= f->nrows || (seen[v >> 3] >> (v & 7) & 1)) bad = "row permutation is not a bijection";
                    else seen[v >> 3] |= (uint8_t)(1 << (v & 7));
                }
                if (!bad && is_valid[i] && p[0] > 1) bad = "validity values must be 0 or 1";
            }
            if (!bad && c->sorted) {                        /* values never decrease; no NaN */
                for (uint64_t j = 0; j < cnt && !bad; j++) {
                    int lt;
                    if (c->isdict) {
                        const uint8_t *q = x->tmp + j * c->l0.isz;
                        uint64_t id = c->l0.isz == 1 ? q[0] : c->l0.isz == 2 ? rd16(q) : rd32(q);
                        lt = have_prev && id < prev_id; prev_id = id;
                    } else if (c->isf) {
                        double d = ld_flt(buf + j * isz, c->dtype);
                        lt = d != d || (have_prev && d < prev_d); prev_d = d;
                    } else {
                        int64_t v = ld_int(buf + j * isz, c->dtype);
                        lt = have_prev && v < prev_i; prev_i = v;
                    }
                    have_prev = 1;
                    if (lt) bad = "column is marked sorted but its values decrease";
                }
            }
            if (!bad && c->fmode) {                         /* a filter that excludes a value of its block would hide rows */
                for (uint64_t j = 0; j < cnt; j++) {
                    uint64_t key;
                    if (c->isdict) { const uint8_t *q = x->tmp + j * c->l0.isz; key = c->l0.isz == 1 ? q[0] : c->l0.isz == 2 ? rd16(q) : rd32(q); }
                    else if (c->isf) { double d = ld_flt(buf + j * isz, c->dtype); if (d != d) continue; if (d == 0) d = 0.0; memcpy(&key, &d, 8); }
                    else key = (uint64_t)ld_int(buf + j * isz, c->dtype);
                    if (!filter_has(c, (uint32_t)b, key)) { bad = "block filter excludes a value that the block holds"; break; }
                }
            }
            if (bad) { errf(err, errlen, "%s", bad); free(dict); free(is_valid); goto fail; }
            (void)first;
        }
        free(dict);
        free(seen); seen = NULL;
    }
    free(is_valid);
    free(buf); buf = NULL;
    free(sp); f->flags = saved;
    return 0;
fail:
    free(sp); free(buf); free(seen); f->flags = saved;
    return -1;
}

/* ------------------------------------------------------------------ open from a path */
/* bytes [off, off + len) of an open file into a new heap block (no-mmap mode) */
static uint8_t *read_copy(int fd, uint64_t off, uint64_t len, char *err, size_t errlen) {
    if (len > (uint64_t)SIZE_MAX - 64) { errf(err, errlen, "file too large for this platform"); return NULL; }
    uint8_t *b = (uint8_t *)malloc((size_t)len + 1);
    if (!b) { errf(err, errlen, "out of memory reading %llu bytes", (unsigned long long)len); return NULL; }
    uint64_t got = 0;
    while (got < len) {
        size_t want = (size_t)(len - got > (1u << 30) ? (1u << 30) : len - got);
        int64_t r = v9_pread(fd, b + got, want, off + got);
        if (r <= 0) { errf(err, errlen, r < 0 ? "read failed: %s" : "file is shorter than it was a moment ago%s", r < 0 ? strerror(errno) : ""); free(b); return NULL; }
        got += (uint64_t)r;
    }
    return b;
}

V9File *v9_open_path(const char *path, int flags, char *err, size_t errlen) {
    int fd = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);
    if (fd < 0) { errf(err, errlen, "cannot open %s: %s", path, strerror(errno)); return NULL; }
    V9Stat st;
    if (v9_fstat(fd, &st) != 0 || !V9_ISREG(st.st_mode) || st.st_size <= 0) { close(fd); errf(err, errlen, "not a regular, non-empty file"); return NULL; }
    if (default_no_mmap()) {
        uint8_t *b = read_copy(fd, 0, (uint64_t)st.st_size, err, errlen);
        close(fd);
        if (!b) return NULL;
        V9File *f = v9_open_buf(b, (uint64_t)st.st_size, flags, err, errlen);
        if (!f) { free(b); return NULL; }
        f->heap = b;
        return f;
    }
    void *m = v9_mmap_ro(fd, 0, (size_t)st.st_size);
    close(fd);
    if (!m) { errf(err, errlen, "mmap failed: %s", strerror(errno)); return NULL; }
    V9File *f = v9_open_buf((const uint8_t *)m, (uint64_t)st.st_size, flags, err, errlen);
    if (!f) { v9_munmap(m, (size_t)st.st_size); return NULL; }
    f->map = m; f->map_len = (uint64_t)st.st_size;
    return f;
}

/* A VCL9 image that sits inside a larger file (the container of SPEC section 15): bytes [off, off + len) of `path`; off is a multiple of 8. */
V9File *v9_open_range(const char *path, uint64_t off, uint64_t len, int flags, char *err, size_t errlen) {
    int fd = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);
    if (fd < 0) { errf(err, errlen, "cannot open %s: %s", path, strerror(errno)); return NULL; }
    V9Stat st;
    if (v9_fstat(fd, &st) != 0 || !V9_ISREG(st.st_mode) || off % 8 || len == 0 || off > (uint64_t)st.st_size || len > (uint64_t)st.st_size - off) {
        close(fd); errf(err, errlen, "bad file range"); return NULL;
    }
    if (default_no_mmap()) {
        uint8_t *b = read_copy(fd, off, len, err, errlen);
        close(fd);
        if (!b) return NULL;
        V9File *f = v9_open_buf(b, len, flags, err, errlen);
        if (!f) { free(b); return NULL; }
        f->heap = b;
        return f;
    }
    long pg = v9_pagesize();
    uint64_t base = off - off % (uint64_t)(pg > 0 ? pg : 4096), delta = off - base;
    void *m = v9_mmap_ro(fd, base, (size_t)(len + delta));
    close(fd);
    if (!m) { errf(err, errlen, "mmap failed: %s", strerror(errno)); return NULL; }
    V9File *f = v9_open_buf((const uint8_t *)m + delta, len, flags, err, errlen);
    if (!f) { v9_munmap(m, (size_t)(len + delta)); return NULL; }
    f->map = m; f->map_len = len + delta;
    return f;
}

/* ------------------------------------------------------------------ warm-up */
int v9_warm(V9File *f, int verify, V9WarmStats *st, char *err, size_t errlen) {
    if (verify && f->map) v9_willneed(f->map, f->map_len);
    for (uint32_t i = 0; i < f->nc; i++) {
        Col *c = &f->cols[i];
        if (verify) {
            Stream *ss[2] = {&c->l0, c->isdict ? &c->d : NULL};
            for (int k = 0; k < 2; k++) {
                Stream *S = ss[k];
                if (!S || !S->starts || !S->ok) continue;
                for (uint32_t b = 0; b < S->nb; b++) { if (blk_check(f, S, b, err, errlen) != 0) return -1; if (st) st->blocks++; }
            }
        }
        if (c->isdict) {
            const uint8_t *d;
            if (dict_cached(f, &f->ctx, c, &d, err, errlen) != 0) return -1;
            if (st) st->dicts++;
        }
        if (c->kind == V9_TEXT) {
            const uint8_t *blob; uint64_t n;
            if (v9_text_table(f, i, &blob, &n, err, errlen) != 0) return -1;
            if (st) st->tables++;
        }
    }
    return 0;
}

void v9_share_checks(V9File *dst, const V9File *src) {
    if (dst->nc != src->nc) return;
    for (uint32_t i = 0; i < dst->nc; i++)
        if (dst->cols[i].l0.nb != src->cols[i].l0.nb || dst->cols[i].d.nb != src->cols[i].d.nb) return;
    for (uint32_t i = 0; i < dst->nc; i++) {
        Col *d = &dst->cols[i];
        const Col *s = &src->cols[i];
        if (d->l0.ok != s->l0.ok) { flags_ref(s->l0.ok); flags_unref(d->l0.ok); d->l0.ok = s->l0.ok; }       /* already sharing: nothing to do */
        if (d->d.ok != s->d.ok) { flags_ref(s->d.ok); flags_unref(d->d.ok); d->d.ok = s->d.ok; }
    }
}

/* ------------------------------------------------------------------ fetch over decoded columns */
typedef struct { int never, isf, dt; int64_t ti; double td; int rng; RBounds rb; } DecT;

/* The value of one predicate in the domain of its column; never = nothing can match (same rules as plan_pred). */
static void dec_target(const Col *c, const V9Pred *p, DecT *t) {
    memset(t, 0, sizeof *t);
    t->dt = c->dtype; t->isf = c->isf;
    if (p->op & V9P_RANGE) { t->rng = 1; rng_bounds(c, p, &t->rb); t->never = t->rb.never; return; }
    if (c->isf) {
        double td = p->is_float ? p->d : (double)p->i;
        if (!p->is_float && (int64_t)td != p->i && fabs(td) < 9.2e18) { t->never = 1; return; }
        if (isnan(td)) { t->never = 1; return; }
        if (!flt_exact(c->dtype, td)) { t->never = 1; return; }
        t->td = td;
        return;
    }
    int64_t ti;
    if (p->is_float) {
        if (!(fabs(p->d) < 9.2e18) || p->d != floor(p->d)) { t->never = 1; return; }
        ti = (int64_t)p->d;
    } else ti = p->i;
    int64_t lo, hi;
    switch (c->dtype) {
    case 1: lo = -128; hi = 127; break; case 2: lo = -32768; hi = 32767; break; case 3: lo = INT32_MIN; hi = INT32_MAX; break;
    case 5: lo = 0; hi = 255; break; case 6: lo = 0; hi = 65535; break; case 7: lo = 0; hi = UINT32_MAX; break;
    case 8: lo = 0; hi = INT64_MAX; break; default: lo = INT64_MIN; hi = INT64_MAX;
    }
    if (ti < lo || ti > hi) { t->never = 1; return; }
    t->ti = ti;
}

static inline int dec_eq(const DecT *t, const uint8_t *a, uint64_t j) {
    switch (t->dt) {
    case 1: return (int8_t)a[j] == (int8_t)t->ti;
    case 2: { int16_t v; memcpy(&v, a + 2 * j, 2); return v == (int16_t)t->ti; }
    case 3: { int32_t v; memcpy(&v, a + 4 * j, 4); return v == (int32_t)t->ti; }
    case 4: { int64_t v; memcpy(&v, a + 8 * j, 8); return v == t->ti; }
    case 5: return a[j] == (uint8_t)t->ti;
    case 6: { uint16_t v; memcpy(&v, a + 2 * j, 2); return v == (uint16_t)t->ti; }
    case 7: { uint32_t v; memcpy(&v, a + 4 * j, 4); return v == (uint32_t)t->ti; }
    case 8: { uint64_t v; memcpy(&v, a + 8 * j, 8); return v == (uint64_t)t->ti; }
    case 9: { float v; memcpy(&v, a + 4 * j, 4); return (double)v == t->td; }
    case 11: return h2d(((const uint16_t *)(const void *)a)[j]) == t->td;
    default: { double v; memcpy(&v, a + 8 * j, 8); return v == t->td; }
    }
}

static inline int dec_in_range(const DecT *t, const uint8_t *a, uint64_t j) {
    const RBounds *r = &t->rb;
    if (t->isf) {
        double v = t->dt == 9 ? (double)((const float *)(const void *)a)[j] : t->dt == 11 ? h2d(((const uint16_t *)(const void *)a)[j]) : ((const double *)(const void *)a)[j];
        return (r->lox ? v > r->dlo : v >= r->dlo) && (r->hix ? v < r->dhi : v <= r->dhi);
    }
    int64_t v;
    switch (t->dt) {
    case 1: v = (int8_t)a[j]; break; case 2: v = ((const int16_t *)(const void *)a)[j]; break; case 3: v = ((const int32_t *)(const void *)a)[j]; break;
    case 5: v = a[j]; break; case 6: v = ((const uint16_t *)(const void *)a)[j]; break; case 7: v = ((const uint32_t *)(const void *)a)[j]; break;
    default: v = ((const int64_t *)(const void *)a)[j]; break;
    }
    return v >= r->lo && v <= r->hi;
}

/* Every row of a decoded column that equals the target: the loop is specialised per type so the compiler can vectorise the comparison. */
static void dec_scan(const DecT *t, const uint8_t *a, uint64_t n, RowBuf *rb) {
    if (t->rng) {
#define SR(T) { const T *q = (const T *)(const void *)a; const int64_t lo = t->rb.lo, hi = t->rb.hi; for (uint64_t j = 0; j < n; j++) { int64_t v = (int64_t)q[j]; if (v >= lo && v <= hi) rb_push(rb, j); } } return;
        switch (t->dt) { case 1: SR(int8_t) case 2: SR(int16_t) case 3: SR(int32_t) case 4: SR(int64_t) case 5: SR(uint8_t) case 6: SR(uint16_t) case 7: SR(uint32_t) case 8: SR(int64_t) default: break; }
#undef SR
        for (uint64_t j = 0; j < n; j++) if (dec_in_range(t, a, j)) rb_push(rb, j);
        return;
    }
#define SC(T, V) { T tv = (T)(V); const T *q = (const T *)(const void *)a; for (uint64_t j = 0; j < n; j++) if (q[j] == tv) rb_push(rb, j); } break;
    switch (t->dt) {
    case 1: SC(int8_t, t->ti) case 2: SC(int16_t, t->ti) case 3: SC(int32_t, t->ti) case 4: SC(int64_t, t->ti)
    case 5: SC(uint8_t, t->ti) case 6: SC(uint16_t, t->ti) case 7: SC(uint32_t, t->ti) case 8: SC(uint64_t, t->ti)
    case 9: SC(float, t->td)
    case 11: { const uint16_t *q = (const uint16_t *)(const void *)a; for (uint64_t j = 0; j < n; j++) if (h2d(q[j]) == t->td) rb_push(rb, j); } break;
    default: SC(double, t->td)
    }
#undef SC
}

int v9_fetch_dec(V9File *f, const V9Pred *preds, uint32_t n, const uint8_t *const *dec, uint64_t **rows, uint64_t *count, char *err, size_t errlen) {
    *rows = NULL; *count = 0;
    if (n == 0) { errf(err, errlen, "no predicate"); return -1; }
    DecT *t = (DecT *)calloc(n, sizeof *t);
    if (!t) { errf(err, errlen, "out of memory"); return -1; }
    int rc = -1, never = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (preds[i].col >= f->nc || !dec[i]) { errf(err, errlen, "no such column"); goto out; }
        dec_target(&f->cols[preds[i].col], &preds[i], &t[i]);
        never |= t[i].never;
    }
    if (never) { rc = 0; goto out; }
    RowBuf rb = {0};
    dec_scan(&t[0], dec[0], f->nrows, &rb);
    for (uint32_t i = 1; i < n && !rb.oom; i++) {
        uint64_t w = 0;
        for (uint64_t k = 0; k < rb.n; k++) if (t[i].rng ? dec_in_range(&t[i], dec[i], rb.p[k]) : dec_eq(&t[i], dec[i], rb.p[k])) rb.p[w++] = rb.p[k];
        rb.n = w;
    }
    if (rb.oom) { free(rb.p); errf(err, errlen, "out of memory"); goto out; }
    if (rb.n == 0) free(rb.p); else { *rows = rb.p; *count = rb.n; }
    rc = 0;
out:
    free(t);
    return rc;
}
