/* core/base.c: the ground the rest stands on: SHA-256, loading libzstd, limits for files from others, arrays, buffers, hashes, options. Part of vcol.c, which includes it. */

/* VCL9 reader. See SPEC.md. Every size and offset read from the file is validated before it is used. */

#if defined(__SSE2__) || (defined(_MSC_VER) && (defined(_M_X64) || _M_IX86_FP >= 2))
#include <emmintrin.h>
#endif
#ifdef VCOL_STATIC_ZSTD                          /* Windows wheels: libzstd is linked in (there is no system copy to load) */
#include <zstd.h>
#endif

#ifdef VCOL_FUZZ_SKIP_CRC
#define SUMS_OFF 1       /* fuzz builds only: let mutated bytes reach the decoders */
#else
#define SUMS_OFF 0
#endif


static inline void errf(char *err, size_t n, const char *fmt, ...) {
    if (!err || !n) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

static inline uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
/* little-endian hosts only: the format is little-endian and values are copied as they are */

/* ------------------------------------------------------------------ SHA-256 */
typedef struct { uint32_t h[8]; uint8_t buf[64]; uint64_t len; size_t fill; EVP_MD_CTX *big; } Sha;      /* big: libcrypto's, which uses what the processor has */
static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static inline void sha_block(Sha *s, const uint8_t *p) {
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
static inline void sha_init(Sha *s) {
    static const uint32_t i0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, i0, sizeof i0); s->len = 0; s->fill = 0; s->big = NULL;
}
/* OpenSSL's, twice as fast at any size; ends with sha_final, also after an error */
static inline void sha_init_big(Sha *s) {
    sha_init(s);
    s->big = EVP_MD_CTX_new();
    if (s->big && EVP_DigestInit_ex(s->big, EVP_sha256(), NULL) != 1) { EVP_MD_CTX_free(s->big); s->big = NULL; }
}
static inline void sha_update(Sha *s, const uint8_t *p, uint64_t n) {
    if (s->big) { if (n) EVP_DigestUpdate(s->big, p, (size_t)n); return; }
    s->len += n;
    while (n) {
        size_t take = 64 - s->fill; if (take > n) take = (size_t)n;
        memcpy(s->buf + s->fill, p, take); s->fill += take; p += take; n -= take;
        if (s->fill == 64) { sha_block(s, s->buf); s->fill = 0; }
    }
}
static inline void sha_final(Sha *s, uint8_t out[32]) {
    if (s->big) { if (EVP_DigestFinal_ex(s->big, out, NULL) != 1) memset(out, 0, 32); EVP_MD_CTX_free(s->big); s->big = NULL; return; }
    uint64_t bits = s->len * 8; uint8_t pad = 0x80;
    sha_update(s, &pad, 1);
    pad = 0;
    while (s->fill != 56) sha_update(s, &pad, 1);
    uint8_t lb[8]; for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_update(s, lb, 8);
    for (int i = 0; i < 8; i++) { out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16); out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i]; }
}
static inline void sha256(const uint8_t *p, uint64_t n, uint8_t out[32]) { Sha s; sha_init_big(&s); sha_update(&s, p, n); sha_final(&s, out); }

/* The digests of a version 6 image are a tree (SPEC.md 19.2.1), so that every byte is hashed once and by any number of threads. A first byte keeps the kinds apart:
 * a leaf (bytes of the file), a partition (over its leaves), all data (over the programs' leaf and the digest of the master table) */
enum { SHA_LEAF = 0, SHA_PART = 1, SHA_DATA = 2 };
static inline void sha_tag(uint8_t tag, const uint8_t *p, uint64_t n, uint8_t out[32]) { Sha s; sha_init_big(&s); sha_update(&s, &tag, 1); sha_update(&s, p, n); sha_final(&s, out); }
typedef struct { const uint8_t *b; uint64_t len, blobs, table, node, chunks; unsigned ow, su, s; } DigBlock;      /* a block; node: bytes of a full node of its chunk table */
static inline uint64_t dig_groups(uint64_t chunks, unsigned s) { return (chunks + (1ull << s) - 1) >> s; }
/* where leaf k begins, k = the number of leaves: the end. From the block's own chunk table, which nobody has checked yet: UINT64_MAX when it points outside */
static inline uint64_t dig_at(const DigBlock *t, uint64_t k) {
    const uint64_t q = k ? (k - 1) << t->s : 0;
    if (!k) return 0;
    if (q >= t->chunks) return t->len;
    const uint8_t *nd = t->b + t->table + (q >> 8) * t->node;
    uint64_t base, v = 0;
    memcpy(&base, nd, 8);
    if (q & 255) memcpy(&v, nd + 8 + ((q & 255) - 1) * (uint64_t)t->ow, t->ow);
    v <<= t->su;
    return base > t->len - t->blobs || v > t->len - t->blobs - base ? UINT64_MAX : t->blobs + base + v;
}
static inline int dig_leaf(const DigBlock *t, uint64_t k, uint8_t out[32]) {
    const uint64_t a = dig_at(t, k), z = dig_at(t, k + 1);
    if (z > t->len || a > z) return -1;
    sha_tag(SHA_LEAF, t->b + a, z - a, out);
    return 0;
}
static inline int dig_part(const DigBlock *t, uint8_t out[32]) {
    const uint64_t n = 1 + dig_groups(t->chunks, t->s);
    uint8_t tag = SHA_PART, h[32];
    int bad = 0;
    Sha s; sha_init_big(&s); sha_update(&s, &tag, 1);
    for (uint64_t k = 0; k < n && !bad; k++) { bad = dig_leaf(t, k, h); if (!bad) sha_update(&s, h, 32); }
    sha_final(&s, out);
    return bad ? -1 : 0;
}
static inline void dig_data(const uint8_t *programs, uint64_t n, const uint8_t master[32], uint8_t out[32]) {
    uint8_t two[64];
    sha_tag(SHA_LEAF, programs, n, two); memcpy(two + 32, master, 32);
    sha_tag(SHA_DATA, two, 64, out);
}

static inline uint32_t crc32_of(const uint8_t *p, uint64_t n) {
    return v5_crc(0, p, n);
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
static inline void zstd_init(void) {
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
static inline int zstd_load(char *err, size_t errlen) {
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
static int g_no_mmap, g_untrusted;
static pthread_once_t env_once = PTHREAD_ONCE_INIT;
static inline void env_init(void) {
    const char *e = sys_env("VCOL_LIMIT_MB");
    if (e && *e) { char *end; unsigned long long mb = strtoull(e, &end, 10); if (*end == 0 && mb > 0 && mb < (1ull << 40)) v9_atomic_store_u64(&g_limit, (uint64_t)(mb << 20)); }
    e = sys_env("VCOL_NO_MMAP");
    if (e && *e && *e != '0') v9_atomic_store_i32(&g_no_mmap, 1);
    e = sys_env("VCOL_UNTRUSTED");
    if (e && *e && *e != '0') {
        v9_atomic_store_i32(&g_untrusted, 1); v9_atomic_store_i32(&g_no_mmap, 1);
        if (v9_atomic_load_u64(&g_limit) > 256ull << 20) v9_atomic_store_u64(&g_limit, 256ull << 20);
    }
}
static inline uint64_t default_limit(void) { pthread_once(&env_once, env_init); return v9_atomic_load_u64(&g_limit); }
static inline int default_no_mmap(void) { pthread_once(&env_once, env_init); return v9_atomic_load_i32(&g_no_mmap); }
void v9_set_default_limit(uint64_t max_column_bytes) { pthread_once(&env_once, env_init); v9_atomic_store_u64(&g_limit, max_column_bytes ? max_column_bytes : (1ull << 32)); }
uint64_t v9_get_default_limit(void) { return default_limit(); }
void v9_set_no_mmap(int on) { pthread_once(&env_once, env_init); v9_atomic_store_i32(&g_no_mmap, on != 0); }
int v9_get_no_mmap(void) { return default_no_mmap(); }
void v9_set_untrusted(int on) {
    pthread_once(&env_once, env_init);
    if (on) { v9_atomic_store_u64(&g_limit, 256ull << 20); v9_atomic_store_i32(&g_no_mmap, 1); }
    v9_atomic_store_i32(&g_untrusted, on != 0);
}
int v9_get_untrusted(void) { pthread_once(&env_once, env_init); return v9_atomic_load_i32(&g_untrusted); }

/* Small pieces of the version 5 writer: arrays, buffers, threads, hashes, options. See w5.h. */

void *w5_alloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) { fputs("vcol writer: out of memory\n", stderr); abort(); }
    return p;
}
void *w5_zalloc(size_t n) {
    void *p = calloc(1, n ? n : 1);
    if (!p) { fputs("vcol writer: out of memory\n", stderr); abort(); }
    return p;
}
void *w5_realloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) { fputs("vcol writer: out of memory\n", stderr); abort(); }
    return q;
}

/* ---- arrays */
W5A w5a(const void *p, uint64_t n, int w, char k) { W5A x = {(uint8_t *)p, n, (uint8_t)w, k, NULL}; return x; }
W5A w5a_new(uint64_t n, int w, char k) { W5A x = {NULL, n, (uint8_t)w, k, NULL}; x.p = x.own = (uint8_t *)w5_zalloc(n * w + 8); return x; }
W5A w5a_copy(W5A x) { W5A y = w5a_new(x.n, x.w, x.k); if (x.n) memcpy(y.p, x.p, x.n * x.w); return y; }
void w5a_free(W5A *x) { free(x->own); x->own = NULL; x->p = NULL; x->n = 0; }
static inline __attribute__((always_inline)) uint64_t a_u(W5A x, uint64_t k) {
    const uint8_t *p = x.p + k * x.w;
    switch (x.w) {
    case 1: return p[0];
    case 2: { uint16_t v; memcpy(&v, p, 2); return v; }
    case 4: { uint32_t v; memcpy(&v, p, 4); return v; }
    default: { uint64_t v; memcpy(&v, p, 8); return v; }
    }
}
uint64_t w5a_u(W5A x, uint64_t k) { return a_u(x, k); }
int64_t w5a_i(W5A x, uint64_t k) {
    uint64_t v = a_u(x, k);
    if (x.k == 'u') return (int64_t)v;
    switch (x.w) { case 1: return (int8_t)v; case 2: return (int16_t)v; case 4: return (int32_t)v; default: return (int64_t)v; }
}
double w5a_f(W5A x, uint64_t k) {
    if (x.k == 'f') {
        if (x.w == 8) { double d; memcpy(&d, x.p + 8 * k, 8); return d; }
        if (x.w == 4) { float f; memcpy(&f, x.p + 4 * k, 4); return f; }
        _Float16 h; memcpy(&h, x.p + 2 * k, 2);
        return (double)h;
    }
    return x.k == 'u' ? (double)w5a_u(x, k) : (double)w5a_i(x, k);
}
void w5a_set(W5A x, uint64_t k, uint64_t v) {
    uint8_t *p = x.p + k * x.w;
    switch (x.w) {
    case 1: p[0] = (uint8_t)v; break;
    case 2: { uint16_t u = (uint16_t)v; memcpy(p, &u, 2); break; }
    case 4: { uint32_t u = (uint32_t)v; memcpy(p, &u, 4); break; }
    default: memcpy(p, &v, 8);
    }
}
W5A w5a_cast(W5A x, int w, char k) {
    W5A y = w5a_new(x.n, w, k);
    if (x.w == w) { memcpy(y.p, x.p, x.n * w); return y; }
    for (uint64_t i = 0; i < x.n; i++) w5a_set(y, i, (uint64_t)w5a_i(x, i));
    return y;
}

int w5_digits(uint64_t n, int most) {
    if (n < 256) return 1;
    if (n < 65536) return 2;
    if (n < 1ull << 32 || most == 4) return 4;
    return 8;
}

/* ---- buffers */
void w5buf_put(W5Buf *b, const void *p, uint64_t n) {
    if (b->n + n > b->cap) {
        b->cap = (b->n + n) * 2 + 64;
        b->p = (uint8_t *)w5_realloc(b->p, b->cap);
    }
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
}
void w5buf_u8(W5Buf *b, uint8_t v) { w5buf_put(b, &v, 1); }
void w5buf_u16(W5Buf *b, uint16_t v) { w5buf_put(b, &v, 2); }
void w5buf_u32(W5Buf *b, uint32_t v) { w5buf_put(b, &v, 4); }
void w5buf_u64(W5Buf *b, uint64_t v) { w5buf_put(b, &v, 8); }
void w5buf_pad(W5Buf *b, uint64_t a) { static const uint8_t z[64] = {0}; while (b->n % a) w5buf_put(b, z, (a - b->n % a) > 64 ? 64 : a - b->n % a); }
void w5buf_free(W5Buf *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

/* ---- a fast 128 bit hash for remembering arrays (not for the file) */
static inline uint64_t wu_rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline uint64_t wu_mix(uint64_t a, uint64_t b) { __uint128_t r = (__uint128_t)a * b; return (uint64_t)r ^ (uint64_t)(r >> 64); }
void w5_hash128(const uint8_t *p, uint64_t n, uint64_t out[2]) {
    const uint64_t s0 = 0xa0761d6478bd642full, s1 = 0xe7037ed1a0b428dbull, s2 = 0x8ebc6af09c88c6e3ull, s3 = 0x589965cc75374cc3ull;
    uint64_t a = s0 ^ n, b = s1 + n, c = s2, d = s3 ^ (n << 1);
    uint64_t i = 0;
    for (; i + 32 <= n; i += 32) {
        a = wu_mix(wu_rd64(p + i) ^ s1, wu_rd64(p + i + 8) ^ a);
        b = wu_mix(wu_rd64(p + i + 16) ^ s2, wu_rd64(p + i + 24) ^ b);
        c = wu_mix(wu_rd64(p + i) ^ s3, wu_rd64(p + i + 16) ^ c);
        d = wu_mix(wu_rd64(p + i + 8) ^ s0, wu_rd64(p + i + 24) ^ d);
    }
    uint8_t tail[32] = {0};
    memcpy(tail, p + i, n - i);
    a = wu_mix(wu_rd64(tail) ^ s1, wu_rd64(tail + 8) ^ a);
    b = wu_mix(wu_rd64(tail + 16) ^ s2, wu_rd64(tail + 24) ^ b);
    c = wu_mix(wu_rd64(tail) ^ s3, wu_rd64(tail + 16) ^ c ^ (n - i));
    d = wu_mix(wu_rd64(tail + 8) ^ s0, wu_rd64(tail + 24) ^ d);
    out[0] = wu_mix(a ^ s3, b ^ c);
    out[1] = wu_mix(c ^ s1, d ^ a ^ out[0]);
}

/* ---- BLAKE2b (RFC 7693), for the key index of documents */
static const uint64_t B2IV[8] = {0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
                                 0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};
static const uint8_t B2S[12][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4}, {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13}, {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11}, {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5}, {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3}};
#define ROTR(x, n) (((x) >> (n)) | ((x) << (64 - (n))))
static inline void b2_compress(uint64_t h[8], const uint8_t blk[128], uint64_t t, int last) {
    uint64_t v[16], m[16];
    for (int i = 0; i < 16; i++) m[i] = wu_rd64(blk + 8 * i);
    for (int i = 0; i < 8; i++) { v[i] = h[i]; v[i + 8] = B2IV[i]; }
    v[12] ^= t;
    if (last) v[14] = ~v[14];
#define G(a, b, c, d, x, y) do { v[a] += v[b] + x; v[d] = ROTR(v[d] ^ v[a], 32); v[c] += v[d]; v[b] = ROTR(v[b] ^ v[c], 24); \
                                 v[a] += v[b] + y; v[d] = ROTR(v[d] ^ v[a], 16); v[c] += v[d]; v[b] = ROTR(v[b] ^ v[c], 63); } while (0)
    for (int r = 0; r < 12; r++) {
        const uint8_t *s = B2S[r];
        G(0, 4, 8, 12, m[s[0]], m[s[1]]); G(1, 5, 9, 13, m[s[2]], m[s[3]]); G(2, 6, 10, 14, m[s[4]], m[s[5]]); G(3, 7, 11, 15, m[s[6]], m[s[7]]);
        G(0, 5, 10, 15, m[s[8]], m[s[9]]); G(1, 6, 11, 12, m[s[10]], m[s[11]]); G(2, 7, 8, 13, m[s[12]], m[s[13]]); G(3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
#undef G
    for (int i = 0; i < 8; i++) h[i] ^= v[i] ^ v[i + 8];
}
void w5_blake2b(uint8_t *out, size_t outlen, const uint8_t *key, size_t keylen, const uint8_t *in, size_t inlen) {
    uint64_t h[8];
    uint8_t blk[128];
    memcpy(h, B2IV, sizeof h);
    h[0] ^= 0x01010000ull ^ (keylen << 8) ^ outlen;
    uint64_t t = 0;
    size_t fill = 0;
    if (keylen) { memset(blk, 0, 128); memcpy(blk, key, keylen); fill = 128; }
    for (size_t i = 0; i < inlen; i++) {
        if (fill == 128) { t += 128; b2_compress(h, blk, t, 0); fill = 0; }
        blk[fill++] = in[i];
    }
    t += fill;
    memset(blk + fill, 0, 128 - fill);
    b2_compress(h, blk, t, 1);
    uint8_t full[64];
    memcpy(full, h, 64);
    memcpy(out, full, outlen);
}

/* ---- long work: whoever started it can be told how far it is and can have it ended. It belongs to the thread that does the work; without it nothing is told */
typedef struct V9Part V9Part;
typedef struct { const volatile int *stop; void (*tell)(void *ctx, uint64_t done, uint64_t total); void *ctx; void (*see)(void *ctx, const char *step, uint64_t done, uint64_t total); V9Part *in; } V9Work;      /* rows; total 0: not known. see: is told of every step (vcol_progress) */
static V9_THREAD_LOCAL V9Work *v9_work;
static int v9_step(uint64_t done, uint64_t total) { V9Work *w = v9_work; if (!w) return 0; if (w->tell) w->tell(w->ctx, done, total); if (w->see && total && !w->in) w->see(w->ctx, "working", done, total); return v9_told(w->stop); }      /* 1: end it */
/* a step that several threads do together. All of them add what they have done, but only the thread that began it tells: nobody is called from two threads. A step inside a step is part of it.
 * Where nobody looks nothing is counted */
struct V9Part { V9Work *w; const char *step; uint64_t total, done; V9Part *up; uint64_t base, room; };      /* room: so much of it is what the next step inside of it does; up, base: of such a step, whose it is and where it began there */
static void v9_part_begin(V9Part *p, const char *step, uint64_t total) {
    V9Work *w = v9_work;
    memset(p, 0, sizeof *p);
    if (!w || !w->see || !total || (w->in && !w->in->room)) return;
    p->w = w; p->step = step; p->total = total; p->up = w->in; w->in = p;
    if (p->up) { p->base = __atomic_load_n(&p->up->done, __ATOMIC_RELAXED); return; }
    w->see(w->ctx, step, 0, total);
}
static V9Part *v9_part_here(void) { return v9_work ? v9_work->in : NULL; }      /* the one that this thread began */
static void v9_part_told(V9Part *p) {                                /* only the thread that began it */
    for (; p->up; p = p->up) {                                       /* what is done of the inner one is done of the outer one */
        const uint64_t d = __atomic_load_n(&p->done, __ATOMIC_RELAXED), at = p->base + (uint64_t)((double)(d < p->total ? d : p->total) / (double)p->total * (double)p->up->room);
        if (__atomic_load_n(&p->up->done, __ATOMIC_RELAXED) < at) __atomic_store_n(&p->up->done, at, __ATOMIC_RELAXED);
    }
    const uint64_t d = __atomic_load_n(&p->done, __ATOMIC_RELAXED);
    p->w->see(p->w->ctx, p->step, d < p->total ? d : p->total, p->total);
}
static void v9_part_add(V9Part *p, uint64_t n) {
    if (!p || !p->w) return;
    __atomic_add_fetch(&p->done, n, __ATOMIC_RELAXED);
    if (v9_work == p->w) v9_part_told(p);
}
static void v9_part_to(V9Part *p, uint64_t n) { if (p->w) { const uint64_t d = __atomic_load_n(&p->done, __ATOMIC_RELAXED); if (d < n) v9_part_add(p, n - d); } }      /* at least so far */
static void v9_part_back(V9Part *p, uint64_t n) { if (p && p->w) __atomic_sub_fetch(&p->done, n, __ATOMIC_RELAXED); }      /* it is done once more */
static void v9_part_room(V9Part *p, uint64_t n) { if (p->w) p->room = n; }      /* the next step that begins here is n of it, 0: steps in it tell nothing */
static void v9_part_end(V9Part *p) { if (p->w && p->up) { V9Part *u = p->up; const uint64_t at = p->base + u->room; p->w->in = u; p->w = NULL; u->room = 0; v9_part_to(u, at); return; } if (p->w) { if (__atomic_load_n(&p->done, __ATOMIC_RELAXED)) v9_part_told(p); p->w->in = NULL; p->w->see(p->w->ctx, NULL, 0, 0); p->w = NULL; } }      /* what other threads did last is told as well. No step: this one has ended, well or not */
/* what one thread does of a step, `all` of its total, in stages that take so many percent of it each and may be cut into jobs */
typedef struct { V9Part *p; uint64_t all, given, of; } V9Share;      /* of: the work of it that v9_share_some counts */
static V9_THREAD_LOCAL V9Share *v9_share;                              /* the next image that this thread writes is this share */
static void v9_share_add(V9Share *s, uint64_t percent, uint64_t jobs) {      /* one job of a stage is done */
    if (!s->p || !s->p->w || !jobs) return;
    const uint64_t n = s->all * percent / 100 / jobs;
    if (__atomic_fetch_add(&s->given, n, __ATOMIC_RELAXED) + n <= s->all) v9_part_add(s->p, n); else __atomic_sub_fetch(&s->given, n, __ATOMIC_RELAXED);      /* one image may be made twice, its share is one */
}
static V9_THREAD_LOCAL V9Share *v9_inner;                              /* what the packers of this thread work for */
static void v9_share_some(V9Share *s, uint64_t n) {                   /* n more of its work */
    if (!s || !s->p || !s->p->w || !s->of) return;
    const uint64_t m = (uint64_t)((double)n * (double)s->all / (double)s->of);
    if (__atomic_fetch_add(&s->given, m, __ATOMIC_RELAXED) + m <= s->all) v9_part_add(s->p, m); else __atomic_sub_fetch(&s->given, m, __ATOMIC_RELAXED);
}
static void v9_share_end(V9Share *s) { const uint64_t n = __atomic_load_n(&s->given, __ATOMIC_RELAXED); if (n < s->all) v9_part_add(s->p, s->all - n); }
static V9_THREAD_LOCAL V9Work v9_seen;
void vcol_progress(void (*see)(void *ctx, const char *step, uint64_t done, uint64_t total), void *ctx) {
    static const volatile int go_on = 0;
    if (!see) { if (v9_work == &v9_seen) v9_work = NULL; return; }
    v9_seen = (V9Work){.stop = &go_on, .ctx = ctx, .see = see};
    v9_work = &v9_seen;
}

/* ---- which commit this will be: told on the thread that commits, right before the bytes are written that make it count (db/db.c), so that it can be looked up after a crash (vd_became).
 * at: its record in the WAL; 0: a trailer of the file. again: the one before it once more, moved from the WAL into the file. c NULL: something else was written that cannot be looked up */
typedef struct { uint64_t gen, salt, txn, at, ino; uint32_t crc; int again; } V9Commit;
static V9_THREAD_LOCAL struct { void (*f)(void *ctx, const char *file, const V9Commit *c); void *ctx; const char *file; int again; } v9_heed;      /* file, again: for vr_write */

/* ---- options */
const double W5_NS[256] = {[V5_ZSTD] = 1.0, [V5_ANS] = 5.5, [V5_MARKOV] = 6.5, [V5_PLANES] = .4, [V5_DELTA] = .5, [V5_ADD] = .1, [V5_DICT] = .3, [V5_BITS] = .25,
                           [V5_RUNS] = .4, [V5_PREDICT] = 1.0, [V5_SCALE] = .3, [V5_GSRVQ] = 10.0, [V5_HUFFMAN] = 1.3, [V5_RANGE] = 31.0, [V5_COPY] = .5,
                           [V5_SPARSE] = .3, [V5_PATCH] = .15, [V5_PATCHIN] = .2, [V5_JOIN] = .1, [V5_MOTION] = .5, [V5_TOKENS] = 1.0, [V5_ATOMS] = 2.0,
                           [V5_WAVE] = 8.0, [V5_SIZES] = 14.0, [V5_FILTER] = 5.5, [V5_GREEN] = .4, [V5_TIMES] = .2, [V5_FIRST] = .5, [V5_RADIX] = 1.0, [V5_LZMA] = 8.0, [V5_TEXT] = 2000.0};

int w5_late(const W5Opt *o) { return o->deadline > 0 && mono_now() >= o->deadline; }
void w5_options(W5Opt *o, int level, double read_speed, int optimize, uint64_t chunk_bytes, int threads, int vocabulary) {
    memset(o, 0, sizeof *o);
    o->words = vocabulary < 0 ? optimize != 0 : vocabulary != 0;
    o->exact = optimize == 2;
    o->optimize = optimize ? 1 : 0;
    o->level = level;
    o->read_ns = 1000.0 / read_speed;
    o->ns_byte = o->optimize ? 2000 > 10 * o->read_ns ? 2000 : 10 * o->read_ns : o->read_ns;      /* for the smallest size a byte less may cost 2 us of reading, but not any time at all */
    o->cut = chunk_bytes != 0;
    o->chunk_bytes = chunk_bytes ? chunk_bytes : (o->optimize ? 1u << 20 : 1u << 18);
    o->threads = threads_for(threads);
    o->lw = 2;
    o->depth = o->optimize ? 3 : 1;
    o->sample = o->optimize ? 1u << 16 : 1u << 14;
}
#undef ROTR
#undef G
