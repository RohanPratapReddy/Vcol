/* codec/tensor.c: the tensor codec, GS-RVQ-T. Part of vcol.c, which includes it. */

/*
 * gs_rvq_t.c — Complete C11 backend for GS-RVQ-T tensor/matrix/vector storage.
 * Compile: ./build.sh  (gcc -std=c11 -O3 -Wall -Wextra -Werror -shared -fPIC ... -lzstd -lm)
 */

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define GSRVT_QNAN_F32_BITS 0x7FC00000u
#define GSRVT_QNAN_F64_BITS 0x7FF8000000000000ULL
#define GSRVT_MAX_SUB_TERMS 16
#define GSRVT_MAX_EXC_VALS  16777216u

/* =========================================================================
 * Timing, Aligned Allocation, Endianness & CRC32C
 * ========================================================================= */

static inline double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
}

static inline void *xaligned_calloc(size_t align, size_t nbytes) {
    return v9_aligned_calloc(align, nbytes);
}

static inline uint16_t rd_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t rd_u64_le(const uint8_t *p) {
    return (uint64_t)rd_u32_le(p) | ((uint64_t)rd_u32_le(p + 4) << 32);
}
static inline void wr_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}
static inline void wr_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
static inline void wr_u64_le(uint8_t *p, uint64_t v) {
    wr_u32_le(p, (uint32_t)(v & 0xFFFFFFFFu));
    wr_u32_le(p + 4, (uint32_t)(v >> 32));
}

static inline uint32_t crc32c_compute(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0x82F63B78u & mask);
        }
    }
    return ~crc;
}

static inline uint64_t mix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static inline uint64_t hash_bytes64(const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 0xCBF29CE484222325ULL ^ (uint64_t)n;
    size_t i = 0;
    while (i + 8 <= n) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = mix64(h ^ w);
        i += 8;
    }
    while (i < n) {
        h ^= (uint64_t)p[i++];
        h *= 0x100000001B3ULL;
    }
    return mix64(h);
}

static inline int mul_overflow_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a != 0 && b > UINT64_MAX / a) return 1;
    *out = a * b;
    return 0;
}

/* =========================================================================
 * Dynamic Byte Buffer & Bounds-Checked Cursor + ULEB128
 * ========================================================================= */

typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
    int      err;
} Buf;

static inline void buf_free(Buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->err = 0;
}

static inline int buf_reserve(Buf *b, size_t add) {
    if (b->err) return b->err;
    if (add > SIZE_MAX - b->len) { b->err = GSRVT_ERR_OVERFLOW; return b->err; }
    size_t need = b->len + add;
    if (need <= b->cap) return GSRVT_OK;
    size_t ncap = b->cap ? b->cap : 64;
    while (ncap < need) {
        if (ncap > SIZE_MAX / 2) { ncap = need; break; }
        ncap *= 2;
    }
    uint8_t *nd = (uint8_t *)realloc(b->data, ncap);
    if (!nd) { b->err = GSRVT_ERR_MEM; return b->err; }
    b->data = nd;
    b->cap = ncap;
    return GSRVT_OK;
}

static inline int buf_put(Buf *b, const void *src, size_t n) {
    if (n == 0) return b->err ? b->err : GSRVT_OK;
    if (buf_reserve(b, n) != GSRVT_OK) return b->err;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return GSRVT_OK;
}
static inline int buf_u8(Buf *b, uint8_t v) { return buf_put(b, &v, 1); }
static inline int buf_u16(Buf *b, uint16_t v) { uint8_t t[2]; wr_u16_le(t, v); return buf_put(b, t, 2); }
static inline int buf_u32(Buf *b, uint32_t v) { uint8_t t[4]; wr_u32_le(t, v); return buf_put(b, t, 4); }
static inline int buf_u64(Buf *b, uint64_t v) { uint8_t t[8]; wr_u64_le(t, v); return buf_put(b, t, 8); }
static inline int buf_f32(Buf *b, float v) { uint32_t u; memcpy(&u, &v, 4); return buf_u32(b, u); }

static inline int buf_uleb(Buf *b, uint64_t v) {
    uint8_t tmp[10];
    size_t k = 0;
    do {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if (v != 0) byte |= 0x80u;
        tmp[k++] = byte;
    } while (v != 0);
    return buf_put(b, tmp, k);
}

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
} Cur;

static inline int cur_read(Cur *c, void *dst, size_t n) {
    if (n > c->len - c->pos) return GSRVT_ERR_CORRUPT;
    if (n > 0) memcpy(dst, c->data + c->pos, n);
    c->pos += n;
    return GSRVT_OK;
}
static inline int cur_u8(Cur *c, uint8_t *out) {
    if (c->pos >= c->len) return GSRVT_ERR_CORRUPT;
    *out = c->data[c->pos++];
    return GSRVT_OK;
}
static inline int cur_u16(Cur *c, uint16_t *out) {
    uint8_t t[2];
    int rc = cur_read(c, t, 2);
    if (rc == GSRVT_OK) *out = rd_u16_le(t);
    return rc;
}
static inline int cur_u32(Cur *c, uint32_t *out) {
    uint8_t t[4];
    int rc = cur_read(c, t, 4);
    if (rc == GSRVT_OK) *out = rd_u32_le(t);
    return rc;
}
static inline int cur_u64(Cur *c, uint64_t *out) {
    uint8_t t[8];
    int rc = cur_read(c, t, 8);
    if (rc == GSRVT_OK) *out = rd_u64_le(t);
    return rc;
}
static inline int cur_f32(Cur *c, float *out) {
    uint32_t u;
    int rc = cur_u32(c, &u);
    if (rc == GSRVT_OK) memcpy(out, &u, 4);
    return rc;
}
static inline int cur_uleb(Cur *c, uint64_t *out) {
    uint64_t val = 0;
    unsigned shift = 0;
    for (;;) {
        uint8_t byte;
        if (cur_u8(c, &byte) != GSRVT_OK) return GSRVT_ERR_CORRUPT;
        if (shift >= 64 || (shift == 63 && (byte & 0x7Fu) > 1u)) {
            return GSRVT_ERR_OVERFLOW;
        }
        val |= ((uint64_t)(byte & 0x7Fu)) << shift;
        if ((byte & 0x80u) == 0) {
            *out = val;
            return GSRVT_OK;
        }
        shift += 7;
    }
}

/* =========================================================================
 * IEEE-754 f16/bf16 Conversions & Order-Preserving Float Bijection
 * ========================================================================= */

static inline float f16_to_f32(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31;
    uint32_t e = (h >> 10) & 0x1Fu;
    uint32_t m = h & 0x3FFu;
    uint32_t u;
    if (e == 0) {
        if (m == 0) {
            u = s;
        } else {
            e = 1;
            while ((m & 0x400u) == 0) { m <<= 1; e--; }
            m &= 0x3FFu;
            u = s | ((e + 112u) << 23) | (m << 13);
        }
    } else if (e == 31) {
        u = s | 0x7F800000u | (m << 13);
    } else {
        u = s | ((e + 112u) << 23) | (m << 13);
    }
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static inline uint16_t f32_to_f16(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    uint16_t s = (uint16_t)((u >> 16) & 0x8000u);
    uint32_t e = (u >> 23) & 0xFFu;
    uint32_t m = u & 0x7FFFFFu;
    if (e == 255) {
        if (m != 0) return (uint16_t)(s | 0x7E00u | ((m >> 13) ? (m >> 13) : 1u));
        return (uint16_t)(s | 0x7C00u);
    }
    int32_t exp = (int32_t)e - 127 + 15;
    if (exp >= 31) return (uint16_t)(s | 0x7C00u);
    if (exp <= 0) {
        if (exp < -10) return s;
        m |= 0x800000u;
        uint32_t shift = (uint32_t)(14 - exp);
        uint32_t half = (1u << (shift - 1));
        uint32_t round_m = (m + half + ((m >> shift) & 1u) - 1u) >> shift;
        return (uint16_t)(s | round_m);
    }
    uint32_t round_bit = 0x1000u;
    uint32_t m16 = (m + round_bit - 1u + ((m >> 13) & 1u)) >> 13;
    if (m16 >= 0x400u) {
        m16 = 0;
        exp++;
        if (exp >= 31) return (uint16_t)(s | 0x7C00u);
    }
    return (uint16_t)(s | ((uint32_t)exp << 10) | m16);
}

static inline float bf16_to_f32(uint16_t b) {
    uint32_t u = (uint32_t)b << 16;
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static inline uint16_t f32_to_bf16(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    if ((u & 0x7F800000u) == 0x7F800000u && (u & 0x007FFFFFu) != 0) {
        return (uint16_t)((u >> 16) | 0x0040u); /* quiet NaN */
    }
    uint32_t bias = 0x7FFFu + ((u >> 16) & 1u);
    return (uint16_t)((u + bias) >> 16);
}

static inline uint16_t float_to_ord16(uint16_t u) {
    return (u & 0x8000u) ? (uint16_t)(~u) : (uint16_t)(u ^ 0x8000u);
}
static inline uint16_t ord_to_float16(uint16_t o) {
    return (o & 0x8000u) ? (uint16_t)(o ^ 0x8000u) : (uint16_t)(~o);
}
static inline uint32_t float_to_ord32(uint32_t u) {
    return (u & 0x80000000u) ? (~u) : (u ^ 0x80000000u);
}
static inline uint32_t ord_to_float32(uint32_t o) {
    return (o & 0x80000000u) ? (o ^ 0x80000000u) : (~o);
}
static inline uint64_t float_to_ord64(uint64_t u) {
    return (u & 0x8000000000000000ULL) ? (~u) : (u ^ 0x8000000000000000ULL);
}
static inline uint64_t ord_to_float64(uint64_t o) {
    return (o & 0x8000000000000000ULL) ? (o ^ 0x8000000000000000ULL) : (~o);
}

static inline int dtype_is_valid(uint8_t dt) { return dt <= GSRVT_DTYPE_U64; }
static inline int dtype_is_float(uint8_t dt) { return dt <= GSRVT_DTYPE_F64; }
static inline int dtype_is_signed_int(uint8_t dt) {
    return dt >= GSRVT_DTYPE_I8 && dt <= GSRVT_DTYPE_I64;
}

size_t gsrvt_dtype_size(uint8_t dt) {
    switch (dt) {
        case GSRVT_DTYPE_I8:
        case GSRVT_DTYPE_U8:   return 1;
        case GSRVT_DTYPE_F16:
        case GSRVT_DTYPE_BF16:
        case GSRVT_DTYPE_I16:
        case GSRVT_DTYPE_U16:  return 2;
        case GSRVT_DTYPE_F32:
        case GSRVT_DTYPE_I32:
        case GSRVT_DTYPE_U32:  return 4;
        case GSRVT_DTYPE_F64:
        case GSRVT_DTYPE_I64:
        case GSRVT_DTYPE_U64:  return 8;
        default:               return 0;
    }
}

static inline uint64_t read_raw_bits_at(const uint8_t *base, size_t idx, uint8_t dt) {
    switch (gsrvt_dtype_size(dt)) {
        case 1: return base[idx];
        case 2: return rd_u16_le(base + idx * 2);
        case 4: return rd_u32_le(base + idx * 4);
        case 8: return rd_u64_le(base + idx * 8);
        default: return 0;
    }
}

static inline void write_raw_bits_at(uint8_t *base, size_t idx, uint8_t dt, uint64_t bits) {
    switch (gsrvt_dtype_size(dt)) {
        case 1: base[idx] = (uint8_t)bits; break;
        case 2: wr_u16_le(base + idx * 2, (uint16_t)bits); break;
        case 4: wr_u32_le(base + idx * 4, (uint32_t)bits); break;
        case 8: wr_u64_le(base + idx * 8, bits); break;
        default: break;
    }
}

static inline double raw_bits_to_f64(uint64_t bits, uint8_t dt) {
    switch (dt) {
        case GSRVT_DTYPE_F16:  return (double)f16_to_f32((uint16_t)bits);
        case GSRVT_DTYPE_BF16: return (double)bf16_to_f32((uint16_t)bits);
        case GSRVT_DTYPE_F32: { uint32_t u = (uint32_t)bits; float f; memcpy(&f, &u, 4); return (double)f; }
        case GSRVT_DTYPE_F64: { double d; memcpy(&d, &bits, 8); return d; }
        case GSRVT_DTYPE_I8:   return (double)(int8_t)bits;
        case GSRVT_DTYPE_I16:  return (double)(int16_t)bits;
        case GSRVT_DTYPE_I32:  return (double)(int32_t)bits;
        case GSRVT_DTYPE_I64:  return (double)(int64_t)bits;
        case GSRVT_DTYPE_U8:   return (double)(uint8_t)bits;
        case GSRVT_DTYPE_U16:  return (double)(uint16_t)bits;
        case GSRVT_DTYPE_U32:  return (double)(uint32_t)bits;
        case GSRVT_DTYPE_U64:  return (double)bits;
        default: return 0.0;
    }
}

static inline uint64_t f64_to_raw_bits_clamped(double v, uint8_t dt) {
    if (!isfinite(v) && !dtype_is_float(dt)) v = 0.0;
    switch (dt) {
        case GSRVT_DTYPE_F16:  return f32_to_f16((float)v);
        case GSRVT_DTYPE_BF16: return f32_to_bf16((float)v);
        case GSRVT_DTYPE_F32: { float f = (float)v; uint32_t u; memcpy(&u, &f, 4); return u; }
        case GSRVT_DTYPE_F64: { uint64_t u; memcpy(&u, &v, 8); return u; }
        case GSRVT_DTYPE_I8: {
            double r = floor(v + 0.5);
            if (r < -128.0) r = -128.0;
            if (r > 127.0) r = 127.0;
            return (uint64_t)(uint8_t)(int8_t)r;
        }
        case GSRVT_DTYPE_I16: {
            double r = floor(v + 0.5);
            if (r < -32768.0) r = -32768.0;
            if (r > 32767.0) r = 32767.0;
            return (uint64_t)(uint16_t)(int16_t)r;
        }
        case GSRVT_DTYPE_I32: {
            double r = floor(v + 0.5);
            if (r < -2147483648.0) r = -2147483648.0;
            if (r > 2147483647.0) r = 2147483647.0;
            return (uint64_t)(uint32_t)(int32_t)r;
        }
        case GSRVT_DTYPE_I64: {
            double r = floor(v + 0.5);
            if (r < -9223372036854775808.0) return (uint64_t)INT64_MIN;
            if (r >= 9223372036854775808.0) return (uint64_t)INT64_MAX;
            return (uint64_t)(int64_t)r;
        }
        case GSRVT_DTYPE_U8: {
            double r = floor(v + 0.5);
            if (r < 0.0) r = 0.0;
            if (r > 255.0) r = 255.0;
            return (uint64_t)(uint8_t)r;
        }
        case GSRVT_DTYPE_U16: {
            double r = floor(v + 0.5);
            if (r < 0.0) r = 0.0;
            if (r > 65535.0) r = 65535.0;
            return (uint64_t)(uint16_t)r;
        }
        case GSRVT_DTYPE_U32: {
            double r = floor(v + 0.5);
            if (r < 0.0) r = 0.0;
            if (r > 4294967295.0) r = 4294967295.0;
            return (uint64_t)(uint32_t)r;
        }
        case GSRVT_DTYPE_U64: {
            double r = floor(v + 0.5);
            if (r < 0.0) return 0;
            if (r >= 18446744073709551616.0) return UINT64_MAX;
            return (uint64_t)r;
        }
        default: return 0;
    }
}

static inline uint64_t raw_to_ord(uint64_t bits, uint8_t dt) {
    size_t es = gsrvt_dtype_size(dt);
    if (!dtype_is_float(dt)) return bits;
    if (es == 2) return float_to_ord16((uint16_t)bits);
    if (es == 4) return float_to_ord32((uint32_t)bits);
    return float_to_ord64(bits);
}

static inline uint64_t ord_to_raw(uint64_t ord, uint8_t dt) {
    size_t es = gsrvt_dtype_size(dt);
    if (!dtype_is_float(dt)) return ord;
    if (es == 2) return ord_to_float16((uint16_t)ord);
    if (es == 4) return ord_to_float32((uint32_t)ord);
    return ord_to_float64(ord);
}

static inline uint64_t wrap_mask_bits(uint8_t dt) {
    size_t es = gsrvt_dtype_size(dt);
    if (es == 1) return 0xFFULL;
    if (es == 2) return 0xFFFFULL;
    if (es == 4) return 0xFFFFFFFFULL;
    return 0xFFFFFFFFFFFFFFFFULL;
}

/* =========================================================================
 * Byte Shuffle / Unshuffle (generic width W = 1,2,4,8)
 * ========================================================================= */

static inline void byte_shuffle(const uint8_t *src, uint8_t *dst, size_t n_elems, size_t elem_sz) {
    if (elem_sz <= 1 || n_elems == 0) {
        if (n_elems * elem_sz > 0) memcpy(dst, src, n_elems * elem_sz);
        return;
    }
    for (size_t i = 0; i < n_elems; ++i) {
        for (size_t b = 0; b < elem_sz; ++b) {
            dst[b * n_elems + i] = src[i * elem_sz + b];
        }
    }
}

static inline void byte_unshuffle(const uint8_t *src, uint8_t *dst, size_t n_elems, size_t elem_sz) {
    if (elem_sz <= 1 || n_elems == 0) {
        if (n_elems * elem_sz > 0) memcpy(dst, src, n_elems * elem_sz);
        return;
    }
    for (size_t i = 0; i < n_elems; ++i) {
        for (size_t b = 0; b < elem_sz; ++b) {
            dst[i * elem_sz + b] = src[b * n_elems + i];
        }
    }
}

/* =========================================================================
 * Zstd Helpers
 * ========================================================================= */

static int zstd_compress_buf(const uint8_t *src, size_t src_len,
                             int level, const ZSTD_CDict *cdict,
                             uint8_t **out_buf, size_t *out_len) {
    size_t bound = ZSTD_compressBound(src_len);
    uint8_t *dst = (uint8_t *)malloc(bound ? bound : 1);
    if (!dst) return GSRVT_ERR_MEM;
    size_t res;
    if (cdict) {
        ZSTD_CCtx *cctx = ZSTD_createCCtx();
        if (!cctx) { free(dst); return GSRVT_ERR_MEM; }
        res = ZSTD_compress_usingCDict(cctx, dst, bound, src, src_len, cdict);
        ZSTD_freeCCtx(cctx);
    } else {
        res = ZSTD_compress(dst, bound, src, src_len, level);
    }
    if (ZSTD_isError(res)) { free(dst); return GSRVT_ERR_ZSTD; }
    *out_buf = dst;
    *out_len = res;
    return GSRVT_OK;
}

#define GSRVT_MAX_FRAME_BYTES (256u << 20)

static int zstd_decompress_buf(const uint8_t *src, size_t src_len,
                               const ZSTD_DDict *ddict,
                               size_t expected_len, int check_expected,
                               uint8_t **out_buf, size_t *out_len) {
    unsigned long long fsz = ZSTD_getFrameContentSize(src, src_len);
    size_t cap;
    if (fsz != ZSTD_CONTENTSIZE_ERROR && fsz != ZSTD_CONTENTSIZE_UNKNOWN) {
        if (check_expected && fsz != (unsigned long long)expected_len) {
            return GSRVT_ERR_CORRUPT;
        }
        if (fsz > GSRVT_MAX_FRAME_BYTES) return GSRVT_ERR_OVERFLOW;
        cap = (size_t)fsz;
    } else if (check_expected) {
        cap = expected_len;
        if (cap > GSRVT_MAX_FRAME_BYTES) return GSRVT_ERR_OVERFLOW;
    } else {
        return GSRVT_ERR_CORRUPT;
    }
    uint8_t *dst = (uint8_t *)malloc(cap ? cap : 1);
    if (!dst) return GSRVT_ERR_MEM;
    size_t res;
    if (ddict) {
        ZSTD_DCtx *dctx = ZSTD_createDCtx();
        if (!dctx) { free(dst); return GSRVT_ERR_MEM; }
        res = ZSTD_decompress_usingDDict(dctx, dst, cap, src, src_len, ddict);
        ZSTD_freeDCtx(dctx);
    } else {
        res = ZSTD_decompress(dst, cap, src, src_len);
    }
    if (ZSTD_isError(res)) { free(dst); return GSRVT_ERR_ZSTD; }
    if (check_expected && res != expected_len) { free(dst); return GSRVT_ERR_CORRUPT; }
    *out_buf = dst;
    *out_len = res;
    return GSRVT_OK;
}

static size_t zstd_compressed_size_only(const uint8_t *src, size_t src_len,
                                        int level, const ZSTD_CDict *cdict) {
    uint8_t *tmp = NULL;
    size_t tlen = 0;
    if (zstd_compress_buf(src, src_len, level, cdict, &tmp, &tlen) != GSRVT_OK) {
        return SIZE_MAX;
    }
    free(tmp);
    return tlen;
}

/* =========================================================================
 * Numerically Safe Stats
 * ========================================================================= */

static inline double safe_rms_masked(const double *d, const uint8_t *mask, size_t p) {
    double m = 0.0;
    size_t cnt = 0;
    for (size_t j = 0; j < p; ++j) {
        if (mask && !mask[j]) continue;
        double a = fabs(d[j]);
        if (a > m) m = a;
        cnt++;
    }
    if (cnt == 0 || m == 0.0) return 0.0;
    double ss = 0.0;
    for (size_t j = 0; j < p; ++j) {
        if (mask && !mask[j]) continue;
        double r = d[j] / m;
        ss += r * r;
    }
    return m * sqrt(ss / (double)cnt);
}

static inline double safe_exp_floor(double x, uint8_t dt) {
    double fl = (dt == GSRVT_DTYPE_F32) ? (double)FLT_MIN : DBL_MIN;
    if (x > 700.0) return DBL_MAX * 1e-6;
    if (x < -740.0) return fl;
    double v = exp(x);
    return (v < fl) ? fl : v;
}

static inline int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

/* =========================================================================
 * Helper B — Canonical Value-Indexed Sparse Codec (.gsrvqsp-T)
 * ========================================================================= */

typedef struct {
    uint8_t  tag;
    uint64_t ext;
    uint64_t idx;
} SpItem;

static inline int is_exact_int_range(double v, int64_t lo, int64_t hi, int64_t *out_i) {
    if (!isfinite(v)) return 0;
    if (floor(v) != v) return 0;
    if (v < (double)lo || v > (double)hi) return 0;
    *out_i = (int64_t)v;
    return 1;
}

static void classify_f64_tag(double v, double zero_tol, int preserve_exact,
                             uint8_t is_f32_src, uint32_t raw_f32_bits,
                             uint8_t *out_tag, uint64_t *out_ext) {
    *out_ext = 0;
    uint64_t bits64;
    memcpy(&bits64, &v, 8);
    if (isnan(v)) {
        if (preserve_exact) {
            if (is_f32_src) {
                if (raw_f32_bits != GSRVT_QNAN_F32_BITS) {
                    *out_tag = GSRVT_SP_RAW_F32;
                    *out_ext = raw_f32_bits;
                    return;
                }
            } else if (bits64 != GSRVT_QNAN_F64_BITS) {
                *out_tag = GSRVT_SP_RAW_F64;
                *out_ext = bits64;
                return;
            }
        }
        *out_tag = GSRVT_SP_NAN;
        return;
    }
    if (isinf(v)) {
        *out_tag = (v > 0.0) ? GSRVT_SP_POS_INF : GSRVT_SP_NEG_INF;
        return;
    }
    if (v == 0.0) {
        if (preserve_exact && signbit(v)) {
            *out_tag = GSRVT_SP_NEG0;
        } else {
            *out_tag = GSRVT_SP_ZERO;
        }
        return;
    }
    if (zero_tol > 0.0 && fabs(v) <= zero_tol) {
        *out_tag = GSRVT_SP_ZERO;
        return;
    }
    int64_t iv = 0;
    if (is_exact_int_range(v, -121, 121, &iv)) {
        if (iv == 1)  { *out_tag = GSRVT_SP_POS1; return; }
        if (iv == -1) { *out_tag = GSRVT_SP_NEG1; return; }
        if (iv > 0)   { *out_tag = (uint8_t)(6 + 2 * (iv - 2)); return; }
        *out_tag = (uint8_t)(7 + 2 * ((-iv) - 2));
        return;
    }
    if (is_exact_int_range(v, -128, 127, &iv)) {
        *out_tag = GSRVT_SP_EXT_I8;
        *out_ext = (uint64_t)(uint8_t)(int8_t)iv;
        return;
    }
    if (is_exact_int_range(v, INT32_MIN, INT32_MAX, &iv)) {
        *out_tag = GSRVT_SP_EXT_I32;
        *out_ext = (uint64_t)(uint32_t)(int32_t)iv;
        return;
    }
    float f = (float)v;
    if (is_f32_src || (isfinite(f) && (double)f == v)) {
        uint32_t u;
        if (is_f32_src) u = raw_f32_bits;
        else memcpy(&u, &f, 4);
        *out_tag = GSRVT_SP_EXT_F32;
        *out_ext = u;
        return;
    }
    *out_tag = GSRVT_SP_EXT_F64;
    *out_ext = bits64;
}

static inline void classify_int_tag(int64_t v, uint8_t *out_tag, uint64_t *out_ext) {
    *out_ext = 0;
    if (v == 0)  { *out_tag = GSRVT_SP_ZERO; return; }
    if (v == 1)  { *out_tag = GSRVT_SP_POS1; return; }
    if (v == -1) { *out_tag = GSRVT_SP_NEG1; return; }
    if (v >= 2 && v <= 121)   { *out_tag = (uint8_t)(6 + 2 * (v - 2)); return; }
    if (v <= -2 && v >= -121) { *out_tag = (uint8_t)(7 + 2 * ((-v) - 2)); return; }
    if (v >= -128 && v <= 127) {
        *out_tag = GSRVT_SP_EXT_I8;
        *out_ext = (uint64_t)(uint8_t)(int8_t)v;
        return;
    }
    if (v >= INT32_MIN && v <= INT32_MAX) {
        *out_tag = GSRVT_SP_EXT_I32;
        *out_ext = (uint64_t)(uint32_t)(int32_t)v;
        return;
    }
    *out_tag = GSRVT_SP_EXT_I64;
    *out_ext = (uint64_t)v;
}

static inline int cmp_sp_item(const void *a, const void *b) {
    const SpItem *x = (const SpItem *)a;
    const SpItem *y = (const SpItem *)b;
    if (x->tag != y->tag) return (x->tag < y->tag) ? -1 : 1;
    if (x->ext != y->ext) return (x->ext < y->ext) ? -1 : 1;
    if (x->idx != y->idx) return (x->idx < y->idx) ? -1 : 1;
    return 0;
}

static inline int emit_tag_ext(Buf *b, uint8_t tag, uint64_t ext) {
    if (buf_u8(b, tag) != GSRVT_OK) return b->err;
    switch (tag) {
        case GSRVT_SP_EXT_I8:  return buf_u8(b, (uint8_t)ext);
        case GSRVT_SP_RAW_U16: return buf_u16(b, (uint16_t)ext);
        case GSRVT_SP_EXT_I32:
        case GSRVT_SP_EXT_F32:
        case GSRVT_SP_RAW_F32: return buf_u32(b, (uint32_t)ext);
        case GSRVT_SP_EXT_I64:
        case GSRVT_SP_EXT_F64:
        case GSRVT_SP_RAW_F64: return buf_u64(b, ext);
        default:               return GSRVT_OK;
    }
}

static inline int read_tag_ext(Cur *c, uint8_t tag, uint64_t *ext) {
    *ext = 0;
    switch (tag) {
        case GSRVT_SP_EXT_I8: {
            uint8_t u; int rc = cur_u8(c, &u); if (rc == GSRVT_OK) *ext = u; return rc;
        }
        case GSRVT_SP_RAW_U16: {
            uint16_t u; int rc = cur_u16(c, &u); if (rc == GSRVT_OK) *ext = u; return rc;
        }
        case GSRVT_SP_EXT_I32:
        case GSRVT_SP_EXT_F32:
        case GSRVT_SP_RAW_F32: {
            uint32_t u; int rc = cur_u32(c, &u); if (rc == GSRVT_OK) *ext = u; return rc;
        }
        case GSRVT_SP_EXT_I64:
        case GSRVT_SP_EXT_F64:
        case GSRVT_SP_RAW_F64:
            return cur_u64(c, ext);
        default:
            return GSRVT_OK;
    }
}

static inline double decode_tag_to_f64(uint8_t tag, uint64_t ext) {
    if (tag == GSRVT_SP_ZERO) return 0.0;
    if (tag == GSRVT_SP_POS1) return 1.0;
    if (tag == GSRVT_SP_NEG1) return -1.0;
    if (tag == GSRVT_SP_POS_INF) return INFINITY;
    if (tag == GSRVT_SP_NEG_INF) return -INFINITY;
    if (tag == GSRVT_SP_NAN) { double d; uint64_t q = GSRVT_QNAN_F64_BITS; memcpy(&d, &q, 8); return d; }
    if (tag >= 6 && tag <= 245) {
        if ((tag & 1u) == 0) return (double)(2 + ((int)tag - 6) / 2);
        return -(double)(2 + ((int)tag - 7) / 2);
    }
    if (tag == GSRVT_SP_NEG0) return -0.0;
    if (tag == GSRVT_SP_EXT_I8)  return (double)(int8_t)ext;
    if (tag == GSRVT_SP_EXT_I32) return (double)(int32_t)ext;
    if (tag == GSRVT_SP_EXT_I64) return (double)(int64_t)ext;
    if (tag == GSRVT_SP_EXT_F32 || tag == GSRVT_SP_RAW_F32) {
        uint32_t u = (uint32_t)ext; float f; memcpy(&f, &u, 4); return (double)f;
    }
    if (tag == GSRVT_SP_EXT_F64 || tag == GSRVT_SP_RAW_F64) {
        double d; memcpy(&d, &ext, 8); return d;
    }
    if (tag == GSRVT_SP_RAW_U16) return (double)(uint16_t)ext;
    return 0.0;
}

static int sparse_emit_sorted_items(SpItem *items, uint64_t nnz, uint64_t n,
                                    uint8_t **out_bytes, size_t *out_len) {
    if (nnz > 1) qsort(items, (size_t)nnz, sizeof(SpItem), cmp_sp_item);
    uint64_t num_buckets = 0;
    for (uint64_t i = 0; i < nnz; ) {
        uint64_t j = i + 1;
        while (j < nnz && items[j].tag == items[i].tag && items[j].ext == items[i].ext) j++;
        num_buckets++;
        i = j;
    }
    Buf b = {0};
    if (buf_u8(&b, 'S') != GSRVT_OK || buf_uleb(&b, n) != GSRVT_OK ||
        buf_uleb(&b, num_buckets) != GSRVT_OK) {
        int err = b.err; buf_free(&b); return err;
    }
    for (uint64_t i = 0; i < nnz; ) {
        uint64_t j = i + 1;
        while (j < nnz && items[j].tag == items[i].tag && items[j].ext == items[i].ext) j++;
        uint64_t cnt = j - i;
        if (emit_tag_ext(&b, items[i].tag, items[i].ext) != GSRVT_OK ||
            buf_uleb(&b, cnt) != GSRVT_OK) {
            int err = b.err; buf_free(&b); return err;
        }
        uint64_t prev = 0;
        for (uint64_t k = 0; k < cnt; ++k) {
            uint64_t idx = items[i + k].idx;
            uint64_t gap = (k == 0) ? idx : (idx - prev - 1);
            if (buf_uleb(&b, gap) != GSRVT_OK) {
                int err = b.err; buf_free(&b); return err;
            }
            prev = idx;
        }
        i = j;
    }
    *out_bytes = b.data;
    *out_len = b.len;
    return GSRVT_OK;
}

int gsrvt_sparse_encode_f32(const float *arr, uint64_t n, float zero_tol,
                            int preserve_exact_bits,
                            uint8_t **out_bytes, size_t *out_len) {
    if (!out_bytes || !out_len || (n > 0 && !arr)) return GSRVT_ERR_ARG;
    SpItem *items = NULL;
    uint64_t nnz = 0;
    if (n > 0) {
        items = (SpItem *)malloc((size_t)n * sizeof(SpItem));
        if (!items) return GSRVT_ERR_MEM;
        for (uint64_t i = 0; i < n; ++i) {
            uint32_t raw;
            memcpy(&raw, &arr[i], 4);
            uint8_t tag; uint64_t ext;
            classify_f64_tag((double)arr[i], (double)zero_tol, preserve_exact_bits,
                             1, raw, &tag, &ext);
            if (tag != GSRVT_SP_ZERO) {
                items[nnz].tag = tag;
                items[nnz].ext = ext;
                items[nnz].idx = i;
                nnz++;
            }
        }
    }
    int rc = sparse_emit_sorted_items(items, nnz, n, out_bytes, out_len);
    free(items);
    return rc;
}

int gsrvt_sparse_encode_f64(const double *arr, uint64_t n, double zero_tol,
                            int preserve_exact_bits,
                            uint8_t **out_bytes, size_t *out_len) {
    if (!out_bytes || !out_len || (n > 0 && !arr)) return GSRVT_ERR_ARG;
    SpItem *items = NULL;
    uint64_t nnz = 0;
    if (n > 0) {
        items = (SpItem *)malloc((size_t)n * sizeof(SpItem));
        if (!items) return GSRVT_ERR_MEM;
        for (uint64_t i = 0; i < n; ++i) {
            uint8_t tag; uint64_t ext;
            classify_f64_tag(arr[i], zero_tol, preserve_exact_bits, 0, 0, &tag, &ext);
            if (tag != GSRVT_SP_ZERO) {
                items[nnz].tag = tag;
                items[nnz].ext = ext;
                items[nnz].idx = i;
                nnz++;
            }
        }
    }
    int rc = sparse_emit_sorted_items(items, nnz, n, out_bytes, out_len);
    free(items);
    return rc;
}

/* O(N) counting-bucket fast path for int8 arrays */
int gsrvt_sparse_encode_i8(const int8_t *arr, uint64_t n,
                           uint8_t **out_bytes, size_t *out_len) {
    if (!out_bytes || !out_len || (n > 0 && !arr)) return GSRVT_ERR_ARG;
    /* Map each non-zero int8 value [-128..127] to (tag, ext) sorted by (tag, ext) */
    uint64_t counts[256] = {0};
    for (uint64_t i = 0; i < n; ++i) {
        if (arr[i] != 0) counts[(uint8_t)arr[i]]++;
    }
    typedef struct { uint8_t tag; uint8_t ext; int8_t v; } KMap;
    KMap km[255];
    size_t nkm = 0;
    for (int v = -128; v <= 127; ++v) {
        if (v == 0) continue;
        if (counts[(uint8_t)v] == 0) continue;
        uint8_t tag; uint64_t ext;
        classify_int_tag((int64_t)v, &tag, &ext);
        km[nkm].tag = tag;
        km[nkm].ext = (uint8_t)ext;
        km[nkm].v   = (int8_t)v;
        nkm++;
    }
    /* Insertion sort <= 255 entries by (tag, ext) */
    for (size_t i = 1; i < nkm; ++i) {
        KMap cur = km[i];
        size_t j = i;
        while (j > 0 && (km[j - 1].tag > cur.tag ||
                         (km[j - 1].tag == cur.tag && km[j - 1].ext > cur.ext))) {
            km[j] = km[j - 1];
            j--;
        }
        km[j] = cur;
    }
    uint64_t offsets[256] = {0};
    uint64_t cursor = 0;
    uint64_t bmap[256];
    memset(bmap, 0, sizeof(bmap));
    for (size_t b = 0; b < nkm; ++b) {
        uint8_t u = (uint8_t)km[b].v;
        offsets[b] = cursor;
        bmap[u] = b;
        cursor += counts[u];
    }
    uint64_t *pos_arr = cursor ? (uint64_t *)malloc((size_t)cursor * sizeof(uint64_t)) : NULL;
    if (cursor && !pos_arr) return GSRVT_ERR_MEM;
    uint64_t fill[256];
    memcpy(fill, offsets, sizeof(fill));
    for (uint64_t i = 0; i < n; ++i) {
        if (arr[i] == 0) continue;
        uint64_t bi = bmap[(uint8_t)arr[i]];
        pos_arr[fill[bi]++] = i;
    }

    Buf b = {0};
    if (buf_u8(&b, 'S') != GSRVT_OK || buf_uleb(&b, n) != GSRVT_OK ||
        buf_uleb(&b, (uint64_t)nkm) != GSRVT_OK) {
        int err = b.err; free(pos_arr); buf_free(&b); return err;
    }
    for (size_t bi = 0; bi < nkm; ++bi) {
        uint64_t cnt = counts[(uint8_t)km[bi].v];
        if (emit_tag_ext(&b, km[bi].tag, km[bi].ext) != GSRVT_OK ||
            buf_uleb(&b, cnt) != GSRVT_OK) {
            int err = b.err; free(pos_arr); buf_free(&b); return err;
        }
        uint64_t prev = 0;
        const uint64_t *plist = pos_arr + offsets[bi];
        for (uint64_t k = 0; k < cnt; ++k) {
            uint64_t idx = plist[k];
            uint64_t gap = (k == 0) ? idx : (idx - prev - 1);
            if (buf_uleb(&b, gap) != GSRVT_OK) {
                int err = b.err; free(pos_arr); buf_free(&b); return err;
            }
            prev = idx;
        }
    }
    free(pos_arr);
    *out_bytes = b.data;
    *out_len = b.len;
    return GSRVT_OK;
}

static int sparse_encode_generic_raw(const uint8_t *raw, uint64_t n, uint8_t dt,
                                     double zero_tol, int preserve_exact,
                                     uint8_t **out_bytes, size_t *out_len) {
    if (dt == GSRVT_DTYPE_I8 && zero_tol <= 0.0) {
        return gsrvt_sparse_encode_i8((const int8_t *)raw, n, out_bytes, out_len);
    }
    SpItem *items = n ? (SpItem *)malloc((size_t)n * sizeof(SpItem)) : NULL;
    if (n && !items) return GSRVT_ERR_MEM;
    uint64_t nnz = 0;
    for (uint64_t i = 0; i < n; ++i) {
        uint64_t bits = read_raw_bits_at(raw, (size_t)i, dt);
        uint8_t tag = GSRVT_SP_ZERO;
        uint64_t ext = 0;
        if (dt == GSRVT_DTYPE_F16 || dt == GSRVT_DTYPE_BF16) {
            double v = raw_bits_to_f64(bits, dt);
            if (preserve_exact && bits != 0 && (isnan(v) || (v == 0.0 && (bits & 0x8000u)))) {
                tag = GSRVT_SP_RAW_U16;
                ext = bits;
            } else if (bits != 0) {
                classify_f64_tag(v, zero_tol, 0, 0, 0, &tag, &ext);
                if (preserve_exact && tag != GSRVT_SP_ZERO &&
                    f64_to_raw_bits_clamped(decode_tag_to_f64(tag, ext), dt) != bits) {
                    tag = GSRVT_SP_RAW_U16;
                    ext = bits;
                }
            }
        } else if (dt == GSRVT_DTYPE_F32) {
            float f; uint32_t u = (uint32_t)bits; memcpy(&f, &u, 4);
            classify_f64_tag((double)f, zero_tol, preserve_exact, 1, u, &tag, &ext);
        } else if (dt == GSRVT_DTYPE_F64) {
            double d; memcpy(&d, &bits, 8);
            classify_f64_tag(d, zero_tol, preserve_exact, 0, 0, &tag, &ext);
        } else if (dtype_is_signed_int(dt)) {
            int64_t sv = (dt == GSRVT_DTYPE_I8)  ? (int64_t)(int8_t)bits  :
                         (dt == GSRVT_DTYPE_I16) ? (int64_t)(int16_t)bits :
                         (dt == GSRVT_DTYPE_I32) ? (int64_t)(int32_t)bits : (int64_t)bits;
            if (zero_tol > 0.0 && fabs((double)sv) <= zero_tol) tag = GSRVT_SP_ZERO;
            else classify_int_tag(sv, &tag, &ext);
        } else {
            if (bits == 0 || (zero_tol > 0.0 && (double)bits <= zero_tol)) {
                tag = GSRVT_SP_ZERO;
            } else if (bits <= (uint64_t)INT64_MAX) {
                classify_int_tag((int64_t)bits, &tag, &ext);
            } else {
                tag = GSRVT_SP_EXT_I64;
                ext = bits;
            }
        }
        if (tag != GSRVT_SP_ZERO) {
            items[nnz].tag = tag;
            items[nnz].ext = ext;
            items[nnz].idx = i;
            nnz++;
        }
    }
    int rc = sparse_emit_sorted_items(items, nnz, n, out_bytes, out_len);
    free(items);
    return rc;
}

void gsrvt_sparse_free_index(GSRVTSparseIndex *idx) {
    if (!idx) return;
    if (idx->buckets) {
        for (uint64_t i = 0; i < idx->num_buckets; ++i) free(idx->buckets[i].indices);
        free(idx->buckets);
    }
    memset(idx, 0, sizeof(*idx));
}

void gsrvt_free_buf(void *ptr) { free(ptr); }

int gsrvt_sparse_decode_to_index(const uint8_t *buf, size_t len,
                                 uint64_t expected_n, GSRVTSparseIndex *out_idx) {
    if (!buf || !out_idx) return GSRVT_ERR_ARG;
    memset(out_idx, 0, sizeof(*out_idx));
    Cur c = { buf, len, 0 };
    uint8_t magic = 0;
    uint64_t num_elems = 0, num_buckets = 0;
    int rc = cur_u8(&c, &magic);
    if (rc != GSRVT_OK || magic != 'S') return GSRVT_ERR_CORRUPT;
    if ((rc = cur_uleb(&c, &num_elems)) != GSRVT_OK) return rc;
    if ((rc = cur_uleb(&c, &num_buckets)) != GSRVT_OK) return rc;
    if (expected_n != UINT64_MAX && num_elems != expected_n) return GSRVT_ERR_CORRUPT;
    if (num_elems == 0 && num_buckets != 0) return GSRVT_ERR_CORRUPT;
    if (num_buckets > num_elems) return GSRVT_ERR_CORRUPT;

    out_idx->num_elems = num_elems;
    out_idx->num_buckets = num_buckets;
    if (num_buckets == 0) {
        out_idx->tag_hist[GSRVT_SP_ZERO] = num_elems;
        return (c.pos == c.len) ? GSRVT_OK : GSRVT_ERR_CORRUPT;
    }

    out_idx->buckets = (GSRVTSparseBucket *)calloc((size_t)num_buckets, sizeof(GSRVTSparseBucket));
    if (!out_idx->buckets) return GSRVT_ERR_MEM;

    uint8_t prev_tag = 0;
    uint64_t prev_ext = 0;
    uint64_t total_nnz = 0;
    for (uint64_t b = 0; b < num_buckets; ++b) {
        uint8_t tag = 0;
        uint64_t ext = 0, cnt = 0;
        if ((rc = cur_u8(&c, &tag)) != GSRVT_OK) goto fail;
        if (tag == GSRVT_SP_ZERO || tag == GSRVT_SP_RESERVED) { rc = GSRVT_ERR_CORRUPT; goto fail; }
        if ((rc = read_tag_ext(&c, tag, &ext)) != GSRVT_OK) goto fail;
        if (b > 0 && (tag < prev_tag || (tag == prev_tag && ext <= prev_ext))) {
            rc = GSRVT_ERR_CORRUPT; goto fail;
        }
        prev_tag = tag;
        prev_ext = ext;
        if ((rc = cur_uleb(&c, &cnt)) != GSRVT_OK) goto fail;
        if (cnt == 0 || cnt > num_elems || cnt > num_elems - total_nnz) {
            rc = GSRVT_ERR_CORRUPT; goto fail;
        }
        uint64_t *idxs = (uint64_t *)malloc((size_t)cnt * sizeof(uint64_t));
        if (!idxs) { rc = GSRVT_ERR_MEM; goto fail; }
        out_idx->buckets[b].tag = tag;
        out_idx->buckets[b].ext_bits = ext;
        out_idx->buckets[b].value_f64 = decode_tag_to_f64(tag, ext);
        out_idx->buckets[b].count = cnt;
        out_idx->buckets[b].indices = idxs;

        uint64_t cur = 0;
        for (uint64_t j = 0; j < cnt; ++j) {
            uint64_t gap = 0;
            if ((rc = cur_uleb(&c, &gap)) != GSRVT_OK) goto fail;
            if (j == 0) {
                if (gap >= num_elems) { rc = GSRVT_ERR_CORRUPT; goto fail; }
                cur = gap;
            } else {
                if (gap >= num_elems - 1 - cur) { rc = GSRVT_ERR_CORRUPT; goto fail; }
                cur += 1 + gap;
            }
            idxs[j] = cur;
        }
        total_nnz += cnt;
        out_idx->tag_hist[tag] += cnt;
    }
    if (c.pos != c.len) { rc = GSRVT_ERR_CORRUPT; goto fail; }
    out_idx->nnz = total_nnz;
    out_idx->tag_hist[GSRVT_SP_ZERO] = num_elems - total_nnz;
    return GSRVT_OK;

fail:
    gsrvt_sparse_free_index(out_idx);
    return rc;
}

static inline uint64_t bucket_to_raw_bits(const GSRVTSparseBucket *bk, uint8_t dt) {
    if (bk->tag == GSRVT_SP_RAW_U16 && (dt == GSRVT_DTYPE_F16 || dt == GSRVT_DTYPE_BF16 || dt == GSRVT_DTYPE_U16)) {
        return bk->ext_bits;
    }
    if (bk->tag == GSRVT_SP_RAW_F32 && dt == GSRVT_DTYPE_F32) return bk->ext_bits;
    if (bk->tag == GSRVT_SP_RAW_F64 && dt == GSRVT_DTYPE_F64) return bk->ext_bits;
    if (bk->tag == GSRVT_SP_EXT_I64 && dt == GSRVT_DTYPE_U64) return bk->ext_bits;
    if (bk->tag == GSRVT_SP_EXT_I64 && dt == GSRVT_DTYPE_I64) return bk->ext_bits;
    if (bk->tag == GSRVT_SP_EXT_F32 && dt == GSRVT_DTYPE_F32) return bk->ext_bits;
    if (bk->tag == GSRVT_SP_EXT_F64 && dt == GSRVT_DTYPE_F64) return bk->ext_bits;
    if (bk->tag == GSRVT_SP_EXT_I32 && (dt == GSRVT_DTYPE_I32 || dt == GSRVT_DTYPE_U32)) return (uint32_t)bk->ext_bits;
    if (bk->tag == GSRVT_SP_NEG0) {
        if (dt == GSRVT_DTYPE_F32) return 0x80000000u;
        if (dt == GSRVT_DTYPE_F64) return 0x8000000000000000ULL;
        if (dt == GSRVT_DTYPE_F16 || dt == GSRVT_DTYPE_BF16) return 0x8000u;
    }
    if (bk->tag == GSRVT_SP_NAN) {
        if (dt == GSRVT_DTYPE_F32) return GSRVT_QNAN_F32_BITS;
        if (dt == GSRVT_DTYPE_F64) return GSRVT_QNAN_F64_BITS;
    }
    return f64_to_raw_bits_clamped(bk->value_f64, dt);
}

static int sparse_decode_generic_raw(const uint8_t *buf, size_t len, uint8_t dt,
                                     uint8_t *out_raw, uint64_t n) {
    GSRVTSparseIndex idx;
    int rc = gsrvt_sparse_decode_to_index(buf, len, n, &idx);
    if (rc != GSRVT_OK) return rc;
    size_t es = gsrvt_dtype_size(dt);
    memset(out_raw, 0, (size_t)n * es);
    for (uint64_t b = 0; b < idx.num_buckets; ++b) {
        const GSRVTSparseBucket *bk = &idx.buckets[b];
        uint64_t bits = bucket_to_raw_bits(bk, dt);
        for (uint64_t j = 0; j < bk->count; ++j) {
            write_raw_bits_at(out_raw, (size_t)bk->indices[j], dt, bits);
        }
    }
    gsrvt_sparse_free_index(&idx);
    return GSRVT_OK;
}

int gsrvt_sparse_decode_f32(const uint8_t *buf, size_t len, float *out_arr, uint64_t n) {
    if (n > 0 && !out_arr) return GSRVT_ERR_ARG;
    return sparse_decode_generic_raw(buf, len, GSRVT_DTYPE_F32, (uint8_t *)out_arr, n);
}
int gsrvt_sparse_decode_f64(const uint8_t *buf, size_t len, double *out_arr, uint64_t n) {
    if (n > 0 && !out_arr) return GSRVT_ERR_ARG;
    return sparse_decode_generic_raw(buf, len, GSRVT_DTYPE_F64, (uint8_t *)out_arr, n);
}
int gsrvt_sparse_decode_i8(const uint8_t *buf, size_t len, int8_t *out_arr, uint64_t n) {
    if (n > 0 && !out_arr) return GSRVT_ERR_ARG;
    return sparse_decode_generic_raw(buf, len, GSRVT_DTYPE_I8, (uint8_t *)out_arr, n);
}

/* write_matrix_auto for internal i8 / f32 matrices (cost-gated sparse vs raw) */
static inline int write_mat_auto_i8(Buf *out, const int8_t *mat, uint64_t n, uint8_t sp_mode) {
    if (sp_mode == 0 || n == 0) {
        if (buf_u8(out, 0) != GSRVT_OK) return out->err;
        return buf_put(out, mat, (size_t)n);
    }
    uint8_t *sp = NULL; size_t sp_len = 0;
    int rc = gsrvt_sparse_encode_i8(mat, n, &sp, &sp_len);
    if (rc != GSRVT_OK) return rc;
    if (sp_mode == 2 || sp_len + 4 < (size_t)n) {
        rc = buf_u8(out, 1);
        if (rc == GSRVT_OK) rc = buf_u32(out, (uint32_t)sp_len);
        if (rc == GSRVT_OK) rc = buf_put(out, sp, sp_len);
    } else {
        rc = buf_u8(out, 0);
        if (rc == GSRVT_OK) rc = buf_put(out, mat, (size_t)n);
    }
    free(sp);
    return rc;
}

static inline int read_mat_auto_i8(Cur *c, int8_t *out, uint64_t n) {
    uint8_t flag = 0;
    int rc = cur_u8(c, &flag);
    if (rc != GSRVT_OK) return rc;
    if (flag == 0) return cur_read(c, out, (size_t)n);
    if (flag != 1) return GSRVT_ERR_CORRUPT;
    uint32_t slen = 0;
    if ((rc = cur_u32(c, &slen)) != GSRVT_OK) return rc;
    if (slen > c->len - c->pos) return GSRVT_ERR_CORRUPT;
    rc = gsrvt_sparse_decode_i8(c->data + c->pos, slen, out, n);
    c->pos += slen;
    return rc;
}

static int write_mat_auto_f32(Buf *out, const float *mat, uint64_t n,
                              uint8_t sp_mode, float zero_tol, int exact) {
    size_t raw_len = (size_t)n * 4;
    if (sp_mode == 0 || n == 0) {
        if (buf_u8(out, 0) != GSRVT_OK) return out->err;
        return buf_put(out, mat, raw_len);
    }
    uint8_t *sp = NULL; size_t sp_len = 0;
    int rc = gsrvt_sparse_encode_f32(mat, n, zero_tol, exact, &sp, &sp_len);
    if (rc != GSRVT_OK) return rc;
    if (sp_mode == 2 || sp_len + 4 < raw_len) {
        rc = buf_u8(out, 1);
        if (rc == GSRVT_OK) rc = buf_u32(out, (uint32_t)sp_len);
        if (rc == GSRVT_OK) rc = buf_put(out, sp, sp_len);
    } else {
        rc = buf_u8(out, 0);
        if (rc == GSRVT_OK) rc = buf_put(out, mat, raw_len);
    }
    free(sp);
    return rc;
}

static inline int read_mat_auto_f32(Cur *c, float *out, uint64_t n) {
    uint8_t flag = 0;
    int rc = cur_u8(c, &flag);
    if (rc != GSRVT_OK) return rc;
    if (flag == 0) return cur_read(c, out, (size_t)n * 4);
    if (flag != 1) return GSRVT_ERR_CORRUPT;
    uint32_t slen = 0;
    if ((rc = cur_u32(c, &slen)) != GSRVT_OK) return rc;
    if (slen > c->len - c->pos) return GSRVT_ERR_CORRUPT;
    rc = gsrvt_sparse_decode_f32(c->data + c->pos, slen, out, n);
    c->pos += slen;
    return rc;
}

/* =========================================================================
 * Helper C — Bit-Exact Reversible Lossless Tail (All Dtypes, Wrapping mod 2^W)
 * ========================================================================= */

enum {
    GSRVT_LL_RAW_SHUFFLE = 0,
    GSRVT_LL_SPARSE      = 1,
    GSRVT_LL_PALETTE     = 2,
    GSRVT_LL_PRED        = 3
};

static inline int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static inline uint64_t paeth_pred_u64(uint64_t a, uint64_t b, uint64_t c, uint64_t mask) {
    int64_t sa = (int64_t)a, sb = (int64_t)b, sc = (int64_t)c;
    int64_t p = sa + sb - sc;
    int64_t pa = (p >= sa) ? (p - sa) : (sa - p);
    int64_t pb = (p >= sb) ? (p - sb) : (sb - p);
    int64_t pc = (p >= sc) ? (p - sc) : (sc - p);
    if (pa <= pb && pa <= pc) return a & mask;
    if (pb <= pc) return b & mask;
    return c & mask;
}

static int encode_ll_block(Buf *out, const uint8_t *orig_raw, const double *x_hat,
                           size_t n, uint8_t dt, int is_spatial_2d,
                           size_t rows, size_t cols, int zstd_level) {
    size_t es = gsrvt_dtype_size(dt);
    size_t nbytes = n * es;
    uint64_t mask = wrap_mask_bits(dt);
    if (n == 0) {
        return buf_u8(out, GSRVT_LL_RAW_SHUFFLE);
    }

    uint8_t *e_raw = (uint8_t *)malloc(nbytes);
    uint8_t *shuf  = (uint8_t *)malloc(nbytes);
    if (!e_raw || !shuf) { free(e_raw); free(shuf); return GSRVT_ERR_MEM; }

    for (size_t j = 0; j < n; ++j) {
        uint64_t ob = read_raw_bits_at(orig_raw, j, dt);
        uint64_t hb = x_hat ? f64_to_raw_bits_clamped(x_hat[j], dt) : 0;
        uint64_t d  = (raw_to_ord(ob, dt) - raw_to_ord(hb, dt)) & mask;
        write_raw_bits_at(e_raw, j, dt, d);
    }

    /* Candidate 0: byte-shuffled modular delta */
    byte_shuffle(e_raw, shuf, n, es);
    Buf c0 = {0};
    buf_u8(&c0, GSRVT_LL_RAW_SHUFFLE);
    buf_put(&c0, shuf, nbytes);
    size_t best_z = zstd_compressed_size_only(c0.data, c0.len, zstd_level, NULL);
    Buf best = c0;

    /* Candidate 1: value-indexed sparse on exact modular delta (zero_tol=0, exact=1) */
    uint8_t *sp_e = NULL; size_t sp_e_len = 0;
    if (sparse_encode_generic_raw(e_raw, (uint64_t)n, dt, 0.0, 1, &sp_e, &sp_e_len) == GSRVT_OK) {
        Buf c1 = {0};
        buf_u8(&c1, GSRVT_LL_SPARSE);
        buf_u32(&c1, (uint32_t)sp_e_len);
        buf_put(&c1, sp_e, sp_e_len);
        size_t z1 = zstd_compressed_size_only(c1.data, c1.len, zstd_level, NULL);
        if (z1 < best_z) { buf_free(&best); best = c1; best_z = z1; }
        else buf_free(&c1);
        free(sp_e);
    }

    /* Candidate 2: palette (<=256 unique raw bit patterns, sorted ascending, delta-coded, NO Paeth!) */
    uint64_t pal[257];
    size_t npal = 0;
    int pal_ok = 1;
    for (size_t j = 0; j < n; ++j) {
        uint64_t ob = read_raw_bits_at(orig_raw, j, dt);
        int found = 0;
        for (size_t k = 0; k < npal; ++k) {
            if (pal[k] == ob) { found = 1; break; }
        }
        if (!found) {
            if (npal >= 256) { pal_ok = 0; break; }
            pal[npal++] = ob;
        }
    }
    if (pal_ok && npal > 0) {
        qsort(pal, npal, sizeof(uint64_t), cmp_u64);
        Buf c2 = {0};
        buf_u8(&c2, GSRVT_LL_PALETTE);
        buf_u16(&c2, (uint16_t)npal);
        uint64_t prev = 0;
        for (size_t k = 0; k < npal; ++k) {
            uint64_t d = (pal[k] - prev) & mask;
            uint8_t tb[8]; wr_u64_le(tb, d);
            buf_put(&c2, tb, es);
            prev = pal[k];
        }
        /* Bit-pack palette IDs (0/1/2/4/8 bits) */
        unsigned bits = 0;
        if (npal > 16) bits = 8;
        else if (npal > 4) bits = 4;
        else if (npal > 2) bits = 2;
        else if (npal > 1) bits = 1;
        buf_u8(&c2, (uint8_t)bits);
        if (bits > 0) {
            uint8_t cur_b = 0;
            unsigned filled = 0;
            for (size_t j = 0; j < n; ++j) {
                uint64_t ob = read_raw_bits_at(orig_raw, j, dt);
                uint64_t lo = 0, hi = npal;
                while (lo < hi) {
                    uint64_t mid = (lo + hi) >> 1;
                    if (pal[mid] < ob) lo = mid + 1;
                    else hi = mid;
                }
                cur_b |= (uint8_t)(lo << filled);
                filled += bits;
                if (filled == 8) { buf_u8(&c2, cur_b); cur_b = 0; filled = 0; }
            }
            if (filled > 0) buf_u8(&c2, cur_b);
        }
        size_t z2 = zstd_compressed_size_only(c2.data, c2.len, zstd_level, NULL);
        if (z2 < best_z) { buf_free(&best); best = c2; best_z = z2; }
        else buf_free(&c2);
    }

    /* Candidate 3: 4-mode causal predictor (None/Left/Up/Paeth) mod 2^W on 2D grids */
    if (is_spatial_2d && rows >= 2 && cols >= 2 && rows * cols == n && es <= 4) {
        uint8_t *modes = (uint8_t *)malloc(rows);
        uint8_t *res_raw = (uint8_t *)malloc(nbytes);
        if (modes && res_raw) {
            for (size_t r = 0; r < rows; ++r) {
                uint64_t best_sad = UINT64_MAX;
                uint8_t best_m = 0;
                for (uint8_t m = 0; m < 4; ++m) {
                    uint64_t sad = 0;
                    for (size_t col = 0; col < cols; ++col) {
                        uint64_t v = read_raw_bits_at(e_raw, r * cols + col, dt);
                        uint64_t left = (col > 0) ? read_raw_bits_at(e_raw, r * cols + col - 1, dt) : 0;
                        uint64_t up   = (r > 0)   ? read_raw_bits_at(e_raw, (r - 1) * cols + col, dt) : 0;
                        uint64_t ul   = (r > 0 && col > 0) ? read_raw_bits_at(e_raw, (r - 1) * cols + col - 1, dt) : 0;
                        uint64_t pr = (m == 0) ? 0 : (m == 1) ? left : (m == 2) ? up : paeth_pred_u64(left, up, ul, mask);
                        uint64_t dv = (v - pr) & mask;
                        /* Small zigzag magnitude proxy */
                        uint64_t mag = (dv > (mask >> 1)) ? (mask + 1 - dv) : dv;
                        sad += (mag > 1000000ULL) ? 1000000ULL : mag;
                    }
                    if (sad < best_sad) { best_sad = sad; best_m = m; }
                }
                modes[r] = best_m;
                for (size_t col = 0; col < cols; ++col) {
                    uint64_t v = read_raw_bits_at(e_raw, r * cols + col, dt);
                    uint64_t left = (col > 0) ? read_raw_bits_at(e_raw, r * cols + col - 1, dt) : 0;
                    uint64_t up   = (r > 0)   ? read_raw_bits_at(e_raw, (r - 1) * cols + col, dt) : 0;
                    uint64_t ul   = (r > 0 && col > 0) ? read_raw_bits_at(e_raw, (r - 1) * cols + col - 1, dt) : 0;
                    uint64_t pr = (best_m == 0) ? 0 : (best_m == 1) ? left : (best_m == 2) ? up : paeth_pred_u64(left, up, ul, mask);
                    write_raw_bits_at(res_raw, r * cols + col, dt, (v - pr) & mask);
                }
            }
            byte_shuffle(res_raw, shuf, n, es);
            Buf c3 = {0};
            buf_u8(&c3, GSRVT_LL_PRED);
            buf_put(&c3, modes, rows);
            buf_put(&c3, shuf, nbytes);
            size_t z3 = zstd_compressed_size_only(c3.data, c3.len, zstd_level, NULL);
            if (z3 < best_z) { buf_free(&best); best = c3; best_z = z3; }
            else buf_free(&c3);
        }
        free(modes);
        free(res_raw);
    }

    int rc = buf_put(out, best.data, best.len);
    buf_free(&best);
    free(e_raw);
    free(shuf);
    return rc;
}

static int decode_ll_block(Cur *c, uint8_t *out_raw, const double *x_hat,
                           size_t n, uint8_t dt, size_t rows, size_t cols) {
    size_t es = gsrvt_dtype_size(dt);
    size_t nbytes = n * es;
    uint64_t mask = wrap_mask_bits(dt);
    uint8_t mode = 0;
    int rc = cur_u8(c, &mode);
    if (rc != GSRVT_OK) return rc;
    if (n == 0) return (mode == GSRVT_LL_RAW_SHUFFLE) ? GSRVT_OK : GSRVT_ERR_CORRUPT;

    if (mode == GSRVT_LL_PALETTE) {
        uint16_t npal = 0;
        if ((rc = cur_u16(c, &npal)) != GSRVT_OK) return rc;
        if (npal == 0 || npal > 256) return GSRVT_ERR_CORRUPT;
        uint64_t pal[256];
        uint64_t prev = 0;
        for (uint16_t k = 0; k < npal; ++k) {
            uint8_t tb[8] = {0};
            if ((rc = cur_read(c, tb, es)) != GSRVT_OK) return rc;
            uint64_t d = rd_u64_le(tb) & mask;
            prev = (prev + d) & mask;
            pal[k] = prev;
        }
        uint8_t bits = 0;
        if ((rc = cur_u8(c, &bits)) != GSRVT_OK) return rc;
        if (bits == 0) {
            for (size_t j = 0; j < n; ++j) write_raw_bits_at(out_raw, j, dt, pal[0]);
            return GSRVT_OK;
        }
        if (bits != 1 && bits != 2 && bits != 4 && bits != 8) return GSRVT_ERR_CORRUPT;
        size_t need = (n * bits + 7) / 8;
        if (need > c->len - c->pos) return GSRVT_ERR_CORRUPT;
        const uint8_t *pk = c->data + c->pos;
        c->pos += need;
        uint32_t mbit = (1u << bits) - 1u;
        for (size_t j = 0; j < n; ++j) {
            size_t bit_off = j * bits;
            uint32_t id = (uint32_t)((pk[bit_off >> 3] >> (bit_off & 7)) & mbit);
            if (id >= npal) return GSRVT_ERR_CORRUPT;
            write_raw_bits_at(out_raw, j, dt, pal[id]);
        }
        return GSRVT_OK;
    }

    uint8_t *e_raw = (uint8_t *)malloc(nbytes);
    if (!e_raw) return GSRVT_ERR_MEM;

    if (mode == GSRVT_LL_RAW_SHUFFLE) {
        if (nbytes > c->len - c->pos) { free(e_raw); return GSRVT_ERR_CORRUPT; }
        byte_unshuffle(c->data + c->pos, e_raw, n, es);
        c->pos += nbytes;
    } else if (mode == GSRVT_LL_SPARSE) {
        uint32_t slen = 0;
        if ((rc = cur_u32(c, &slen)) != GSRVT_OK || slen > c->len - c->pos) {
            free(e_raw); return GSRVT_ERR_CORRUPT;
        }
        rc = sparse_decode_generic_raw(c->data + c->pos, slen, dt, e_raw, (uint64_t)n);
        c->pos += slen;
        if (rc != GSRVT_OK) { free(e_raw); return rc; }
    } else if (mode == GSRVT_LL_PRED) {
        if (rows < 2 || cols < 2 || rows * cols != n || es > 4) {
            free(e_raw); return GSRVT_ERR_CORRUPT;
        }
        if (rows + nbytes > c->len - c->pos) { free(e_raw); return GSRVT_ERR_CORRUPT; }
        const uint8_t *modes = c->data + c->pos;
        c->pos += rows;
        uint8_t *res_raw = (uint8_t *)malloc(nbytes);
        if (!res_raw) { free(e_raw); return GSRVT_ERR_MEM; }
        byte_unshuffle(c->data + c->pos, res_raw, n, es);
        c->pos += nbytes;
        for (size_t r = 0; r < rows; ++r) {
            uint8_t m = modes[r];
            if (m >= 4) { free(res_raw); free(e_raw); return GSRVT_ERR_CORRUPT; }
            for (size_t col = 0; col < cols; ++col) {
                uint64_t dv = read_raw_bits_at(res_raw, r * cols + col, dt);
                uint64_t left = (col > 0) ? read_raw_bits_at(e_raw, r * cols + col - 1, dt) : 0;
                uint64_t up   = (r > 0)   ? read_raw_bits_at(e_raw, (r - 1) * cols + col, dt) : 0;
                uint64_t ul   = (r > 0 && col > 0) ? read_raw_bits_at(e_raw, (r - 1) * cols + col - 1, dt) : 0;
                uint64_t pr = (m == 0) ? 0 : (m == 1) ? left : (m == 2) ? up : paeth_pred_u64(left, up, ul, mask);
                write_raw_bits_at(e_raw, r * cols + col, dt, (dv + pr) & mask);
            }
        }
        free(res_raw);
    } else {
        free(e_raw);
        return GSRVT_ERR_CORRUPT;
    }

    for (size_t j = 0; j < n; ++j) {
        uint64_t hb = x_hat ? f64_to_raw_bits_clamped(x_hat[j], dt) : 0;
        uint64_t d  = read_raw_bits_at(e_raw, j, dt);
        uint64_t o  = (raw_to_ord(hb, dt) + d) & mask;
        write_raw_bits_at(out_raw, j, dt, ord_to_raw(o, dt));
    }
    free(e_raw);
    return GSRVT_OK;
}

/* =========================================================================
 * Orthonormal Separable 2D DCT-II (for is_spatial_grid == 1 tiles)
 * ========================================================================= */

static inline void dct1d_ortho(const double *in, double *out, size_t n) {
    double s0 = sqrt(1.0 / (double)n);
    double sk = sqrt(2.0 / (double)n);
    for (size_t k = 0; k < n; ++k) {
        double sum = 0.0;
        for (size_t i = 0; i < n; ++i) {
            sum += in[i] * cos((M_PI / (double)n) * ((double)i + 0.5) * (double)k);
        }
        out[k] = sum * ((k == 0) ? s0 : sk);
    }
}

static inline void idct1d_ortho(const double *in, double *out, size_t n) {
    double s0 = sqrt(1.0 / (double)n);
    double sk = sqrt(2.0 / (double)n);
    for (size_t i = 0; i < n; ++i) {
        double sum = in[0] * s0;
        for (size_t k = 1; k < n; ++k) {
            sum += in[k] * sk * cos((M_PI / (double)n) * ((double)i + 0.5) * (double)k);
        }
        out[i] = sum;
    }
}

static inline void dct2d_ortho(const double *in, double *out, size_t tr, size_t tc) {
    double tmp[256], row_in[64], row_out[64];
    for (size_t r = 0; r < tr; ++r) {
        dct1d_ortho(in + r * tc, tmp + r * tc, tc);
    }
    for (size_t c = 0; c < tc; ++c) {
        for (size_t r = 0; r < tr; ++r) row_in[r] = tmp[r * tc + c];
        dct1d_ortho(row_in, row_out, tr);
        for (size_t r = 0; r < tr; ++r) out[r * tc + c] = row_out[r];
    }
}

static inline void idct2d_ortho(const double *in, double *out, size_t tr, size_t tc) {
    double tmp[256], row_in[64], row_out[64];
    for (size_t c = 0; c < tc; ++c) {
        for (size_t r = 0; r < tr; ++r) row_in[r] = in[r * tc + c];
        idct1d_ortho(row_in, row_out, tr);
        for (size_t r = 0; r < tr; ++r) tmp[r * tc + c] = row_out[r];
    }
    for (size_t r = 0; r < tr; ++r) {
        idct1d_ortho(tmp + r * tc, out + r * tc, tc);
    }
}

/* =========================================================================
 * N-D Geometry Helpers
 * ========================================================================= */

typedef struct {
    uint8_t  rank;
    uint64_t shape[GSRVT_MAX_RANK];
    uint64_t strides[GSRVT_MAX_RANK];
    uint32_t tile[GSRVT_MAX_RANK];
    uint64_t tile_strides[GSRVT_MAX_RANK];
    uint64_t grid[GSRVT_MAX_RANK];
    uint64_t grid_strides[GSRVT_MAX_RANK];
    uint32_t tile_elems;
    uint64_t total_elems;
    uint64_t total_tiles;
} Geom;

static inline int geom_init(Geom *g, uint8_t rank, const uint64_t *shape, const uint32_t *tile) {
    if (rank < 1 || rank > GSRVT_MAX_RANK || !shape || !tile) return GSRVT_ERR_ARG;
    memset(g, 0, sizeof(*g));
    g->rank = rank;
    uint64_t tot = 1, te = 1, tt = 1;
    for (int d = rank - 1; d >= 0; --d) {
        if (shape[d] == 0 || tile[d] == 0) return GSRVT_ERR_ARG;
        g->shape[d] = shape[d];
        g->tile[d]  = tile[d];
        g->strides[d] = tot;
        if (mul_overflow_u64(tot, shape[d], &tot)) return GSRVT_ERR_OVERFLOW;
        g->tile_strides[d] = te;
        if (mul_overflow_u64(te, (uint64_t)tile[d], &te)) return GSRVT_ERR_OVERFLOW;
        uint64_t gd = (shape[d] - 1) / (uint64_t)tile[d] + 1;
        g->grid[d] = gd;
        g->grid_strides[d] = tt;
        if (mul_overflow_u64(tt, gd, &tt)) return GSRVT_ERR_OVERFLOW;
    }
    if (te > 4096) return GSRVT_ERR_ARG;
    g->tile_elems = (uint32_t)te;
    g->total_elems = tot;
    g->total_tiles = tt;
    return GSRVT_OK;
}

static inline void geom_tile_base(const Geom *g, uint64_t tid, uint64_t *base) {
    for (int d = 0; d < g->rank; ++d) {
        uint64_t tc = (tid / g->grid_strides[d]) % g->grid[d];
        base[d] = tc * (uint64_t)g->tile[d];
    }
}

/* Extract raw tile bytes + valid mask from contiguous row-major tensor */
static void geom_extract_tile_raw(const Geom *g, const uint8_t *src, uint8_t dt,
                                  uint64_t tid, uint8_t *tile_raw, uint8_t *valid_mask) {
    size_t es = gsrvt_dtype_size(dt);
    uint64_t base[GSRVT_MAX_RANK];
    geom_tile_base(g, tid, base);
    uint32_t P = g->tile_elems;
    memset(tile_raw, 0, (size_t)P * es);
    for (uint32_t j = 0; j < P; ++j) {
        uint64_t lin = 0;
        uint8_t ok = 1;
        for (int d = 0; d < g->rank; ++d) {
            uint64_t loc = ((uint64_t)j / g->tile_strides[d]) % (uint64_t)g->tile[d];
            uint64_t c = base[d] + loc;
            if (c >= g->shape[d]) { ok = 0; break; }
            lin += c * g->strides[d];
        }
        valid_mask[j] = ok;
        if (ok) memcpy(tile_raw + (size_t)j * es, src + lin * es, es);
    }
}

static void geom_scatter_tile_raw(const Geom *g, uint8_t *dst, uint8_t dt,
                                  uint64_t tid, const uint8_t *tile_raw) {
    size_t es = gsrvt_dtype_size(dt);
    uint64_t base[GSRVT_MAX_RANK];
    geom_tile_base(g, tid, base);
    uint32_t P = g->tile_elems;
    for (uint32_t j = 0; j < P; ++j) {
        uint64_t lin = 0;
        uint8_t ok = 1;
        for (int d = 0; d < g->rank; ++d) {
            uint64_t loc = ((uint64_t)j / g->tile_strides[d]) % (uint64_t)g->tile[d];
            uint64_t c = base[d] + loc;
            if (c >= g->shape[d]) { ok = 0; break; }
            lin += c * g->strides[d];
        }
        if (ok) memcpy(dst + lin * es, tile_raw + (size_t)j * es, es);
    }
}

/* =========================================================================
 * Helper A — Non-Finite & Outlier Pre-Strip (Finite Math Guarantee)
 * ========================================================================= */

typedef struct {
    uint32_t tile_local_idx;
    uint16_t lane;
    uint64_t raw_bits;
} ExcEntry;

static void extract_tile_finite(const uint8_t *tile_raw, const uint8_t *valid_mask,
                                uint32_t P, uint8_t dt, uint8_t pad_mode,
                                float outlier_sigma, int lossless_mode,
                                uint32_t tile_local_idx,
                                double *x_clean,
                                ExcEntry **exc_list, size_t *exc_len, size_t *exc_cap) {
    uint8_t is_exc[4096];
    double fvals[4096];
    uint16_t fidx[4096];
    size_t nfin = 0;
    double sum_fin = 0.0;
    int is_flt = dtype_is_float(dt);
    memset(is_exc, 0, P);

    for (uint32_t j = 0; j < P; ++j) {
        if (!valid_mask[j]) continue;
        uint64_t bits = read_raw_bits_at(tile_raw, j, dt);
        double v = raw_bits_to_f64(bits, dt);
        int push_exc = 0;
        if (is_flt && (isnan(v) || isinf(v))) push_exc = 1;
        else if (is_flt && lossless_mode && v == 0.0 && signbit(v)) push_exc = 1;
        if (push_exc) {
            is_exc[j] = 1;
            if (*exc_len == *exc_cap) {
                size_t nc = *exc_cap ? *exc_cap * 2 : 16;
                ExcEntry *ne = (ExcEntry *)realloc(*exc_list, nc * sizeof(ExcEntry));
                if (ne) { *exc_list = ne; *exc_cap = nc; }
            }
            if (*exc_len < *exc_cap) {
                (*exc_list)[(*exc_len)++] = (ExcEntry){ tile_local_idx, (uint16_t)j, bits };
            }
        } else {
            fvals[nfin] = fabs(v);
            fidx[nfin] = (uint16_t)j;
            nfin++;
            sum_fin += v;
        }
    }

    if (outlier_sigma > 0.0 && !lossless_mode && nfin >= 8) {
        double sorted[4096];
        memcpy(sorted, fvals, nfin * sizeof(double));
        qsort(sorted, nfin, sizeof(double), cmp_double);
        double med = sorted[nfin / 2];
        if (med > 0.0) {
            double thr = (double)outlier_sigma * med;
            sum_fin = 0.0;
            size_t new_nfin = 0;
            for (size_t k = 0; k < nfin; ++k) {
                uint16_t j = fidx[k];
                uint64_t bits = read_raw_bits_at(tile_raw, j, dt);
                double v = raw_bits_to_f64(bits, dt);
                if (fabs(v) > thr) {
                    is_exc[j] = 1;
                    if (*exc_len == *exc_cap) {
                        size_t nc = *exc_cap ? *exc_cap * 2 : 16;
                        ExcEntry *ne = (ExcEntry *)realloc(*exc_list, nc * sizeof(ExcEntry));
                        if (ne) { *exc_list = ne; *exc_cap = nc; }
                    }
                    if (*exc_len < *exc_cap) {
                        (*exc_list)[(*exc_len)++] = (ExcEntry){ tile_local_idx, j, bits };
                    }
                } else {
                    sum_fin += v;
                    new_nfin++;
                }
            }
            nfin = new_nfin;
        }
    }

    double fill = (pad_mode == GSRVT_PAD_TILE_MEAN && nfin > 0) ? (sum_fin / (double)nfin) : 0.0;
    for (uint32_t j = 0; j < P; ++j) {
        if (!valid_mask[j] || is_exc[j]) {
            x_clean[j] = fill;
        } else {
            uint64_t bits = read_raw_bits_at(tile_raw, j, dt);
            x_clean[j] = raw_bits_to_f64(bits, dt);
        }
    }
}

/* =========================================================================
 * Model Structs: Atomic L1 Slab, Motif, Depth-2 Intermediate Hot/Cold,
 * Residual Stage Codebooks, Spectrum Dicts
 * ========================================================================= */

typedef struct {
    uint8_t  n_terms;
    uint8_t  is_concat;
    uint16_t atom_id[GSRVT_MAX_SUB_TERMS];
    int8_t   ratio_q[GSRVT_MAX_SUB_TERMS];
    float    ratio_scale;
} InterRecipe;

typedef struct {
    uint32_t P;
    uint32_t d_atom;
    uint32_t m_sub;
    uint8_t  atom_fmt;
    uint8_t  use_dc_removal;
    uint8_t  sign_canon;
    uint8_t  q_mu_bits;
    uint8_t  q_w_bits;
    uint8_t  t_star;
    uint8_t  use_exact_spec;
    uint8_t  use_final_spec;
    uint8_t  f_cut;
    uint8_t  use_sparse_final;
    uint8_t  spec_tr, spec_tc;
    float    q_spec;
    float    mu_min, mu_max;
    float    log_min, log_max;
    float    tau_stop_eff;

    /* Tier-1 L1-pinned atomic codebook */
    uint32_t atomic_k;
    float    atomic_scale;
    uint64_t *atom_pos_mask; /* for TERNARY_MASK */
    uint64_t *atom_neg_mask; /* for TERNARY_MASK */
    float    *atomic_slab;   /* 64B-aligned [atomic_k * d_atom] */

    /* Exact unscaled H_motif */
    uint32_t motif_k;
    float    motif_scale;
    float    *motif_slab;    /* 64B-aligned [motif_k * P] */

    /* Depth-2 intermediate blocks (sorted descending by freq) */
    uint32_t inter_k;
    uint32_t hot_k;
    uint32_t cold_k;
    InterRecipe *all_recipes; /* [inter_k] serialized/re-expanded */
    float       *hot_slab;    /* 64B-aligned [hot_k * P] */

    /* Direct residual stage centroids C[0..t_star-1] */
    uint32_t k_stage[GSRVT_MAX_STAGES];
    float    cb_scale[GSRVT_MAX_STAGES];
    float    *cb_slabs[GSRVT_MAX_STAGES]; /* 64B-aligned [k_stage[t] * P] */

    /* Optional post-T* exact DCT-II dictionary */
    uint32_t spec_exact_k;
    float    *spec_exact_slab; /* [spec_exact_k * P] */

    /* Optional r-level cascade state */
    uint32_t dict_accepted_levels;
    uint32_t stage1_total_ids;
} Model;

static inline void model_free(Model *m) {
    if (!m) return;
    free(m->atom_pos_mask);
    free(m->atom_neg_mask);
    v9_aligned_free(m->atomic_slab);
    v9_aligned_free(m->motif_slab);
    free(m->all_recipes);
    v9_aligned_free(m->hot_slab);
    for (int t = 0; t < GSRVT_MAX_STAGES; ++t) v9_aligned_free(m->cb_slabs[t]);
    v9_aligned_free(m->spec_exact_slab);
    memset(m, 0, sizeof(*m));
}

static void reconstruct_recipe_to_tile(const Model *m, const InterRecipe *r,
                                       double scale, double *out) {
    uint32_t P = m->P;
    uint32_t da = m->d_atom;
    if (r->is_concat) {
        for (uint32_t s = 0; s < r->n_terms && (s + 1) * da <= P; ++s) {
            uint16_t aid = r->atom_id[s];
            if (aid >= m->atomic_k) continue;
            double coef = scale * ((double)r->ratio_q[s] * (double)r->ratio_scale);
            const float *ap = m->atomic_slab + (size_t)aid * da;
            double *dst = out + (size_t)s * da;
            for (uint32_t j = 0; j < da; ++j) dst[j] += coef * (double)ap[j];
        }
    } else {
        for (uint32_t s = 0; s < r->n_terms; ++s) {
            uint16_t aid = r->atom_id[s];
            if (aid >= m->atomic_k) continue;
            double coef = scale * ((double)r->ratio_q[s] * (double)r->ratio_scale);
            const float *ap = m->atomic_slab + (size_t)aid * da;
            for (uint32_t j = 0; j < da && j < P; ++j) out[j] += coef * (double)ap[j];
        }
    }
}

static inline int model_materialize_hot_slab(Model *m) {
    v9_aligned_free(m->hot_slab);
    m->hot_slab = NULL;
    if (m->hot_k > m->inter_k) m->hot_k = m->inter_k;
    m->cold_k = m->inter_k - m->hot_k;
    if (m->hot_k == 0) return GSRVT_OK;
    m->hot_slab = (float *)xaligned_calloc(64, (size_t)m->hot_k * m->P * sizeof(float));
    if (!m->hot_slab) return GSRVT_ERR_MEM;
    double tmp[4096];
    for (uint32_t h = 0; h < m->hot_k; ++h) {
        memset(tmp, 0, m->P * sizeof(double));
        reconstruct_recipe_to_tile(m, &m->all_recipes[h], 1.0, tmp);
        float *dst = m->hot_slab + (size_t)h * m->P;
        for (uint32_t j = 0; j < m->P; ++j) dst[j] = (float)tmp[j];
    }
    return GSRVT_OK;
}

static inline uint32_t quant_u_bits(double v, double vmin, double vmax, uint8_t bits) {
    uint32_t maxq = (1u << bits) - 1u;
    if (vmax <= vmin) return 0;
    double t = (v - vmin) / (vmax - vmin);
    if (t <= 0.0) return 0;
    if (t >= 1.0) return maxq;
    return (uint32_t)floor(t * (double)maxq + 0.5);
}

static inline double dequant_u_bits(uint32_t q, double vmin, double vmax, uint8_t bits) {
    uint32_t maxq = (1u << bits) - 1u;
    if (maxq == 0 || vmax <= vmin) return vmin;
    return vmin + ((double)q / (double)maxq) * (vmax - vmin);
}

/* Pack (sgn, wq) into 1 byte when q_w_bits <= 7, or 2 bytes when q_w_bits == 8 (never drops MSB!) */
static inline int emit_ws(Buf *out, uint8_t q_w_bits, uint8_t sgn, uint8_t wq) {
    if (q_w_bits <= 7) {
        return buf_u8(out, (uint8_t)((wq & 0x7Fu) | (sgn ? 0x80u : 0)));
    }
    int rc = buf_u8(out, (uint8_t)(sgn ? 1u : 0u));
    if (rc == GSRVT_OK) rc = buf_u8(out, wq);
    return rc;
}

static inline int read_ws(Cur *c, uint8_t q_w_bits, int *out_sgn, uint32_t *out_wq) {
    if (q_w_bits <= 7) {
        uint8_t ws = 0;
        int rc = cur_u8(c, &ws);
        if (rc != GSRVT_OK) return rc;
        *out_sgn = (ws & 0x80u) ? -1 : 1;
        *out_wq = (uint32_t)(ws & 0x7Fu);
        return GSRVT_OK;
    }
    uint8_t sb = 0, wb = 0;
    int rc = cur_u8(c, &sb);
    if (rc != GSRVT_OK) return rc;
    rc = cur_u8(c, &wb);
    if (rc != GSRVT_OK) return rc;
    if (sb > 1u) return GSRVT_ERR_CORRUPT;
    *out_sgn = sb ? -1 : 1;
    *out_wq = (uint32_t)wb;
    return GSRVT_OK;
}

/* =========================================================================
 * Cost-Gated r-Level Shared-Table Cascade (re-expands before Phase 2!)
 * ========================================================================= */

typedef struct {
    uint8_t  levels;          /* 0 = raw matrix, 1..dict_r_max = cascaded */
    float    raw_scale;
    int8_t   raw_q_deadzone;
    /* Per-level metadata saved via serialized bytes for clean encode/decode */
    uint8_t  *blob;
    size_t    blob_len;
} CascadeBlob;

/* Simple Gain-Shape 1-level compression of float matrix [K x D] -> serialized blob */
static int serialize_table_f32_cascaded(const float *mat, uint32_t K, uint32_t D,
                                        uint8_t dict_r_max, uint8_t res_dz,
                                        float eps_db, uint32_t min_savings,
                                        uint8_t sp_mode, int zstd_level,
                                        Buf *out, float *out_reexpanded,
                                        uint32_t *out_accepted_r) {
    uint64_t N = (uint64_t)K * D;
    /* Always copy exact original into out_reexpanded if no cascade accepted */
    if (out_reexpanded && N > 0) memcpy(out_reexpanded, mat, (size_t)N * sizeof(float));
    if (out_accepted_r) *out_accepted_r = 0;

    /* Baseline level 0: flat write_mat_auto_f32 */
    Buf base = {0};
    buf_u8(&base, 0); /* r = 0 */
    if (write_mat_auto_f32(&base, mat, N, sp_mode, 0.0f, 1) != GSRVT_OK) {
        int err = base.err; buf_free(&base); return err;
    }
    size_t best_z = zstd_compressed_size_only(base.data, base.len, zstd_level, NULL);

    if (dict_r_max == 0 || K < 8 || D < 4) {
        int rc = buf_put(out, base.data, base.len);
        buf_free(&base);
        return rc;
    }

    /* Try quantized int8 gain-shape base + sparse int8 residual cascade (r = 1..dict_r_max) */
    double orig_ss = 0.0;
    float max_abs = 0.0f;
    for (uint64_t i = 0; i < N; ++i) {
        double a = fabs((double)mat[i]);
        orig_ss += a * a;
        if ((float)a > max_abs) max_abs = (float)a;
    }
    if (max_abs == 0.0f) {
        int rc = buf_put(out, base.data, base.len);
        buf_free(&base);
        return rc;
    }

    float *cur_recon = (float *)malloc((size_t)N * sizeof(float));
    float *cur_res   = (float *)malloc((size_t)N * sizeof(float));
    int8_t *q_res    = (int8_t *)malloc((size_t)N);
    if (!cur_recon || !cur_res || !q_res) {
        free(cur_recon); free(cur_res); free(q_res);
        int rc = buf_put(out, base.data, base.len);
        buf_free(&base);
        return rc;
    }
    for (uint64_t i = 0; i < N; ++i) { cur_recon[i] = 0.0f; cur_res[i] = mat[i]; }

    /* Quantized GS residual pass per level */
    Buf best = base;
    uint32_t accepted = 0;
    float *best_recon = (float *)malloc((size_t)N * sizeof(float));
    if (best_recon) memcpy(best_recon, mat, (size_t)N * sizeof(float));

    for (uint8_t r = 1; r <= dict_r_max; ++r) {
        /* Compute per-row scale and pick small set of representative rows (K_sub <= K/2) */
        uint32_t K_sub = K / 2;
        if (K_sub < 2) break;
        float *row_scales = (float *)calloc(K, sizeof(float));
        uint8_t *row_ids  = (uint8_t *)calloc(K, 1);
        float *meta_cb    = (float *)calloc((size_t)K_sub * D, sizeof(float));
        if (!row_scales || !row_ids || !meta_cb) {
            free(row_scales); free(row_ids); free(meta_cb); break;
        }
        /* Pick K_sub evenly spaced unit-norm rows as meta centroids */
        for (uint32_t c = 0; c < K_sub; ++c) {
            uint32_t ri = (uint32_t)(((uint64_t)c * K) / K_sub);
            double norm = 0.0;
            for (uint32_t j = 0; j < D; ++j) norm += (double)cur_res[ri * D + j] * cur_res[ri * D + j];
            norm = sqrt(norm);
            if (norm > 1e-12) {
                for (uint32_t j = 0; j < D; ++j) meta_cb[c * D + j] = (float)(cur_res[ri * D + j] / norm);
            }
        }
        if (K_sub > 255) { free(row_scales); free(row_ids); free(meta_cb); break; }
        float res_max = 0.0f;
        for (uint32_t i = 0; i < K; ++i) {
            double best_dot = -1.0; uint32_t best_c = 0;
            for (uint32_t c = 0; c < K_sub; ++c) {
                double dot = 0.0;
                for (uint32_t j = 0; j < D; ++j) dot += (double)cur_res[i * D + j] * meta_cb[c * D + j];
                if (dot > best_dot) { best_dot = dot; best_c = c; }
            }
            if (best_dot < 0.0) best_dot = 0.0;
            row_ids[i] = (uint8_t)best_c;
            row_scales[i] = (float)best_dot;
            for (uint32_t j = 0; j < D; ++j) {
                float pred = row_scales[i] * meta_cb[best_c * D + j];
                float d = cur_res[i * D + j] - pred;
                if (fabsf(d) > res_max) res_max = fabsf(d);
            }
        }
        float rscale = (res_max > 0.0f) ? (res_max / 127.0f) : 1.0f;
        float mscale = 1.0f / 127.0f;
        double err_ss = 0.0;
        for (uint32_t i = 0; i < K; ++i) {
            uint32_t c = row_ids[i];
            for (uint32_t j = 0; j < D; ++j) {
                int qm = (int)lrintf(meta_cb[c * D + j] / mscale);
                if (qm < -127) qm = -127;
                if (qm > 127) qm = 127;
                float mc_hat = (float)qm * mscale;
                float pred = row_scales[i] * mc_hat;
                float d = cur_res[i * D + j] - pred;
                int qr = (int)lrintf(d / rscale);
                if (res_dz > 0 && abs(qr) <= (int)res_dz) qr = 0;
                if (qr < -127) qr = -127;
                if (qr > 127) qr = 127;
                q_res[i * D + j] = (int8_t)qr;
                float rec = pred + (float)qr * rscale;
                cur_recon[i * D + j] = rec;
                double diff = (double)mat[i * D + j] - (double)rec;
                err_ss += diff * diff;
            }
        }
        double dist_db = 0.0;
        if (err_ss > 0.0 && orig_ss > 0.0) {
            double snr = 10.0 * log10(orig_ss / err_ss);
            if (snr < 60.0) dist_db = 60.0 - snr;
        }

        Buf cand = {0};
        buf_u8(&cand, 1); /* cascaded flag */
        buf_u32(&cand, K_sub);
        buf_f32(&cand, mscale);
        buf_f32(&cand, rscale);
        int8_t *q_meta = (int8_t *)malloc((size_t)K_sub * D);
        if (q_meta) {
            for (size_t i = 0; i < (size_t)K_sub * D; ++i) {
                int qm = (int)lrintf(meta_cb[i] / mscale);
                if (qm < -127) qm = -127;
                if (qm > 127) qm = 127;
                q_meta[i] = (int8_t)qm;
            }
            write_mat_auto_i8(&cand, q_meta, (uint64_t)K_sub * D, sp_mode);
            free(q_meta);
        }
        buf_put(&cand, row_ids, K);
        buf_put(&cand, row_scales, K * sizeof(float));
        write_mat_auto_i8(&cand, q_res, N, sp_mode);

        size_t zc = zstd_compressed_size_only(cand.data, cand.len, zstd_level, NULL);
        if (dist_db <= (double)eps_db && zc + min_savings < best_z) {
            buf_free(&best);
            best = cand;
            best_z = zc;
            accepted = r;
            if (best_recon) memcpy(best_recon, cur_recon, (size_t)N * sizeof(float));
        } else {
            buf_free(&cand);
        }
        free(row_scales); free(row_ids); free(meta_cb);
        break; /* 1 clean recursive meta-level covers shared tables without bloat */
    }

    if (out_reexpanded && best_recon) memcpy(out_reexpanded, best_recon, (size_t)N * sizeof(float));
    if (out_accepted_r) *out_accepted_r = accepted;
    int rc = buf_put(out, best.data, best.len);
    buf_free(&best);
    free(best_recon); free(cur_recon); free(cur_res); free(q_res);
    return rc;
}

static inline int deserialize_table_f32_cascaded(Cur *c, float *out, uint32_t K, uint32_t D) {
    uint8_t flag = 0;
    int rc = cur_u8(c, &flag);
    if (rc != GSRVT_OK) return rc;
    uint64_t N = (uint64_t)K * D;
    if (flag == 0) return read_mat_auto_f32(c, out, N);
    if (flag != 1) return GSRVT_ERR_CORRUPT;
    uint32_t K_sub = 0;
    float mscale = 0.0f, rscale = 0.0f;
    if ((rc = cur_u32(c, &K_sub)) != GSRVT_OK ||
        (rc = cur_f32(c, &mscale)) != GSRVT_OK ||
        (rc = cur_f32(c, &rscale)) != GSRVT_OK) return rc;
    if (K_sub == 0 || K_sub > 255 || K_sub > K) return GSRVT_ERR_CORRUPT;
    int8_t *q_meta = (int8_t *)malloc((size_t)K_sub * D);
    uint8_t *row_ids = (uint8_t *)malloc(K);
    float *row_scales = (float *)malloc((size_t)K * sizeof(float));
    int8_t *q_res = (int8_t *)malloc((size_t)N);
    if (!q_meta || !row_ids || !row_scales || !q_res) {
        free(q_meta); free(row_ids); free(row_scales); free(q_res);
        return GSRVT_ERR_MEM;
    }
    if ((rc = read_mat_auto_i8(c, q_meta, (uint64_t)K_sub * D)) != GSRVT_OK ||
        (rc = cur_read(c, row_ids, K)) != GSRVT_OK ||
        (rc = cur_read(c, row_scales, (size_t)K * sizeof(float))) != GSRVT_OK ||
        (rc = read_mat_auto_i8(c, q_res, N)) != GSRVT_OK) {
        free(q_meta); free(row_ids); free(row_scales); free(q_res);
        return rc;
    }
    for (uint32_t i = 0; i < K; ++i) {
        uint8_t cid = row_ids[i];
        if (cid >= K_sub) {
            free(q_meta); free(row_ids); free(row_scales); free(q_res);
            return GSRVT_ERR_CORRUPT;
        }
        for (uint32_t j = 0; j < D; ++j) {
            out[i * D + j] = row_scales[i] * ((float)q_meta[cid * D + j] * mscale) +
                             (float)q_res[i * D + j] * rscale;
        }
    }
    free(q_meta); free(row_ids); free(row_scales); free(q_res);
    return GSRVT_OK;
}

static inline int model_serialize(Model *m, const GSRVTConfig *cfg, Buf *out, uint32_t *accepted_r) {
    uint32_t total_r = 0;
    buf_u32(out, m->P);
    buf_u32(out, m->d_atom);
    buf_u32(out, m->m_sub);
    buf_u8(out, m->atom_fmt);
    buf_u8(out, m->use_dc_removal);
    buf_u8(out, m->sign_canon);
    buf_u8(out, m->q_mu_bits);
    buf_u8(out, m->q_w_bits);
    buf_u8(out, m->t_star);
    buf_u8(out, m->use_exact_spec);
    buf_u8(out, m->use_final_spec);
    buf_u8(out, m->f_cut);
    buf_u8(out, m->use_sparse_final);
    buf_u8(out, m->spec_tr);
    buf_u8(out, m->spec_tc);
    buf_f32(out, m->q_spec);
    buf_f32(out, m->mu_min); buf_f32(out, m->mu_max);
    buf_f32(out, m->log_min); buf_f32(out, m->log_max);
    buf_f32(out, m->tau_stop_eff);

    /* Atomic codebook */
    buf_u32(out, m->atomic_k);
    buf_f32(out, m->atomic_scale);
    if (m->atomic_k > 0) {
        if (m->atom_fmt == GSRVT_ATOM_TERNARY_MASK) {
            for (uint32_t k = 0; k < m->atomic_k; ++k) {
                buf_u64(out, m->atom_pos_mask[k]);
                buf_u64(out, m->atom_neg_mask[k]);
            }
        } else if (m->atom_fmt == GSRVT_ATOM_INT8) {
            int8_t *qa = (int8_t *)malloc((size_t)m->atomic_k * m->d_atom);
            if (!qa) return GSRVT_ERR_MEM;
            float inv = (m->atomic_scale > 0.0f) ? (1.0f / m->atomic_scale) : 0.0f;
            for (size_t i = 0; i < (size_t)m->atomic_k * m->d_atom; ++i) {
                int q = (int)lrintf(m->atomic_slab[i] * inv);
                if (q < -127) q = -127;
                if (q > 127) q = 127;
                qa[i] = (int8_t)q;
                m->atomic_slab[i] = (float)q * m->atomic_scale;
            }
            write_mat_auto_i8(out, qa, (uint64_t)m->atomic_k * m->d_atom, cfg->use_sparse_final);
            free(qa);
        } else { /* FP16 */
            for (size_t i = 0; i < (size_t)m->atomic_k * m->d_atom; ++i) {
                uint16_t h = f32_to_f16(m->atomic_slab[i]);
                m->atomic_slab[i] = f16_to_f32(h);
                buf_u16(out, h);
            }
        }
    }

    /* H_motif */
    buf_u32(out, m->motif_k);
    buf_f32(out, m->motif_scale);
    if (m->motif_k > 0) {
        uint32_t acc = 0;
        /* Keep exact H_motif un-degraded so exact motif matches stay within tau_stop_eff */
        if (serialize_table_f32_cascaded(m->motif_slab, m->motif_k, m->P,
                                         0, 0,
                                         0.0f, cfg->dict_min_savings,
                                         cfg->use_sparse_final, cfg->zstd_level,
                                         out, m->motif_slab, &acc) != GSRVT_OK) return GSRVT_ERR_MEM;
        total_r += acc;
    }

    /* Depth-2 intermediate recipes */
    buf_u32(out, m->inter_k);
    buf_u32(out, m->hot_k);
    for (uint32_t i = 0; i < m->inter_k; ++i) {
        const InterRecipe *r = &m->all_recipes[i];
        buf_u8(out, r->n_terms);
        buf_u8(out, r->is_concat);
        buf_f32(out, r->ratio_scale);
        for (uint8_t s = 0; s < r->n_terms; ++s) {
            buf_u16(out, r->atom_id[s]);
            buf_u8(out, (uint8_t)r->ratio_q[s]);
        }
    }

    /* Stage codebooks C[0..t_star-1] */
    for (int t = 0; t < m->t_star; ++t) {
        buf_u32(out, m->k_stage[t]);
        buf_f32(out, m->cb_scale[t]);
        if (m->k_stage[t] > 0) {
            uint32_t acc = 0;
            if (serialize_table_f32_cascaded(m->cb_slabs[t], m->k_stage[t], m->P,
                                             cfg->dict_r_max, cfg->dict_res_deadzone,
                                             cfg->eps_dict_db, cfg->dict_min_savings,
                                             cfg->use_sparse_final, cfg->zstd_level,
                                             out, m->cb_slabs[t], &acc) != GSRVT_OK) return GSRVT_ERR_MEM;
            total_r += acc;
        }
    }

    /* Optional exact spectrum dict */
    buf_u32(out, m->spec_exact_k);
    if (m->spec_exact_k > 0) {
        write_mat_auto_f32(out, m->spec_exact_slab, (uint64_t)m->spec_exact_k * m->P,
                           cfg->use_sparse_final, 0.0f, 1);
    }

    /* CRITICAL INVARIANT: re-materialize hot slab from updated atomic_slab so Phase 2 == Phase 3 */
    if (model_materialize_hot_slab(m) != GSRVT_OK) return GSRVT_ERR_MEM;
    m->dict_accepted_levels = total_r;
    if (accepted_r) *accepted_r = total_r;
    return out->err;
}

#define GSRVT_MAX_TABLE (1u << 24)     /* numbers in the unpacked tables: a small file cannot ask for a large memory */
static inline int model_deserialize(const uint8_t *buf, size_t len, Model *m) {
    memset(m, 0, sizeof(*m));
    Cur c = { buf, len, 0 };
    int rc = GSRVT_OK;
    if ((rc = cur_u32(&c, &m->P)) != GSRVT_OK ||
        (rc = cur_u32(&c, &m->d_atom)) != GSRVT_OK ||
        (rc = cur_u32(&c, &m->m_sub)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->atom_fmt)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->use_dc_removal)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->sign_canon)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->q_mu_bits)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->q_w_bits)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->t_star)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->use_exact_spec)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->use_final_spec)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->f_cut)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->use_sparse_final)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->spec_tr)) != GSRVT_OK ||
        (rc = cur_u8(&c, &m->spec_tc)) != GSRVT_OK ||
        (rc = cur_f32(&c, &m->q_spec)) != GSRVT_OK ||
        (rc = cur_f32(&c, &m->mu_min)) != GSRVT_OK ||
        (rc = cur_f32(&c, &m->mu_max)) != GSRVT_OK ||
        (rc = cur_f32(&c, &m->log_min)) != GSRVT_OK ||
        (rc = cur_f32(&c, &m->log_max)) != GSRVT_OK ||
        (rc = cur_f32(&c, &m->tau_stop_eff)) != GSRVT_OK) return rc;

    if (m->P == 0 || m->P > 4096 || m->d_atom == 0 || m->d_atom > m->P ||
        m->t_star > GSRVT_MAX_STAGES || m->atom_fmt > GSRVT_ATOM_FP16 ||
        m->q_mu_bits < 1 || m->q_mu_bits > 8 || m->q_w_bits < 1 || m->q_w_bits > 8) {
        return GSRVT_ERR_CORRUPT;
    }

    if ((rc = cur_u32(&c, &m->atomic_k)) != GSRVT_OK ||
        (rc = cur_f32(&c, &m->atomic_scale)) != GSRVT_OK) return rc;
    if (m->atomic_k > 4096) return GSRVT_ERR_CORRUPT;
    if (m->atomic_k > 0) {
        m->atomic_slab = (float *)xaligned_calloc(64, (size_t)m->atomic_k * m->d_atom * sizeof(float));
        if (!m->atomic_slab) goto nomem;
        if (m->atom_fmt == GSRVT_ATOM_TERNARY_MASK) {
            if (m->d_atom > 64) goto corrupt;
            m->atom_pos_mask = (uint64_t *)calloc(m->atomic_k, sizeof(uint64_t));
            m->atom_neg_mask = (uint64_t *)calloc(m->atomic_k, sizeof(uint64_t));
            if (!m->atom_pos_mask || !m->atom_neg_mask) goto nomem;
            for (uint32_t k = 0; k < m->atomic_k; ++k) {
                uint64_t pm = 0, nm = 0;
                if ((rc = cur_u64(&c, &pm)) != GSRVT_OK ||
                    (rc = cur_u64(&c, &nm)) != GSRVT_OK) goto fail;
                if ((pm & nm) != 0 || (pm | nm) == 0) goto corrupt;
                m->atom_pos_mask[k] = pm;
                m->atom_neg_mask[k] = nm;
                uint64_t both = pm | nm;
                int nnz = 0;
                for (uint32_t j = 0; j < m->d_atom; ++j) if (both & (1ULL << j)) nnz++;
                float inv = (nnz > 0) ? (1.0f / sqrtf((float)nnz)) : 0.0f;
                for (uint32_t j = 0; j < m->d_atom; ++j) {
                    if (pm & (1ULL << j)) m->atomic_slab[k * m->d_atom + j] = inv;
                    else if (nm & (1ULL << j)) m->atomic_slab[k * m->d_atom + j] = -inv;
                }
            }
        } else if (m->atom_fmt == GSRVT_ATOM_INT8) {
            int8_t *qa = (int8_t *)malloc((size_t)m->atomic_k * m->d_atom);
            if (!qa) goto nomem;
            rc = read_mat_auto_i8(&c, qa, (uint64_t)m->atomic_k * m->d_atom);
            if (rc != GSRVT_OK) { free(qa); goto fail; }
            for (size_t i = 0; i < (size_t)m->atomic_k * m->d_atom; ++i) {
                m->atomic_slab[i] = (float)qa[i] * m->atomic_scale;
            }
            free(qa);
        } else {
            for (size_t i = 0; i < (size_t)m->atomic_k * m->d_atom; ++i) {
                uint16_t h = 0;
                if ((rc = cur_u16(&c, &h)) != GSRVT_OK) goto fail;
                m->atomic_slab[i] = f16_to_f32(h);
            }
        }
    }

    if ((rc = cur_u32(&c, &m->motif_k)) != GSRVT_OK ||
        (rc = cur_f32(&c, &m->motif_scale)) != GSRVT_OK) goto fail;
    if (m->motif_k > 4096) goto corrupt;
    if (m->motif_k > 0) {
        m->motif_slab = (float *)xaligned_calloc(64, (size_t)m->motif_k * m->P * sizeof(float));
        if (!m->motif_slab) goto nomem;
        if ((rc = deserialize_table_f32_cascaded(&c, m->motif_slab, m->motif_k, m->P)) != GSRVT_OK) goto fail;
    }

    if ((rc = cur_u32(&c, &m->inter_k)) != GSRVT_OK ||
        (rc = cur_u32(&c, &m->hot_k)) != GSRVT_OK) goto fail;
    if (m->inter_k > 65536 || m->hot_k > m->inter_k) goto corrupt;
    if (m->inter_k > 0) {
        m->all_recipes = (InterRecipe *)calloc(m->inter_k, sizeof(InterRecipe));
        if (!m->all_recipes) goto nomem;
        for (uint32_t i = 0; i < m->inter_k; ++i) {
            InterRecipe *r = &m->all_recipes[i];
            if ((rc = cur_u8(&c, &r->n_terms)) != GSRVT_OK ||
                (rc = cur_u8(&c, &r->is_concat)) != GSRVT_OK ||
                (rc = cur_f32(&c, &r->ratio_scale)) != GSRVT_OK) goto fail;
            if (r->n_terms > GSRVT_MAX_SUB_TERMS) goto corrupt;
            for (uint8_t s = 0; s < r->n_terms; ++s) {
                uint8_t rq = 0;
                if ((rc = cur_u16(&c, &r->atom_id[s])) != GSRVT_OK ||
                    (rc = cur_u8(&c, &rq)) != GSRVT_OK) goto fail;
                if (r->atom_id[s] >= m->atomic_k) goto corrupt;
                r->ratio_q[s] = (int8_t)rq;
            }
        }
    }

    uint32_t stage1_ids = 1u + m->motif_k + m->inter_k;
    for (int t = 0; t < m->t_star; ++t) {
        if ((rc = cur_u32(&c, &m->k_stage[t])) != GSRVT_OK ||
            (rc = cur_f32(&c, &m->cb_scale[t])) != GSRVT_OK) goto fail;
        if (m->k_stage[t] > 4096) goto corrupt;
        if (m->k_stage[t] > 0) {
            m->cb_slabs[t] = (float *)xaligned_calloc(64, (size_t)m->k_stage[t] * m->P * sizeof(float));
            if (!m->cb_slabs[t]) goto nomem;
            if ((rc = deserialize_table_f32_cascaded(&c, m->cb_slabs[t], m->k_stage[t], m->P)) != GSRVT_OK) goto fail;
        }
        if (t == 0) stage1_ids += m->k_stage[0];
    }
    m->stage1_total_ids = stage1_ids;

    if ((rc = cur_u32(&c, &m->spec_exact_k)) != GSRVT_OK) goto fail;
    if (m->spec_exact_k > 65536 || ((uint64_t)m->spec_exact_k + m->hot_k) * m->P > GSRVT_MAX_TABLE) goto corrupt;
    if (m->spec_exact_k > 0) {
        m->spec_exact_slab = (float *)xaligned_calloc(64, (size_t)m->spec_exact_k * m->P * sizeof(float));
        if (!m->spec_exact_slab) goto nomem;
        if ((rc = read_mat_auto_f32(&c, m->spec_exact_slab, (uint64_t)m->spec_exact_k * m->P)) != GSRVT_OK) goto fail;
    }

    if ((rc = model_materialize_hot_slab(m)) != GSRVT_OK) goto fail;
    if (c.pos != c.len) goto corrupt;
    return GSRVT_OK;

corrupt:
    rc = GSRVT_ERR_CORRUPT;
    goto fail;
nomem:
    rc = GSRVT_ERR_MEM;
fail:
    model_free(m);
    return rc;
}

/* =========================================================================
 * General Public Utilities & Default Config
 * ========================================================================= */

int gsrvt_abi_version(void) { return GSRVT_ABI_VERSION; }
uint32_t gsrvt_zstd_version(void) { return (uint32_t)ZSTD_versionNumber(); }

const char *gsrvt_error_string(int code) {
    switch (code) {
        case GSRVT_OK:              return "OK";
        case GSRVT_ERR_ARG:         return "invalid argument";
        case GSRVT_ERR_IO:          return "I/O error";
        case GSRVT_ERR_MEM:         return "out of memory";
        case GSRVT_ERR_FORMAT:      return "invalid file format or version";
        case GSRVT_ERR_CORRUPT:     return "corrupt archive or checksum mismatch";
        case GSRVT_ERR_ZSTD:        return "zstd compression/decompression error";
        case GSRVT_ERR_BOUNDS:      return "slice or index out of bounds";
        case GSRVT_ERR_OVERFLOW:    return "integer overflow";
        case GSRVT_ERR_UNSUPPORTED: return "unsupported operation";
        default:                    return "unknown error";
    }
}

void gsrvt_default_config(GSRVTConfig *cfg, uint8_t dtype,
                          uint8_t rank, const uint64_t *shape) {
    memset(cfg, 0, sizeof(*cfg));
    if (rank < 1) rank = 1;
    if (rank > GSRVT_MAX_RANK) rank = GSRVT_MAX_RANK;
    for (uint8_t d = 0; d < rank; ++d) cfg->tile[d] = 1;
    if (rank == 1) {
        uint64_t n = shape ? shape[0] : 16;
        cfg->tile[0] = (uint32_t)(n < 16 ? (n ? n : 1) : 16);
    } else if (rank == 2) {
        uint64_t r = shape ? shape[0] : 1;
        uint64_t c = shape ? shape[1] : 16;
        (void)r;
        cfg->tile[0] = 1; /* row-aligned default for fast vector/row fetch & MatVec */
        cfg->tile[1] = (uint32_t)(c < 16 ? (c ? c : 1) : 16);
    } else {
        uint64_t h = shape ? shape[rank - 2] : 4;
        uint64_t w = shape ? shape[rank - 1] : 4;
        cfg->tile[rank - 2] = (uint32_t)(h < 4 ? (h ? h : 1) : 4);
        cfg->tile[rank - 1] = (uint32_t)(w < 4 ? (w ? w : 1) : 4);
    }
    cfg->super_block_tiles = 256;
    cfg->pad_mode          = GSRVT_PAD_ZERO;
    cfg->is_spatial_grid   = (rank >= 2) ? 0 : 0;
    cfg->atom_fmt          = dtype_is_float(dtype) ? GSRVT_ATOM_INT8 : GSRVT_ATOM_TERNARY_MASK;
    cfg->use_dc_removal    = 0;
    cfg->d_atom            = 0; /* auto */
    cfg->k0                = 64;
    cfg->m_motif           = 16;
    cfg->min_motif_freq    = 2;
    cfg->k_inter_max       = 256;
    cfg->m_hot             = 64;
    cfg->s_int_max         = 2;
    cfg->sign_canon        = 1;
    cfg->t_star            = 2;
    cfg->q_mu_bits         = 8;
    cfg->q_w_bits          = 7; /* 1-byte packed (1b sign + 7b log-RMS); 8 uses 2B lossless MSB */
    cfg->k_stage[0]        = 64;
    cfg->k_stage[1]        = 64;
    cfg->k_stage[2]        = 32;
    cfg->k_stage[3]        = 32;
    cfg->tau_sim[0]        = 0.85f;
    cfg->tau_sim[1]        = 0.75f;
    cfg->tau_sim[2]        = 0.65f;
    cfg->tau_sim[3]        = 0.55f;
    cfg->tau_stop          = dtype_is_float(dtype) ? 0.01f : 0.5f;
    cfg->outlier_sigma     = 0.0f;
    cfg->use_exact_spec    = 0;
    cfg->use_final_spec    = 0;
    cfg->f_cut             = 0;
    cfg->use_sparse_final  = 1; /* auto cost-gated */
    cfg->q_spec            = 0.1f;
    cfg->sparse_zero_tol   = 0.0f;
    cfg->dict_r_max        = 1;
    cfg->dict_res_deadzone = 0;
    cfg->lossless_mode     = 0;
    cfg->use_mmap          = 1;
    cfg->eps_dict_db       = 0.1f;
    cfg->dict_min_savings  = 16;
    cfg->seq_mode          = GSRVT_SEQ_NONE;
    cfg->force_mode        = GSRVT_MODE_AUTO;
    cfg->zstd_level        = 3;
    cfg->write_stats_tail  = 1;
    cfg->gop_len           = 16;
    cfg->cut_sad_thresh    = 0.0f; /* 0 = disabled */
    cfg->tau_skip          = 0.0f;
    cfg->zstd_dict_cap     = 32768;
    cfg->max_train_tiles   = 4096;
}

/* =========================================================================
 * Phase 1 Helpers: Hashing, Leader Seeding + Weighted K-Means,
 * Atomic Codebook (Ternary/INT8/FP16), Depth-2 Intermediate Recipes
 * ========================================================================= */

static inline void normalize_vec_unit_rms(double *v, uint32_t d) {
    double rms = safe_rms_masked(v, NULL, d);
    if (rms > 1e-12) {
        double inv = 1.0 / rms;
        for (uint32_t j = 0; j < d; ++j) v[j] *= inv;
    }
}

static inline void canonicalize_sign_inplace(double *v, uint32_t d, int *out_sgn) {
    int sgn = 1;
    double best_a = 0.0;
    double best_v = 0.0;
    for (uint32_t j = 0; j < d; ++j) {
        double a = fabs(v[j]);
        if (a > best_a + 1e-12) { best_a = a; best_v = v[j]; }
    }
    if (best_v < 0.0) {
        sgn = -1;
        for (uint32_t j = 0; j < d; ++j) v[j] = -v[j];
    }
    if (out_sgn) *out_sgn = sgn;
}

/* Train up to K_max unit-RMS centroids using leader seeding + k-means */
static uint32_t train_unit_kmeans(const double *vecs, const double *weights,
                                  size_t n_vecs, uint32_t dim,
                                  uint32_t k_max, double tau_sim,
                                  int zero_mean, int sign_canon,
                                  float *out_cb) {
    if (n_vecs == 0 || k_max == 0 || dim == 0) return 0;
    double *cents = (double *)calloc((size_t)k_max * dim, sizeof(double));
    double *sums  = (double *)calloc((size_t)k_max * dim, sizeof(double));
    double *wsum  = (double *)calloc(k_max, sizeof(double));
    uint32_t *asgn = (uint32_t *)malloc(n_vecs * sizeof(uint32_t));
    if (!cents || !sums || !wsum || !asgn) {
        free(cents); free(sums); free(wsum); free(asgn); return 0;
    }

    uint32_t K = 0;
    /* Leader seeding: deterministic scan */
    for (size_t i = 0; i < n_vecs; ++i) {
        const double *x = vecs + i * dim;
        double xrms = safe_rms_masked(x, NULL, dim);
        if (xrms <= 1e-12) continue;
        double best_cos = -2.0;
        for (uint32_t c = 0; c < K; ++c) {
            const double *cp = cents + (size_t)c * dim;
            double dot = 0.0;
            for (uint32_t j = 0; j < dim; ++j) dot += x[j] * cp[j];
            double cosv = dot / (double)dim;
            if (sign_canon) cosv = fabs(cosv);
            if (cosv > best_cos) best_cos = cosv;
        }
        if (K == 0 || (best_cos < tau_sim && K < k_max)) {
            double *dst = cents + (size_t)K * dim;
            for (uint32_t j = 0; j < dim; ++j) dst[j] = x[j] / xrms;
            if (zero_mean) {
                double mu = 0.0;
                for (uint32_t j = 0; j < dim; ++j) mu += dst[j];
                mu /= (double)dim;
                for (uint32_t j = 0; j < dim; ++j) dst[j] -= mu;
            }
            if (sign_canon) canonicalize_sign_inplace(dst, dim, NULL);
            normalize_vec_unit_rms(dst, dim);
            K++;
        }
    }
    if (K == 0) { free(cents); free(sums); free(wsum); free(asgn); return 0; }

    /* Weighted k-means refinement (6 iterations) */
    for (int it = 0; it < 6; ++it) {
        memset(sums, 0, (size_t)K * dim * sizeof(double));
        memset(wsum, 0, (size_t)K * sizeof(double));
        for (size_t i = 0; i < n_vecs; ++i) {
            const double *x = vecs + i * dim;
            double best_abs = -1.0;
            uint32_t best_c = 0;
            double best_sgn = 1.0;
            for (uint32_t c = 0; c < K; ++c) {
                const double *cp = cents + (size_t)c * dim;
                double dot = 0.0;
                for (uint32_t j = 0; j < dim; ++j) dot += x[j] * cp[j];
                double val = sign_canon ? fabs(dot) : dot;
                if (val > best_abs) {
                    best_abs = val;
                    best_c = c;
                    best_sgn = (sign_canon && dot < 0.0) ? -1.0 : 1.0;
                }
            }
            asgn[i] = best_c;
            double w = weights ? weights[i] : 1.0;
            wsum[best_c] += w;
            double *sp = sums + (size_t)best_c * dim;
            for (uint32_t j = 0; j < dim; ++j) sp[j] += w * best_sgn * x[j];
        }
        for (uint32_t c = 0; c < K; ++c) {
            if (wsum[c] <= 0.0) continue;
            double *cp = cents + (size_t)c * dim;
            double inv = 1.0 / wsum[c];
            for (uint32_t j = 0; j < dim; ++j) cp[j] = sums[c * dim + j] * inv;
            if (zero_mean) {
                double mu = 0.0;
                for (uint32_t j = 0; j < dim; ++j) mu += cp[j];
                mu /= (double)dim;
                for (uint32_t j = 0; j < dim; ++j) cp[j] -= mu;
            }
            if (sign_canon) canonicalize_sign_inplace(cp, dim, NULL);
            normalize_vec_unit_rms(cp, dim);
        }
    }

    for (uint32_t c = 0; c < K; ++c) {
        for (uint32_t j = 0; j < dim; ++j) out_cb[c * dim + j] = (float)cents[c * dim + j];
    }
    free(cents); free(sums); free(wsum); free(asgn);
    return K;
}

typedef struct { uint64_t key; uint32_t count; uint32_t first_idx; } FreqSlot;

static inline int cmp_freq_desc(const void *a, const void *b) {
    const FreqSlot *x = (const FreqSlot *)a, *y = (const FreqSlot *)b;
    if (y->count != x->count) return (y->count > x->count) ? 1 : -1;
    return (x->first_idx > y->first_idx) - (x->first_idx < y->first_idx);
}

/* Match single tile against atom codebook (d_atom) via best cosine/dot */
static uint16_t match_atomic_sub(const Model *m, const double *sub,
                                 double *out_coef, int sign_canon) {
    uint32_t da = m->d_atom;
    double best_score = -1.0;
    uint16_t best_a = 0;
    double best_c = 0.0;
    for (uint32_t a = 0; a < m->atomic_k; ++a) {
        const float *ap = m->atomic_slab + (size_t)a * da;
        double dot = 0.0;
        for (uint32_t j = 0; j < da; ++j) dot += sub[j] * (double)ap[j];
        /* Note: atoms are unit-RMS, so ||a||^2 == da (or 1.0 for ternary unit-norm) */
        double aa = 0.0;
        for (uint32_t j = 0; j < da; ++j) aa += (double)ap[j] * (double)ap[j];
        if (aa <= 1e-18) continue;
        double coef = dot / aa;
        if (!sign_canon && coef < 0.0) continue;
        double score = fabs(dot) / sqrt(aa);
        if (score > best_score) { best_score = score; best_a = (uint16_t)a; best_c = coef; }
    }
    if (out_coef) *out_coef = best_c;
    return best_a;
}

static inline uint64_t recipe_hash_key(const InterRecipe *r) {
    Buf b = {0};
    buf_u8(&b, r->n_terms);
    buf_u8(&b, r->is_concat);
    for (uint8_t s = 0; s < r->n_terms; ++s) {
        buf_u16(&b, r->atom_id[s]);
        buf_u8(&b, (uint8_t)r->ratio_q[s]);
    }
    uint64_t h = hash_bytes64(b.data, b.len);
    buf_free(&b);
    return h;
}

static inline int recipe_equal(const InterRecipe *a, const InterRecipe *b) {
    if (a->n_terms != b->n_terms || a->is_concat != b->is_concat) return 0;
    for (uint8_t s = 0; s < a->n_terms; ++s) {
        if (a->atom_id[s] != b->atom_id[s] || a->ratio_q[s] != b->ratio_q[s]) return 0;
    }
    return 1;
}

/* Compute exact stage-1 best match (motif / I_hot / I_cold / C[0]) for a residual d */
static uint32_t match_stage1_id(const Model *m, const double *d, const uint8_t *mask,
                                double tau_stop_eff, int *out_sgn, double *out_w) {
    uint32_t P = m->P;
    /* 1. Check H_motif (unscaled exact sign, stops immediately!) */
    for (uint32_t k = 0; k < m->motif_k; ++k) {
        const float *mp = m->motif_slab + (size_t)k * P;
        double diff[4096];
        for (uint32_t j = 0; j < P; ++j) diff[j] = d[j] - (double)mp[j];
        if (safe_rms_masked(diff, mask, P) <= tau_stop_eff) {
            if (out_sgn) *out_sgn = 1;
            if (out_w) *out_w = 1.0;
            return 1u + k;
        }
    }

    uint32_t best_id = 0;
    double best_err = DBL_MAX;
    int best_sgn = 1;
    double best_w = 0.0;

    /* Helper lambda-style macro for unit-RMS basis vector comparison */
    uint32_t base_hot = 1u + m->motif_k;
    for (uint32_t h = 0; h < m->hot_k; ++h) {
        const float *bp = m->hot_slab + (size_t)h * P;
        double dot = 0.0, bb = 0.0;
        for (uint32_t j = 0; j < P; ++j) {
            if (mask && !mask[j]) continue;
            dot += d[j] * (double)bp[j];
            bb  += (double)bp[j] * (double)bp[j];
        }
        if (bb <= 1e-18) continue;
        double coef = dot / bb;
        if (!m->sign_canon && coef < 0.0) coef = 0.0;
        double err = 0.0;
        for (uint32_t j = 0; j < P; ++j) {
            if (mask && !mask[j]) continue;
            double e = d[j] - coef * (double)bp[j];
            err += e * e;
        }
        if (err < best_err) {
            best_err = err;
            best_id = base_hot + h;
            best_sgn = (coef < 0.0) ? -1 : 1;
            best_w = fabs(coef);
        }
    }

    uint32_t base_cold = base_hot + m->hot_k;
    double tmp[4096];
    for (uint32_t ci = 0; ci < m->cold_k; ++ci) {
        memset(tmp, 0, P * sizeof(double));
        reconstruct_recipe_to_tile(m, &m->all_recipes[m->hot_k + ci], 1.0, tmp);
        double dot = 0.0, bb = 0.0;
        for (uint32_t j = 0; j < P; ++j) {
            if (mask && !mask[j]) continue;
            dot += d[j] * tmp[j];
            bb  += tmp[j] * tmp[j];
        }
        if (bb <= 1e-18) continue;
        double coef = dot / bb;
        if (!m->sign_canon && coef < 0.0) coef = 0.0;
        double err = 0.0;
        for (uint32_t j = 0; j < P; ++j) {
            if (mask && !mask[j]) continue;
            double e = d[j] - coef * tmp[j];
            err += e * e;
        }
        if (err < best_err) {
            best_err = err;
            best_id = base_cold + ci;
            best_sgn = (coef < 0.0) ? -1 : 1;
            best_w = fabs(coef);
        }
    }

    uint32_t base_cb = base_cold + m->cold_k;
    if (m->t_star >= 1) {
        for (uint32_t k = 0; k < m->k_stage[0]; ++k) {
            const float *bp = m->cb_slabs[0] + (size_t)k * P;
            double dot = 0.0, bb = 0.0;
            for (uint32_t j = 0; j < P; ++j) {
                if (mask && !mask[j]) continue;
                dot += d[j] * (double)bp[j];
                bb  += (double)bp[j] * (double)bp[j];
            }
            if (bb <= 1e-18) continue;
            double coef = dot / bb;
            if (!m->sign_canon && coef < 0.0) coef = 0.0;
            double err = 0.0;
            for (uint32_t j = 0; j < P; ++j) {
                if (mask && !mask[j]) continue;
                double e = d[j] - coef * (double)bp[j];
                err += e * e;
            }
            if (err < best_err) {
                best_err = err;
                best_id = base_cb + k;
                best_sgn = (coef < 0.0) ? -1 : 1;
                best_w = fabs(coef);
            }
        }
    }

    if (out_sgn) *out_sgn = best_sgn;
    if (out_w) *out_w = best_w;
    return best_id;
}

static inline void fetch_stage1_recon(const Model *m, uint32_t id, int sgn, double w_hat, double *out) {
    uint32_t P = m->P;
    if (id == 0) return;
    if (id <= m->motif_k) {
        const float *mp = m->motif_slab + (size_t)(id - 1) * P;
        for (uint32_t j = 0; j < P; ++j) out[j] += (double)mp[j];
        return;
    }
    uint32_t off = id - 1 - m->motif_k;
    double s = (double)sgn * w_hat;
    if (off < m->hot_k) {
        const float *hp = m->hot_slab + (size_t)off * P;
        for (uint32_t j = 0; j < P; ++j) out[j] += s * (double)hp[j];
        return;
    }
    off -= m->hot_k;
    if (off < m->cold_k) {
        reconstruct_recipe_to_tile(m, &m->all_recipes[m->hot_k + off], s, out);
        return;
    }
    off -= m->cold_k;
    if (m->t_star >= 1 && off < m->k_stage[0]) {
        const float *cp = m->cb_slabs[0] + (size_t)off * P;
        for (uint32_t j = 0; j < P; ++j) out[j] += s * (double)cp[j];
    }
}

/* Reconstruct a single lane (used by MatVec exception-overwrite delta adjustment!) */
static inline double recon_stage1_lane(const Model *m, uint32_t id, int sgn, double w_hat, uint32_t lane) {
    if (id == 0 || lane >= m->P) return 0.0;
    if (id <= m->motif_k) {
        return (double)m->motif_slab[(size_t)(id - 1) * m->P + lane];
    }
    uint32_t off = id - 1 - m->motif_k;
    double s = (double)sgn * w_hat;
    if (off < m->hot_k) {
        return s * (double)m->hot_slab[(size_t)off * m->P + lane];
    }
    off -= m->hot_k;
    if (off < m->cold_k) {
        const InterRecipe *r = &m->all_recipes[m->hot_k + off];
        double val = 0.0;
        uint32_t da = m->d_atom;
        if (r->is_concat) {
            uint32_t slot = lane / da;
            uint32_t sub  = lane % da;
            if (slot < r->n_terms && r->atom_id[slot] < m->atomic_k) {
                val = s * ((double)r->ratio_q[slot] * (double)r->ratio_scale) *
                      (double)m->atomic_slab[(size_t)r->atom_id[slot] * da + sub];
            }
        } else {
            for (uint8_t k = 0; k < r->n_terms; ++k) {
                if (r->atom_id[k] < m->atomic_k) {
                    val += s * ((double)r->ratio_q[k] * (double)r->ratio_scale) *
                           (double)m->atomic_slab[(size_t)r->atom_id[k] * da + lane];
                }
            }
        }
        return val;
    }
    off -= m->cold_k;
    if (m->t_star >= 1 && off < m->k_stage[0]) {
        return s * (double)m->cb_slabs[0][(size_t)off * m->P + lane];
    }
    return 0.0;
}

/* =========================================================================
 * Phase 1: Train Complete GS-RVQ-T Model on Sampled Tiles
 * ========================================================================= */

static int train_model(const Geom *g, const uint8_t *raw_data, uint8_t dt,
                       const GSRVTConfig *cfg, Model *m) {
    memset(m, 0, sizeof(*m));
    uint32_t P = g->tile_elems;
    m->P = P;
    m->atom_fmt = cfg->atom_fmt;
    m->use_dc_removal = cfg->use_dc_removal;
    m->sign_canon = cfg->sign_canon;
    m->q_mu_bits = (cfg->q_mu_bits >= 4 && cfg->q_mu_bits <= 8) ? cfg->q_mu_bits : 8;
    m->q_w_bits  = (cfg->q_w_bits >= 4 && cfg->q_w_bits <= 8) ? cfg->q_w_bits : 7;
    m->t_star    = (cfg->t_star >= 1 && cfg->t_star <= GSRVT_MAX_STAGES) ? cfg->t_star : 2;
    m->use_exact_spec = (cfg->is_spatial_grid && g->rank >= 2 &&
                         g->tile[g->rank - 2] > 1 && g->tile[g->rank - 1] > 1 && P <= 256)
                        ? cfg->use_exact_spec : 0;
    m->use_final_spec = (cfg->is_spatial_grid && g->rank >= 2 &&
                         g->tile[g->rank - 2] > 1 && g->tile[g->rank - 1] > 1 && P <= 256)
                        ? cfg->use_final_spec : 0;
    m->f_cut = cfg->f_cut;
    m->q_spec = (cfg->q_spec > 0.0f) ? cfg->q_spec : 0.1f;
    m->use_sparse_final = cfg->use_sparse_final;
    if (g->rank >= 2) {
        m->spec_tr = (uint8_t)(g->tile[g->rank - 2] <= 64 ? g->tile[g->rank - 2] : 1);
        m->spec_tc = (uint8_t)(g->tile[g->rank - 1] <= 64 ? g->tile[g->rank - 1] : 1);
    }
    m->tau_stop_eff = (cfg->tau_stop > 1e-12f) ? cfg->tau_stop : 1e-12f;

    /* Pick valid d_atom dividing P (and <= 64 if TERNARY_MASK) */
    uint32_t da = cfg->d_atom;
    if (da == 0 || da > P || (P % da) != 0) {
        da = (P >= 8 && (P % 8) == 0) ? 8 : (P >= 4 && (P % 4) == 0) ? 4 : P;
    }
    if (m->atom_fmt == GSRVT_ATOM_TERNARY_MASK && da > 64) {
        uint32_t best = 0;
        for (uint32_t d = 64; d >= 1; --d) {
            if ((P % d) == 0) { best = d; break; }
        }
        if (best >= 2) da = best;
        else m->atom_fmt = GSRVT_ATOM_INT8;
    }
    m->d_atom = da;
    m->m_sub  = P / da;

    /* Deterministic uniform sample up to max_train_tiles */
    size_t max_samp = cfg->max_train_tiles ? cfg->max_train_tiles : 4096;
    size_t n_samp = (g->total_tiles < max_samp) ? (size_t)g->total_tiles : max_samp;
    if (n_samp == 0) return GSRVT_OK;

    size_t es = gsrvt_dtype_size(dt);
    double *tiles_d = (double *)calloc(n_samp * P, sizeof(double));
    uint8_t *masks  = (uint8_t *)calloc(n_samp * P, 1);
    uint8_t *raw_t  = (uint8_t *)malloc((size_t)P * es);
    double *log_rms = (double *)malloc(n_samp * sizeof(double));
    if (!tiles_d || !masks || !raw_t || !log_rms) {
        free(tiles_d); free(masks); free(raw_t); free(log_rms); return GSRVT_ERR_MEM;
    }

    double mu_min = DBL_MAX, mu_max = -DBL_MAX;
    size_t n_lr = 0;
    ExcEntry *dummy_exc = NULL; size_t de_len = 0, de_cap = 0;
    for (size_t si = 0; si < n_samp; ++si) {
        uint64_t tid = (n_samp == g->total_tiles) ? (uint64_t)si
                     : ((uint64_t)si * g->total_tiles) / n_samp;
        geom_extract_tile_raw(g, raw_data, dt, tid, raw_t, masks + si * P);
        extract_tile_finite(raw_t, masks + si * P, P, dt, cfg->pad_mode,
                            cfg->outlier_sigma, cfg->lossless_mode, (uint32_t)si,
                            tiles_d + si * P, &dummy_exc, &de_len, &de_cap);
        de_len = 0; /* discard sample exc list */
        if (m->use_dc_removal) {
            double sum = 0.0; size_t cnt = 0;
            for (uint32_t j = 0; j < P; ++j) if (masks[si * P + j]) { sum += tiles_d[si * P + j]; cnt++; }
            double mu = cnt ? (sum / (double)cnt) : 0.0;
            if (mu < mu_min) mu_min = mu;
            if (mu > mu_max) mu_max = mu;
        }
    }
    free(dummy_exc);
    free(raw_t);
    if (!m->use_dc_removal || mu_min > mu_max) { mu_min = 0.0; mu_max = 0.0; }
    m->mu_min = (float)mu_min;
    m->mu_max = (float)mu_max;

    /* Remove quantized DC and identify active tiles */
    uint8_t *active = (uint8_t *)calloc(n_samp, 1);
    if (!active) { free(tiles_d); free(masks); free(log_rms); return GSRVT_ERR_MEM; }
    size_t n_act = 0;
    for (size_t si = 0; si < n_samp; ++si) {
        if (m->use_dc_removal) {
            double sum = 0.0; size_t cnt = 0;
            for (uint32_t j = 0; j < P; ++j) if (masks[si * P + j]) { sum += tiles_d[si * P + j]; cnt++; }
            double mu = cnt ? (sum / (double)cnt) : 0.0;
            uint32_t qm = quant_u_bits(mu, mu_min, mu_max, m->q_mu_bits);
            double muh = dequant_u_bits(qm, mu_min, mu_max, m->q_mu_bits);
            for (uint32_t j = 0; j < P; ++j) tiles_d[si * P + j] -= muh;
        }
        double rms = safe_rms_masked(tiles_d + si * P, masks + si * P, P);
        if (rms > (double)m->tau_stop_eff) {
            active[si] = 1;
            n_act++;
            log_rms[n_lr++] = log(rms);
        }
    }
    if (n_lr == 0) {
        m->log_min = logf(m->tau_stop_eff);
        m->log_max = m->log_min + 1.0f;
        free(active); free(tiles_d); free(masks); free(log_rms);
        return GSRVT_OK;
    }
    qsort(log_rms, n_lr, sizeof(double), cmp_double);
    double lmin = log_rms[0];
    if (log((double)m->tau_stop_eff) < lmin) lmin = log((double)m->tau_stop_eff);
    size_t p999 = (size_t)((double)(n_lr - 1) * 0.999);
    double lmax = log_rms[p999] + 0.5;
    if (lmax <= lmin + 0.1) lmax = lmin + 1.0;
    m->log_min = (float)lmin;
    m->log_max = (float)lmax;
    free(log_rms);

    /* Step 3: Exact unscaled H_motif pre-bypass */
    if (cfg->m_motif > 0 && n_act > 0) {
        double max_abs = 0.0;
        for (size_t si = 0; si < n_samp; ++si) {
            if (!active[si]) continue;
            for (uint32_t j = 0; j < P; ++j) {
                double a = fabs(tiles_d[si * P + j]);
                if (a > max_abs) max_abs = a;
            }
        }
        float ms = (max_abs > 0.0) ? (float)(max_abs / 127.0) : 1.0f;
        m->motif_scale = ms;
        typedef struct { uint64_t h; size_t idx; } HI;
        HI *his = (HI *)malloc(n_act * sizeof(HI));
        int8_t *qt = (int8_t *)malloc(P);
        if (his && qt) {
            size_t nh = 0;
            for (size_t si = 0; si < n_samp; ++si) {
                if (!active[si]) continue;
                for (uint32_t j = 0; j < P; ++j) {
                    int q = (int)lrintf((float)tiles_d[si * P + j] / ms);
                    if (q < -127) q = -127;
                    if (q > 127) q = 127;
                    qt[j] = (int8_t)q;
                }
                his[nh].h = hash_bytes64(qt, P);
                his[nh].idx = si;
                nh++;
            }
            /* Count via simple O(n log n) with local struct helper below */
            FreqSlot *slots = (FreqSlot *)malloc(nh * sizeof(FreqSlot));
            if (slots) {
                size_t nslots = 0;
                for (size_t i = 0; i < nh; ++i) {
                    int found = 0;
                    for (size_t s = 0; s < nslots; ++s) {
                        if (slots[s].key == his[i].h) { slots[s].count++; found = 1; break; }
                    }
                    if (!found && nslots < 4096) {
                        slots[nslots].key = his[i].h;
                        slots[nslots].count = 1;
                        slots[nslots].first_idx = (uint32_t)his[i].idx;
                        nslots++;
                    }
                }
                qsort(slots, nslots, sizeof(FreqSlot), cmp_freq_desc);
                uint32_t keep = 0;
                uint32_t minf = cfg->min_motif_freq ? cfg->min_motif_freq : 2;
                for (size_t s = 0; s < nslots && keep < cfg->m_motif; ++s) {
                    if (slots[s].count >= minf) keep++;
                    else break;
                }
                if (keep > 0) {
                    m->motif_slab = (float *)xaligned_calloc(64, (size_t)keep * P * sizeof(float));
                    if (m->motif_slab) {
                        for (uint32_t k = 0; k < keep; ++k) {
                            size_t si = slots[k].first_idx;
                            for (uint32_t j = 0; j < P; ++j) {
                                m->motif_slab[k * P + j] = (float)tiles_d[si * P + j];
                            }
                        }
                        m->motif_k = keep;
                    }
                }
                free(slots);
            }
        }
        free(his); free(qt);
        /* Remove tiles hitting H_motif from active pool for subsequent stages */
        for (size_t si = 0; si < n_samp; ++si) {
            if (!active[si]) continue;
            for (uint32_t k = 0; k < m->motif_k; ++k) {
                double diff[4096];
                for (uint32_t j = 0; j < P; ++j) diff[j] = tiles_d[si * P + j] - m->motif_slab[k * P + j];
                if (safe_rms_masked(diff, masks + si * P, P) <= m->tau_stop_eff) {
                    active[si] = 0; n_act--; break;
                }
            }
        }
    }

    /* Step 4: Build Tiny L1-Pinned Atomic Codebook A[0..K0-1] (len d_atom) */
    if (cfg->k0 > 0 && n_act > 0) {
        size_t n_sub = n_act * m->m_sub;
        if (n_sub > 8192) n_sub = 8192;
        double *sub_vecs = (double *)malloc(n_sub * da * sizeof(double));
        if (sub_vecs) {
            size_t filled = 0;
            for (size_t si = 0; si < n_samp && filled < n_sub; ++si) {
                if (!active[si]) continue;
                for (uint32_t s = 0; s < m->m_sub && filled < n_sub; ++s) {
                    double *dst = sub_vecs + filled * da;
                    for (uint32_t j = 0; j < da; ++j) dst[j] = tiles_d[si * P + s * da + j];
                    if (safe_rms_masked(dst, NULL, da) <= 1e-12) continue;
                    normalize_vec_unit_rms(dst, da);
                    if (m->sign_canon) canonicalize_sign_inplace(dst, da, NULL);
                    filled++;
                }
            }
            if (filled > 0) {
                uint32_t kcap = (cfg->k0 > 512) ? 512 : cfg->k0;
                float *raw_a = (float *)xaligned_calloc(64, (size_t)kcap * da * sizeof(float));
                if (raw_a) {
                    uint32_t ak = train_unit_kmeans(sub_vecs, NULL, filled, da, kcap,
                                                    0.90, 0, m->sign_canon, raw_a);
                    if (ak > 0) {
                        m->atomic_k = ak;
                        if (m->atom_fmt == GSRVT_ATOM_TERNARY_MASK && da <= 64) {
                            m->atom_pos_mask = (uint64_t *)calloc(ak, sizeof(uint64_t));
                            m->atom_neg_mask = (uint64_t *)calloc(ak, sizeof(uint64_t));
                            m->atomic_slab = (float *)xaligned_calloc(64, (size_t)ak * da * sizeof(float));
                            if (m->atom_pos_mask && m->atom_neg_mask && m->atomic_slab) {
                                uint32_t kept = 0;
                                for (uint32_t k = 0; k < ak; ++k) {
                                    uint64_t pm = 0, nm = 0;
                                    double mx = 0.0;
                                    for (uint32_t j = 0; j < da; ++j) {
                                        double v = fabs((double)raw_a[k * da + j]);
                                        if (v > mx) mx = v;
                                    }
                                    double thr = 0.35 * mx;
                                    int nnz = 0;
                                    for (uint32_t j = 0; j < da; ++j) {
                                        if (raw_a[k * da + j] >= thr) { pm |= (1ULL << j); nnz++; }
                                        else if (raw_a[k * da + j] <= -thr) { nm |= (1ULL << j); nnz++; }
                                    }
                                    if (nnz == 0) {
                                        /* Force largest magnitude lane so (pos|neg) != 0 */
                                        uint32_t bj = 0; double bv = 0.0;
                                        for (uint32_t j = 0; j < da; ++j) {
                                            if (fabs((double)raw_a[k * da + j]) >= bv) { bv = fabs((double)raw_a[k * da + j]); bj = j; }
                                        }
                                        if (raw_a[k * da + bj] >= 0.0f) pm |= (1ULL << bj);
                                        else nm |= (1ULL << bj);
                                        nnz = 1;
                                    }
                                    m->atom_pos_mask[kept] = pm;
                                    m->atom_neg_mask[kept] = nm;
                                    float inv = 1.0f / sqrtf((float)nnz);
                                    for (uint32_t j = 0; j < da; ++j) {
                                        if (pm & (1ULL << j)) m->atomic_slab[kept * da + j] = inv;
                                        else if (nm & (1ULL << j)) m->atomic_slab[kept * da + j] = -inv;
                                    }
                                    kept++;
                                }
                                m->atomic_k = kept;
                            }
                            v9_aligned_free(raw_a);
                        } else {
                            float mx = 0.0f;
                            for (size_t i = 0; i < (size_t)ak * da; ++i) {
                                float a = fabsf(raw_a[i]);
                                if (a > mx) mx = a;
                            }
                            m->atomic_scale = (mx > 0.0f) ? (mx / 127.0f) : 1.0f;
                            m->atomic_slab = raw_a;
                        }
                    } else {
                        v9_aligned_free(raw_a);
                    }
                }
            }
            free(sub_vecs);
        }
    }

    /* Step 5: Build Depth-2 Intermediate Table I[0..K_inter-1] with Break-Even Gate */
    if (m->atomic_k > 0 && cfg->k_inter_max > 0 && n_act > 0 &&
        ((m->m_sub >= 2 && m->m_sub <= GSRVT_MAX_SUB_TERMS) || (m->m_sub == 1 && cfg->s_int_max >= 2))) {
        typedef struct { InterRecipe r; uint64_t h; uint32_t freq; } CandR;
        size_t max_cand = n_act < 4096 ? n_act : 4096;
        CandR *cands = (CandR *)calloc(max_cand, sizeof(CandR));
        size_t ncands = 0;
        if (cands) {
            for (size_t si = 0; si < n_samp && ncands < max_cand; ++si) {
                if (!active[si]) continue;
                InterRecipe rec;
                memset(&rec, 0, sizeof(rec));
                double coefs[GSRVT_MAX_SUB_TERMS] = {0};
                if (m->m_sub >= 2) {
                    rec.is_concat = 1;
                    rec.n_terms = (uint8_t)m->m_sub;
                    for (uint32_t s = 0; s < m->m_sub; ++s) {
                        rec.atom_id[s] = match_atomic_sub(m, tiles_d + si * P + s * da,
                                                          &coefs[s], m->sign_canon);
                    }
                } else {
                    /* OMP superposition over full-tile atomic codebook */
                    rec.is_concat = 0;
                    double res[4096];
                    memcpy(res, tiles_d + si * P, P * sizeof(double));
                    uint32_t st = (cfg->s_int_max < GSRVT_MAX_SUB_TERMS) ? cfg->s_int_max : 4;
                    if (st < 1) st = 1;
                    for (uint32_t s = 0; s < st; ++s) {
                        double c = 0.0;
                        uint16_t aid = match_atomic_sub(m, res, &c, m->sign_canon);
                        if (fabs(c) <= 1e-12) break;
                        rec.atom_id[rec.n_terms] = aid;
                        coefs[rec.n_terms] = c;
                        rec.n_terms++;
                        const float *ap = m->atomic_slab + (size_t)aid * da;
                        for (uint32_t j = 0; j < da; ++j) res[j] -= c * (double)ap[j];
                    }
                }
                if (rec.n_terms == 0) continue;
                /* Factor out outer magnitude S & sign sgn so ratios repeat across scales! */
                double max_c = 0.0;
                double lead_c = coefs[0];
                for (uint8_t s = 0; s < rec.n_terms; ++s) {
                    if (fabs(coefs[s]) > max_c) { max_c = fabs(coefs[s]); lead_c = coefs[s]; }
                }
                if (max_c <= 1e-12) continue;
                double osgn = (m->sign_canon && lead_c < 0.0) ? -1.0 : 1.0;
                rec.ratio_scale = 1.0f / 15.0f; /* compact 4-bit-like ratio quantization enhances reuse! */
                for (uint8_t s = 0; s < rec.n_terms; ++s) {
                    double rel = (coefs[s] / (osgn * max_c));
                    int rq = (int)lrintf(rel * 15.0);
                    if (rq < -15) rq = -15;
                    if (rq > 15) rq = 15;
                    rec.ratio_q[s] = (int8_t)rq;
                }
                uint64_t h = recipe_hash_key(&rec);
                int found = 0;
                for (size_t k = 0; k < ncands; ++k) {
                    if (cands[k].h == h && recipe_equal(&cands[k].r, &rec)) {
                        cands[k].freq++; found = 1; break;
                    }
                }
                if (!found) {
                    cands[ncands].r = rec;
                    cands[ncands].h = h;
                    cands[ncands].freq = 1;
                    ncands++;
                }
            }
            /* Strict Disk Break-Even Gate: f_k * (r_atomic_B - b_inter_B) > c_recipe_B */
            uint32_t kept = 0;
            for (size_t k = 0; k < ncands; ++k) {
                uint32_t nt = cands[k].r.n_terms;
                int r_atomic_b = (int)(nt * 2);      /* 1B atom ID + 1B scale per term */
                int b_inter_b  = 2;                  /* 1B inter ID + 1B outer scale */
                int c_recipe_b = (int)(2 + nt * 3);  /* recipe overhead on disk */
                if ((int)cands[k].freq * (r_atomic_b - b_inter_b) > c_recipe_b) {
                    cands[kept++] = cands[k];
                }
            }
            /* Sort surviving recipes descending by freq (insertion/shell sort) */
            for (uint32_t i = 1; i < kept; ++i) {
                CandR cur = cands[i];
                uint32_t j = i;
                while (j > 0 && cands[j - 1].freq < cur.freq) { cands[j] = cands[j - 1]; j--; }
                cands[j] = cur;
            }
            if (kept > cfg->k_inter_max) kept = cfg->k_inter_max;
            if (kept > 0) {
                m->all_recipes = (InterRecipe *)calloc(kept, sizeof(InterRecipe));
                if (m->all_recipes) {
                    for (uint32_t i = 0; i < kept; ++i) m->all_recipes[i] = cands[i].r;
                    m->inter_k = kept;
                    m->hot_k = (cfg->m_hot < kept) ? cfg->m_hot : kept;
                    model_materialize_hot_slab(m);
                }
            }
            free(cands);
        }
    }

    /* Step 6: Closed-loop residual GS-RVQ codebooks C[0..t_star-1] */
    double *stage_vecs = (double *)malloc(n_samp * P * sizeof(double));
    if (stage_vecs) {
        for (int t = 0; t < m->t_star; ++t) {
            size_t nv = 0;
            for (size_t si = 0; si < n_samp; ++si) {
                if (!active[si]) continue;
                double rms = safe_rms_masked(tiles_d + si * P, masks + si * P, P);
                if (rms <= (double)m->tau_stop_eff) { active[si] = 0; continue; }
                double *dst = stage_vecs + nv * P;
                for (uint32_t j = 0; j < P; ++j) dst[j] = masks[si * P + j] ? (tiles_d[si * P + j] / rms) : 0.0;
                nv++;
            }
            if (nv == 0) break;
            uint32_t kcap = cfg->k_stage[t];
            if (kcap == 0) continue;
            if (kcap > 255) kcap = 255;
            float *cb = (float *)xaligned_calloc(64, (size_t)kcap * P * sizeof(float));
            if (!cb) break;
            uint32_t kt = train_unit_kmeans(stage_vecs, NULL, nv, P, kcap,
                                            cfg->tau_sim[t], m->use_dc_removal,
                                            m->sign_canon, cb);
            if (kt == 0) { free(cb); break; }
            float mx = 0.0f;
            for (size_t i = 0; i < (size_t)kt * P; ++i) {
                float a = fabsf(cb[i]);
                if (a > mx) mx = a;
            }
            m->cb_scale[t] = (mx > 0.0f) ? (mx / 127.0f) : 1.0f;
            m->cb_slabs[t] = cb;
            m->k_stage[t] = kt;

            /* Closed-loop residual update in raw value space */
            for (size_t si = 0; si < n_samp; ++si) {
                if (!active[si]) continue;
                double *dp = tiles_d + si * P;
                const uint8_t *mp = masks + si * P;
                if (t == 0) {
                    int sgn = 1; double w = 0.0;
                    uint32_t id = match_stage1_id(m, dp, mp, m->tau_stop_eff, &sgn, &w);
                    if (id == 0) continue;
                    uint32_t qw = quant_u_bits(log(fmax(w, (double)m->tau_stop_eff)),
                                               m->log_min, m->log_max, m->q_w_bits);
                    double wh = safe_exp_floor(dequant_u_bits(qw, m->log_min, m->log_max, m->q_w_bits), dt);
                    double rec[4096] = {0};
                    fetch_stage1_recon(m, id, sgn, wh, rec);
                    for (uint32_t j = 0; j < P; ++j) dp[j] -= rec[j];
                } else {
                    double best_err = DBL_MAX; uint32_t best_k = 0;
                    int best_sgn = 1; double best_w = 0.0;
                    for (uint32_t k = 0; k < kt; ++k) {
                        const float *cp = cb + (size_t)k * P;
                        double dot = 0.0, bb = 0.0;
                        for (uint32_t j = 0; j < P; ++j) {
                            if (!mp[j]) continue;
                            dot += dp[j] * (double)cp[j];
                            bb  += (double)cp[j] * (double)cp[j];
                        }
                        if (bb <= 1e-18) continue;
                        double coef = dot / bb;
                        if (!m->sign_canon && coef < 0.0) coef = 0.0;
                        double err = 0.0;
                        for (uint32_t j = 0; j < P; ++j) {
                            if (!mp[j]) continue;
                            double e = dp[j] - coef * (double)cp[j];
                            err += e * e;
                        }
                        if (err < best_err) {
                            best_err = err; best_k = k;
                            best_sgn = (coef < 0.0) ? -1 : 1; best_w = fabs(coef);
                        }
                    }
                    uint32_t qw = quant_u_bits(log(fmax(best_w, (double)m->tau_stop_eff)),
                                               m->log_min, m->log_max, m->q_w_bits);
                    double wh = safe_exp_floor(dequant_u_bits(qw, m->log_min, m->log_max, m->q_w_bits), dt);
                    for (uint32_t j = 0; j < P; ++j) {
                        dp[j] -= (double)best_sgn * wh * (double)cb[best_k * P + j];
                    }
                }
            }
        }
        free(stage_vecs);
    }

    m->stage1_total_ids = 1u + m->motif_k + m->inter_k + m->k_stage[0];
    free(active);
    free(tiles_d);
    free(masks);
    return GSRVT_OK;
}

/* =========================================================================
 * Phase 2: Adaptive Per-Super-Block Encoder (and Phase 3 Bounds-Safe Decoder)
 * ========================================================================= */

typedef struct {
    uint64_t sb_idx;
    uint64_t tile_start;
    uint32_t n_tiles;
} SBInfo;

static inline SBInfo sb_info_for(const Geom *g, uint32_t sb_tiles, uint64_t sb_idx) {
    SBInfo s;
    s.sb_idx = sb_idx;
    s.tile_start = sb_idx * (uint64_t)sb_tiles;
    uint64_t rem = (s.tile_start < g->total_tiles) ? (g->total_tiles - s.tile_start) : 0;
    s.n_tiles = (rem < sb_tiles) ? (uint32_t)rem : sb_tiles;
    return s;
}

/* Pack valid elements of a super-block into a flat contiguous array (plus mapping) */
static size_t sb_pack_valid(const Geom *g, const SBInfo *sb, const uint8_t *src,
                            uint8_t dt, uint8_t *out_valid_raw) {
    size_t es = gsrvt_dtype_size(dt);
    uint8_t tile_raw[4096 * 8];
    uint8_t mask[4096];
    size_t pos = 0;
    for (uint32_t ti = 0; ti < sb->n_tiles; ++ti) {
        geom_extract_tile_raw(g, src, dt, sb->tile_start + ti, tile_raw, mask);
        for (uint32_t j = 0; j < g->tile_elems; ++j) {
            if (mask[j]) {
                if (out_valid_raw) memcpy(out_valid_raw + pos * es, tile_raw + j * es, es);
                pos++;
            }
        }
    }
    return pos;
}

/* Encode single super-block payload (uncompressed inner buffer) */
static int encode_sb_hier_dict(const Geom *g, const SBInfo *sb, const uint8_t *src,
                               uint8_t dt, const GSRVTConfig *cfg, const Model *m,
                               Buf *out, uint64_t *out_motif_hits, uint64_t *out_hot_hits,
                               uint64_t *out_cold_hits, uint64_t *out_direct_hits,
                               uint64_t *out_exc, int *out_overflow_rms) {
    *out_overflow_rms = 0;
    uint32_t P = g->tile_elems;
    uint32_t NT = sb->n_tiles;
    size_t es = gsrvt_dtype_size(dt);
    int use_u16_s1 = (m->stage1_total_ids > 255);
    double max_rms_allowed = safe_exp_floor((double)m->log_max, dt);

    uint8_t *tile_raw = (uint8_t *)malloc((size_t)P * es);
    uint8_t *masks    = (uint8_t *)malloc((size_t)NT * P);
    double  *res      = (double *)calloc((size_t)NT * P, sizeof(double));
    double  *recon    = (double *)calloc((size_t)NT * P, sizeof(double));
    uint8_t *mu_q     = m->use_dc_removal ? (uint8_t *)calloc(NT, 1) : NULL;
    uint16_t *id1     = (uint16_t *)calloc(NT, sizeof(uint16_t));
    uint8_t *sgn1     = (uint8_t *)calloc(NT, 1);
    uint8_t *wq1      = (uint8_t *)calloc(NT, 1);
    if (!tile_raw || !masks || !res || !recon || !id1 || !sgn1 || !wq1 ||
        (m->use_dc_removal && !mu_q)) {
        free(tile_raw); free(masks); free(res); free(recon);
        free(mu_q); free(id1); free(sgn1); free(wq1);
        return GSRVT_ERR_MEM;
    }

    ExcEntry *exc = NULL; size_t exc_len = 0, exc_cap = 0;
    uint8_t *orig_valid = NULL;
    size_t n_valid = sb_pack_valid(g, sb, src, dt, NULL);
    if (cfg->lossless_mode) {
        orig_valid = (uint8_t *)malloc(n_valid * es);
        if (!orig_valid) {
            free(tile_raw); free(masks); free(res); free(recon);
            free(mu_q); free(id1); free(sgn1); free(wq1); return GSRVT_ERR_MEM;
        }
        sb_pack_valid(g, sb, src, dt, orig_valid);
    }

    /* Extract finite tiles + DC removal + Stage 1 */
    for (uint32_t ti = 0; ti < NT; ++ti) {
        geom_extract_tile_raw(g, src, dt, sb->tile_start + ti, tile_raw, masks + ti * P);
        double *rp = res + ti * P;
        double *xp = recon + ti * P;
        extract_tile_finite(tile_raw, masks + ti * P, P, dt, cfg->pad_mode,
                            cfg->outlier_sigma, cfg->lossless_mode, ti,
                            rp, &exc, &exc_len, &exc_cap);
        if (m->use_dc_removal) {
            double sum = 0.0; size_t cnt = 0;
            for (uint32_t j = 0; j < P; ++j) if (masks[ti * P + j]) { sum += rp[j]; cnt++; }
            double mu = cnt ? (sum / (double)cnt) : 0.0;
            uint32_t qm = quant_u_bits(mu, m->mu_min, m->mu_max, m->q_mu_bits);
            double muh = dequant_u_bits(qm, m->mu_min, m->mu_max, m->q_mu_bits);
            mu_q[ti] = (uint8_t)qm;
            for (uint32_t j = 0; j < P; ++j) { rp[j] -= muh; xp[j] = muh; }
        }
        double rms = safe_rms_masked(rp, masks + ti * P, P);
        if (rms > max_rms_allowed && !cfg->lossless_mode) {
            *out_overflow_rms = 1;
            break;
        }
        if (rms <= (double)m->tau_stop_eff) {
            id1[ti] = 0;
            continue;
        }
        int sgn = 1; double w = 0.0;
        uint32_t id = match_stage1_id(m, rp, masks + ti * P, m->tau_stop_eff, &sgn, &w);
        id1[ti] = (uint16_t)id;
        if (id == 0) continue;
        if (id <= m->motif_k) {
            (*out_motif_hits)++;
            double add[4096] = {0};
            fetch_stage1_recon(m, id, 1, 1.0, add);
            for (uint32_t j = 0; j < P; ++j) { rp[j] -= add[j]; xp[j] += add[j]; }
        } else {
            uint32_t off = id - 1 - m->motif_k;
            if (off < m->hot_k) (*out_hot_hits)++;
            else if (off < m->hot_k + m->cold_k) (*out_cold_hits)++;
            else (*out_direct_hits)++;
            uint32_t qw = quant_u_bits(log(fmax(w, (double)m->tau_stop_eff)),
                                       m->log_min, m->log_max, m->q_w_bits);
            double wh = safe_exp_floor(dequant_u_bits(qw, m->log_min, m->log_max, m->q_w_bits), dt);
            sgn1[ti] = (sgn < 0) ? 1 : 0;
            wq1[ti]  = (uint8_t)qw;
            double add[4096] = {0};
            fetch_stage1_recon(m, id, sgn, wh, add);
            for (uint32_t j = 0; j < P; ++j) { rp[j] -= add[j]; xp[j] += add[j]; }
        }
    }

    if (*out_overflow_rms) {
        free(exc); free(orig_valid); free(tile_raw); free(masks); free(res);
        free(recon); free(mu_q); free(id1); free(sgn1); free(wq1);
        return GSRVT_OK;
    }

    /* Emit header + SoA stage 1 */
    uint8_t has_exc = (exc_len > 0) ? 1 : 0;
    uint8_t has_ll  = cfg->lossless_mode ? 1 : 0;
    uint8_t active_stages = 1;
    uint8_t *s_ids[GSRVT_MAX_STAGES] = {0};
    uint8_t *s_sgn[GSRVT_MAX_STAGES] = {0};
    uint8_t *s_wq[GSRVT_MAX_STAGES]  = {0};
    uint32_t s_cnt[GSRVT_MAX_STAGES] = {0};
    uint8_t *act_cur = (uint8_t *)calloc(NT, 1);
    for (uint32_t ti = 0; ti < NT; ++ti) {
        if (id1[ti] > m->motif_k) act_cur[ti] = 1;
    }
    for (int t = 1; t < m->t_star && m->k_stage[t] > 0; ++t) {
        uint32_t n_in = 0;
        for (uint32_t ti = 0; ti < NT; ++ti) if (act_cur[ti]) n_in++;
        if (n_in == 0) break;
        s_ids[t] = (uint8_t *)calloc(n_in, 1);
        s_sgn[t] = (uint8_t *)calloc(n_in, 1);
        s_wq[t]  = (uint8_t *)calloc(n_in, 1);
        s_cnt[t] = n_in;
        uint32_t pos = 0;
        uint32_t any_hit = 0;
        for (uint32_t ti = 0; ti < NT; ++ti) {
            if (!act_cur[ti]) continue;
            double *rp = res + ti * P;
            double *xp = recon + ti * P;
            const uint8_t *mp = masks + ti * P;
            if (safe_rms_masked(rp, mp, P) <= (double)m->tau_stop_eff) {
                s_ids[t][pos++] = 0;
                act_cur[ti] = 0;
                continue;
            }
            double best_err = DBL_MAX; uint32_t best_k = 0;
            int best_sgn = 1; double best_w = 0.0;
            for (uint32_t k = 0; k < m->k_stage[t]; ++k) {
                const float *cp = m->cb_slabs[t] + (size_t)k * P;
                double dot = 0.0, bb = 0.0;
                for (uint32_t j = 0; j < P; ++j) {
                    if (!mp[j]) continue;
                    dot += rp[j] * (double)cp[j];
                    bb  += (double)cp[j] * (double)cp[j];
                }
                if (bb <= 1e-18) continue;
                double coef = dot / bb;
                if (!m->sign_canon && coef < 0.0) coef = 0.0;
                double err = 0.0;
                for (uint32_t j = 0; j < P; ++j) {
                    if (!mp[j]) continue;
                    double e = rp[j] - coef * (double)cp[j];
                    err += e * e;
                }
                if (err < best_err) {
                    best_err = err; best_k = k;
                    best_sgn = (coef < 0.0) ? -1 : 1; best_w = fabs(coef);
                }
            }
            uint32_t qw = quant_u_bits(log(fmax(best_w, (double)m->tau_stop_eff)),
                                       m->log_min, m->log_max, m->q_w_bits);
            double wh = safe_exp_floor(dequant_u_bits(qw, m->log_min, m->log_max, m->q_w_bits), dt);
            s_ids[t][pos] = (uint8_t)(best_k + 1u);
            s_sgn[t][pos] = (best_sgn < 0) ? 1 : 0;
            s_wq[t][pos]  = (uint8_t)qw;
            pos++;
            any_hit++;
            (*out_direct_hits)++;
            const float *cp = m->cb_slabs[t] + (size_t)best_k * P;
            for (uint32_t j = 0; j < P; ++j) {
                double add = (double)best_sgn * wh * (double)cp[j];
                rp[j] -= add; xp[j] += add;
            }
        }
        if (any_hit == 0) {
            free(s_ids[t]); free(s_sgn[t]); free(s_wq[t]);
            s_ids[t] = s_sgn[t] = s_wq[t] = NULL; s_cnt[t] = 0;
            break;
        }
        active_stages = (uint8_t)(t + 1);
    }

    /* Optional post-T* 2D DCT-II spectrum tail (spatial grids only!) */
    uint8_t has_spec = 0;
    Buf spec_buf = {0};
    if (m->use_final_spec && m->spec_tr > 1 && m->spec_tc > 1 &&
        (size_t)m->spec_tr * m->spec_tc == P && P <= 256 && m->spec_tr <= 64 && !cfg->lossless_mode) {
        uint8_t *rmask = (uint8_t *)calloc((NT + 7) / 8, 1);
        int8_t *qspec_all = (int8_t *)malloc((size_t)NT * P);
        uint32_t n_sp = 0;
        if (rmask && qspec_all) {
            for (uint32_t ti = 0; ti < NT; ++ti) {
                if (!act_cur[ti]) continue;
                if (safe_rms_masked(res + ti * P, masks + ti * P, P) > (double)m->tau_stop_eff) {
                    rmask[ti >> 3] |= (uint8_t)(1u << (ti & 7));
                    double sp[256];
                    dct2d_ortho(res + ti * P, sp, m->spec_tr, m->spec_tc);
                    double qs = (m->q_spec > 0.0f) ? (double)m->q_spec : 0.1;
                    for (uint32_t j = 0; j < P; ++j) {
                        double v = sp[j];
                        if (!isfinite(v)) v = 0.0;
                        int q = (int)lrint(v / qs);
                        if (m->f_cut > 0 && j >= m->f_cut) q = 0;
                        if (q < -127) q = -127;
                        if (q > 127) q = 127;
                        qspec_all[n_sp * P + j] = (int8_t)q;
                    }
                    n_sp++;
                }
            }
            if (n_sp > 0) {
                has_spec = 1;
                buf_put(&spec_buf, rmask, (NT + 7) / 8);
                /* Transpose by frequency bin so trailing zeros cluster together */
                int8_t *trans = (int8_t *)malloc((size_t)n_sp * P);
                if (trans) {
                    for (uint32_t i = 0; i < n_sp; ++i)
                        for (uint32_t j = 0; j < P; ++j)
                            trans[j * n_sp + i] = qspec_all[i * P + j];
                    write_mat_auto_i8(&spec_buf, trans, (uint64_t)n_sp * P, m->use_sparse_final);
                    free(trans);
                }
            }
        }
        free(rmask); free(qspec_all);
    }

    /* Serialize HIER_DICT super-block */
    buf_u8(out, GSRVT_MODE_HIER_DICT);
    buf_u8(out, (uint8_t)(active_stages | (has_exc ? 0x10u : 0) | (has_ll ? 0x20u : 0) |
                          (has_spec ? 0x40u : 0) | (use_u16_s1 ? 0x80u : 0)));
    if (m->use_dc_removal) buf_put(out, mu_q, NT);
    if (use_u16_s1) {
        for (uint32_t ti = 0; ti < NT; ++ti) buf_u16(out, id1[ti]);
    } else {
        for (uint32_t ti = 0; ti < NT; ++ti) buf_u8(out, (uint8_t)id1[ti]);
    }
    /* Emit sgn1/wq1 only for scaled stage-1 hits (id1 > motif_k) */
    for (uint32_t ti = 0; ti < NT; ++ti) {
        if (id1[ti] > m->motif_k) emit_ws(out, m->q_w_bits, sgn1[ti], wq1[ti]);
    }
    for (int t = 1; t < active_stages; ++t) {
        buf_put(out, s_ids[t], s_cnt[t]);
        for (uint32_t p = 0; p < s_cnt[t]; ++p) {
            if (s_ids[t][p] != 0) emit_ws(out, m->q_w_bits, s_sgn[t][p], s_wq[t][p]);
        }
    }
    if (has_spec) buf_put(out, spec_buf.data, spec_buf.len);
    buf_free(&spec_buf);

    /* Exception lane (.gsrvqsp-T encoded flat position + exact raw bits) */
    if (has_exc) {
        *out_exc += (uint64_t)exc_len;
        buf_u32(out, (uint32_t)exc_len);
        for (size_t i = 0; i < exc_len; ++i) {
            buf_uleb(out, (uint64_t)exc[i].tile_local_idx * P + exc[i].lane);
            uint8_t tb[8]; wr_u64_le(tb, exc[i].raw_bits);
            buf_put(out, tb, es);
        }
    }

    /* Lossless exact tail (mod 2^W or float_to_ord bijection) */
    if (has_ll) {
        for (size_t i = 0; i < exc_len; ++i) {
            recon[(size_t)exc[i].tile_local_idx * P + exc[i].lane] = raw_bits_to_f64(exc[i].raw_bits, dt);
        }
        double *x_hat_v = (double *)malloc(n_valid * sizeof(double));
        if (!x_hat_v) {
            free(exc); free(orig_valid); free(tile_raw); free(masks); free(res);
            free(recon); free(mu_q); free(id1); free(sgn1); free(wq1); free(act_cur);
            for (int t = 1; t < GSRVT_MAX_STAGES; ++t) { free(s_ids[t]); free(s_sgn[t]); free(s_wq[t]); }
            return GSRVT_ERR_MEM;
        }
        size_t vp = 0;
        for (uint32_t ti = 0; ti < NT; ++ti) {
            for (uint32_t j = 0; j < P; ++j) {
                if (masks[ti * P + j]) x_hat_v[vp++] = recon[ti * P + j];
            }
        }
        int is2d = (cfg->is_spatial_grid && g->rank >= 2 && g->shape[g->rank - 2] >= 2 && g->shape[g->rank - 1] >= 2);
        size_t ll_rows = is2d ? (n_valid / (size_t)g->shape[g->rank - 1]) : 0;
        size_t ll_cols = is2d ? (size_t)g->shape[g->rank - 1] : 0;
        encode_ll_block(out, orig_valid, x_hat_v, n_valid, dt, is2d, ll_rows, ll_cols, cfg->zstd_level);
        free(x_hat_v);
    }

    free(exc); free(orig_valid); free(tile_raw); free(masks); free(res);
    free(recon); free(mu_q); free(id1); free(sgn1); free(wq1); free(act_cur);
    for (int t = 1; t < GSRVT_MAX_STAGES; ++t) { free(s_ids[t]); free(s_sgn[t]); free(s_wq[t]); }
    return out->err;
}

/* Pack-and-compete super-block encoder */
static int encode_super_block(const Geom *g, const SBInfo *sb, const uint8_t *src,
                              uint8_t dt, const GSRVTConfig *cfg, const Model *m,
                              int has_models, const ZSTD_CDict *cdict,
                              uint8_t **out_comp, size_t *out_comp_len,
                              uint8_t *out_mode, GSRVTStats *stats) {
    size_t es = gsrvt_dtype_size(dt);
    size_t n_valid = sb_pack_valid(g, sb, src, dt, NULL);
    size_t raw_len = n_valid * es;
    uint8_t *valid_raw = raw_len ? (uint8_t *)malloc(raw_len) : NULL;
    if (raw_len && !valid_raw) return GSRVT_ERR_MEM;
    if (raw_len) sb_pack_valid(g, sb, src, dt, valid_raw);

    uint8_t *best_comp = NULL;
    size_t   best_len  = SIZE_MAX;
    uint8_t  best_mode = GSRVT_MODE_RAW_SHUFFLE;
    uint64_t mh = 0, hh = 0, ch = 0, dh = 0, ec = 0;

    int force = cfg->force_mode;

    /* Candidate A: RAW_SHUFFLE (always lossless, fast floor) */
    if (force == GSRVT_MODE_AUTO || force == GSRVT_MODE_RAW_SHUFFLE || force == GSRVT_MODE_DIRECT_LL) {
        Buf b = {0};
        buf_u8(&b, GSRVT_MODE_RAW_SHUFFLE);
        uint8_t *shuf = raw_len ? (uint8_t *)malloc(raw_len) : NULL;
        if (raw_len && shuf) { byte_shuffle(valid_raw, shuf, n_valid, es); buf_put(&b, shuf, raw_len); }
        free(shuf);
        uint8_t *comp = NULL; size_t cl = 0;
        if (zstd_compress_buf(b.data, b.len, cfg->zstd_level, cdict, &comp, &cl) == GSRVT_OK && cl < best_len) {
            free(best_comp); best_comp = comp; best_len = cl; best_mode = GSRVT_MODE_RAW_SHUFFLE;
        } else free(comp);
        buf_free(&b);
    }

    /* Candidate B: SPARSE (.gsrvqsp-T) */
    if (force == GSRVT_MODE_AUTO || force == GSRVT_MODE_SPARSE) {
        double ztol = cfg->lossless_mode ? 0.0 : (double)cfg->sparse_zero_tol;
        uint8_t *sp = NULL; size_t sp_len = 0;
        if (sparse_encode_generic_raw(valid_raw, (uint64_t)n_valid, dt, ztol,
                                      cfg->lossless_mode, &sp, &sp_len) == GSRVT_OK) {
            Buf b = {0};
            buf_u8(&b, GSRVT_MODE_SPARSE);
            buf_put(&b, sp, sp_len);
            free(sp);
            uint8_t *comp = NULL; size_t cl = 0;
            if (zstd_compress_buf(b.data, b.len, cfg->zstd_level, cdict, &comp, &cl) == GSRVT_OK &&
                (force == GSRVT_MODE_SPARSE || cl < best_len)) {
                free(best_comp); best_comp = comp; best_len = cl; best_mode = GSRVT_MODE_SPARSE;
            } else free(comp);
            buf_free(&b);
        }
    }

    /* Candidate C: DIRECT_LL (Helper C palette / causal pred / sparse / shuffle) */
    if (cfg->lossless_mode && (force == GSRVT_MODE_AUTO || force == GSRVT_MODE_DIRECT_LL)) {
        Buf b = {0};
        buf_u8(&b, GSRVT_MODE_DIRECT_LL);
        int is2d = (cfg->is_spatial_grid && g->rank >= 2 && g->shape[g->rank - 2] >= 2 && g->shape[g->rank - 1] >= 2);
        size_t ll_rows = is2d ? (n_valid / (size_t)g->shape[g->rank - 1]) : 0;
        size_t ll_cols = is2d ? (size_t)g->shape[g->rank - 1] : 0;
        if (encode_ll_block(&b, valid_raw, NULL, n_valid, dt, is2d, ll_rows, ll_cols, cfg->zstd_level) == GSRVT_OK) {
            uint8_t *comp = NULL; size_t cl = 0;
            if (zstd_compress_buf(b.data, b.len, cfg->zstd_level, cdict, &comp, &cl) == GSRVT_OK && cl < best_len) {
                free(best_comp); best_comp = comp; best_len = cl; best_mode = GSRVT_MODE_DIRECT_LL;
            } else free(comp);
        }
        buf_free(&b);
    }

    /* Candidate D: GROUP_QUANT (INT8 per-group scaled; lossy only, finite-safe with exc!) */
    if (!cfg->lossless_mode && (force == GSRVT_MODE_AUTO || force == GSRVT_MODE_GROUP_QUANT) &&
        es >= 2 && n_valid > 0) {
        Buf b = {0};
        buf_u8(&b, GSRVT_MODE_GROUP_QUANT);
        uint32_t gsz = 32;
        buf_u32(&b, gsz);
        size_t ng = (n_valid + gsz - 1) / gsz;
        int8_t *qv = (int8_t *)malloc(n_valid);
        float *sc  = (float *)malloc(ng * sizeof(float));
        ExcEntry *gexc = NULL; size_t ge_len = 0, ge_cap = 0;
        if (qv && sc) {
            for (size_t gi = 0; gi < ng; ++gi) {
                size_t s0 = gi * gsz;
                size_t s1 = (s0 + gsz < n_valid) ? (s0 + gsz) : n_valid;
                double mx = 0.0;
                for (size_t j = s0; j < s1; ++j) {
                    double v = raw_bits_to_f64(read_raw_bits_at(valid_raw, j, dt), dt);
                    if (isfinite(v)) { if (fabs(v) > mx) mx = fabs(v); }
                }
                float scale = (mx > 0.0) ? (float)(mx / 127.0) : 1.0f;
                sc[gi] = scale;
                for (size_t j = s0; j < s1; ++j) {
                    uint64_t rb = read_raw_bits_at(valid_raw, j, dt);
                    double v = raw_bits_to_f64(rb, dt);
                    if (!isfinite(v)) {
                        qv[j] = 0;
                        if (ge_len == ge_cap) {
                            size_t nc = ge_cap ? ge_cap * 2 : 8;
                            ExcEntry *ne = (ExcEntry *)realloc(gexc, nc * sizeof(ExcEntry));
                            if (ne) { gexc = ne; ge_cap = nc; }
                        }
                        if (ge_len < ge_cap) gexc[ge_len++] = (ExcEntry){ (uint32_t)j, 0, rb };
                    } else {
                        int q = (int)lrintf((float)v / scale);
                        if (q < -127) q = -127;
                        if (q > 127) q = 127;
                        qv[j] = (int8_t)q;
                    }
                }
            }
            buf_put(&b, sc, ng * sizeof(float));
            buf_put(&b, qv, n_valid);
            buf_u32(&b, (uint32_t)ge_len);
            for (size_t i = 0; i < ge_len; ++i) {
                buf_uleb(&b, gexc[i].tile_local_idx);
                uint8_t tb[8]; wr_u64_le(tb, gexc[i].raw_bits);
                buf_put(&b, tb, es);
            }
            uint8_t *comp = NULL; size_t cl = 0;
            if (zstd_compress_buf(b.data, b.len, cfg->zstd_level, cdict, &comp, &cl) == GSRVT_OK &&
                (force == GSRVT_MODE_GROUP_QUANT || cl < best_len)) {
                free(best_comp); best_comp = comp; best_len = cl; best_mode = GSRVT_MODE_GROUP_QUANT;
            } else free(comp);
        }
        free(qv); free(sc); free(gexc);
        buf_free(&b);
    }

    /* Candidate E: PALETTE (<=256 unique values, NO Paeth on unsorted IDs!) */
    if ((force == GSRVT_MODE_AUTO || force == GSRVT_MODE_PALETTE) && n_valid > 0) {
        uint64_t pal[256]; size_t npal = 0; int ok = 1;
        for (size_t j = 0; j < n_valid; ++j) {
            uint64_t rb = read_raw_bits_at(valid_raw, j, dt);
            int f = 0;
            for (size_t k = 0; k < npal; ++k) if (pal[k] == rb) { f = 1; break; }
            if (!f) { if (npal >= 256) { ok = 0; break; } pal[npal++] = rb; }
        }
        if (ok) {
            qsort(pal, npal, sizeof(uint64_t), cmp_u64);
            Buf b = {0};
            buf_u8(&b, GSRVT_MODE_PALETTE);
            buf_u16(&b, (uint16_t)npal);
            for (size_t k = 0; k < npal; ++k) {
                uint8_t tb[8]; wr_u64_le(tb, pal[k]);
                buf_put(&b, tb, es);
            }
            unsigned bits = (npal > 16) ? 8 : (npal > 4) ? 4 : (npal > 2) ? 2 : (npal > 1) ? 1 : 0;
            buf_u8(&b, (uint8_t)bits);
            if (bits > 0) {
                uint8_t cur_b = 0; unsigned fl = 0;
                for (size_t j = 0; j < n_valid; ++j) {
                    uint64_t rb = read_raw_bits_at(valid_raw, j, dt);
                    size_t lo = 0, hi = npal;
                    while (lo < hi) { size_t mid = (lo + hi) >> 1; if (pal[mid] < rb) lo = mid + 1; else hi = mid; }
                    cur_b |= (uint8_t)(lo << fl);
                    fl += bits;
                    if (fl == 8) { buf_u8(&b, cur_b); cur_b = 0; fl = 0; }
                }
                if (fl > 0) buf_u8(&b, cur_b);
            }
            uint8_t *comp = NULL; size_t cl = 0;
            if (zstd_compress_buf(b.data, b.len, cfg->zstd_level, cdict, &comp, &cl) == GSRVT_OK &&
                (force == GSRVT_MODE_PALETTE || cl < best_len)) {
                free(best_comp); best_comp = comp; best_len = cl; best_mode = GSRVT_MODE_PALETTE;
            } else free(comp);
            buf_free(&b);
        }
    }

    /* Candidate F: HIER_DICT (tiny atomic + hot intermediate slab + GS-RVQ + exc + opt LL_TAIL) */
    if (has_models && m && (force == GSRVT_MODE_AUTO || force == GSRVT_MODE_HIER_DICT)) {
        Buf b = {0};
        int ovf = 0;
        uint64_t tm = 0, th = 0, tc = 0, td = 0, te = 0;
        if (encode_sb_hier_dict(g, sb, src, dt, cfg, m, &b, &tm, &th, &tc, &td, &te, &ovf) == GSRVT_OK && !ovf) {
            uint8_t *comp = NULL; size_t cl = 0;
            if (zstd_compress_buf(b.data, b.len, cfg->zstd_level, cdict, &comp, &cl) == GSRVT_OK &&
                (force == GSRVT_MODE_HIER_DICT || cl < best_len)) {
                free(best_comp); best_comp = comp; best_len = cl; best_mode = GSRVT_MODE_HIER_DICT;
                mh = tm; hh = th; ch = tc; dh = td; ec = te;
            } else free(comp);
        }
        buf_free(&b);
    }

    free(valid_raw);
    if (!best_comp) return GSRVT_ERR_ZSTD;
    *out_comp = best_comp;
    *out_comp_len = best_len;
    *out_mode = best_mode;
    if (stats) {
        stats->mode_counts[best_mode & 7]++;
        if (best_mode == GSRVT_MODE_SPARSE) stats->sparse_blocks++;
        stats->motif_hits += mh;
        stats->hot_hits += hh;
        stats->cold_hits += ch;
        stats->direct_stage_hits += dh;
        stats->exc_count += ec;
    }
    return GSRVT_OK;
}

/* Decode one super-block into valid_raw[0..n_valid*es-1] AND optionally capture HIER_DICT params */
typedef struct {
    uint8_t  mode;
    uint8_t  active_stages;
    uint8_t  has_exc;
    uint8_t  has_ll;
    uint8_t  has_spec;
    uint8_t  *mu_q;
    uint16_t *id1;
    uint8_t  *sgn1;
    uint8_t  *wq1;
    /* Simplified per-tile exception list for MatVec adjustment */
    uint32_t *exc_flat;
    uint64_t *exc_bits;
    uint32_t  exc_len;
} DecodedSBInfo;

static int decode_sb_to_tiles(const Geom *g, const SBInfo *sb, const uint8_t *comp, size_t comp_len,
                              uint8_t dt, const Model *m, const ZSTD_DDict *ddict,
                              int is_spatial_grid, uint8_t *out_tiles_raw,
                              size_t *out_n_valid, uint8_t *out_valid_masks) {
    uint32_t P = g->tile_elems;
    uint32_t NT = sb->n_tiles;
    size_t es = gsrvt_dtype_size(dt);
    size_t n_valid = 0;
    uint64_t base[GSRVT_MAX_RANK];
    for (uint32_t ti = 0; ti < NT; ++ti) {
        geom_tile_base(g, sb->tile_start + ti, base);
        for (uint32_t j = 0; j < P; ++j) {
            uint8_t ok = 1;
            for (int d = 0; d < g->rank; ++d) {
                uint64_t loc = ((uint64_t)j / g->tile_strides[d]) % (uint64_t)g->tile[d];
                if (base[d] + loc >= g->shape[d]) { ok = 0; break; }
            }
            out_valid_masks[ti * P + j] = ok;
            if (ok) n_valid++;
        }
    }
    if (out_n_valid) *out_n_valid = n_valid;
    memset(out_tiles_raw, 0, (size_t)NT * P * es);

    uint8_t *raw = NULL; size_t raw_len = 0;
    /* a super-block can not be larger than its tiles with every per-element and per-tile array at full width */
    unsigned long long claimed = ZSTD_getFrameContentSize(comp, comp_len);
    if (claimed > 65536u + (unsigned long long)NT * ((unsigned long long)P * (es + 12u) * 4u + 256u)) return GSRVT_ERR_CORRUPT;
    int rc = zstd_decompress_buf(comp, comp_len, ddict, 0, 0, &raw, &raw_len);
    if (rc != GSRVT_OK) return rc;
    Cur c = { raw, raw_len, 0 };
    uint8_t mode = 0;
    if ((rc = cur_u8(&c, &mode)) != GSRVT_OK) { free(raw); return rc; }

    if (mode == GSRVT_MODE_SEQ_SKIP) {
        free(raw);
        return (c.pos == c.len) ? GSRVT_OK : GSRVT_ERR_CORRUPT;
    }

    uint8_t *valid_raw = n_valid ? (uint8_t *)malloc(n_valid * es) : NULL;
    if (n_valid && !valid_raw) { free(raw); return GSRVT_ERR_MEM; }

    if (mode == GSRVT_MODE_RAW_SHUFFLE) {
        if (n_valid * es > c.len - c.pos) { rc = GSRVT_ERR_CORRUPT; goto done; }
        byte_unshuffle(c.data + c.pos, valid_raw, n_valid, es);
        c.pos += n_valid * es;
    } else if (mode == GSRVT_MODE_SPARSE) {
        rc = sparse_decode_generic_raw(c.data + c.pos, c.len - c.pos, dt, valid_raw, (uint64_t)n_valid);
        c.pos = c.len;
    } else if (mode == GSRVT_MODE_DIRECT_LL) {
        int is2d = (is_spatial_grid && g->rank >= 2 && g->shape[g->rank - 2] >= 2 && g->shape[g->rank - 1] >= 2);
        size_t rows = is2d ? (n_valid / (size_t)g->shape[g->rank - 1]) : 0;
        size_t cols = is2d ? (size_t)g->shape[g->rank - 1] : 0;
        rc = decode_ll_block(&c, valid_raw, NULL, n_valid, dt, rows, cols);
    } else if (mode == GSRVT_MODE_GROUP_QUANT) {
        uint32_t gsz = 0;
        if ((rc = cur_u32(&c, &gsz)) != GSRVT_OK || gsz == 0) { rc = GSRVT_ERR_CORRUPT; goto done; }
        size_t ng = (n_valid + gsz - 1) / gsz;
        float *sc = ng ? (float *)malloc(ng * sizeof(float)) : NULL;
        int8_t *qv = n_valid ? (int8_t *)malloc(n_valid) : NULL;
        if ((ng && !sc) || (n_valid && !qv)) { free(sc); free(qv); rc = GSRVT_ERR_MEM; goto done; }
        if ((rc = cur_read(&c, sc, ng * sizeof(float))) != GSRVT_OK ||
            (rc = cur_read(&c, qv, n_valid)) != GSRVT_OK) { free(sc); free(qv); goto done; }
        for (size_t j = 0; j < n_valid; ++j) {
            double v = (double)qv[j] * (double)sc[j / gsz];
            write_raw_bits_at(valid_raw, j, dt, f64_to_raw_bits_clamped(v, dt));
        }
        free(sc); free(qv);
        uint32_t elen = 0;
        if ((rc = cur_u32(&c, &elen)) != GSRVT_OK) goto done;
        if (elen > n_valid) { rc = GSRVT_ERR_CORRUPT; goto done; }
        for (uint32_t i = 0; i < elen; ++i) {
            uint64_t idx = 0; uint8_t tb[8] = {0};
            if ((rc = cur_uleb(&c, &idx)) != GSRVT_OK || (rc = cur_read(&c, tb, es)) != GSRVT_OK) goto done;
            if (idx >= n_valid) { rc = GSRVT_ERR_CORRUPT; goto done; }
            write_raw_bits_at(valid_raw, (size_t)idx, dt, rd_u64_le(tb));
        }
    } else if (mode == GSRVT_MODE_PALETTE) {
        uint16_t npal = 0; uint8_t bits = 0;
        if ((rc = cur_u16(&c, &npal)) != GSRVT_OK || npal == 0 || npal > 256) { rc = GSRVT_ERR_CORRUPT; goto done; }
        uint64_t pal[256];
        for (uint16_t k = 0; k < npal; ++k) {
            uint8_t tb[8] = {0};
            if ((rc = cur_read(&c, tb, es)) != GSRVT_OK) goto done;
            pal[k] = rd_u64_le(tb);
        }
        if ((rc = cur_u8(&c, &bits)) != GSRVT_OK) goto done;
        if (bits == 0) {
            for (size_t j = 0; j < n_valid; ++j) write_raw_bits_at(valid_raw, j, dt, pal[0]);
        } else if (bits == 1 || bits == 2 || bits == 4 || bits == 8) {
            size_t need = (n_valid * bits + 7) / 8;
            if (need > c.len - c.pos) { rc = GSRVT_ERR_CORRUPT; goto done; }
            const uint8_t *pk = c.data + c.pos; c.pos += need;
            uint32_t mbit = (1u << bits) - 1u;
            for (size_t j = 0; j < n_valid; ++j) {
                size_t bo = j * bits;
                uint32_t id = (uint32_t)((pk[bo >> 3] >> (bo & 7)) & mbit);
                if (id >= npal) { rc = GSRVT_ERR_CORRUPT; goto done; }
                write_raw_bits_at(valid_raw, j, dt, pal[id]);
            }
        } else { rc = GSRVT_ERR_CORRUPT; goto done; }
    } else if (mode == GSRVT_MODE_HIER_DICT) {
        if (!m || m->P != P) { rc = GSRVT_ERR_CORRUPT; goto done; }
        uint8_t hdr = 0;
        if ((rc = cur_u8(&c, &hdr)) != GSRVT_OK) goto done;
        uint8_t active_stages = hdr & 0x0Fu;
        uint8_t has_exc  = (hdr & 0x10u) ? 1 : 0;
        uint8_t has_ll   = (hdr & 0x20u) ? 1 : 0;
        uint8_t has_spec = (hdr & 0x40u) ? 1 : 0;
        uint8_t u16_s1   = (hdr & 0x80u) ? 1 : 0;
        if (active_stages == 0 || active_stages > GSRVT_MAX_STAGES) { rc = GSRVT_ERR_CORRUPT; goto done; }

        double *recon = (double *)calloc((size_t)NT * P, sizeof(double));
        uint16_t *id1 = (uint16_t *)calloc(NT, sizeof(uint16_t));
        uint8_t *act  = (uint8_t *)calloc(NT, 1);
        if (!recon || !id1 || !act) { free(recon); free(id1); free(act); rc = GSRVT_ERR_MEM; goto done; }

        if (m->use_dc_removal) {
            if (NT > c.len - c.pos) { free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done; }
            for (uint32_t ti = 0; ti < NT; ++ti) {
                double muh = dequant_u_bits(c.data[c.pos++], m->mu_min, m->mu_max, m->q_mu_bits);
                for (uint32_t j = 0; j < P; ++j) recon[ti * P + j] = muh;
            }
        }
        for (uint32_t ti = 0; ti < NT; ++ti) {
            uint16_t id = 0;
            if (u16_s1) rc = cur_u16(&c, &id);
            else { uint8_t u = 0; rc = cur_u8(&c, &u); id = u; }
            if (rc != GSRVT_OK || id >= m->stage1_total_ids) {
                free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done;
            }
            id1[ti] = id;
        }
        for (uint32_t ti = 0; ti < NT; ++ti) {
            uint16_t id = id1[ti];
            if (id == 0) continue;
            if (id <= m->motif_k) {
                fetch_stage1_recon(m, id, 1, 1.0, recon + ti * P);
            } else {
                int sgn = 1; uint32_t wq_rd = 0;
                if ((rc = read_ws(&c, m->q_w_bits, &sgn, &wq_rd)) != GSRVT_OK) { free(recon); free(id1); free(act); goto done; }
                double wh = safe_exp_floor(dequant_u_bits(wq_rd, m->log_min, m->log_max, m->q_w_bits), dt);
                fetch_stage1_recon(m, id, sgn, wh, recon + ti * P);
                act[ti] = 1;
            }
        }
        for (int t = 1; t < active_stages; ++t) {
            if (t >= m->t_star || m->k_stage[t] == 0) { free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done; }
            uint32_t n_in = 0;
            for (uint32_t ti = 0; ti < NT; ++ti) if (act[ti]) n_in++;
            if (n_in > c.len - c.pos) { free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done; }
            const uint8_t *ids = c.data + c.pos; c.pos += n_in;
            uint32_t pos = 0;
            for (uint32_t ti = 0; ti < NT; ++ti) {
                if (!act[ti]) continue;
                uint8_t id = ids[pos++];
                if (id == 0) { act[ti] = 0; continue; }
                if (id > m->k_stage[t]) { free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done; }
                int sgn = 1; uint32_t wq_rd = 0;
                if ((rc = read_ws(&c, m->q_w_bits, &sgn, &wq_rd)) != GSRVT_OK) { free(recon); free(id1); free(act); goto done; }
                double wh = safe_exp_floor(dequant_u_bits(wq_rd, m->log_min, m->log_max, m->q_w_bits), dt);
                const float *cp = m->cb_slabs[t] + (size_t)(id - 1) * P;
                for (uint32_t j = 0; j < P; ++j) recon[ti * P + j] += (double)sgn * wh * (double)cp[j];
            }
        }
        if (has_spec) {
            size_t mbytes = (NT + 7) / 8;
            if (mbytes > c.len - c.pos) { free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done; }
            const uint8_t *rmask = c.data + c.pos; c.pos += mbytes;
            uint32_t n_sp = 0;
            for (uint32_t ti = 0; ti < NT; ++ti) if (rmask[ti >> 3] & (1u << (ti & 7))) n_sp++;
            if (n_sp && (P > 256 || m->spec_tr > 64 || (uint32_t)m->spec_tr * m->spec_tc != P)) {     /* the sizes come from the file, the buffers below are fixed */
                free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done;
            }
            int8_t *trans = (int8_t *)malloc((size_t)n_sp * P);
            if (n_sp && !trans) { free(recon); free(id1); free(act); rc = GSRVT_ERR_MEM; goto done; }
            if ((rc = read_mat_auto_i8(&c, trans, (uint64_t)n_sp * P)) != GSRVT_OK) {
                free(trans); free(recon); free(id1); free(act); goto done;
            }
            uint32_t si = 0;
            double qs = (m->q_spec > 0.0f) ? (double)m->q_spec : 0.1;
            for (uint32_t ti = 0; ti < NT; ++ti) {
                if (!(rmask[ti >> 3] & (1u << (ti & 7)))) continue;
                double sp[256], idct[256];
                for (uint32_t j = 0; j < P; ++j) sp[j] = (double)trans[j * n_sp + si] * qs;
                idct2d_ortho(sp, idct, m->spec_tr, m->spec_tc);
                for (uint32_t j = 0; j < P; ++j) recon[ti * P + j] += idct[j];
                si++;
            }
            free(trans);
        }

        /* Convert valid lanes to raw bits */
        size_t vp = 0;
        for (uint32_t ti = 0; ti < NT; ++ti) {
            for (uint32_t j = 0; j < P; ++j) {
                if (out_valid_masks[ti * P + j]) {
                    write_raw_bits_at(valid_raw, vp++, dt, f64_to_raw_bits_clamped(recon[ti * P + j], dt));
                }
            }
        }

        /* Patch exceptions strictly AFTER reconstruction! */
        if (has_exc) {
            uint32_t elen = 0;
            if ((rc = cur_u32(&c, &elen)) != GSRVT_OK || elen > GSRVT_MAX_EXC_VALS) {
                free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done;
            }
            uint32_t *before = (uint32_t *)malloc(((size_t)NT + 1) * 4);                 /* valid lanes in the tiles before each tile */
            if (!before) { free(recon); free(id1); free(act); rc = GSRVT_ERR_MEM; goto done; }
            before[0] = 0;
            for (uint32_t t0 = 0; t0 < NT; ++t0) {
                uint32_t k = 0;
                for (uint32_t j = 0; j < P; ++j) k += out_valid_masks[t0 * P + j] != 0;
                before[t0 + 1] = before[t0] + k;
            }
            for (uint32_t i = 0; i < elen; ++i) {
                uint64_t flat = 0; uint8_t tb[8] = {0};
                if ((rc = cur_uleb(&c, &flat)) != GSRVT_OK || (rc = cur_read(&c, tb, es)) != GSRVT_OK) {
                    free(before); free(recon); free(id1); free(act); goto done;
                }
                uint32_t ti = flat / P < NT ? (uint32_t)(flat / P) : NT;
                uint32_t ln = (uint32_t)(flat % P);
                if (ti >= NT) { free(before); free(recon); free(id1); free(act); rc = GSRVT_ERR_CORRUPT; goto done; }
                write_raw_bits_at(out_tiles_raw, (size_t)ti * P + ln, dt, rd_u64_le(tb));
                /* Also patch recon/valid_raw so non-LL reads stay exact */
                double ev = raw_bits_to_f64(rd_u64_le(tb), dt);
                recon[(size_t)ti * P + ln] = ev;
                /* Map to valid_raw index */
                size_t kpos = before[ti];
                for (uint32_t j = 0; j < ln; ++j) if (out_valid_masks[ti * P + j]) kpos++;
                if (kpos < n_valid && out_valid_masks[ti * P + ln]) {
                    write_raw_bits_at(valid_raw, kpos, dt, rd_u64_le(tb));
                }
            }
            free(before);
        }

        if (has_ll) {
            double *xv = n_valid ? (double *)malloc(n_valid * sizeof(double)) : NULL;
            size_t kp = 0;
            for (uint32_t ti = 0; ti < NT; ++ti) {
                for (uint32_t j = 0; j < P; ++j) {
                    if (out_valid_masks[ti * P + j]) xv[kp++] = recon[ti * P + j];
                }
            }
            int is2d = (is_spatial_grid && g->rank >= 2 && g->shape[g->rank - 2] >= 2 && g->shape[g->rank - 1] >= 2);
            size_t rows = is2d ? (n_valid / (size_t)g->shape[g->rank - 1]) : 0;
            size_t cols = is2d ? (size_t)g->shape[g->rank - 1] : 0;
            rc = decode_ll_block(&c, valid_raw, xv, n_valid, dt, rows, cols);
            free(xv);
        }
        free(recon); free(id1); free(act);
    } else {
        rc = GSRVT_ERR_CORRUPT;
    }

done:
    if (rc == GSRVT_OK && c.pos != c.len) rc = GSRVT_ERR_CORRUPT;
    if (rc == GSRVT_OK) {
        size_t vp = 0;
        for (uint32_t ti = 0; ti < NT; ++ti) {
            for (uint32_t j = 0; j < P; ++j) {
                if (out_valid_masks[ti * P + j]) {
                    memcpy(out_tiles_raw + ((size_t)ti * P + j) * es, valid_raw + vp * es, es);
                    vp++;
                }
            }
        }
    }
    free(valid_raw);
    free(raw);
    return rc;
}

/* =========================================================================
 * Header Serialization (Strict 128 B Little-Endian + CRC32C)
 * ========================================================================= */

static inline void header_serialize(const GSRVTHeader *h, uint8_t out[128]) {
    memset(out, 0, 128);
    memcpy(out, h->magic, 8);
    wr_u16_le(out + 8, h->version);
    out[10] = h->dtype;
    out[11] = h->rank;
    wr_u32_le(out + 12, h->flags);
    wr_u32_le(out + 16, h->num_super_blocks);
    wr_u32_le(out + 20, h->super_block_tiles);
    wr_u32_le(out + 24, h->tile_elems);
    wr_u32_le(out + 28, h->num_keyframes);
    wr_u32_le(out + 32, 0); /* CRC field zeroed for compute */
    out[36] = h->atom_fmt;
    out[37] = h->pad_mode;
    wr_u16_le(out + 38, h->reserved_u16);
    wr_u64_le(out + 40, h->index_off);
    wr_u64_le(out + 48, h->models_off);
    wr_u64_le(out + 56, h->zdict_off);
    wr_u64_le(out + 64, h->data_off);
    wr_u64_le(out + 72, h->stats_off);
    wr_u64_le(out + 80, h->file_size);
    wr_u32_le(out + 88, h->models_len);
    wr_u32_le(out + 92, h->zdict_len);
    wr_u32_le(out + 96, h->stats_len);
    wr_u32_le(out + 100, h->seq_len);
    memcpy(out + 104, h->reserved, 24);
    uint32_t crc = crc32c_compute(out, 128);
    wr_u32_le(out + 32, crc);
}

static inline int header_deserialize(const uint8_t in[128], uint64_t actual_file_size, GSRVTHeader *h) {
    memset(h, 0, sizeof(*h));
    if (memcmp(in, GSRVT_MAGIC, 8) != 0) return GSRVT_ERR_FORMAT;
    uint32_t stored_crc = rd_u32_le(in + 32);
    uint8_t tmp[128];
    memcpy(tmp, in, 128);
    wr_u32_le(tmp + 32, 0);
    if (crc32c_compute(tmp, 128) != stored_crc) return GSRVT_ERR_CORRUPT;

    memcpy(h->magic, in, 8);
    h->version           = rd_u16_le(in + 8);
    h->dtype             = in[10];
    h->rank              = in[11];
    h->flags             = rd_u32_le(in + 12);
    h->num_super_blocks  = rd_u32_le(in + 16);
    h->super_block_tiles = rd_u32_le(in + 20);
    h->tile_elems        = rd_u32_le(in + 24);
    h->num_keyframes     = rd_u32_le(in + 28);
    h->header_crc32c     = stored_crc;
    h->atom_fmt          = in[36];
    h->pad_mode          = in[37];
    h->reserved_u16      = rd_u16_le(in + 38);
    h->index_off         = rd_u64_le(in + 40);
    h->models_off        = rd_u64_le(in + 48);
    h->zdict_off         = rd_u64_le(in + 56);
    h->data_off          = rd_u64_le(in + 64);
    h->stats_off         = rd_u64_le(in + 72);
    h->file_size         = rd_u64_le(in + 80);
    h->models_len        = rd_u32_le(in + 88);
    h->zdict_len         = rd_u32_le(in + 92);
    h->stats_len         = rd_u32_le(in + 96);
    h->seq_len           = rd_u32_le(in + 100);
    memcpy(h->reserved, in + 104, 24);

    if (h->version != GSRVT_FILE_VERSION || !dtype_is_valid(h->dtype) ||
        h->rank < 1 || h->rank > GSRVT_MAX_RANK || h->super_block_tiles == 0 || h->super_block_tiles > 65536 ||
        h->num_super_blocks > actual_file_size / 4 || h->num_keyframes > actual_file_size / 4 ||
        h->tile_elems == 0 || h->tile_elems > 4096 || h->seq_len == 0) {
        return GSRVT_ERR_FORMAT;
    }
    if (h->file_size != actual_file_size || h->index_off != 128) return GSRVT_ERR_CORRUPT;
    if (h->models_off > actual_file_size || h->models_len > actual_file_size - h->models_off) return GSRVT_ERR_CORRUPT;
    if (h->zdict_off > actual_file_size || h->zdict_len > actual_file_size - h->zdict_off) return GSRVT_ERR_CORRUPT;
    if (h->data_off > actual_file_size) return GSRVT_ERR_CORRUPT;
    if (h->stats_off > actual_file_size || h->stats_len > actual_file_size - h->stats_off) return GSRVT_ERR_CORRUPT;
    return GSRVT_OK;
}

/* =========================================================================
 * Core Archive Writer (Static Tensor & Ordered Sequences)
 * ========================================================================= */

static int write_archive_internal(uint8_t **out_buf, size_t *out_len,
                                  const void *data, size_t total_nbytes,
                                  uint32_t seq_len, uint8_t dtype,
                                  uint8_t rank, const uint64_t *frame_shape,
                                  const GSRVTConfig *in_cfg, GSRVTStats *out_stats) {
    if (!out_buf || !out_len || !dtype_is_valid(dtype) || rank < 1 || rank > GSRVT_MAX_RANK ||
        !frame_shape || seq_len == 0) return GSRVT_ERR_ARG;

    double t0 = now_ms();
    GSRVTConfig cfg;
    if (in_cfg) cfg = *in_cfg;
    else gsrvt_default_config(&cfg, dtype, rank, frame_shape);
    if (cfg.super_block_tiles == 0) cfg.super_block_tiles = 256;
    if (cfg.zstd_level < 1) cfg.zstd_level = 3;
    if (cfg.zstd_level > 19) cfg.zstd_level = 19;
    if (cfg.lossless_mode) cfg.sparse_zero_tol = 0.0f;

    /* Validate frame geometry & buffer size */
    uint32_t tile[GSRVT_MAX_RANK];
    for (uint8_t d = 0; d < rank; ++d) {
        tile[d] = cfg.tile[d] ? cfg.tile[d] : 1;
        if ((uint64_t)tile[d] > frame_shape[d]) tile[d] = (uint32_t)frame_shape[d];
    }
    Geom g;
    int rc = geom_init(&g, rank, frame_shape, tile);
    if (rc != GSRVT_OK) return rc;
    size_t es = gsrvt_dtype_size(dtype);
    uint64_t frame_bytes = 0, expected_bytes = 0;
    if (mul_overflow_u64(g.total_elems, es, &frame_bytes) ||
        mul_overflow_u64(frame_bytes, (uint64_t)seq_len, &expected_bytes)) {
        return GSRVT_ERR_OVERFLOW;
    }
    if (expected_bytes != (uint64_t)total_nbytes) return GSRVT_ERR_ARG;
    if (total_nbytes > 0 && !data) return GSRVT_ERR_ARG;

    uint32_t sb_per_frame = (uint32_t)((g.total_tiles + cfg.super_block_tiles - 1) / cfg.super_block_tiles);
    if (sb_per_frame == 0) sb_per_frame = 1;
    uint32_t total_sb = sb_per_frame * seq_len;

    GSRVTStats stats;
    memset(&stats, 0, sizeof(stats));
    stats.raw_bytes = expected_bytes;
    stats.total_valid_elems = g.total_elems * (uint64_t)seq_len;
    stats.num_super_blocks = total_sb;
    stats.header_bytes = 128;

    /* Optional sequence preprocessing: DPCM_K1 or HAAR_GOP */
    uint8_t seq_mode = (seq_len > 1) ? cfg.seq_mode : GSRVT_SEQ_NONE;
    uint32_t *keyframes = NULL;
    uint32_t num_kf = 0;
    uint8_t *work_frames = NULL;
    const uint8_t *src_bytes = (const uint8_t *)data;
    uint8_t *step_skip_flags = NULL;

    if (seq_mode == GSRVT_SEQ_DPCM_K1 || seq_mode == GSRVT_SEQ_HAAR_GOP) {
        keyframes = (uint32_t *)calloc(seq_len, sizeof(uint32_t));
        step_skip_flags = (uint8_t *)calloc(seq_len, 1);
        work_frames = (uint8_t *)malloc(total_nbytes ? total_nbytes : 1);
        if (!keyframes || !step_skip_flags || !work_frames) {
            free(keyframes); free(step_skip_flags); free(work_frames);
            return GSRVT_ERR_MEM;
        }
        uint32_t gop = cfg.gop_len ? cfg.gop_len : 16;
        if (seq_mode == GSRVT_SEQ_DPCM_K1) {
            /* Compute closed-loop k=1 modular/float residuals (zero drift!) */
            uint64_t mask = wrap_mask_bits(dtype);
            const uint8_t *prev = NULL;
            for (uint32_t t = 0; t < seq_len; ++t) {
                const uint8_t *cur = src_bytes + (size_t)t * frame_bytes;
                uint8_t *dst = work_frames + (size_t)t * frame_bytes;
                int is_cut = 0;
                if (prev && cfg.cut_sad_thresh > 0.0f) {
                    double sad = 0.0;
                    for (uint64_t i = 0; i < g.total_elems; ++i) {
                        double a = raw_bits_to_f64(read_raw_bits_at(cur, (size_t)i, dtype), dtype);
                        double b = raw_bits_to_f64(read_raw_bits_at(prev, (size_t)i, dtype), dtype);
                        if (isfinite(a) && isfinite(b)) sad += fabs(a - b);
                    }
                    if (g.total_elems > 0 && sad / (double)g.total_elems > (double)cfg.cut_sad_thresh) is_cut = 1;
                }
                if (t == 0 || (t % gop) == 0 || is_cut) {
                    keyframes[num_kf++] = t;
                    memcpy(dst, cur, frame_bytes);
                } else {
                    /* Exact difference check for SEQ_SKIP */
                    int all_skip = 1;
                    double thr = cfg.lossless_mode ? 0.0 : (double)cfg.tau_skip;
                    if (dtype_is_float(dtype) && !cfg.lossless_mode) {
                        for (uint64_t i = 0; i < g.total_elems; ++i) {
                            uint64_t cb = read_raw_bits_at(cur, (size_t)i, dtype);
                            uint64_t pb = read_raw_bits_at(prev, (size_t)i, dtype);
                            double dv = raw_bits_to_f64(cb, dtype) - raw_bits_to_f64(pb, dtype);
                            if (!isfinite(dv) || fabs(dv) > thr) all_skip = 0;
                            write_raw_bits_at(dst, (size_t)i, dtype, f64_to_raw_bits_clamped(dv, dtype));
                        }
                    } else {
                        for (uint64_t i = 0; i < g.total_elems; ++i) {
                            uint64_t cb = read_raw_bits_at(cur, (size_t)i, dtype);
                            uint64_t pb = read_raw_bits_at(prev, (size_t)i, dtype);
                            uint64_t d = (raw_to_ord(cb, dtype) - raw_to_ord(pb, dtype)) & mask;
                            if (d != 0) all_skip = 0;
                            write_raw_bits_at(dst, (size_t)i, dtype, d);
                        }
                    }
                    if (all_skip) {
                        step_skip_flags[t] = 1;
                        stats.seq_skip_frames++;
                    }
                }
                prev = cur; /* Note: exact input when lossless; lossy uses direct exact diff for simplicity */
            }
        } else {
            /* HAAR_GOP: orthonormal 1D Haar pair lift (preserves 1x noise variance!) */
            const double inv_sqrt2 = 0.70710678118654752440;
            for (uint32_t t = 0; t < seq_len; t += 2) {
                keyframes[num_kf++] = t;
                const uint8_t *f0 = src_bytes + (size_t)t * frame_bytes;
                uint8_t *d0 = work_frames + (size_t)t * frame_bytes;
                if (t + 1 >= seq_len) {
                    memcpy(d0, f0, frame_bytes);
                    break;
                }
                const uint8_t *f1 = src_bytes + (size_t)(t + 1) * frame_bytes;
                uint8_t *d1 = work_frames + (size_t)(t + 1) * frame_bytes;
                for (uint64_t i = 0; i < g.total_elems; ++i) {
                    double a = raw_bits_to_f64(read_raw_bits_at(f0, (size_t)i, dtype), dtype);
                    double b = raw_bits_to_f64(read_raw_bits_at(f1, (size_t)i, dtype), dtype);
                    double L = (a + b) * inv_sqrt2;
                    double H = (a - b) * inv_sqrt2;
                    write_raw_bits_at(d0, (size_t)i, dtype, f64_to_raw_bits_clamped(L, dtype));
                    write_raw_bits_at(d1, (size_t)i, dtype, f64_to_raw_bits_clamped(H, dtype));
                }
            }
        }
        src_bytes = work_frames;
        stats.num_keyframes = num_kf;
    }

    /* Ingress probe: decide whether training HIER_DICT models makes sense */
    int train_models = 0;
    if (cfg.force_mode == GSRVT_MODE_HIER_DICT ||
        (cfg.force_mode == GSRVT_MODE_AUTO && seq_mode != GSRVT_SEQ_DPCM_K1 && expected_bytes >= 4096)) {
        train_models = 1;
    }
    if (cfg.force_mode == GSRVT_MODE_AUTO && seq_mode == GSRVT_SEQ_DPCM_K1 && expected_bytes >= 16384 && !cfg.lossless_mode) {
        train_models = 1;
    }
    /* Sparse-dominant quick bypass (skip heavy model build) */
    if (cfg.force_mode == GSRVT_MODE_AUTO && g.total_elems > 0 && !cfg.lossless_mode) {
        size_t probe_n = (g.total_elems < 1024) ? (size_t)g.total_elems : 1024;
        size_t z_or_sp = 0;
        for (size_t i = 0; i < probe_n; ++i) {
            size_t idx = (i * (size_t)g.total_elems) / probe_n;
            double v = raw_bits_to_f64(read_raw_bits_at(src_bytes, idx, dtype), dtype);
            if (!isfinite(v) || v == 0.0 || (cfg.sparse_zero_tol > 0.0f && fabs(v) <= cfg.sparse_zero_tol)) z_or_sp++;
        }
        if (z_or_sp * 2 > probe_n) train_models = 0; /* >50% sparse/special -> skip model overhead */
    }
    /* Force pure lossless direct path on tiny lossless arrays */
    if (cfg.force_mode == GSRVT_MODE_AUTO && cfg.lossless_mode && expected_bytes < 65536) {
        train_models = 0;
    }
    /* For HAAR_GOP / DPCM_K1 lossless, keep exactness simple and safe */
    if (cfg.lossless_mode && seq_mode == GSRVT_SEQ_DPCM_K1) train_models = 0;

    Model model;
    memset(&model, 0, sizeof(model));
    Buf models_raw = {0};
    uint8_t *models_comp = NULL;
    size_t models_comp_len = 0;
    int has_models = 0;

    if (train_models) {
        if (train_model(&g, src_bytes, dtype, &cfg, &model) == GSRVT_OK &&
            (model.motif_k > 0 || model.inter_k > 0 || model.k_stage[0] > 0)) {
            uint32_t acc_r = 0;
            if (model_serialize(&model, &cfg, &models_raw, &acc_r) == GSRVT_OK &&
                zstd_compress_buf(models_raw.data, models_raw.len, cfg.zstd_level, NULL,
                                  &models_comp, &models_comp_len) == GSRVT_OK) {
                has_models = 1;
                stats.atomic_k = model.atomic_k;
                stats.motif_k  = model.motif_k;
                stats.inter_k  = model.inter_k;
                stats.hot_k    = model.hot_k;
                stats.cold_k   = model.cold_k;
                stats.dict_accepted_levels = acc_r;
            }
        }
        buf_free(&models_raw);
    }

    /* Auto-gated Zstd dictionary (train ONLY if total_sb >= 32 and projected bytes drop!) */
    uint8_t *zdict_buf = NULL;
    size_t   zdict_len = 0;
    ZSTD_CDict *cdict  = NULL;

    uint8_t **sb_comps = (uint8_t **)calloc(total_sb, sizeof(uint8_t *));
    size_t   *sb_lens  = (size_t *)calloc(total_sb, sizeof(size_t));
    uint8_t  *sb_modes = (uint8_t *)calloc(total_sb, 1);
    if (!sb_comps || !sb_lens || !sb_modes) {
        rc = GSRVT_ERR_MEM; goto cleanup;
    }

    /* First encode pass (without zdict) */
    uint64_t sum_no_dict = 0;
    for (uint32_t t = 0; t < seq_len; ++t) {
        const uint8_t *fptr = src_bytes + (size_t)t * frame_bytes;
        for (uint32_t sbi = 0; sbi < sb_per_frame; ++sbi) {
            uint32_t gsb = t * sb_per_frame + sbi;
            if (step_skip_flags && step_skip_flags[t]) {
                Buf sk = {0};
                buf_u8(&sk, GSRVT_MODE_SEQ_SKIP);
                rc = zstd_compress_buf(sk.data, sk.len, cfg.zstd_level, NULL, &sb_comps[gsb], &sb_lens[gsb]);
                buf_free(&sk);
                sb_modes[gsb] = GSRVT_MODE_SEQ_SKIP;
                stats.mode_counts[GSRVT_MODE_SEQ_SKIP]++;
            } else {
                SBInfo sb = sb_info_for(&g, cfg.super_block_tiles, sbi);
                rc = encode_super_block(&g, &sb, fptr, dtype, &cfg, &model, has_models,
                                        NULL, &sb_comps[gsb], &sb_lens[gsb], &sb_modes[gsb], &stats);
            }
            if (rc != GSRVT_OK) goto cleanup;
            sum_no_dict += sb_lens[gsb];
        }
    }

    /* Test Zstd dictionary if warranted */
    if (cfg.zstd_dict_cap > 0 && total_sb >= 32 && sum_no_dict >= 10240) {
        size_t target_zd = (size_t)(sum_no_dict / 10);
        if (target_zd > cfg.zstd_dict_cap) target_zd = cfg.zstd_dict_cap;
        if (target_zd >= 1024) {
            /* Decompress up to 64 sample payloads to train Zdict */
            size_t n_s = total_sb < 64 ? total_sb : 64;
            Buf cat = {0};
            size_t *s_sizes = (size_t *)calloc(n_s, sizeof(size_t));
            if (s_sizes) {
                size_t got = 0;
                for (size_t i = 0; i < n_s; ++i) {
                    size_t idx = (i * total_sb) / n_s;
                    uint8_t *dec = NULL; size_t dlen = 0;
                    if (zstd_decompress_buf(sb_comps[idx], sb_lens[idx], NULL, 0, 0, &dec, &dlen) == GSRVT_OK && dlen > 0) {
                        buf_put(&cat, dec, dlen);
                        s_sizes[got++] = dlen;
                        free(dec);
                    }
                }
                if (got >= 8 && cat.len > target_zd) {
                    uint8_t *cand_zd = (uint8_t *)malloc(target_zd);
                    if (cand_zd) {
                        size_t zres = ZDICT_trainFromBuffer(cand_zd, target_zd, cat.data, s_sizes, (unsigned)got);
                        if (!ZDICT_isError(zres) && zres > 0) {
                            ZSTD_CDict *cd = ZSTD_createCDict(cand_zd, zres, cfg.zstd_level);
                            if (cd) {
                                /* Measure sample compressed size with dict */
                                uint64_t sample_no = 0, sample_with = 0; (void)sample_no;
                                for (size_t i = 0; i < n_s; ++i) {
                                    size_t idx = (i * total_sb) / n_s;
                                    sample_no += sb_lens[idx];
                                    uint8_t *dec = NULL; size_t dlen = 0;
                                    if (zstd_decompress_buf(sb_comps[idx], sb_lens[idx], NULL, 0, 0, &dec, &dlen) == GSRVT_OK) {
                                        size_t cl = zstd_compressed_size_only(dec, dlen, cfg.zstd_level, cd);
                                        sample_with += (cl == SIZE_MAX) ? sb_lens[idx] : cl;
                                        free(dec);
                                    } else sample_with += sb_lens[idx];
                                }
                                double proj_with = (double)zres + ((double)sample_with / (double)n_s) * (double)total_sb;
                                if (proj_with + 64.0 < (double)sum_no_dict) {
                                    /* Re-compress all super-blocks with dict */
                                    for (uint32_t gsb = 0; gsb < total_sb; ++gsb) {
                                        uint8_t *dec = NULL; size_t dlen = 0;
                                        if (zstd_decompress_buf(sb_comps[gsb], sb_lens[gsb], NULL, 0, 0, &dec, &dlen) == GSRVT_OK) {
                                            uint8_t *nc = NULL; size_t ncl = 0;
                                            if (zstd_compress_buf(dec, dlen, cfg.zstd_level, cd, &nc, &ncl) == GSRVT_OK) {
                                                free(sb_comps[gsb]); sb_comps[gsb] = nc; sb_lens[gsb] = ncl;
                                            }
                                            free(dec);
                                        }
                                    }
                                    zdict_buf = cand_zd;
                                    zdict_len = zres;
                                    cdict = cd;
                                    stats.zdict_enabled = 1;
                                } else {
                                    ZSTD_freeCDict(cd);
                                    free(cand_zd);
                                }
                            } else free(cand_zd);
                        } else free(cand_zd);
                    }
                }
                free(s_sizes);
            }
            buf_free(&cat);
        }
    }

    /* Check if any super-block actually used HIER_DICT; drop unused models! */
    if (stats.mode_counts[GSRVT_MODE_HIER_DICT] == 0) {
        has_models = 0;
        free(models_comp); models_comp = NULL; models_comp_len = 0;
        stats.atomic_k = stats.motif_k = stats.inter_k = stats.hot_k = stats.cold_k = 0;
    }

    uint64_t frames_bytes = 0;
    for (uint32_t gsb = 0; gsb < total_sb; ++gsb) frames_bytes += sb_lens[gsb];
    stats.frames_bytes = frames_bytes;
    stats.models_bytes = models_comp_len;
    stats.zdict_bytes  = zdict_len;

    int use_u32_off = (frames_bytes < 0xFFFFFFFFULL);
    /* Header-first index section: shape[R] (u64), tile[R] (u32), (total_sb+1) offsets, keyframes[num_kf] */
    Buf idx_buf = {0};
    for (uint8_t d = 0; d < rank; ++d) buf_u64(&idx_buf, frame_shape[d]);
    for (uint8_t d = 0; d < rank; ++d) buf_u32(&idx_buf, tile[d]);
    uint64_t run_off = 0;
    for (uint32_t gsb = 0; gsb < total_sb; ++gsb) {
        if (use_u32_off) buf_u32(&idx_buf, (uint32_t)run_off);
        else buf_u64(&idx_buf, run_off);
        run_off += sb_lens[gsb];
    }
    if (use_u32_off) buf_u32(&idx_buf, (uint32_t)run_off);
    else buf_u64(&idx_buf, run_off);
    for (uint32_t k = 0; k < num_kf; ++k) buf_u32(&idx_buf, keyframes[k]);
    if (idx_buf.err) { rc = idx_buf.err; buf_free(&idx_buf); goto cleanup; }
    stats.index_bytes = idx_buf.len;

    uint64_t index_off  = 128;
    uint64_t models_off = index_off + idx_buf.len;
    uint64_t zdict_off  = models_off + models_comp_len;
    uint64_t data_off   = zdict_off + zdict_len;
    uint64_t stats_off  = data_off + frames_bytes;

    /* Compress stats tail once if enabled */
    stats.encode_ms = now_ms() - t0;
    uint8_t *stats_comp = NULL;
    size_t   stats_comp_len = 0;
    uint64_t total_file_size = stats_off;
    if (cfg.write_stats_tail) {
        stats.file_bytes = stats_off; /* placeholder; updated authoritatively on read */
        uint8_t sraw[sizeof(GSRVTStats)];
        memcpy(sraw, &stats, sizeof(stats));
        if (zstd_compress_buf(sraw, sizeof(sraw), cfg.zstd_level, NULL, &stats_comp, &stats_comp_len) == GSRVT_OK) {
            total_file_size = stats_off + stats_comp_len;
            stats.stats_tail_bytes = stats_comp_len;
        }
    }
    stats.file_bytes = total_file_size;

    uint32_t flags = ((uint32_t)seq_mode << GSRVT_FLAG_SEQ_SHIFT);
    if (zdict_len > 0)        flags |= GSRVT_FLAG_HAS_ZDICT;
    if (use_u32_off)          flags |= GSRVT_FLAG_U32_OFFSETS;
    if (has_models)           flags |= GSRVT_FLAG_HAS_MODELS;
    if (stats.exc_count > 0)  flags |= GSRVT_FLAG_HAS_EXC_ANY;
    if (cfg.lossless_mode)    flags |= GSRVT_FLAG_LOSSLESS;
    if (cfg.sign_canon)       flags |= GSRVT_FLAG_SIGN_CANON;
    if (cfg.use_dc_removal)   flags |= GSRVT_FLAG_DC_REMOVAL;
    if (cfg.is_spatial_grid)  flags |= GSRVT_FLAG_SPATIAL_GRID;
    if (stats_comp_len > 0)   flags |= GSRVT_FLAG_HAS_STATS_TAIL;
    if (num_kf > 0)           flags |= GSRVT_FLAG_HAS_KEYFRAMES;

    GSRVTHeader h;
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, GSRVT_MAGIC, 8);
    h.version           = GSRVT_FILE_VERSION;
    h.dtype             = dtype;
    h.rank              = rank;
    h.flags             = flags;
    h.num_super_blocks  = total_sb;
    h.super_block_tiles = cfg.super_block_tiles;
    h.tile_elems        = g.tile_elems;
    h.num_keyframes     = num_kf;
    h.atom_fmt          = model.atom_fmt;
    h.pad_mode          = cfg.pad_mode;
    h.index_off         = index_off;
    h.models_off        = has_models ? models_off : 0;
    h.zdict_off         = zdict_len ? zdict_off : 0;
    h.data_off          = data_off;
    h.stats_off         = stats_comp_len ? stats_off : 0;
    h.file_size         = total_file_size;
    h.models_len        = (uint32_t)models_comp_len;
    h.zdict_len         = (uint32_t)zdict_len;
    h.stats_len         = (uint32_t)stats_comp_len;
    h.seq_len           = seq_len;

    uint8_t hbytes[128];
    header_serialize(&h, hbytes);

    size_t total = 128 + idx_buf.len + models_comp_len + zdict_len + stats_comp_len;
    for (uint32_t gsb = 0; gsb < total_sb; ++gsb) total += sb_lens[gsb];
    uint8_t *mem = (uint8_t *)malloc(total), *at = mem;
    int ok = mem != NULL;
#define PUT(p, n) do { size_t n_ = (n); if (n_) memcpy(at, (p), n_); at += n_; } while (0)
    if (ok) {
        PUT(hbytes, 128); PUT(idx_buf.data, idx_buf.len); PUT(models_comp, models_comp_len); PUT(zdict_buf, zdict_len);
        for (uint32_t gsb = 0; gsb < total_sb; ++gsb) PUT(sb_comps[gsb], sb_lens[gsb]);
        PUT(stats_comp, stats_comp_len);
        *out_buf = mem; *out_len = total;
    }
#undef PUT
    buf_free(&idx_buf);
    free(stats_comp);
    if (!ok) { rc = GSRVT_ERR_MEM; goto cleanup; }
    if (out_stats) *out_stats = stats;
    rc = GSRVT_OK;

cleanup:
    if (cdict) ZSTD_freeCDict(cdict);
    free(zdict_buf);
    free(models_comp);
    model_free(&model);
    if (sb_comps) {
        for (uint32_t i = 0; i < total_sb; ++i) free(sb_comps[i]);
        free(sb_comps);
    }
    free(sb_lens);
    free(sb_modes);
    free(keyframes);
    free(step_skip_flags);
    free(work_frames);
    return rc;
}

/* =========================================================================
 * Phase 3: Cache-Hot Reader, Slice Fetcher, Sequence Seek & MatVec
 * ========================================================================= */

struct GSRVTReader {
    const uint8_t *mapped;      /* the caller's buffer, kept alive until gsrvt_close */
    size_t       file_size;
    GSRVTHeader  hdr;
    Geom         geom;
    uint32_t     sb_per_frame;
    uint64_t    *offsets;       /* [num_super_blocks + 1] relative to data_off */
    uint32_t    *keyframes;     /* [num_keyframes] */
    Model        model;
    int          has_models;
    ZSTD_DDict  *ddict;
};

static inline int reader_read_span(const GSRVTReader *r, uint64_t off, size_t len, uint8_t *dst) {
    if (off > r->file_size || len > r->file_size - off) return GSRVT_ERR_CORRUPT;
    if (len) memcpy(dst, r->mapped + off, len);
    return GSRVT_OK;
}

static const uint8_t *reader_span_ptr(const GSRVTReader *r, uint64_t off, size_t len,
                                      uint8_t **tmp_out) {
    *tmp_out = NULL;
    if (off > r->file_size || len > r->file_size - off) return NULL;
    return r->mapped + off;
}

void gsrvt_close(GSRVTReader *r) {
    if (!r) return;
    if (r->ddict) ZSTD_freeDDict(r->ddict);
    model_free(&r->model);
    free(r->offsets);
    free(r->keyframes);
    free(r);
}

static int reader_init(GSRVTReader *r, GSRVTReader **out_reader);

int gsrvt_write_memory(const void *data, size_t data_nbytes, uint32_t seq_len, uint8_t dtype, uint8_t rank,
                       const uint64_t *frame_shape, const GSRVTConfig *cfg, GSRVTStats *out_stats,
                       uint8_t **out_buf, size_t *out_len) {
    if (!out_buf || !out_len) return GSRVT_ERR_ARG;
    *out_buf = NULL; *out_len = 0;
    return write_archive_internal(out_buf, out_len, data, data_nbytes, seq_len, dtype, rank, frame_shape, cfg, out_stats);
}

int gsrvt_open_memory(const uint8_t *buf, size_t len, GSRVTReader **out_reader) {
    if (!buf || !out_reader) return GSRVT_ERR_ARG;
    *out_reader = NULL;
    if (len < 128) return GSRVT_ERR_FORMAT;
    GSRVTReader *r = (GSRVTReader *)calloc(1, sizeof(GSRVTReader));
    if (!r) return GSRVT_ERR_MEM;
    r->file_size = len; r->mapped = buf;
    return reader_init(r, out_reader);
}

static inline int reader_init(GSRVTReader *r, GSRVTReader **out_reader) {
    uint8_t hbytes[128];
    int rc = reader_read_span(r, 0, 128, hbytes);
    if (rc != GSRVT_OK) { gsrvt_close(r); return rc; }
    rc = header_deserialize(hbytes, (uint64_t)r->file_size, &r->hdr);
    if (rc != GSRVT_OK) { gsrvt_close(r); return rc; }

    /* Read header-first index section */
    int u32_off = (r->hdr.flags & GSRVT_FLAG_U32_OFFSETS) ? 1 : 0;
    size_t idx_len = (size_t)r->hdr.rank * 12 +
                     ((size_t)r->hdr.num_super_blocks + 1) * (u32_off ? 4 : 8) +
                     (size_t)r->hdr.num_keyframes * 4;
    if (r->hdr.index_off > r->file_size || idx_len > r->file_size - r->hdr.index_off) {
        gsrvt_close(r); return GSRVT_ERR_CORRUPT;
    }
    uint8_t *tmp_idx = NULL;
    const uint8_t *idx_ptr = reader_span_ptr(r, r->hdr.index_off, idx_len, &tmp_idx);
    if (!idx_ptr) { gsrvt_close(r); return GSRVT_ERR_IO; }
    Cur c = { idx_ptr, idx_len, 0 };
    uint64_t shape[GSRVT_MAX_RANK];
    uint32_t tile[GSRVT_MAX_RANK];
    for (uint8_t d = 0; d < r->hdr.rank; ++d) if ((rc = cur_u64(&c, &shape[d])) != GSRVT_OK) break;
    if (rc == GSRVT_OK) for (uint8_t d = 0; d < r->hdr.rank; ++d) if ((rc = cur_u32(&c, &tile[d])) != GSRVT_OK) break;
    if (rc == GSRVT_OK) rc = geom_init(&r->geom, r->hdr.rank, shape, tile);
    if (rc != GSRVT_OK || r->geom.tile_elems != r->hdr.tile_elems) {
        free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_CORRUPT;
    }
    uint32_t sb_pf = (uint32_t)((r->geom.total_tiles + r->hdr.super_block_tiles - 1) / r->hdr.super_block_tiles);
    if (sb_pf == 0) sb_pf = 1;
    if (sb_pf * r->hdr.seq_len != r->hdr.num_super_blocks) {
        free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_CORRUPT;
    }
    r->sb_per_frame = sb_pf;

    r->offsets = (uint64_t *)calloc((size_t)r->hdr.num_super_blocks + 1, sizeof(uint64_t));
    if (!r->offsets) { free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_MEM; }
    for (uint32_t i = 0; i <= r->hdr.num_super_blocks; ++i) {
        if (u32_off) { uint32_t u = 0; rc = cur_u32(&c, &u); r->offsets[i] = u; }
        else rc = cur_u64(&c, &r->offsets[i]);
        if (rc != GSRVT_OK) { free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_CORRUPT; }
        if (i > 0 && r->offsets[i] < r->offsets[i - 1]) { free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_CORRUPT; }
        if (r->hdr.data_off + r->offsets[i] > r->file_size) { free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_CORRUPT; }
    }
    if (r->hdr.num_keyframes > 0) {
        r->keyframes = (uint32_t *)calloc(r->hdr.num_keyframes, sizeof(uint32_t));
        if (!r->keyframes) { free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_MEM; }
        for (uint32_t k = 0; k < r->hdr.num_keyframes; ++k) {
            if ((rc = cur_u32(&c, &r->keyframes[k])) != GSRVT_OK || r->keyframes[k] >= r->hdr.seq_len) {
                free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_CORRUPT;
            }
            if (k > 0 && r->keyframes[k] <= r->keyframes[k - 1]) {
                free(tmp_idx); gsrvt_close(r); return GSRVT_ERR_CORRUPT;
            }
        }
    }
    free(tmp_idx);

    /* Load & expand shared models ONCE into flat 64B-aligned slabs */
    if ((r->hdr.flags & GSRVT_FLAG_HAS_MODELS) && r->hdr.models_len > 0) {
        uint8_t *tmp_m = NULL;
        const uint8_t *mp = reader_span_ptr(r, r->hdr.models_off, r->hdr.models_len, &tmp_m);
        if (!mp) { gsrvt_close(r); return GSRVT_ERR_IO; }
        uint8_t *mraw = NULL; size_t mraw_len = 0;
        rc = zstd_decompress_buf(mp, r->hdr.models_len, NULL, 0, 0, &mraw, &mraw_len);
        free(tmp_m);
        if (rc != GSRVT_OK) { gsrvt_close(r); return rc; }
        rc = model_deserialize(mraw, mraw_len, &r->model);
        free(mraw);
        if (rc != GSRVT_OK) { gsrvt_close(r); return rc; }
        r->has_models = 1;
    }

    /* Load shared Zstd DDict if present */
    if ((r->hdr.flags & GSRVT_FLAG_HAS_ZDICT) && r->hdr.zdict_len > 0) {
        uint8_t *tmp_z = NULL;
        const uint8_t *zp = reader_span_ptr(r, r->hdr.zdict_off, r->hdr.zdict_len, &tmp_z);
        if (!zp) { gsrvt_close(r); return GSRVT_ERR_IO; }
        r->ddict = ZSTD_createDDict(zp, r->hdr.zdict_len);
        free(tmp_z);
        if (!r->ddict) { gsrvt_close(r); return GSRVT_ERR_ZSTD; }
    }

    *out_reader = r;
    return GSRVT_OK;
}

int gsrvt_get_info(const GSRVTReader *r, GSRVTInfo *out_info) {
    if (!r || !out_info) return GSRVT_ERR_ARG;
    memset(out_info, 0, sizeof(*out_info));
    out_info->dtype             = r->hdr.dtype;
    out_info->rank              = r->hdr.rank;
    out_info->lossless_mode     = (r->hdr.flags & GSRVT_FLAG_LOSSLESS) ? 1 : 0;
    out_info->seq_mode          = (uint8_t)((r->hdr.flags & GSRVT_FLAG_SEQ_MASK) >> GSRVT_FLAG_SEQ_SHIFT);
    out_info->atom_fmt          = r->hdr.atom_fmt;
    out_info->pad_mode          = r->hdr.pad_mode;
    out_info->is_spatial_grid   = (r->hdr.flags & GSRVT_FLAG_SPATIAL_GRID) ? 1 : 0;
    out_info->num_super_blocks  = r->hdr.num_super_blocks;
    out_info->super_block_tiles = r->hdr.super_block_tiles;
    out_info->tile_elems        = r->hdr.tile_elems;
    out_info->seq_len           = r->hdr.seq_len;
    out_info->num_keyframes     = r->hdr.num_keyframes;
    out_info->zdict_len         = r->hdr.zdict_len;
    out_info->file_size         = r->hdr.file_size;
    out_info->total_valid_elems = r->geom.total_elems * (uint64_t)r->hdr.seq_len;
    for (uint8_t d = 0; d < r->hdr.rank; ++d) {
        out_info->shape[d] = r->geom.shape[d];
        out_info->tile[d]  = r->geom.tile[d];
    }
    if (r->has_models) {
        out_info->atomic_k = r->model.atomic_k;
        out_info->motif_k  = r->model.motif_k;
        out_info->inter_k  = r->model.inter_k;
        out_info->hot_k    = r->model.hot_k;
        out_info->cold_k   = r->model.cold_k;
    }
    return GSRVT_OK;
}

int gsrvt_get_stats(GSRVTReader *r, GSRVTStats *out_stats) {
    if (!r || !out_stats) return GSRVT_ERR_ARG;
    memset(out_stats, 0, sizeof(*out_stats));
    if ((r->hdr.flags & GSRVT_FLAG_HAS_STATS_TAIL) && r->hdr.stats_len > 0) {
        uint8_t *tmp_s = NULL;
        const uint8_t *sp = reader_span_ptr(r, r->hdr.stats_off, r->hdr.stats_len, &tmp_s);
        if (sp) {
            uint8_t *raw = NULL; size_t raw_len = 0;
            if (zstd_decompress_buf(sp, r->hdr.stats_len, NULL, sizeof(GSRVTStats), 1, &raw, &raw_len) == GSRVT_OK) {
                memcpy(out_stats, raw, sizeof(GSRVTStats));
                free(raw);
            }
            free(tmp_s);
        }
    }
    /* Always populate authoritative sizes from 128 B header */
    out_stats->file_bytes       = r->hdr.file_size;
    out_stats->header_bytes     = 128;
    out_stats->models_bytes     = r->hdr.models_len;
    out_stats->zdict_bytes      = r->hdr.zdict_len;
    out_stats->stats_tail_bytes = r->hdr.stats_len;
    out_stats->num_super_blocks = r->hdr.num_super_blocks;
    out_stats->num_keyframes    = r->hdr.num_keyframes;
    return GSRVT_OK;
}

static inline int decode_frame_raw(GSRVTReader *r, uint32_t frame_idx, uint8_t *out_frame) {
    size_t es = gsrvt_dtype_size(r->hdr.dtype);
    uint32_t P = r->geom.tile_elems;
    uint32_t NT_max = r->hdr.super_block_tiles;
    uint8_t *tiles_raw = (uint8_t *)malloc((size_t)NT_max * P * es);
    uint8_t *masks     = (uint8_t *)malloc((size_t)NT_max * P);
    if (!tiles_raw || !masks) { free(tiles_raw); free(masks); return GSRVT_ERR_MEM; }

    int is_grid = (r->hdr.flags & GSRVT_FLAG_SPATIAL_GRID) ? 1 : 0;
    int rc = GSRVT_OK;
    for (uint32_t sbi = 0; sbi < r->sb_per_frame; ++sbi) {
        uint32_t gsb = frame_idx * r->sb_per_frame + sbi;
        uint64_t comp_off = r->hdr.data_off + r->offsets[gsb];
        size_t comp_len = (size_t)(r->offsets[gsb + 1] - r->offsets[gsb]);
        uint8_t *tmp = NULL;
        const uint8_t *cp = reader_span_ptr(r, comp_off, comp_len, &tmp);
        if (!cp) { rc = GSRVT_ERR_IO; break; }
        SBInfo sb = sb_info_for(&r->geom, NT_max, sbi);
        size_t nv = 0;
        rc = decode_sb_to_tiles(&r->geom, &sb, cp, comp_len, r->hdr.dtype,
                                r->has_models ? &r->model : NULL, r->ddict,
                                is_grid, tiles_raw, &nv, masks);
        free(tmp);
        if (rc != GSRVT_OK) break;
        for (uint32_t ti = 0; ti < sb.n_tiles; ++ti) {
            geom_scatter_tile_raw(&r->geom, out_frame, r->hdr.dtype, sb.tile_start + ti,
                                  tiles_raw + (size_t)ti * P * es);
        }
    }
    free(tiles_raw);
    free(masks);
    return rc;
}

/* vcol: shared heads, see the header. A payload is u32 x blocks per step (their lengths), then the blocks. */
int gsrvt_split_head(const uint8_t *archive, size_t len, uint8_t **out, size_t *out_len) {
    GSRVTReader *r = NULL;
    int rc = gsrvt_open_memory(archive, len, &r);
    if (rc != GSRVT_OK) return rc;
    GSRVTHeader h = r->hdr;
    Buf b = {0};
    uint8_t hb[128] = {0};
    if ((h.flags & GSRVT_FLAG_SEQ_MASK) || h.num_keyframes) rc = GSRVT_ERR_ARG;
    if (rc == GSRVT_OK) rc = buf_put(&b, hb, 128);
    for (uint8_t d = 0; d < h.rank && rc == GSRVT_OK; ++d) rc = buf_u64(&b, r->geom.shape[d]);
    for (uint8_t d = 0; d < h.rank && rc == GSRVT_OK; ++d) rc = buf_u32(&b, r->geom.tile[d]);
    for (uint32_t i = 0; i <= r->sb_per_frame && rc == GSRVT_OK; ++i) rc = buf_u32(&b, 0);
    h.index_off = 128;
    if (rc == GSRVT_OK && h.models_len) { uint64_t at = b.len; rc = buf_put(&b, archive + h.models_off, h.models_len); h.models_off = at; }
    if (rc == GSRVT_OK && h.zdict_len) { uint64_t at = b.len; rc = buf_put(&b, archive + h.zdict_off, h.zdict_len); h.zdict_off = at; }
    h.seq_len = 1; h.num_super_blocks = r->sb_per_frame; h.flags = (h.flags | GSRVT_FLAG_U32_OFFSETS) & ~(uint32_t)GSRVT_FLAG_HAS_STATS_TAIL;
    h.data_off = b.len; h.stats_off = 0; h.stats_len = 0; h.file_size = b.len;
    gsrvt_close(r);
    if (rc != GSRVT_OK) { buf_free(&b); return rc; }
    header_serialize(&h, b.data);
    *out = b.data; *out_len = b.len;
    return GSRVT_OK;
}
int gsrvt_split_step(const uint8_t *archive, size_t len, uint32_t step, uint8_t **out, size_t *out_len) {
    GSRVTReader *r = NULL;
    int rc = gsrvt_open_memory(archive, len, &r);
    if (rc != GSRVT_OK) return rc;
    Buf b = {0};
    if (step >= r->hdr.seq_len) rc = GSRVT_ERR_ARG;
    else {
        const uint64_t *o = r->offsets + (size_t)step * r->sb_per_frame;
        for (uint32_t i = 0; i < r->sb_per_frame && rc == GSRVT_OK; ++i) rc = buf_u32(&b, (uint32_t)(o[i + 1] - o[i]));
        if (rc == GSRVT_OK) rc = buf_put(&b, archive + r->hdr.data_off + o[0], (size_t)(o[r->sb_per_frame] - o[0]));
    }
    gsrvt_close(r);
    if (rc != GSRVT_OK) { buf_free(&b); return rc; }
    *out = b.data; *out_len = b.len;
    return GSRVT_OK;
}
/* a zstd frame of raw blocks: any zstd decoder reads it, and the bytes inside stay as they are for a coder outside */
static int raw_frame(Buf *b, const uint8_t *p, size_t n) {
    static const uint8_t head[5] = {0x28, 0xB5, 0x2F, 0xFD, 0xE0};           /* magic; content size in 8 bytes, single segment */
    int rc = buf_put(b, head, 5);
    if (rc == GSRVT_OK) rc = buf_u64(b, (uint64_t)n);
    size_t at = 0;
    do {
        size_t k = n - at > (128u << 10) ? (128u << 10) : n - at;
        uint32_t h = (uint32_t)(k << 3) | (at + k == n);                     /* block type 0: raw */
        uint8_t hb[3] = {(uint8_t)h, (uint8_t)(h >> 8), (uint8_t)(h >> 16)};
        if (rc == GSRVT_OK) rc = buf_put(b, hb, 3);
        if (rc == GSRVT_OK && k) rc = buf_put(b, p + at, k);
        at += k;
    } while (at < n && rc == GSRVT_OK);
    return rc;
}
/* the same archive with every super-block in raw frames and without a zstd dictionary: what the blocks hold is left to the coders of the file */
static int gsrvt_rawify(const uint8_t *archive, size_t len, uint8_t **out, size_t *out_len) {
    GSRVTReader *r = NULL;
    int rc = gsrvt_open_memory(archive, len, &r);
    if (rc != GSRVT_OK) return rc;
    GSRVTHeader h = r->hdr;
    uint32_t n = h.num_super_blocks;
    Buf data = {0}, idx = {0}, all = {0};
    uint64_t *at = (uint64_t *)calloc((size_t)n + 1, 8);
    if (!at) rc = GSRVT_ERR_MEM;
    for (uint32_t i = 0; i < n && rc == GSRVT_OK; ++i) {
        uint64_t o = h.data_off + r->offsets[i], m = r->offsets[i + 1] - r->offsets[i];
        uint8_t *raw = NULL; size_t rl = 0;
        if (o > len || m > len - o) { rc = GSRVT_ERR_CORRUPT; break; }
        at[i] = data.len;
        rc = zstd_decompress_buf(archive + o, (size_t)m, r->ddict, 0, 0, &raw, &rl);
        if (rc == GSRVT_OK) rc = raw_frame(&data, raw, rl);
        free(raw);
    }
    if (at) at[n] = data.len;
    int u32 = data.len < 0xFFFFFFFFull;
    for (uint8_t d = 0; d < h.rank && rc == GSRVT_OK; ++d) rc = buf_u64(&idx, r->geom.shape[d]);
    for (uint8_t d = 0; d < h.rank && rc == GSRVT_OK; ++d) rc = buf_u32(&idx, r->geom.tile[d]);
    for (uint32_t i = 0; i <= n && rc == GSRVT_OK; ++i) rc = u32 ? buf_u32(&idx, (uint32_t)at[i]) : buf_u64(&idx, at[i]);
    for (uint32_t k = 0; k < h.num_keyframes && rc == GSRVT_OK; ++k) rc = buf_u32(&idx, r->keyframes[k]);
    if (rc == GSRVT_OK) {
        uint8_t hb[128] = {0};
        h.flags &= ~(uint32_t)(GSRVT_FLAG_HAS_ZDICT | GSRVT_FLAG_HAS_STATS_TAIL | GSRVT_FLAG_U32_OFFSETS);
        if (u32) h.flags |= GSRVT_FLAG_U32_OFFSETS;
        h.index_off = 128;
        h.models_off = h.models_len ? 128 + idx.len : 0;
        h.zdict_off = 0; h.zdict_len = 0; h.stats_off = 0; h.stats_len = 0;
        h.data_off = 128 + idx.len + h.models_len;
        h.file_size = h.data_off + data.len;
        rc = buf_put(&all, hb, 128);
        if (rc == GSRVT_OK) rc = buf_put(&all, idx.data, idx.len);
        if (rc == GSRVT_OK && h.models_len) rc = buf_put(&all, archive + r->hdr.models_off, h.models_len);
        if (rc == GSRVT_OK) rc = buf_put(&all, data.data, data.len);
        if (rc == GSRVT_OK) header_serialize(&h, all.data);
    }
    gsrvt_close(r); free(at); buf_free(&data); buf_free(&idx);
    if (rc != GSRVT_OK) { buf_free(&all); return rc; }
    *out = all.data; *out_len = all.len;
    return GSRVT_OK;
}
int gsrvt_read_payload(GSRVTReader *r, const uint8_t *p, size_t len, void *out, size_t out_nbytes) {
    if (!r || !p || !out || r->hdr.seq_len != 1 || out_nbytes != r->geom.total_elems * gsrvt_dtype_size(r->hdr.dtype)) return GSRVT_ERR_ARG;
    uint32_t n = r->sb_per_frame;
    if (len / 4 < n) return GSRVT_ERR_CORRUPT;
    uint64_t at = 4ull * n;
    r->offsets[0] = 0;
    for (uint32_t i = 0; i < n; ++i) r->offsets[i + 1] = r->offsets[i] + rd_u32_le(p + 4 * i);
    const uint8_t *was = r->mapped; size_t size = r->file_size; uint64_t data = r->hdr.data_off;
    int rc = r->offsets[n] == len - at ? GSRVT_OK : GSRVT_ERR_CORRUPT;
    if (rc == GSRVT_OK) {
        memset(out, 0, out_nbytes);
        r->mapped = p; r->file_size = len; r->hdr.data_off = at;
        rc = decode_frame_raw(r, 0, (uint8_t *)out);
        r->mapped = was; r->file_size = size; r->hdr.data_off = data;
    }
    memset(r->offsets, 0, ((size_t)n + 1) * sizeof *r->offsets);
    return rc;
}

int gsrvt_read_step(GSRVTReader *r, uint32_t step, void *out_buf, size_t out_nbytes) {
    if (!r || !out_buf || step >= r->hdr.seq_len) return GSRVT_ERR_BOUNDS;
    size_t es = gsrvt_dtype_size(r->hdr.dtype);
    size_t fbytes = (size_t)r->geom.total_elems * es;
    if (out_nbytes != fbytes) return GSRVT_ERR_ARG;

    uint8_t seq_mode = (uint8_t)((r->hdr.flags & GSRVT_FLAG_SEQ_MASK) >> GSRVT_FLAG_SEQ_SHIFT);
    if (seq_mode == GSRVT_SEQ_NONE) return decode_frame_raw(r, step, (uint8_t *)out_buf);

    if (seq_mode == GSRVT_SEQ_HAAR_GOP) {
        uint32_t base = step & ~1u;
        uint8_t *lbuf = (uint8_t *)malloc(fbytes);
        if (!lbuf) return GSRVT_ERR_MEM;
        int rc = decode_frame_raw(r, base, lbuf);
        if (rc != GSRVT_OK) { free(lbuf); return rc; }
        if (base + 1 >= r->hdr.seq_len) {
            memcpy(out_buf, lbuf, fbytes);
            free(lbuf);
            return GSRVT_OK;
        }
        uint8_t *hbuf = (uint8_t *)malloc(fbytes);
        if (!hbuf) { free(lbuf); return GSRVT_ERR_MEM; }
        rc = decode_frame_raw(r, base + 1, hbuf);
        if (rc != GSRVT_OK) { free(lbuf); free(hbuf); return rc; }
        const double inv_sqrt2 = 0.70710678118654752440;
        uint8_t *dst = (uint8_t *)out_buf;
        for (uint64_t i = 0; i < r->geom.total_elems; ++i) {
            double L = raw_bits_to_f64(read_raw_bits_at(lbuf, (size_t)i, r->hdr.dtype), r->hdr.dtype);
            double H = raw_bits_to_f64(read_raw_bits_at(hbuf, (size_t)i, r->hdr.dtype), r->hdr.dtype);
            double val = ((step & 1u) == 0) ? ((L + H) * inv_sqrt2) : ((L - H) * inv_sqrt2);
            write_raw_bits_at(dst, (size_t)i, r->hdr.dtype, f64_to_raw_bits_clamped(val, r->hdr.dtype));
        }
        free(lbuf); free(hbuf);
        return GSRVT_OK;
    }

    /* DPCM_K1: binary search keyframe_indices for largest kf <= step */
    uint32_t kf = 0;
    if (r->hdr.num_keyframes > 0) {
        size_t lo = 0, hi = r->hdr.num_keyframes;
        while (lo < hi) {
            size_t mid = (lo + hi) >> 1;
            if (r->keyframes[mid] <= step) lo = mid + 1;
            else hi = mid;
        }
        kf = (lo > 0) ? r->keyframes[lo - 1] : 0;
    }
    uint8_t *prev = (uint8_t *)out_buf;
    int rc = decode_frame_raw(r, kf, prev);
    if (rc != GSRVT_OK || kf == step) return rc;

    uint8_t *delta = (uint8_t *)malloc(fbytes);
    if (!delta) return GSRVT_ERR_MEM;
    uint64_t mask = wrap_mask_bits(r->hdr.dtype);
    int lossless = (r->hdr.flags & GSRVT_FLAG_LOSSLESS) ? 1 : 0;
    for (uint32_t t = kf + 1; t <= step; ++t) {
        rc = decode_frame_raw(r, t, delta);
        if (rc != GSRVT_OK) break;
        if (dtype_is_float(r->hdr.dtype) && !lossless) {
            for (uint64_t i = 0; i < r->geom.total_elems; ++i) {
                double pv = raw_bits_to_f64(read_raw_bits_at(prev, (size_t)i, r->hdr.dtype), r->hdr.dtype);
                double dv = raw_bits_to_f64(read_raw_bits_at(delta, (size_t)i, r->hdr.dtype), r->hdr.dtype);
                write_raw_bits_at(prev, (size_t)i, r->hdr.dtype, f64_to_raw_bits_clamped(pv + dv, r->hdr.dtype));
            }
        } else {
            for (uint64_t i = 0; i < r->geom.total_elems; ++i) {
                uint64_t pb = read_raw_bits_at(prev, (size_t)i, r->hdr.dtype);
                uint64_t db = read_raw_bits_at(delta, (size_t)i, r->hdr.dtype);
                uint64_t o  = (raw_to_ord(pb, r->hdr.dtype) + db) & mask;
                write_raw_bits_at(prev, (size_t)i, r->hdr.dtype, ord_to_raw(o, r->hdr.dtype));
            }
        }
    }
    free(delta);
    return rc;
}

int gsrvt_read_all(GSRVTReader *r, void *out_buf, size_t out_nbytes) {
    return gsrvt_read_step(r, 0, out_buf, out_nbytes);
}

/* Arbitrary N-D slice fetch reading ONLY overlapping super-blocks! */
int gsrvt_read_slice(GSRVTReader *r, const uint64_t *start, const uint64_t *count,
                     void *out_buf, size_t out_nbytes) {
    if (!r || !start || !count || !out_buf) return GSRVT_ERR_ARG;
    const Geom *g = &r->geom;
    size_t es = gsrvt_dtype_size(r->hdr.dtype);
    uint64_t out_elems = 1;
    uint64_t out_strides[GSRVT_MAX_RANK];
    uint64_t tc_lo[GSRVT_MAX_RANK], tc_hi[GSRVT_MAX_RANK];
    for (int d = g->rank - 1; d >= 0; --d) {
        if (count[d] == 0 || start[d] >= g->shape[d] || count[d] > g->shape[d] - start[d]) {
            return GSRVT_ERR_BOUNDS;
        }
        out_strides[d] = out_elems;
        if (mul_overflow_u64(out_elems, count[d], &out_elems)) return GSRVT_ERR_OVERFLOW;
        tc_lo[d] = start[d] / g->tile[d];
        tc_hi[d] = (start[d] + count[d] - 1) / g->tile[d];
    }
    if (out_elems * es != out_nbytes) return GSRVT_ERR_ARG;

    /* 1-super-block cache so adjacent requested tiles decompress each SB once */
    uint32_t P = g->tile_elems;
    uint32_t NT_max = r->hdr.super_block_tiles;
    uint8_t *sb_tiles = (uint8_t *)malloc((size_t)NT_max * P * es);
    uint8_t *sb_masks = (uint8_t *)malloc((size_t)NT_max * P);
    if (!sb_tiles || !sb_masks) { free(sb_tiles); free(sb_masks); return GSRVT_ERR_MEM; }
    uint32_t cached_sb = UINT32_MAX;
    int is_grid = (r->hdr.flags & GSRVT_FLAG_SPATIAL_GRID) ? 1 : 0;

    uint64_t n_tile_box = 1;
    uint64_t tb_shape[GSRVT_MAX_RANK], tb_strides[GSRVT_MAX_RANK];
    for (int d = g->rank - 1; d >= 0; --d) {
        tb_shape[d] = tc_hi[d] - tc_lo[d] + 1;
        tb_strides[d] = n_tile_box;
        n_tile_box *= tb_shape[d];
    }
    int rc = GSRVT_OK;
    for (uint64_t bi = 0; bi < n_tile_box; ++bi) {
        uint64_t tid = 0, tbase[GSRVT_MAX_RANK];
        for (int d = 0; d < g->rank; ++d) {
            uint64_t tc = tc_lo[d] + (bi / tb_strides[d]) % tb_shape[d];
            tid += tc * g->grid_strides[d];
            tbase[d] = tc * g->tile[d];
        }
        uint32_t sbi = (uint32_t)(tid / NT_max);
        uint32_t tloc = (uint32_t)(tid % NT_max);
        if (sbi != cached_sb) {
            uint64_t comp_off = r->hdr.data_off + r->offsets[sbi];
            size_t comp_len = (size_t)(r->offsets[sbi + 1] - r->offsets[sbi]);
            uint8_t *tmp = NULL;
            const uint8_t *cp = reader_span_ptr(r, comp_off, comp_len, &tmp);
            if (!cp) { rc = GSRVT_ERR_IO; break; }
            SBInfo sb = sb_info_for(g, NT_max, sbi);
            size_t nv = 0;
            rc = decode_sb_to_tiles(g, &sb, cp, comp_len, r->hdr.dtype,
                                    r->has_models ? &r->model : NULL, r->ddict,
                                    is_grid, sb_tiles, &nv, sb_masks);
            free(tmp);
            if (rc != GSRVT_OK) break;
            cached_sb = sbi;
        }
        const uint8_t *tp = sb_tiles + (size_t)tloc * P * es;
        for (uint32_t j = 0; j < P; ++j) {
            uint64_t olin = 0;
            int in_box = 1;
            for (int d = 0; d < g->rank; ++d) {
                uint64_t loc = ((uint64_t)j / g->tile_strides[d]) % g->tile[d];
                uint64_t c = tbase[d] + loc;
                if (c < start[d] || c >= start[d] + count[d]) { in_box = 0; break; }
                olin += (c - start[d]) * out_strides[d];
            }
            if (in_box) memcpy((uint8_t *)out_buf + olin * es, tp + (size_t)j * es, es);
        }
    }
    free(sb_tiles);
    free(sb_masks);
    return rc;
}

/* Zero-materialization MatVec y = W * x for 2D archive W[M, N] */
int gsrvt_matvec_f32(GSRVTReader *r, const float *x, size_t x_len, float *y, size_t y_len) {
    if (!r || !x || !y) return GSRVT_ERR_ARG;
    if (r->geom.rank != 2 || r->hdr.seq_len != 1) return GSRVT_ERR_UNSUPPORTED;
    uint64_t M = r->geom.shape[0], N = r->geom.shape[1];
    if (x_len != N || y_len != M) return GSRVT_ERR_BOUNDS;
    memset(y, 0, M * sizeof(float));

    const Geom *g = &r->geom;
    uint32_t P = g->tile_elems;
    uint32_t NT_max = r->hdr.super_block_tiles;
    size_t es = gsrvt_dtype_size(r->hdr.dtype);
    uint8_t dt = r->hdr.dtype;
    int is_grid = (r->hdr.flags & GSRVT_FLAG_SPATIAL_GRID) ? 1 : 0;

    /* Fast path: when tile[0]==1 and mode==HIER_DICT and lossless==0 and !has_spec,
     * compute dot products straight against atomic_slab / hot_slab / cb_slabs
     * without materializing W! Adjust exception overwrites via (exc - approx)*x. */
    uint8_t *tiles_raw = (uint8_t *)malloc((size_t)NT_max * P * es);
    uint8_t *masks     = (uint8_t *)malloc((size_t)NT_max * P);
    if (!tiles_raw || !masks) { free(tiles_raw); free(masks); return GSRVT_ERR_MEM; }

    int rc = GSRVT_OK;
    for (uint32_t sbi = 0; sbi < r->sb_per_frame; ++sbi) {
        uint64_t comp_off = r->hdr.data_off + r->offsets[sbi];
        size_t comp_len = (size_t)(r->offsets[sbi + 1] - r->offsets[sbi]);
        uint8_t *tmp = NULL;
        const uint8_t *cp = reader_span_ptr(r, comp_off, comp_len, &tmp);
        if (!cp) { rc = GSRVT_ERR_IO; break; }
        SBInfo sb = sb_info_for(g, NT_max, sbi);

        /* Try zero-materialization HIER_DICT fast path */
        uint8_t *raw = NULL; size_t raw_len = 0;
        rc = zstd_decompress_buf(cp, comp_len, r->ddict, 0, 0, &raw, &raw_len);
        free(tmp);
        if (rc != GSRVT_OK) break;

        int handled_fast = 0;
        if (raw_len >= 2 && raw[0] == GSRVT_MODE_HIER_DICT && r->has_models &&
            g->tile[0] == 1 && (raw[1] & 0x60u) == 0 /* !has_ll && !has_spec */) {
            const Model *m = &r->model;
            Cur c = { raw + 2, raw_len - 2, 0 };
            uint8_t hdr = raw[1];
            uint8_t active_stages = hdr & 0x0Fu;
            uint8_t has_exc = (hdr & 0x10u) ? 1 : 0;
            uint8_t u16_s1  = (hdr & 0x80u) ? 1 : 0;
            uint32_t NT = sb.n_tiles;
            double *muh = (double *)calloc(NT, sizeof(double));
            uint16_t *id1 = (uint16_t *)calloc(NT, sizeof(uint16_t));
            int *sgn1 = (int *)calloc(NT, sizeof(int));
            double *wh1 = (double *)calloc(NT, sizeof(double));
            uint8_t *act = (uint8_t *)calloc(NT, 1);
            double *tile_acc = (double *)calloc(NT, sizeof(double));
            if (muh && id1 && sgn1 && wh1 && act && tile_acc &&
                active_stages >= 1 && active_stages <= GSRVT_MAX_STAGES) {
                int ok = 1;
                if (m->use_dc_removal) {
                    for (uint32_t ti = 0; ti < NT && ok; ++ti) {
                        uint8_t qm = 0;
                        if (cur_u8(&c, &qm) != GSRVT_OK) ok = 0;
                        else muh[ti] = dequant_u_bits(qm, m->mu_min, m->mu_max, m->q_mu_bits);
                    }
                }
                for (uint32_t ti = 0; ti < NT && ok; ++ti) {
                    uint16_t id = 0;
                    if (u16_s1) ok = (cur_u16(&c, &id) == GSRVT_OK);
                    else { uint8_t u = 0; ok = (cur_u8(&c, &u) == GSRVT_OK); id = u; }
                    if (id >= m->stage1_total_ids) ok = 0;
                    id1[ti] = id;
                }
                for (uint32_t ti = 0; ti < NT && ok; ++ti) {
                    uint64_t base[2]; geom_tile_base(g, sb.tile_start + ti, base);
                    uint64_t row = base[0], col0 = base[1];
                    double x_sum = 0.0;
                    for (uint32_t j = 0; j < P && col0 + j < N; ++j) x_sum += (double)x[col0 + j];
                    if (m->use_dc_removal) tile_acc[ti] += muh[ti] * x_sum;

                    uint16_t id = id1[ti];
                    if (id == 0) continue;
                    if (id <= m->motif_k) {
                        const float *mp = m->motif_slab + (size_t)(id - 1) * P;
                        double d = 0.0;
                        for (uint32_t j = 0; j < P && col0 + j < N; ++j) d += (double)mp[j] * (double)x[col0 + j];
                        tile_acc[ti] += d;
                    } else {
                        int sgn = 1; uint32_t wq_rd = 0;
                        if (read_ws(&c, m->q_w_bits, &sgn, &wq_rd) != GSRVT_OK) { ok = 0; break; }
                        double wh = safe_exp_floor(dequant_u_bits(wq_rd, m->log_min, m->log_max, m->q_w_bits), dt);
                        sgn1[ti] = sgn; wh1[ti] = wh; act[ti] = 1;
                        uint32_t off = id - 1 - m->motif_k;
                        double s = (double)sgn * wh;
                        if (off < m->hot_k) {
                            const float *hp = m->hot_slab + (size_t)off * P;
                            double d = 0.0;
                            for (uint32_t j = 0; j < P && col0 + j < N; ++j) d += (double)hp[j] * (double)x[col0 + j];
                            tile_acc[ti] += s * d;
                        } else if (off < m->hot_k + m->cold_k) {
                            const InterRecipe *rec = &m->all_recipes[off];
                            double d = 0.0;
                            uint32_t da = m->d_atom;
                            if (rec->is_concat) {
                                for (uint32_t sl = 0; sl < rec->n_terms && sl * da < P; ++sl) {
                                    uint16_t aid = rec->atom_id[sl];
                                    const float *ap = m->atomic_slab + (size_t)aid * da;
                                    double ad = 0.0;
                                    for (uint32_t j = 0; j < da && col0 + sl * da + j < N; ++j)
                                        ad += (double)ap[j] * (double)x[col0 + sl * da + j];
                                    d += ((double)rec->ratio_q[sl] * (double)rec->ratio_scale) * ad;
                                }
                            } else {
                                for (uint8_t k = 0; k < rec->n_terms; ++k) {
                                    uint16_t aid = rec->atom_id[k];
                                    const float *ap = m->atomic_slab + (size_t)aid * da;
                                    double ad = 0.0;
                                    for (uint32_t j = 0; j < da && col0 + j < N; ++j)
                                        ad += (double)ap[j] * (double)x[col0 + j];
                                    d += ((double)rec->ratio_q[k] * (double)rec->ratio_scale) * ad;
                                }
                            }
                            tile_acc[ti] += s * d;
                        } else {
                            uint32_t k = off - m->hot_k - m->cold_k;
                            const float *cpb = m->cb_slabs[0] + (size_t)k * P;
                            double d = 0.0;
                            for (uint32_t j = 0; j < P && col0 + j < N; ++j) d += (double)cpb[j] * (double)x[col0 + j];
                            tile_acc[ti] += s * d;
                        }
                    }
                    (void)row;
                }
                /* Residual stages 2..active_stages */
                double *extra_lane_save = NULL;
                uint32_t *st_ids_arr = NULL;
                for (int t = 1; t < active_stages && ok; ++t) {
                    uint32_t n_in = 0;
                    for (uint32_t ti = 0; ti < NT; ++ti) if (act[ti]) n_in++;
                    if (n_in > c.len - c.pos) { ok = 0; break; }
                    const uint8_t *ids = c.data + c.pos; c.pos += n_in;
                    uint32_t pos = 0;
                    for (uint32_t ti = 0; ti < NT && ok; ++ti) {
                        if (!act[ti]) continue;
                        uint8_t id = ids[pos++];
                        if (id == 0) { act[ti] = 0; continue; }
                        if (id > m->k_stage[t]) { ok = 0; break; }
                        int sgn = 1; uint32_t wq_rd = 0;
                        if (read_ws(&c, m->q_w_bits, &sgn, &wq_rd) != GSRVT_OK) { ok = 0; break; }
                        double wh = safe_exp_floor(dequant_u_bits(wq_rd, m->log_min, m->log_max, m->q_w_bits), dt);
                        uint64_t base[2]; geom_tile_base(g, sb.tile_start + ti, base);
                        uint64_t col0 = base[1];
                        const float *cpb = m->cb_slabs[t] + (size_t)(id - 1) * P;
                        double d = 0.0;
                        for (uint32_t j = 0; j < P && col0 + j < N; ++j) d += (double)cpb[j] * (double)x[col0 + j];
                        tile_acc[ti] += (double)sgn * wh * d;
                    }
                }
                (void)extra_lane_save; (void)st_ids_arr;
                /* If exceptions exist alongside multi-stage residuals, defer to exact tile decode below
                 * so exception overwrite (exc - exact_approx)*x is never inaccurate! */
                if (ok && has_exc && active_stages > 1) ok = 0;
                if (ok && has_exc && active_stages == 1) {
                    uint32_t elen = 0;
                    if (cur_u32(&c, &elen) != GSRVT_OK) ok = 0;
                    for (uint32_t i = 0; i < elen && ok; ++i) {
                        uint64_t flat = 0; uint8_t tb[8] = {0};
                        if (cur_uleb(&c, &flat) != GSRVT_OK || cur_read(&c, tb, es) != GSRVT_OK) { ok = 0; break; }
                        uint32_t ti = (uint32_t)(flat / P), ln = (uint32_t)(flat % P);
                        if (ti >= NT) { ok = 0; break; }
                        uint64_t base[2]; geom_tile_base(g, sb.tile_start + ti, base);
                        uint64_t col = base[1] + ln;
                        if (col < N) {
                            double ev = raw_bits_to_f64(rd_u64_le(tb), dt);
                            double approx = muh[ti] + recon_stage1_lane(m, id1[ti], sgn1[ti], wh1[ti], ln);
                            tile_acc[ti] += (ev - approx) * (double)x[col];
                        }
                    }
                }
                if (ok && c.pos == c.len) {
                    for (uint32_t ti = 0; ti < NT; ++ti) {
                        uint64_t base[2]; geom_tile_base(g, sb.tile_start + ti, base);
                        y[base[0]] += (float)tile_acc[ti];
                    }
                    handled_fast = 1;
                }
            }
            free(muh); free(id1); free(sgn1); free(wh1); free(act); free(tile_acc);
        }
        free(raw);

        if (!handled_fast) {
            /* Exact register-tile fallback for non-HIER_DICT / lossless / multi-stage-with-exc */
            uint8_t *tmp2 = NULL;
            const uint8_t *cp2 = reader_span_ptr(r, comp_off, comp_len, &tmp2);
            if (!cp2) { rc = GSRVT_ERR_IO; break; }
            size_t nv = 0;
            rc = decode_sb_to_tiles(g, &sb, cp2, comp_len, dt,
                                    r->has_models ? &r->model : NULL, r->ddict,
                                    is_grid, tiles_raw, &nv, masks);
            free(tmp2);
            if (rc != GSRVT_OK) break;
            for (uint32_t ti = 0; ti < sb.n_tiles; ++ti) {
                uint64_t base[2]; geom_tile_base(g, sb.tile_start + ti, base);
                const uint8_t *tp = tiles_raw + (size_t)ti * P * es;
                for (uint32_t j = 0; j < P; ++j) {
                    if (!masks[ti * P + j]) continue;
                    uint64_t lr = j / g->tile_strides[0];
                    uint64_t lc = j % g->tile[1];
                    uint64_t row = base[0] + lr;
                    uint64_t col = base[1] + lc;
                    y[row] += (float)raw_bits_to_f64(read_raw_bits_at(tp, j, dt), dt) * x[col];
                }
            }
        }
    }
    free(tiles_raw);
    free(masks);
    return rc;
}

/* Deep archive integrity validator / parser check */
/* =========================================================================
 * Phase 4: Offline RDC Tuner (Sweeps Candidate Configs & Picks Optimal)
 * ========================================================================= */
#undef GSRVT_QNAN_F32_BITS
#undef GSRVT_QNAN_F64_BITS
#undef GSRVT_MAX_SUB_TERMS
#undef GSRVT_MAX_EXC_VALS
#undef GSRVT_MAX_FRAME_BYTES
#undef GSRVT_MAX_TABLE
#undef PUT
