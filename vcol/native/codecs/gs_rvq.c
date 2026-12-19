#define _POSIX_C_SOURCE 200809L

#include "gs_rvq.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>


#include <zstd.h>
#include <zdict.h>

#define GSRVQ_MAX_MODEL_BYTES (64u << 20)
#define GSRVQ_MAX_FRAME_BYTES (512u << 20)
#define GSRVQ_MAX_PIXELS (1u << 28)
#define GSRVQ_MAX_TABLE_ROWS 4096

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define GSRVQ_MAGIC "GSRVQ001"
#define GSRVQ_FILE_VERSION 2
#define GSRVQ_SP_STREAM_MAGIC 0x53u /* 'S' */
#define GSRVQ_SP_FILE_MAGIC "GSRVQSP1"
#define GSRVQ_SP_FILE_VERSION 1
#define GSRVQ_MAX_CHANNELS 3

/* =========================================================================
 * Timing, Aligned Allocation, PRNG, Fast 64-bit Hash
 * ========================================================================= */

static double now_ms(void) {
 struct timespec ts;
 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
}

static void *aligned_alloc64(size_t bytes) {
 if (bytes == 0) bytes = 64;
 size_t padded = (bytes + 63u) & ~63u;
 void *ptr = NULL;
#if defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L
 if (posix_memalign(&ptr, 64, padded) != 0) return NULL;
#else
 ptr = malloc(padded);
#endif
 if (ptr) memset(ptr, 0, padded);
 return ptr;
}

static inline uint64_t splitmix64(uint64_t *state) {
 uint64_t z = (*state += 0x9e3779b97f4a7c15ULL);
 z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
 z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
 return z ^ (z >> 31);
}

static inline float rand_uniform(uint64_t *state) {
 return (float)(splitmix64(state) >> 40) * (1.0f / 16777216.0f);
}

/* Fast deterministic 64-bit hash (xxHash-inspired avalanching mixer) */
static uint64_t hash_bytes64(const void *data, size_t len) {
 const uint8_t *p = (const uint8_t *)data;
 uint64_t h = 0x9e3779b185ebca87ULL ^ (uint64_t)len * 0xc2b2ae3d27d4eb4fULL;
 while (len >= 8) {
 uint64_t k;
 memcpy(&k, p, 8);
 k *= 0xc2b2ae3d27d4eb4fULL;
 k = (k << 31) | (k >> 33);
 k *= 0x9e3779b185ebca87ULL;
 h ^= k;
 h = ((h << 27) | (h >> 37)) * 0x9e3779b185ebca87ULL + 0x52dce729ULL;
 p += 8;
 len -= 8;
 }
 while (len > 0) {
 h ^= (uint64_t)(*p++) * 0x165667b19e3779f9ULL;
 h = ((h << 11) | (h >> 53)) * 0x9e3779b185ebca87ULL;
 len--;
 }
 h ^= h >> 33;
 h *= 0xc2b2ae3d27d4eb4fULL;
 h ^= h >> 29;
 h *= 0x165667b19e3779f9ULL;
 h ^= h >> 32;
 return h;
}

static inline float clampf(float x, float lo, float hi) {
 return x < lo ? lo : (x > hi ? hi : x);
}

static inline int32_t clampi(int32_t x, int32_t lo, int32_t hi) {
 return x < lo ? lo : (x > hi ? hi : x);
}

static inline uint8_t clamp_u8_f(float x) {
 int32_t v = (int32_t)lrintf(x);
 return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static inline uint8_t zigzag_encode_i8(int8_t d) {
 return (uint8_t)(((uint32_t)(int32_t)d << 1) ^ (uint32_t)((int32_t)d >> 31));
}

static inline int8_t zigzag_decode_i8(uint8_t z) {
 return (int8_t)((z >> 1) ^ (-(int32_t)(z & 1u)));
}

/* =========================================================================
 * Dynamic Byte Buffer Helper
 * ========================================================================= */

typedef struct ByteBuf {
 uint8_t *data;
 size_t len;
 size_t cap;
} ByteBuf;

static void bb_free(ByteBuf *b) {
 free(b->data);
 b->data = NULL;
 b->len = 0;
 b->cap = 0;
}

static int bb_reserve(ByteBuf *b, size_t extra) {
 if (b->len + extra <= b->cap) return 0;
 size_t ncap = b->cap ? b->cap : 256;
 while (ncap < b->len + extra) {
 if (ncap > (SIZE_MAX >> 1)) return GSRVQ_ERR_OOM;
 ncap <<= 1;
 }
 uint8_t *nd = (uint8_t *)realloc(b->data, ncap);
 if (!nd) return GSRVQ_ERR_OOM;
 b->data = nd;
 b->cap = ncap;
 return 0;
}

static int bb_write(ByteBuf *b, const void *src, size_t n) {
 if (n == 0) return 0;
 if (bb_reserve(b, n) != 0) return GSRVQ_ERR_OOM;
 memcpy(b->data + b->len, src, n);
 b->len += n;
 return 0;
}

static int bb_write_u8(ByteBuf *b, uint8_t v) { return bb_write(b, &v, 1); }
static int bb_write_u16(ByteBuf *b, uint16_t v) { return bb_write(b, &v, 2); }
static int bb_write_u32(ByteBuf *b, uint32_t v) { return bb_write(b, &v, 4); }
static int bb_write_i32(ByteBuf *b, int32_t v) { return bb_write(b, &v, 4); }
static int bb_write_f32(ByteBuf *b, float v) { return bb_write(b, &v, 4); }

typedef struct ByteReader {
 const uint8_t *data;
 size_t len;
 size_t pos;
} ByteReader;

static int br_read(ByteReader *r, void *dst, size_t n) {
 if (r->pos + n > r->len) return GSRVQ_ERR_FORMAT;
 if (n > 0) memcpy(dst, r->data + r->pos, n);
 r->pos += n;
 return 0;
}

static int br_u8(ByteReader *r, uint8_t *v) { return br_read(r, v, 1); }
static int br_u32(ByteReader *r, uint32_t *v) { return br_read(r, v, 4); }
static int br_i32(ByteReader *r, int32_t *v) { return br_read(r, v, 4); }
static int br_f32(ByteReader *r, float *v) { return br_read(r, v, 4); }

/* Bit-pack unsigned values of width `bits` (1..8) */
static size_t packed_byte_len(size_t count, int bits) {
 if (bits >= 8) return count;
 return (count * (size_t)bits + 7u) / 8u;
}

static int bb_write_packed(ByteBuf *b, const uint8_t *vals, size_t count, int bits) {
 if (bits >= 8) return bb_write(b, vals, count);
 size_t nbytes = packed_byte_len(count, bits);
 if (bb_reserve(b, nbytes) != 0) return GSRVQ_ERR_OOM;
 uint8_t *out = b->data + b->len;
 memset(out, 0, nbytes);
 uint32_t mask = (1u << bits) - 1u;
 size_t bitpos = 0;
 for (size_t i = 0; i < count; i++) {
 uint32_t v = ((uint32_t)vals[i]) & mask;
 size_t byte_idx = bitpos >> 3;
 int bit_off = (int)(bitpos & 7u);
 out[byte_idx] |= (uint8_t)(v << bit_off);
 if (bit_off + bits > 8) {
 out[byte_idx + 1] |= (uint8_t)(v >> (8 - bit_off));
 }
 bitpos += (size_t)bits;
 }
 b->len += nbytes;
 return 0;
}

static int br_read_packed(ByteReader *r, uint8_t *out, size_t count, int bits) {
 if (bits >= 8) return br_read(r, out, count);
 size_t nbytes = packed_byte_len(count, bits);
 if (r->pos + nbytes > r->len) return GSRVQ_ERR_FORMAT;
 const uint8_t *in = r->data + r->pos;
 uint32_t mask = (1u << bits) - 1u;
 size_t bitpos = 0;
 for (size_t i = 0; i < count; i++) {
 size_t byte_idx = bitpos >> 3;
 int bit_off = (int)(bitpos & 7u);
 uint32_t v = (uint32_t)(in[byte_idx] >> bit_off);
 if (bit_off + bits > 8) {
 v |= ((uint32_t)in[byte_idx + 1]) << (8 - bit_off);
 }
 out[i] = (uint8_t)(v & mask);
 bitpos += (size_t)bits;
 }
 r->pos += nbytes;
 return 0;
}


/* ULEB128 varint encoding/decoding for strictly sorted sparse index gaps */
static int bb_write_uleb128(ByteBuf *b, uint64_t v) {
    uint8_t tmp[10];
    size_t n = 0;
    do {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if (v != 0) byte |= 0x80u;
        tmp[n++] = byte;
    } while (v != 0);
    return bb_write(b, tmp, n);
}

static int br_read_uleb128(ByteReader *r, uint64_t *out) {
    uint64_t val = 0;
    int shift = 0;
    for (;;) {
        uint8_t byte = 0;
        if (br_u8(r, &byte) != 0) return GSRVQ_ERR_FORMAT;
        if (shift >= 64 || (shift == 63 && byte > 1u)) return GSRVQ_ERR_FORMAT;
        val |= ((uint64_t)(byte & 0x7Fu)) << shift;
        if ((byte & 0x80u) == 0) {
            *out = val;
            return GSRVQ_OK;
        }
        shift += 7;
    }
}

static int bb_write_u32_le(ByteBuf *b, uint32_t v) {
    uint8_t tmp[4] = {
        (uint8_t)(v & 0xFFu), (uint8_t)((v >> 8) & 0xFFu),
        (uint8_t)((v >> 16) & 0xFFu), (uint8_t)((v >> 24) & 0xFFu)
    };
    return bb_write(b, tmp, 4);
}

static int br_read_u32_le(ByteReader *r, uint32_t *out) {
    uint8_t tmp[4];
    if (br_read(r, tmp, 4) != 0) return GSRVQ_ERR_FORMAT;
    *out = (uint32_t)tmp[0] | ((uint32_t)tmp[1] << 8) |
           ((uint32_t)tmp[2] << 16) | ((uint32_t)tmp[3] << 24);
    return GSRVQ_OK;
}

/* =========================================================================
 * Value-Indexed Sparse Final-Patch Engine (0, +1.0, -1.0, +Inf, -Inf, NaN, ...)
 * ========================================================================= */

static inline uint32_t float_to_bits(float v) {
    uint32_t u = 0;
    memcpy(&u, &v, 4);
    return u;
}

static inline float bits_to_float(uint32_t u) {
    float v = 0.0f;
    memcpy(&v, &u, 4);
    return v;
}

uint8_t gs_rvq_sparse_tag_from_float(float v, int32_t *out_ext_i32, uint32_t *out_ext_f32_bits) {
    if (out_ext_i32) *out_ext_i32 = 0;
    if (out_ext_f32_bits) *out_ext_f32_bits = 0;
    if (isnan(v)) return GSRVQ_SP_NAN;
    if (isinf(v)) return (v > 0.0f) ? GSRVQ_SP_POS_INF : GSRVQ_SP_NEG_INF;
    if (v == 0.0f) return GSRVQ_SP_ZERO; /* covers both +0.0f and -0.0f */
    if (v == 1.0f) return GSRVQ_SP_POS1;
    if (v == -1.0f) return GSRVQ_SP_NEG1;
    if (fabsf(v) <= (float)GSRVQ_SP_SMALL_MAX && floorf(v) == v) {
        int32_t k = (int32_t)v;
        if (k > 0) return (uint8_t)(6 + 2 * (k - 2));
        return (uint8_t)(7 + 2 * ((-k) - 2));
    }
    if (v >= -128.0f && v <= 127.0f && floorf(v) == v) {
        if (out_ext_i32) *out_ext_i32 = (int32_t)v;
        return GSRVQ_SP_EXT_I8;
    }
    if (v >= -2147483648.0f && v < 2147483648.0f && floorf(v) == v) {
        if (out_ext_i32) *out_ext_i32 = (int32_t)v;
        return GSRVQ_SP_EXT_I32;
    }
    if (out_ext_f32_bits) *out_ext_f32_bits = float_to_bits(v);
    return GSRVQ_SP_EXT_F32;
}

float gs_rvq_sparse_tag_to_float(uint8_t tag, int32_t ext_i32, uint32_t ext_f32_bits) {
    switch (tag) {
        case GSRVQ_SP_ZERO:    return 0.0f;
        case GSRVQ_SP_POS1:    return 1.0f;
        case GSRVQ_SP_NEG1:    return -1.0f;
        case GSRVQ_SP_POS_INF: return INFINITY;
        case GSRVQ_SP_NEG_INF: return -INFINITY;
        case GSRVQ_SP_NAN:     return NAN;
        case GSRVQ_SP_EXT_I8:  return (float)((int8_t)ext_i32);
        case GSRVQ_SP_EXT_I32: return (float)ext_i32;
        case GSRVQ_SP_EXT_F32: return bits_to_float(ext_f32_bits);
        default:
            if (tag >= 6 && tag <= 251) {
                int32_t mag = 2 + (int32_t)((tag - 6) >> 1);
                return ((tag & 1u) == 0) ? (float)mag : (float)(-mag);
            }
            return 0.0f;
    }
}

const char *gs_rvq_sparse_tag_name(uint8_t tag) {
    switch (tag) {
        case GSRVQ_SP_ZERO:    return "0";
        case GSRVQ_SP_POS1:    return "+1.0";
        case GSRVQ_SP_NEG1:    return "-1.0";
        case GSRVQ_SP_POS_INF: return "+Inf";
        case GSRVQ_SP_NEG_INF: return "-Inf";
        case GSRVQ_SP_NAN:     return "NaN";
        case GSRVQ_SP_POS2:    return "+2.0";
        case GSRVQ_SP_NEG2:    return "-2.0";
        case GSRVQ_SP_EXT_I8:  return "ext_i8";
        case GSRVQ_SP_EXT_I32: return "ext_i32";
        case GSRVQ_SP_EXT_F32: return "ext_f32";
        default:
            if (tag >= 8 && tag <= 251) return ((tag & 1u) == 0) ? "+k" : "-k";
            return "reserved";
    }
}

int32_t gs_rvq_sparse_tag_hist_bin(uint8_t tag) {
    if (tag <= 5) return (int32_t)tag;           /* 0, +1, -1, +Inf, -Inf, NaN */
    if (tag <= 251) return 6;                    /* +-2..+-124 */
    return 7;                                    /* ext_i8 / ext_i32 / ext_f32 */
}

static inline uint8_t i8_to_sparse_tag(int8_t v) {
    if (v == 0) return GSRVQ_SP_ZERO;
    if (v == 1) return GSRVQ_SP_POS1;
    if (v == -1) return GSRVQ_SP_NEG1;
    if (v >= 2 && v <= GSRVQ_SP_SMALL_MAX) return (uint8_t)(6 + 2 * (v - 2));
    if (v <= -2 && v >= -GSRVQ_SP_SMALL_MAX) return (uint8_t)(7 + 2 * ((-v) - 2));
    return GSRVQ_SP_EXT_I8;
}

static void record_i8_sparse_hist(const int8_t *data, size_t n, uint64_t hist[GSRVQ_SP_HIST_BINS], uint64_t *nnz_out) {
    uint64_t nnz = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t tag = i8_to_sparse_tag(data[i]);
        hist[gs_rvq_sparse_tag_hist_bin(tag)]++;
        if (tag != GSRVQ_SP_ZERO) nnz++;
    }
    if (nnz_out) *nnz_out += nnz;
}

typedef struct SparseElem {
    uint8_t  tag;
    uint8_t  pad[3];
    int32_t  ext_i32;
    uint32_t ext_f32_bits;
    uint32_t idx;
} SparseElem;

static int cmp_sparse_elem(const void *a, const void *b) {
    const SparseElem *x = (const SparseElem *)a;
    const SparseElem *y = (const SparseElem *)b;
    if (x->tag != y->tag) return (int)x->tag - (int)y->tag;
    if (x->tag == GSRVQ_SP_EXT_I8 || x->tag == GSRVQ_SP_EXT_I32) {
        if (x->ext_i32 < y->ext_i32) return -1;
        if (x->ext_i32 > y->ext_i32) return 1;
    } else if (x->tag == GSRVQ_SP_EXT_F32) {
        if (x->ext_f32_bits < y->ext_f32_bits) return -1;
        if (x->ext_f32_bits > y->ext_f32_bits) return 1;
    }
    if (x->idx < y->idx) return -1;
    if (x->idx > y->idx) return 1;
    return 0;
}

/* Serialize inverted value buckets from sorted SparseElem array */
static int sparse_write_stream_from_elems(ByteBuf *out, uint64_t num_elems,
                                          const SparseElem *elems, size_t nnz) {
    /* Count distinct non-zero buckets */
    uint64_t num_buckets = 0;
    size_t pos = 0;
    while (pos < nnz) {
        size_t end = pos + 1;
        while (end < nnz &&
               elems[end].tag == elems[pos].tag &&
               elems[end].ext_i32 == elems[pos].ext_i32 &&
               elems[end].ext_f32_bits == elems[pos].ext_f32_bits) {
            end++;
        }
        num_buckets++;
        pos = end;
    }
    if (bb_write_u8(out, GSRVQ_SP_STREAM_MAGIC) != 0 ||
        bb_write_uleb128(out, num_elems) != 0 ||
        bb_write_uleb128(out, num_buckets) != 0)
        return GSRVQ_ERR_OOM;

    pos = 0;
    while (pos < nnz) {
        size_t end = pos + 1;
        while (end < nnz &&
               elems[end].tag == elems[pos].tag &&
               elems[end].ext_i32 == elems[pos].ext_i32 &&
               elems[end].ext_f32_bits == elems[pos].ext_f32_bits) {
            end++;
        }
        uint8_t tag = elems[pos].tag;
        if (bb_write_u8(out, tag) != 0) return GSRVQ_ERR_OOM;
        if (tag == GSRVQ_SP_EXT_I8) {
            if (bb_write_u8(out, (uint8_t)((int8_t)elems[pos].ext_i32)) != 0) return GSRVQ_ERR_OOM;
        } else if (tag == GSRVQ_SP_EXT_I32) {
            if (bb_write_u32_le(out, (uint32_t)elems[pos].ext_i32) != 0) return GSRVQ_ERR_OOM;
        } else if (tag == GSRVQ_SP_EXT_F32) {
            if (bb_write_u32_le(out, elems[pos].ext_f32_bits) != 0) return GSRVQ_ERR_OOM;
        }
        uint64_t cnt = (uint64_t)(end - pos);
        if (bb_write_uleb128(out, cnt) != 0) return GSRVQ_ERR_OOM;
        uint32_t prev = 0;
        for (size_t j = pos; j < end; j++) {
            uint32_t cur = elems[j].idx;
            uint64_t gap = (j == pos) ? (uint64_t)cur : (uint64_t)(cur - prev - 1u);
            if (bb_write_uleb128(out, gap) != 0) return GSRVQ_ERR_OOM;
            prev = cur;
        }
        pos = end;
    }
    return GSRVQ_OK;
}

int32_t gs_rvq_sparse_encode_f32(const float *data, uint64_t num_elems, float zero_tol,
                                 uint8_t **out_bytes, size_t *out_len) {
    if (!out_bytes || !out_len || (num_elems > 0 && !data)) return GSRVQ_ERR_INVALID_ARG;
    if (num_elems > (uint64_t)UINT32_MAX) return GSRVQ_ERR_INVALID_ARG;
    *out_bytes = NULL;
    *out_len = 0;

    float tol = (zero_tol > 0.0f && isfinite(zero_tol)) ? zero_tol : 0.0f;
    size_t nnz = 0;
    for (uint64_t i = 0; i < num_elems; i++) {
        float v = data[i];
        /* Note: fabsf(NaN) <= tol is false; fabsf(+-Inf) <= tol is false */
        if (v == 0.0f || (tol > 0.0f && fabsf(v) <= tol)) continue;
        nnz++;
    }
    SparseElem *elems = (nnz > 0) ? (SparseElem *)malloc(nnz * sizeof(SparseElem)) : NULL;
    if (nnz > 0 && !elems) return GSRVQ_ERR_OOM;
    size_t wp = 0;
    for (uint64_t i = 0; i < num_elems; i++) {
        float v = data[i];
        if (v == 0.0f || (tol > 0.0f && fabsf(v) <= tol)) continue;
        int32_t ei = 0;
        uint32_t ef = 0;
        uint8_t tag = gs_rvq_sparse_tag_from_float(v, &ei, &ef);
        elems[wp].tag = tag;
        elems[wp].ext_i32 = ei;
        elems[wp].ext_f32_bits = ef;
        elems[wp].idx = (uint32_t)i;
        wp++;
    }
    if (nnz > 1) qsort(elems, nnz, sizeof(SparseElem), cmp_sparse_elem);
    ByteBuf bb = {0};
    int st = sparse_write_stream_from_elems(&bb, num_elems, elems, nnz);
    free(elems);
    if (st != GSRVQ_OK) { bb_free(&bb); return st; }
    *out_bytes = bb.data;
    *out_len = bb.len;
    return GSRVQ_OK;
}

/* Fast O(N) counting-bucket encoder for int8 final patches (no qsort!) */
int32_t gs_rvq_sparse_encode_i8(const int8_t *data, uint64_t num_elems,
                                uint8_t **out_bytes, size_t *out_len) {
    if (!out_bytes || !out_len || (num_elems > 0 && !data)) return GSRVQ_ERR_INVALID_ARG;
    if (num_elems > (uint64_t)UINT32_MAX) return GSRVQ_ERR_INVALID_ARG;
    *out_bytes = NULL;
    *out_len = 0;

    /* Map every non-zero int8 value v into canonical bucket order:
     *   0:  +1 (tag 1)
     *   1:  -1 (tag 2)
     *   2..247: +2, -2, ..., +124, -124 (tags 6..251)
     *   248..251: -128, -127, -126, -125 (tag 252, sorted signed)
     *   252..254: +125, +126, +127 (tag 252, sorted signed)
     */
    uint32_t counts[256];
    memset(counts, 0, sizeof(counts));
    int val_to_slot[256];
    int8_t slot_to_val[256];
    uint8_t slot_to_tag[256];
    int num_slots = 0;
    for (int i = 0; i < 256; i++) val_to_slot[i] = -1;

    /* Register canonical slots in exact sorted order */
    val_to_slot[(uint8_t)(int8_t)1]  = num_slots; slot_to_val[num_slots] = 1;  slot_to_tag[num_slots] = GSRVQ_SP_POS1; num_slots++;
    val_to_slot[(uint8_t)(int8_t)-1] = num_slots; slot_to_val[num_slots] = -1; slot_to_tag[num_slots] = GSRVQ_SP_NEG1; num_slots++;
    for (int k = 2; k <= GSRVQ_SP_SMALL_MAX; k++) {
        val_to_slot[(uint8_t)(int8_t)k]    = num_slots; slot_to_val[num_slots] = (int8_t)k;    slot_to_tag[num_slots] = (uint8_t)(6 + 2 * (k - 2)); num_slots++;
        val_to_slot[(uint8_t)(int8_t)(-k)] = num_slots; slot_to_val[num_slots] = (int8_t)(-k); slot_to_tag[num_slots] = (uint8_t)(7 + 2 * (k - 2)); num_slots++;
    }
    for (int v = -128; v <= -125; v++) {
        val_to_slot[(uint8_t)(int8_t)v] = num_slots; slot_to_val[num_slots] = (int8_t)v; slot_to_tag[num_slots] = GSRVQ_SP_EXT_I8; num_slots++;
    }
    for (int v = 125; v <= 127; v++) {
        val_to_slot[(uint8_t)(int8_t)v] = num_slots; slot_to_val[num_slots] = (int8_t)v; slot_to_tag[num_slots] = GSRVQ_SP_EXT_I8; num_slots++;
    }

    size_t nnz = 0;
    for (uint64_t i = 0; i < num_elems; i++) {
        int s = val_to_slot[(uint8_t)data[i]];
        if (s >= 0) { counts[s]++; nnz++; }
    }
    uint64_t num_buckets = 0;
    uint32_t offsets[256];
    uint32_t cursor[256];
    uint32_t off = 0;
    for (int s = 0; s < num_slots; s++) {
        offsets[s] = off;
        cursor[s] = off;
        if (counts[s] > 0) { num_buckets++; off += counts[s]; }
    }

    uint32_t *idx_pool = (nnz > 0) ? (uint32_t *)malloc(nnz * sizeof(uint32_t)) : NULL;
    if (nnz > 0 && !idx_pool) return GSRVQ_ERR_OOM;
    for (uint64_t i = 0; i < num_elems; i++) {
        int s = val_to_slot[(uint8_t)data[i]];
        if (s >= 0) idx_pool[cursor[s]++] = (uint32_t)i;
    }

    ByteBuf bb = {0};
    int st = GSRVQ_OK;
    if (bb_write_u8(&bb, GSRVQ_SP_STREAM_MAGIC) != 0 ||
        bb_write_uleb128(&bb, num_elems) != 0 ||
        bb_write_uleb128(&bb, num_buckets) != 0) {
        st = GSRVQ_ERR_OOM;
    } else {
        for (int s = 0; s < num_slots; s++) {
            if (counts[s] == 0) continue;
            uint8_t tag = slot_to_tag[s];
            if (bb_write_u8(&bb, tag) != 0) { st = GSRVQ_ERR_OOM; break; }
            if (tag == GSRVQ_SP_EXT_I8) {
                if (bb_write_u8(&bb, (uint8_t)slot_to_val[s]) != 0) { st = GSRVQ_ERR_OOM; break; }
            }
            if (bb_write_uleb128(&bb, (uint64_t)counts[s]) != 0) { st = GSRVQ_ERR_OOM; break; }
            const uint32_t *arr = idx_pool + offsets[s];
            uint32_t prev = 0;
            for (uint32_t j = 0; j < counts[s]; j++) {
                uint32_t cur = arr[j];
                uint64_t gap = (j == 0) ? (uint64_t)cur : (uint64_t)(cur - prev - 1u);
                if (bb_write_uleb128(&bb, gap) != 0) { st = GSRVQ_ERR_OOM; break; }
                prev = cur;
            }
            if (st != GSRVQ_OK) break;
        }
    }
    free(idx_pool);
    if (st != GSRVQ_OK) { bb_free(&bb); return st; }
    *out_bytes = bb.data;
    *out_len = bb.len;
    return GSRVQ_OK;
}

int32_t gs_rvq_sparse_decode_f32(const uint8_t *bytes, size_t len, float *out_data, uint64_t num_elems) {
    if (!bytes || (num_elems > 0 && !out_data)) return GSRVQ_ERR_INVALID_ARG;
    ByteReader r = { bytes, len, 0 };
    uint8_t magic = 0;
    uint64_t n_el = 0, n_bkt = 0;
    if (br_u8(&r, &magic) != 0 || magic != GSRVQ_SP_STREAM_MAGIC ||
        br_read_uleb128(&r, &n_el) != 0 || br_read_uleb128(&r, &n_bkt) != 0)
        return GSRVQ_ERR_FORMAT;
    if (n_el != num_elems) return GSRVQ_ERR_FORMAT;
    if (num_elems > 0) memset(out_data, 0, (size_t)num_elems * sizeof(float));

    for (uint64_t b = 0; b < n_bkt; b++) {
        uint8_t tag = 0;
        if (br_u8(&r, &tag) != 0 || tag == GSRVQ_SP_ZERO || tag == GSRVQ_SP_RESERVED)
            return GSRVQ_ERR_FORMAT;
        int32_t ei = 0;
        uint32_t ef = 0;
        if (tag == GSRVQ_SP_EXT_I8) {
            uint8_t u8 = 0;
            if (br_u8(&r, &u8) != 0) return GSRVQ_ERR_FORMAT;
            ei = (int32_t)((int8_t)u8);
        } else if (tag == GSRVQ_SP_EXT_I32) {
            uint32_t u32 = 0;
            if (br_read_u32_le(&r, &u32) != 0) return GSRVQ_ERR_FORMAT;
            ei = (int32_t)u32;
        } else if (tag == GSRVQ_SP_EXT_F32) {
            if (br_read_u32_le(&r, &ef) != 0) return GSRVQ_ERR_FORMAT;
        }
        float val = gs_rvq_sparse_tag_to_float(tag, ei, ef);
        uint64_t cnt = 0;
        if (br_read_uleb128(&r, &cnt) != 0 || cnt == 0 || cnt > num_elems) return GSRVQ_ERR_FORMAT;
        uint64_t cur = 0;
        for (uint64_t j = 0; j < cnt; j++) {
            uint64_t gap = 0;
            if (br_read_uleb128(&r, &gap) != 0) return GSRVQ_ERR_FORMAT;
            if (j == 0) cur = gap;
            else {
                if (gap >= num_elems || cur + 1u > num_elems - gap) return GSRVQ_ERR_FORMAT;
                cur += 1u + gap;
            }
            if (cur >= num_elems) return GSRVQ_ERR_FORMAT;
            out_data[cur] = val;
        }
    }
    return GSRVQ_OK;
}

int32_t gs_rvq_sparse_decode_i8(const uint8_t *bytes, size_t len, int8_t *out_data, uint64_t num_elems) {
    if (!bytes || (num_elems > 0 && !out_data)) return GSRVQ_ERR_INVALID_ARG;
    ByteReader r = { bytes, len, 0 };
    uint8_t magic = 0;
    uint64_t n_el = 0, n_bkt = 0;
    if (br_u8(&r, &magic) != 0 || magic != GSRVQ_SP_STREAM_MAGIC ||
        br_read_uleb128(&r, &n_el) != 0 || br_read_uleb128(&r, &n_bkt) != 0)
        return GSRVQ_ERR_FORMAT;
    if (n_el != num_elems) return GSRVQ_ERR_FORMAT;
    if (num_elems > 0) memset(out_data, 0, (size_t)num_elems);

    for (uint64_t b = 0; b < n_bkt; b++) {
        uint8_t tag = 0;
        if (br_u8(&r, &tag) != 0 || tag == GSRVQ_SP_ZERO || tag == GSRVQ_SP_RESERVED)
            return GSRVQ_ERR_FORMAT;
        int8_t iv = 0;
        if (tag == GSRVQ_SP_POS1) iv = 1;
        else if (tag == GSRVQ_SP_NEG1) iv = -1;
        else if (tag >= 6 && tag <= 251) {
            int32_t mag = 2 + (int32_t)((tag - 6) >> 1);
            iv = (int8_t)(((tag & 1u) == 0) ? mag : -mag);
        } else if (tag == GSRVQ_SP_EXT_I8) {
            uint8_t u8 = 0;
            if (br_u8(&r, &u8) != 0) return GSRVQ_ERR_FORMAT;
            iv = (int8_t)u8;
        } else {
            return GSRVQ_ERR_FORMAT; /* non-int8 tag in int8 stream */
        }
        uint64_t cnt = 0;
        if (br_read_uleb128(&r, &cnt) != 0 || cnt == 0 || cnt > num_elems) return GSRVQ_ERR_FORMAT;
        uint64_t cur = 0;
        for (uint64_t j = 0; j < cnt; j++) {
            uint64_t gap = 0;
            if (br_read_uleb128(&r, &gap) != 0) return GSRVQ_ERR_FORMAT;
            if (j == 0) cur = gap;
            else {
                if (gap >= num_elems || cur + 1u > num_elems - gap) return GSRVQ_ERR_FORMAT;
                cur += 1u + gap;
            }
            if (cur >= num_elems) return GSRVQ_ERR_FORMAT;
            out_data[cur] = iv;
        }
    }
    return GSRVQ_OK;
}

void gs_rvq_free(void *ptr) { free(ptr); }
void gs_rvq_sparse_free_buffer(uint8_t *ptr) { free(ptr); }
void gs_rvq_sparse_free_u32(uint32_t *ptr) { free(ptr); }

void gs_rvq_sparse_index_free(GSRVQSparseIndex *idx) {
    if (!idx) return;
    if (idx->buckets) {
        for (uint32_t i = 0; i < idx->num_buckets; i++) free(idx->buckets[i].indices);
        free(idx->buckets);
    }
    memset(idx, 0, sizeof(*idx));
}

int32_t gs_rvq_sparse_index_from_bytes(const uint8_t *bytes, size_t len,
                                       uint64_t num_rows, uint64_t cols,
                                       GSRVQSparseIndex *out_idx) {
    if (!bytes || !out_idx) return GSRVQ_ERR_INVALID_ARG;
    memset(out_idx, 0, sizeof(*out_idx));
    ByteReader r = { bytes, len, 0 };
    uint8_t magic = 0;
    uint64_t n_el = 0, n_bkt = 0;
    if (br_u8(&r, &magic) != 0 || magic != GSRVQ_SP_STREAM_MAGIC ||
        br_read_uleb128(&r, &n_el) != 0 || br_read_uleb128(&r, &n_bkt) != 0)
        return GSRVQ_ERR_FORMAT;
    if (cols > 0 && num_rows > UINT64_MAX / cols) return GSRVQ_ERR_FORMAT;
    if (n_el != num_rows * cols || n_bkt > (uint64_t)UINT32_MAX) return GSRVQ_ERR_FORMAT;

    out_idx->num_rows = num_rows;
    out_idx->cols = cols;
    out_idx->num_elems = n_el;
    out_idx->num_buckets = (uint32_t)n_bkt;
    if (n_bkt > 0) {
        out_idx->buckets = (GSRVQSparseBucket *)calloc((size_t)n_bkt, sizeof(GSRVQSparseBucket));
        if (!out_idx->buckets) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_OOM; }
    }
    uint64_t nnz = 0;
    for (uint64_t b = 0; b < n_bkt; b++) {
        uint8_t tag = 0;
        if (br_u8(&r, &tag) != 0 || tag == GSRVQ_SP_ZERO || tag == GSRVQ_SP_RESERVED) {
            gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT;
        }
        int32_t ei = 0;
        uint32_t ef = 0;
        if (tag == GSRVQ_SP_EXT_I8) {
            uint8_t u8 = 0;
            if (br_u8(&r, &u8) != 0) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT; }
            ei = (int32_t)((int8_t)u8);
        } else if (tag == GSRVQ_SP_EXT_I32) {
            uint32_t u32 = 0;
            if (br_read_u32_le(&r, &u32) != 0) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT; }
            ei = (int32_t)u32;
        } else if (tag == GSRVQ_SP_EXT_F32) {
            if (br_read_u32_le(&r, &ef) != 0) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT; }
        }
        uint64_t cnt = 0;
        if (br_read_uleb128(&r, &cnt) != 0 || cnt == 0 || cnt > n_el || cnt > (uint64_t)UINT32_MAX) {
            gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT;
        }
        GSRVQSparseBucket *bk = &out_idx->buckets[b];
        bk->tag = tag;
        bk->ext_i32 = ei;
        bk->value_f32 = gs_rvq_sparse_tag_to_float(tag, ei, ef);
        bk->count = (uint32_t)cnt;
        bk->indices = (uint32_t *)malloc((size_t)cnt * sizeof(uint32_t));
        if (!bk->indices) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_OOM; }
        uint64_t cur = 0;
        for (uint64_t j = 0; j < cnt; j++) {
            uint64_t gap = 0;
            if (br_read_uleb128(&r, &gap) != 0) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT; }
            if (j == 0) cur = gap;
            else {
                if (gap >= n_el || cur + 1u > n_el - gap) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT; }
                cur += 1u + gap;
            }
            if (cur >= n_el) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT; }
            bk->indices[j] = (uint32_t)cur;
        }
        out_idx->tag_hist[gs_rvq_sparse_tag_hist_bin(tag)] += cnt;
        nnz += cnt;
    }
    if (nnz > n_el) { gs_rvq_sparse_index_free(out_idx); return GSRVQ_ERR_FORMAT; }
    out_idx->nnz = nnz;
    out_idx->tag_hist[0] = n_el - nnz;
    return GSRVQ_OK;
}

int32_t gs_rvq_sparse_index_build_f32(const float *data, uint64_t num_rows, uint64_t cols,
                                      float zero_tol, GSRVQSparseIndex *out_idx) {
    if (!out_idx || (num_rows * cols > 0 && !data)) return GSRVQ_ERR_INVALID_ARG;
    if (cols > 0 && num_rows > UINT64_MAX / cols) return GSRVQ_ERR_INVALID_ARG;
    uint8_t *buf = NULL;
    size_t len = 0;
    int32_t st = gs_rvq_sparse_encode_f32(data, num_rows * cols, zero_tol, &buf, &len);
    if (st != GSRVQ_OK) return st;
    st = gs_rvq_sparse_index_from_bytes(buf, len, num_rows, cols, out_idx);
    free(buf);
    return st;
}

int32_t gs_rvq_sparse_index_to_dense_f32(const GSRVQSparseIndex *idx, float *out_data, uint64_t max_elems) {
    if (!idx || (idx->num_elems > 0 && !out_data) || max_elems < idx->num_elems)
        return GSRVQ_ERR_INVALID_ARG;
    if (idx->num_elems > 0) memset(out_data, 0, (size_t)idx->num_elems * sizeof(float));
    for (uint32_t b = 0; b < idx->num_buckets; b++) {
        const GSRVQSparseBucket *bk = &idx->buckets[b];
        float v = bk->value_f32;
        for (uint32_t j = 0; j < bk->count; j++) out_data[bk->indices[j]] = v;
    }
    return GSRVQ_OK;
}

const GSRVQSparseBucket *gs_rvq_sparse_index_find_bucket(const GSRVQSparseIndex *idx, uint8_t tag,
                                                         int32_t ext_i32, float ext_f32) {
    if (!idx || tag == GSRVQ_SP_ZERO || tag == GSRVQ_SP_RESERVED) return NULL;
    uint32_t fbits = float_to_bits(ext_f32);
    for (uint32_t b = 0; b < idx->num_buckets; b++) {
        const GSRVQSparseBucket *bk = &idx->buckets[b];
        if (bk->tag != tag) continue;
        if (tag == GSRVQ_SP_EXT_I8 || tag == GSRVQ_SP_EXT_I32) {
            if (bk->ext_i32 == ext_i32) return bk;
        } else if (tag == GSRVQ_SP_EXT_F32) {
            if (float_to_bits(bk->value_f32) == fbits) return bk;
        } else {
            return bk;
        }
    }
    return NULL;
}

int32_t gs_rvq_sparse_index_get_zeros(const GSRVQSparseIndex *idx, uint32_t **out_indices, uint64_t *out_count) {
    if (!idx || !out_indices || !out_count) return GSRVQ_ERR_INVALID_ARG;
    *out_indices = NULL;
    *out_count = 0;
    uint64_t n = idx->num_elems;
    uint64_t nz = (n >= idx->nnz) ? (n - idx->nnz) : 0;
    if (nz == 0) return GSRVQ_OK;
    uint8_t *used = (uint8_t *)calloc((size_t)n, 1);
    uint32_t *zs = (uint32_t *)malloc((size_t)nz * sizeof(uint32_t));
    if (!used || !zs) { free(used); free(zs); return GSRVQ_ERR_OOM; }
    for (uint32_t b = 0; b < idx->num_buckets; b++) {
        const GSRVQSparseBucket *bk = &idx->buckets[b];
        for (uint32_t j = 0; j < bk->count; j++) {
            if (bk->indices[j] < n) used[bk->indices[j]] = 1;
        }
    }
    uint64_t wp = 0;
    for (uint64_t i = 0; i < n && wp < nz; i++) {
        if (!used[i]) zs[wp++] = (uint32_t)i;
    }
    free(used);
    *out_indices = zs;
    *out_count = wp;
    return GSRVQ_OK;
}

/* Helper to write an int8 matrix dense (flag=0) or value-indexed sparse (flag=1) */
static int bb_write_i8_matrix(ByteBuf *out, const int8_t *data, size_t n,
                              int32_t use_sparse, uint64_t *n_sparse, uint64_t *n_dense) {
    if (n == 0 || use_sparse == 0) {
        if (n_dense) (*n_dense)++;
        if (bb_write_u8(out, 0) != 0) return GSRVQ_ERR_OOM;
        return bb_write(out, data, n);
    }
    uint8_t *sp = NULL;
    size_t sp_len = 0;
    int st = gs_rvq_sparse_encode_i8(data, (uint64_t)n, &sp, &sp_len);
    if (st != GSRVQ_OK) return st;
    int pick_sparse = (use_sparse == 2) || (sp_len + 4 < n);
    if (pick_sparse) {
        if (n_sparse) (*n_sparse)++;
        st = bb_write_u8(out, 1);
        if (st == GSRVQ_OK) st = bb_write_u32(out, (uint32_t)sp_len);
        if (st == GSRVQ_OK) st = bb_write(out, sp, sp_len);
    } else {
        if (n_dense) (*n_dense)++;
        st = bb_write_u8(out, 0);
        if (st == GSRVQ_OK) st = bb_write(out, data, n);
    }
    free(sp);
    return st;
}

static int br_read_i8_matrix(ByteReader *r, int8_t *dst, size_t n) {
    uint8_t flag = 0;
    if (br_u8(r, &flag) != 0) return GSRVQ_ERR_FORMAT;
    if (flag == 0) {
        return br_read(r, dst, n);
    }
    if (flag == 1) {
        uint32_t sp_len = 0;
        if (br_u32(r, &sp_len) != 0 || r->pos + sp_len > r->len) return GSRVQ_ERR_FORMAT;
        int st = gs_rvq_sparse_decode_i8(r->data + r->pos, (size_t)sp_len, dst, (uint64_t)n);
        if (st != GSRVQ_OK) return st;
        r->pos += sp_len;
        return GSRVQ_OK;
    }
    return GSRVQ_ERR_FORMAT;
}

/* =========================================================================
 * Default Config & Errors
 * ========================================================================= */

int32_t gs_rvq_abi_version(void) { return GSRVQ_ABI_VERSION; }
const char *gs_rvq_zstd_version(void) { return ZSTD_versionString(); }

const char *gs_rvq_strerror(int32_t status) {
 switch (status) {
 case GSRVQ_OK: return "OK";
 case GSRVQ_ERR_INVALID_ARG: return "Invalid argument";
 case GSRVQ_ERR_OOM: return "Out of memory";
 case GSRVQ_ERR_IO: return "I/O error";
 case GSRVQ_ERR_FORMAT: return "Invalid or corrupted GSRVQ archive format";
 case GSRVQ_ERR_ZSTD: return "Zstd compression/decompression error";
 default: return "Internal error";
 }
}

void gs_rvq_default_config(GSRVQConfig *cfg) {
 memset(cfg, 0, sizeof(*cfg));
 cfg->patch_size = 8;
 cfg->channels = 3;
 cfg->chroma_420 = 1;
 cfg->t_star = 3;
 cfg->m_motif = 32;
 cfg->min_motif_freq = 4;
 for (int i = 0; i < GSRVQ_MAX_STAGES; i++) {
 cfg->k_max[i] = (i == 0) ? 223 : 255;
 cfg->tau_sim[i] = (i == 0) ? 0.55f : 0.45f;
 }
 cfg->kmeans_iters = 12;
 cfg->tau_stop = 4.5f;
 cfg->tau_stop_chroma = 3.5f;
 cfg->q_mu = 8;
 cfg->q_w = 8;
 cfg->use_grid_dct = 0;
 cfg->grid_dct_q = 0.25f;
 cfg->grid_dct_exc_rel = 0.10f;
 cfg->use_final_spec = 1;
 cfg->num_spec_bands = 2;
 cfg->spec_band_start[0] = 0; cfg->spec_band_end[0] = 8;
 cfg->spec_band_start[1] = 8; cfg->spec_band_end[1] = 16;
 cfg->q_spec = 12.0f;
 cfg->f_cut = 16;
 cfg->min_spec_freq = 3;
 cfg->k_spec_max = 255;
 cfg->dict_r_max = 2;
 cfg->eps_dict_db = 0.15f;
 cfg->dict_res_deadzone = 0.0f;
 cfg->dict_min_savings_bytes = 64;
 cfg->lossless_mode = 0;
 cfg->zstd_level = 3;
 cfg->zstd_dict_bytes = 32768;
 cfg->max_train_patches = 120000;
 cfg->use_mmap = 1;
 cfg->seed = 42u;
 cfg->use_sparse_final = 1;
 cfg->sparse_zero_tol = 0.0f;
}

static int validate_config(const GSRVQConfig *cfg) {
 if (!cfg) return GSRVQ_ERR_INVALID_ARG;
 if (cfg->patch_size != 4 && cfg->patch_size != 8 && cfg->patch_size != 16)
 return GSRVQ_ERR_INVALID_ARG;
 if (cfg->channels != 1 && cfg->channels != 3)
 return GSRVQ_ERR_INVALID_ARG;
 if (cfg->t_star < 1 || cfg->t_star > GSRVQ_MAX_STAGES)
 return GSRVQ_ERR_INVALID_ARG;
 if (cfg->m_motif < 0 || cfg->m_motif > 63)
 return GSRVQ_ERR_INVALID_ARG;
 if (cfg->q_mu < 4 || cfg->q_mu > 8 || cfg->q_w < 4 || cfg->q_w > 8)
 return GSRVQ_ERR_INVALID_ARG;
 if (cfg->tau_stop <= 0.0f)
 return GSRVQ_ERR_INVALID_ARG;
 if (cfg->k_max[0] < 1 || cfg->k_max[0] + cfg->m_motif > 255)
 return GSRVQ_ERR_INVALID_ARG;
 for (int t = 1; t < cfg->t_star; t++) {
 if (cfg->k_max[t] < 1 || cfg->k_max[t] > 255)
 return GSRVQ_ERR_INVALID_ARG;
 }
 if (cfg->use_final_spec) {
 int P = cfg->patch_size * cfg->patch_size;
 if (cfg->num_spec_bands < 1 || cfg->num_spec_bands > GSRVQ_MAX_BANDS)
 return GSRVQ_ERR_INVALID_ARG;
 if (cfg->q_spec <= 0.0f) return GSRVQ_ERR_INVALID_ARG;
 if (cfg->k_spec_max < 1 || cfg->k_spec_max > 4095) return GSRVQ_ERR_INVALID_ARG;
 for (int b = 0; b < cfg->num_spec_bands; b++) {
 if (cfg->spec_band_start[b] < 0 || cfg->spec_band_end[b] <= cfg->spec_band_start[b] ||
 cfg->spec_band_end[b] > P)
 return GSRVQ_ERR_INVALID_ARG;
 }
 }
 if (cfg->dict_r_max < 0 || cfg->dict_r_max > 4)
 return GSRVQ_ERR_INVALID_ARG;
 if (cfg->use_sparse_final < 0 || cfg->use_sparse_final > 2)
 return GSRVQ_ERR_INVALID_ARG;
 return GSRVQ_OK;
}

/* =========================================================================
 * Color Space Conversion (BT.601 Full-Range) & 4:2:0 Subsampling
 * ========================================================================= */

void gs_rvq_rgb_to_ycbcr(const uint8_t *rgb, uint32_t w, uint32_t h,
 float *y, float *cb, float *cr) {
 size_t n = (size_t)w * (size_t)h;
 for (size_t i = 0; i < n; i++) {
 float r = (float)rgb[3 * i + 0];
 float g = (float)rgb[3 * i + 1];
 float b = (float)rgb[3 * i + 2];
 y[i] = 0.299f * r + 0.587f * g + 0.114f * b;
 cb[i] = -0.168736f * r - 0.331264f * g + 0.5f * b + 128.0f;
 cr[i] = 0.5f * r - 0.418688f * g - 0.081312f * b + 128.0f;
 }
}

void gs_rvq_ycbcr_to_rgb(const float *y, const float *cb, const float *cr,
 uint32_t w, uint32_t h, uint8_t *rgb) {
 size_t n = (size_t)w * (size_t)h;
 for (size_t i = 0; i < n; i++) {
 float Y = y[i];
 float Cb = cb[i] - 128.0f;
 float Cr = cr[i] - 128.0f;
 float r = Y + 1.402f * Cr;
 float g = Y - 0.344136f * Cb - 0.714136f * Cr;
 float b = Y + 1.772f * Cb;
 rgb[3 * i + 0] = clamp_u8_f(r);
 rgb[3 * i + 1] = clamp_u8_f(g);
 rgb[3 * i + 2] = clamp_u8_f(b);
 }
}

static void downsample_420(const float *src, uint32_t w, uint32_t h,
 float *dst, uint32_t cw, uint32_t ch) {
 for (uint32_t y = 0; y < ch; y++) {
 uint32_t y0 = 2 * y;
 uint32_t y1 = (y0 + 1 < h) ? y0 + 1 : y0;
 for (uint32_t x = 0; x < cw; x++) {
 uint32_t x0 = 2 * x;
 uint32_t x1 = (x0 + 1 < w) ? x0 + 1 : x0;
 dst[(size_t)y * cw + x] = 0.25f * (
 src[(size_t)y0 * w + x0] + src[(size_t)y0 * w + x1] +
 src[(size_t)y1 * w + x0] + src[(size_t)y1 * w + x1]
 );
 }
 }
}

static void upsample_420_bilinear(const float *src, uint32_t cw, uint32_t ch,
 float *dst, uint32_t w, uint32_t h) {
 for (uint32_t y = 0; y < h; y++) {
 float fy = ((float)y + 0.5f) * 0.5f - 0.5f;
 int32_t y0 = (int32_t)floorf(fy);
 float wy = fy - (float)y0;
 int32_t yy0 = clampi(y0, 0, (int32_t)ch - 1);
 int32_t yy1 = clampi(y0 + 1, 0, (int32_t)ch - 1);
 for (uint32_t x = 0; x < w; x++) {
 float fx = ((float)x + 0.5f) * 0.5f - 0.5f;
 int32_t x0 = (int32_t)floorf(fx);
 float wx = fx - (float)x0;
 int32_t xx0 = clampi(x0, 0, (int32_t)cw - 1);
 int32_t xx1 = clampi(x0 + 1, 0, (int32_t)cw - 1);
 float v00 = src[(size_t)yy0 * cw + xx0];
 float v01 = src[(size_t)yy0 * cw + xx1];
 float v10 = src[(size_t)yy1 * cw + xx0];
 float v11 = src[(size_t)yy1 * cw + xx1];
 float top = v00 + wx * (v01 - v00);
 float bot = v10 + wx * (v11 - v10);
 dst[(size_t)y * w + x] = top + wy * (bot - top);
 }
 }
}

/* =========================================================================
 * Orthonormal 2D DCT-II / IDCT-II & Zigzag Tables
 * ========================================================================= */

typedef struct DCTContext {
 int p;
 int P;
 float *D; /* [p * p] orthonormal DCT matrix */
 int32_t *zigzag; /* [p * p] linear index (row*p + col) in zigzag order */
} DCTContext;

static void dct_free(DCTContext *ctx) {
 free(ctx->D);
 free(ctx->zigzag);
 memset(ctx, 0, sizeof(*ctx));
}

static int dct_init(DCTContext *ctx, int p) {
 memset(ctx, 0, sizeof(*ctx));
 ctx->p = p;
 ctx->P = p * p;
 ctx->D = (float *)aligned_alloc64((size_t)ctx->P * sizeof(float));
 ctx->zigzag = (int32_t *)malloc((size_t)ctx->P * sizeof(int32_t));
 if (!ctx->D || !ctx->zigzag) {
 dct_free(ctx);
 return GSRVQ_ERR_OOM;
 }
 float s0 = sqrtf(1.0f / (float)p);
 float s1 = sqrtf(2.0f / (float)p);
 for (int k = 0; k < p; k++) {
 float s = (k == 0) ? s0 : s1;
 for (int n = 0; n < p; n++) {
 ctx->D[k * p + n] = s * cosf((float)M_PI * (2.0f * n + 1.0f) * (float)k / (2.0f * p));
 }
 }
 /* Generate zigzag traversal for any square p x p */
 int idx = 0;
 for (int sum = 0; sum <= 2 * (p - 1); sum++) {
 if ((sum & 1) == 0) {
 int r = (sum < p) ? sum : p - 1;
 int c = sum - r;
 while (r >= 0 && c < p) {
 ctx->zigzag[idx++] = r * p + c;
 r--; c++;
 }
 } else {
 int c = (sum < p) ? sum : p - 1;
 int r = sum - c;
 while (c >= 0 && r < p) {
 ctx->zigzag[idx++] = r * p + c;
 r++; c--;
 }
 }
 }
 return GSRVQ_OK;
}

static void dct2d_patch(const DCTContext *ctx, const float *in, float *out) {
 int p = ctx->p;
 float tmp[256]; /* p <= 16 -> max 256 */
 const float *D = ctx->D;
 /* tmp = D * in */
 for (int r = 0; r < p; r++) {
 const float *Dr = D + r * p;
 float *tr = tmp + r * p;
 for (int c = 0; c < p; c++) {
 float acc = 0.0f;
 for (int k = 0; k < p; k++) acc += Dr[k] * in[k * p + c];
 tr[c] = acc;
 }
 }
 /* out = tmp * D^T */
 for (int r = 0; r < p; r++) {
 const float *tr = tmp + r * p;
 float *orow = out + r * p;
 for (int c = 0; c < p; c++) {
 const float *Dc = D + c * p;
 float acc = 0.0f;
 for (int k = 0; k < p; k++) acc += tr[k] * Dc[k];
 orow[c] = acc;
 }
 }
}

static void idct2d_patch(const DCTContext *ctx, const float *in, float *out) {
 int p = ctx->p;
 float tmp[256];
 const float *D = ctx->D;
 /* tmp = D^T * in */
 for (int r = 0; r < p; r++) {
 float *tr = tmp + r * p;
 for (int c = 0; c < p; c++) {
 float acc = 0.0f;
 for (int k = 0; k < p; k++) acc += D[k * p + r] * in[k * p + c];
 tr[c] = acc;
 }
 }
 /* out = tmp * D */
 for (int r = 0; r < p; r++) {
 const float *tr = tmp + r * p;
 float *orow = out + r * p;
 for (int c = 0; c < p; c++) {
 float acc = 0.0f;
 for (int k = 0; k < p; k++) acc += tr[k] * D[k * p + c];
 orow[c] = acc;
 }
 }
}

/* Generic rectangular 2D DCT-II / IDCT-II for optional use_grid_dct */
static int dct2d_rect(const float *in, int H, int W, float *out, int inverse, float *tmp_buf) {
 float *Dh = (float *)malloc((size_t)H * H * sizeof(float));
 float *Dw = (float *)malloc((size_t)W * W * sizeof(float));
 if (!Dh || !Dw) { free(Dh); free(Dw); return GSRVQ_ERR_OOM; }

 float sh0 = sqrtf(1.0f / (float)H), sh1 = sqrtf(2.0f / (float)H);
 for (int k = 0; k < H; k++) {
 float s = (k == 0) ? sh0 : sh1;
 for (int n = 0; n < H; n++)
 Dh[k * H + n] = s * cosf((float)M_PI * (2.0f * n + 1.0f) * (float)k / (2.0f * H));
 }
 float sw0 = sqrtf(1.0f / (float)W), sw1 = sqrtf(2.0f / (float)W);
 for (int k = 0; k < W; k++) {
 float s = (k == 0) ? sw0 : sw1;
 for (int n = 0; n < W; n++)
 Dw[k * W + n] = s * cosf((float)M_PI * (2.0f * n + 1.0f) * (float)k / (2.0f * W));
 }

 if (!inverse) {
 for (int r = 0; r < H; r++) {
 for (int c = 0; c < W; c++) {
 float acc = 0.0f;
 for (int k = 0; k < H; k++) acc += Dh[r * H + k] * in[k * W + c];
 tmp_buf[r * W + c] = acc;
 }
 }
 for (int r = 0; r < H; r++) {
 for (int c = 0; c < W; c++) {
 float acc = 0.0f;
 for (int k = 0; k < W; k++) acc += tmp_buf[r * W + k] * Dw[c * W + k];
 out[r * W + c] = acc;
 }
 }
 } else {
 for (int r = 0; r < H; r++) {
 for (int c = 0; c < W; c++) {
 float acc = 0.0f;
 for (int k = 0; k < H; k++) acc += Dh[k * H + r] * in[k * W + c];
 tmp_buf[r * W + c] = acc;
 }
 }
 for (int r = 0; r < H; r++) {
 for (int c = 0; c < W; c++) {
 float acc = 0.0f;
 for (int k = 0; k < W; k++) acc += tmp_buf[r * W + k] * Dw[k * W + c];
 out[r * W + c] = acc;
 }
 }
 }
 free(Dh);
 free(Dw);
 return GSRVQ_OK;
}

/* =========================================================================
 * Scalar Quantization & Vector Helpers
 * ========================================================================= */

static inline uint8_t quant_mu(float mu, int q_bits) {
 int32_t levels = (1 << q_bits) - 1;
 float q = clampf(mu / 255.0f, 0.0f, 1.0f) * (float)levels;
 return (uint8_t)clampi((int32_t)lrintf(q), 0, levels);
}

static inline float dequant_mu(uint8_t q, int q_bits) {
 int32_t levels = (1 << q_bits) - 1;
 return ((float)q / (float)levels) * 255.0f;
}

static inline uint8_t quant_logw(float logw, float lo, float hi, int q_bits) {
 int32_t levels = (1 << q_bits) - 1;
 if (hi <= lo + 1e-6f) return 0;
 float norm = clampf((logw - lo) / (hi - lo), 0.0f, 1.0f);
 return (uint8_t)clampi((int32_t)lrintf(norm * (float)levels), 0, levels);
}

static inline float dequant_logw(uint8_t q, float lo, float hi, int q_bits) {
 int32_t levels = (1 << q_bits) - 1;
 if (levels <= 0 || hi <= lo + 1e-6f) return lo;
 return lo + ((float)q / (float)levels) * (hi - lo);
}

static inline int8_t quant_deadzone_i8(float v, float step) {
 if (isnan(v)) return 0;
 if (isinf(v)) return (v > 0.0f) ? 127 : -127;
 float av = fabsf(v);
 if (av < 0.5f * step) return 0;
 int32_t q = (int32_t)floorf(av / step + 0.5f);
 if (q > 127) q = 127;
 return (int8_t)(v < 0.0f ? -q : q);
}

static inline int16_t quant_deadzone_i16(float v, float step) {
 if (isnan(v)) return 0;
 if (isinf(v)) return (v > 0.0f) ? 32767 : -32767;
 float av = fabsf(v);
 if (av < 0.5f * step) return 0;
 int32_t q = (int32_t)floorf(av / step + 0.5f);
 if (q > 32767) q = 32767;
 return (int16_t)(v < 0.0f ? -q : q);
}

static inline float vec_mean(const float *x, int n) {
 float s = 0.0f;
 for (int i = 0; i < n; i++) s += x[i];
 return s / (float)n;
}

static inline float vec_rms(const float *x, int n) {
 float s = 0.0f;
 for (int i = 0; i < n; i++) s += x[i] * x[i];
 return sqrtf(s / (float)n);
}

static inline float vec_dot(const float *a, const float *b, int n) {
 float s = 0.0f;
 for (int i = 0; i < n; i++) s += a[i] * b[i];
 return s;
}

static inline float vec_sqnorm(const float *a, int n) {
 float s = 0.0f;
 for (int i = 0; i < n; i++) s += a[i] * a[i];
 return s;
}

/* =========================================================================
 * Open-Addressing Byte-Vector Frequency Hash Table (for dedup & O(1) lookup)
 * ========================================================================= */

typedef struct VecEntry {
 uint64_t hash;
 int32_t vec_idx; /* -1 = empty */
 uint32_t count;
} VecEntry;

typedef struct VecTable {
 int dim;
 int8_t *vecs; /* packed [num * dim] */
 uint32_t *counts; /* [num] */
 uint32_t num;
 uint32_t cap_vecs;
 VecEntry *slots;
 size_t num_slots; /* power of 2 */
} VecTable;

static void vt_free(VecTable *t) {
 free(t->vecs);
 free(t->counts);
 free(t->slots);
 memset(t, 0, sizeof(*t));
}

static int vt_init(VecTable *t, int dim, size_t init_slots) {
 memset(t, 0, sizeof(*t));
 t->dim = dim;
 size_t s = 64;
 while (s < init_slots) s <<= 1;
 t->slots = (VecEntry *)malloc(s * sizeof(VecEntry));
 if (!t->slots) return GSRVQ_ERR_OOM;
 for (size_t i = 0; i < s; i++) { t->slots[i].vec_idx = -1; t->slots[i].count = 0; t->slots[i].hash = 0; }
 t->num_slots = s;
 t->cap_vecs = (uint32_t)(s / 2);
 t->vecs = (int8_t *)malloc((size_t)t->cap_vecs * dim);
 t->counts = (uint32_t *)malloc((size_t)t->cap_vecs * sizeof(uint32_t));
 if (!t->vecs || !t->counts) { vt_free(t); return GSRVQ_ERR_OOM; }
 return GSRVQ_OK;
}

static int vt_grow(VecTable *t) {
 size_t ns = t->num_slots << 1;
 uint32_t ncap = t->cap_vecs << 1;
 VecEntry *nslots = (VecEntry *)malloc(ns * sizeof(VecEntry));
 int8_t *nvecs = (int8_t *)realloc(t->vecs, (size_t)ncap * t->dim);
 uint32_t *ncounts = (uint32_t *)realloc(t->counts, (size_t)ncap * sizeof(uint32_t));
 if (!nslots || !nvecs || !ncounts) {
 free(nslots);
 if (nvecs) t->vecs = nvecs;
 if (ncounts) t->counts = ncounts;
 return GSRVQ_ERR_OOM;
 }
 t->vecs = nvecs;
 t->counts = ncounts;
 t->cap_vecs = ncap;
 for (size_t i = 0; i < ns; i++) { nslots[i].vec_idx = -1; nslots[i].count = 0; nslots[i].hash = 0; }
 size_t mask = ns - 1;
 for (size_t i = 0; i < t->num_slots; i++) {
 if (t->slots[i].vec_idx >= 0) {
 size_t j = (size_t)t->slots[i].hash & mask;
 while (nslots[j].vec_idx >= 0) j = (j + 1) & mask;
 nslots[j] = t->slots[i];
 }
 }
 free(t->slots);
 t->slots = nslots;
 t->num_slots = ns;
 return GSRVQ_OK;
}

static int vt_add(VecTable *t, const int8_t *v, uint32_t weight, int32_t *out_idx) {
 if (t->num + 1 >= t->cap_vecs) {
 if (vt_grow(t) != 0) return GSRVQ_ERR_OOM;
 }
 uint64_t h = hash_bytes64(v, (size_t)t->dim);
 size_t mask = t->num_slots - 1;
 size_t j = (size_t)h & mask;
 while (t->slots[j].vec_idx >= 0) {
 int32_t vi = t->slots[j].vec_idx;
 if (t->slots[j].hash == h && memcmp(t->vecs + (size_t)vi * t->dim, v, (size_t)t->dim) == 0) {
 t->slots[j].count += weight;
 t->counts[vi] += weight;
 if (out_idx) *out_idx = vi;
 return GSRVQ_OK;
 }
 j = (j + 1) & mask;
 }
 int32_t vi = (int32_t)t->num++;
 memcpy(t->vecs + (size_t)vi * t->dim, v, (size_t)t->dim);
 t->counts[vi] = weight;
 t->slots[j].hash = h;
 t->slots[j].vec_idx = vi;
 t->slots[j].count = weight;
 if (out_idx) *out_idx = vi;
 return GSRVQ_OK;
}

/* Returns 1-based id in table (vec_idx + 1) or 0 if not found */
static int32_t vt_find_1based(const VecTable *t, const int8_t *v) {
 if (!t || t->num == 0 || t->num_slots == 0) return 0;
 uint64_t h = hash_bytes64(v, (size_t)t->dim);
 size_t mask = t->num_slots - 1;
 size_t j = (size_t)h & mask;
 while (t->slots[j].vec_idx >= 0) {
 int32_t vi = t->slots[j].vec_idx;
 if (t->slots[j].hash == h && memcmp(t->vecs + (size_t)vi * t->dim, v, (size_t)t->dim) == 0) {
 return vi + 1;
 }
 j = (j + 1) & mask;
 }
 return 0;
}

/* Sort helper for descending count */
typedef struct IdxCount {
 int32_t idx;
 uint32_t count;
} IdxCount;

static int cmp_idx_count_desc(const void *a, const void *b) {
 const IdxCount *x = (const IdxCount *)a;
 const IdxCount *y = (const IdxCount *)b;
 if (y->count > x->count) return 1;
 if (y->count < x->count) return -1;
 return x->idx - y->idx;
}

/* =========================================================================
 * Cost-Gated r-Level Recursive Table Compression (Shared Tables Only)
 * ========================================================================= */

typedef struct CascadeLevel {
 int32_t rows;
 int32_t cols;
 int32_t k_meta;
 float scale_meta;
 float log_g_min;
 float log_g_max;
 int8_t *mu_q; /* [rows] */
 uint8_t *g_q; /* [rows] */
 uint8_t *ids; /* [rows] 0 = zero shape, 1..k_meta = meta centroid */
 int8_t *res_q; /* [rows * cols] quantized residual */
} CascadeLevel;

typedef struct CascadeTable {
 int32_t orig_rows;
 int32_t cols;
 int32_t num_levels; /* 0 = raw stored directly, >=1 = cascaded */
 int8_t *raw_base; /* base table U_{num_levels} [base_rows * cols] */
 int32_t base_rows;
 CascadeLevel levels[4]; /* levels[0] compresses orig -> U_1; ... */
 int32_t use_sparse;
 uint64_t raw_zstd_bytes;
 uint64_t comp_zstd_bytes;
 uint64_t sparse_blocks;
 uint64_t dense_blocks;
} CascadeTable;

static void cascade_free(CascadeTable *ct) {
 free(ct->raw_base);
 for (int i = 0; i < ct->num_levels; i++) {
 free(ct->levels[i].mu_q);
 free(ct->levels[i].g_q);
 free(ct->levels[i].ids);
 free(ct->levels[i].res_q);
 }
 memset(ct, 0, sizeof(*ct));
}

static size_t zstd_bound_size(const void *buf, size_t len, int level) {
 if (len == 0) return 0;
 size_t b = ZSTD_compressBound(len);
 void *tmp = malloc(b);
 if (!tmp) return len;
 size_t c = ZSTD_compress(tmp, b, buf, len, level);
 free(tmp);
 return ZSTD_isError(c) ? len : c;
}

static int cascade_serialize_payload(const CascadeTable *ct, ByteBuf *out,
 uint64_t *n_sparse, uint64_t *n_dense) {
 if (bb_write_i32(out, ct->orig_rows) ||
 bb_write_i32(out, ct->cols) ||
 bb_write_i32(out, ct->num_levels) ||
 bb_write_i32(out, ct->base_rows))
 return GSRVQ_ERR_OOM;
 if (ct->base_rows > 0 && ct->cols > 0) {
 if (bb_write_i8_matrix(out, ct->raw_base, (size_t)ct->base_rows * ct->cols,
 ct->use_sparse, n_sparse, n_dense) != GSRVQ_OK)
 return GSRVQ_ERR_OOM;
 }
 for (int l = 0; l < ct->num_levels; l++) {
 const CascadeLevel *lv = &ct->levels[l];
 if (bb_write_i32(out, lv->rows) ||
 bb_write_i32(out, lv->cols) ||
 bb_write_i32(out, lv->k_meta) ||
 bb_write_f32(out, lv->scale_meta) ||
 bb_write_f32(out, lv->log_g_min) ||
 bb_write_f32(out, lv->log_g_max) ||
 bb_write(out, lv->mu_q, (size_t)lv->rows) ||
 bb_write(out, lv->g_q, (size_t)lv->rows) ||
 bb_write(out, lv->ids, (size_t)lv->rows))
 return GSRVQ_ERR_OOM;
 if (bb_write_i8_matrix(out, lv->res_q, (size_t)lv->rows * lv->cols,
 ct->use_sparse, n_sparse, n_dense) != GSRVQ_OK)
 return GSRVQ_ERR_OOM;
 }
 return GSRVQ_OK;
}

/* Reconstruct U_0 [orig_rows * cols] from r-level cascade (called once on open!) */
static int cascade_expand(const CascadeTable *ct, int8_t **out_rows) {
 if (ct->orig_rows == 0 || ct->cols == 0) {
 *out_rows = NULL;
 return GSRVQ_OK;
 }
 int32_t cur_rows = ct->base_rows;
 int32_t cols = ct->cols;
 int8_t *cur = (int8_t *)malloc((size_t)cur_rows * cols);
 if (!cur) return GSRVQ_ERR_OOM;
 memcpy(cur, ct->raw_base, (size_t)cur_rows * cols);

 for (int l = ct->num_levels - 1; l >= 0; l--) {
 const CascadeLevel *lv = &ct->levels[l];
 if (lv->k_meta != cur_rows || lv->cols != cols) {
 free(cur);
 return GSRVQ_ERR_FORMAT;
 }
 int8_t *next = (int8_t *)malloc((size_t)lv->rows * cols);
 if (!next) { free(cur); return GSRVQ_ERR_OOM; }
 for (int r = 0; r < lv->rows; r++) {
 float mu = (float)lv->mu_q[r];
 uint8_t id = lv->ids[r];
 float g = 0.0f;
 if (id > 0 && id <= lv->k_meta) {
 g = expf(dequant_logw(lv->g_q[r], lv->log_g_min, lv->log_g_max, 8));
 }
 const int8_t *meta = (id > 0 && id <= lv->k_meta) ? (cur + (size_t)(id - 1) * cols) : NULL;
 const int8_t *res = lv->res_q + (size_t)r * cols;
 int8_t *dst = next + (size_t)r * cols;
 for (int c = 0; c < cols; c++) {
 float pred = mu;
 if (meta) pred += g * ((float)meta[c] * lv->scale_meta);
 int32_t val = (int32_t)lrintf(pred) + (int32_t)res[c];
 dst[c] = (int8_t)clampi(val, -127, 127);
 }
 }
 free(cur);
 cur = next;
 cur_rows = lv->rows;
 }
 if (cur_rows != ct->orig_rows) { free(cur); return GSRVQ_ERR_FORMAT; }
 *out_rows = cur;
 return GSRVQ_OK;
}

/* Simple 1-pass Gain-Shape compression of an int8 matrix [R x D] */
static int build_one_cascade_level(const int8_t *src, int32_t R, int32_t D,
 float deadzone, uint64_t *rng,
 CascadeLevel *lv, int8_t **out_u_next) {
 memset(lv, 0, sizeof(*lv));
 int32_t k_meta = R / 4;
 if (k_meta > 64) k_meta = 64;
 if (k_meta < 4) k_meta = 4;
 if (k_meta >= R) return 1; /* cannot shrink */

 float *shapes = (float *)calloc((size_t)R * D, sizeof(float));
 float *mus = (float *)calloc((size_t)R, sizeof(float));
 float *gs = (float *)calloc((size_t)R, sizeof(float));
 float *cents = (float *)calloc((size_t)k_meta * D, sizeof(float));
 float *acc = (float *)calloc((size_t)k_meta * D, sizeof(float));
 int32_t *cnt = (int32_t *)calloc((size_t)k_meta, sizeof(int32_t));
 int32_t *assign = (int32_t *)calloc((size_t)R, sizeof(int32_t));
 if (!shapes || !mus || !gs || !cents || !acc || !cnt || !assign) {
 free(shapes); free(mus); free(gs); free(cents); free(acc); free(cnt); free(assign);
 return GSRVQ_ERR_OOM;
 }

 float log_min = 1e9f, log_max = -1e9f;
 for (int r = 0; r < R; r++) {
 float m = 0.0f;
 for (int c = 0; c < D; c++) m += (float)src[(size_t)r * D + c];
 m /= (float)D;
 mus[r] = clampf(roundf(m), -127.0f, 127.0f);
 float ss = 0.0f;
 for (int c = 0; c < D; c++) {
 float d = (float)src[(size_t)r * D + c] - mus[r];
 shapes[(size_t)r * D + c] = d;
 ss += d * d;
 }
 float rms = sqrtf(ss / (float)D);
 gs[r] = rms;
 if (rms > 0.5f) {
 float lw = logf(rms);
 if (lw < log_min) log_min = lw;
 if (lw > log_max) log_max = lw;
 for (int c = 0; c < D; c++) shapes[(size_t)r * D + c] /= rms;
 } else {
 gs[r] = 0.0f;
 memset(shapes + (size_t)r * D, 0, (size_t)D * sizeof(float));
 }
 }
 if (log_min > log_max) { log_min = 0.0f; log_max = 0.0f; }

 /* Initialize k_meta centroids randomly from active rows */
 int seeded = 0;
 for (int k = 0; k < k_meta; k++) {
 int pick = (int)(rand_uniform(rng) * (float)R) % R;
 memcpy(cents + (size_t)k * D, shapes + (size_t)pick * D, (size_t)D * sizeof(float));
 seeded++;
 }
 for (int it = 0; it < 8; it++) {
 memset(acc, 0, (size_t)k_meta * D * sizeof(float));
 memset(cnt, 0, (size_t)k_meta * sizeof(int32_t));
 for (int r = 0; r < R; r++) {
 if (gs[r] <= 0.0f) { assign[r] = -1; continue; }
 const float *x = shapes + (size_t)r * D;
 int best = 0;
 float best_dot = -1e30f;
 for (int k = 0; k < seeded; k++) {
 float dot = vec_dot(x, cents + (size_t)k * D, D);
 if (dot > best_dot) { best_dot = dot; best = k; }
 }
 assign[r] = best;
 cnt[best]++;
 float *ak = acc + (size_t)best * D;
 for (int c = 0; c < D; c++) ak[c] += x[c];
 }
 for (int k = 0; k < seeded; k++) {
 if (cnt[k] > 0) {
 float *ck = cents + (size_t)k * D;
 float inv = 1.0f / (float)cnt[k];
 float m = 0.0f;
 for (int c = 0; c < D; c++) { ck[c] = acc[(size_t)k * D + c] * inv; m += ck[c]; }
 m /= (float)D;
 for (int c = 0; c < D; c++) ck[c] -= m;
 float rms = vec_rms(ck, D);
 if (rms > 1e-6f) for (int c = 0; c < D; c++) ck[c] /= rms;
 }
 }
 }

 float max_abs = 0.0f;
 for (int i = 0; i < k_meta * D; i++) {
 float av = fabsf(cents[i]);
 if (av > max_abs) max_abs = av;
 }
 float scale_meta = (max_abs > 1e-6f) ? (max_abs / 127.0f) : 1.0f;
 int8_t *u_next = (int8_t *)malloc((size_t)k_meta * D);
 lv->mu_q = (int8_t *)malloc((size_t)R);
 lv->g_q = (uint8_t *)malloc((size_t)R);
 lv->ids = (uint8_t *)malloc((size_t)R);
 lv->res_q = (int8_t *)malloc((size_t)R * D);
 if (!u_next || !lv->mu_q || !lv->g_q || !lv->ids || !lv->res_q) {
 free(shapes); free(mus); free(gs); free(cents); free(acc); free(cnt); free(assign);
 free(u_next);
 free(lv->mu_q); free(lv->g_q); free(lv->ids); free(lv->res_q);
 memset(lv, 0, sizeof(*lv));
 return GSRVQ_ERR_OOM;
 }
 for (int i = 0; i < k_meta * D; i++) {
 u_next[i] = (int8_t)clampi((int32_t)lrintf(cents[i] / scale_meta), -127, 127);
 }

 lv->rows = R;
 lv->cols = D;
 lv->k_meta = k_meta;
 lv->scale_meta = scale_meta;
 lv->log_g_min = log_min;
 lv->log_g_max = log_max;

 for (int r = 0; r < R; r++) {
 lv->mu_q[r] = (int8_t)mus[r];
 if (gs[r] <= 0.0f) {
 lv->ids[r] = 0;
 lv->g_q[r] = 0;
 for (int c = 0; c < D; c++) {
 float res = (float)src[(size_t)r * D + c] - (float)lv->mu_q[r];
 if (fabsf(res) <= deadzone) res = 0.0f;
 lv->res_q[(size_t)r * D + c] = (int8_t)clampi((int32_t)lrintf(res), -127, 127);
 }
 } else {
 uint8_t gq = quant_logw(logf(gs[r]), log_min, log_max, 8);
 float ghat = expf(dequant_logw(gq, log_min, log_max, 8));
 int best = assign[r] >= 0 ? assign[r] : 0;
 lv->ids[r] = (uint8_t)(best + 1);
 lv->g_q[r] = gq;
 const int8_t *meta = u_next + (size_t)best * D;
 for (int c = 0; c < D; c++) {
 float pred = (float)lv->mu_q[r] + ghat * ((float)meta[c] * scale_meta);
 float res = (float)src[(size_t)r * D + c] - roundf(pred);
 if (fabsf(res) <= deadzone) res = 0.0f;
 lv->res_q[(size_t)r * D + c] = (int8_t)clampi((int32_t)lrintf(res), -127, 127);
 }
 }
 }

 free(shapes); free(mus); free(gs); free(cents); free(acc); free(cnt); free(assign);
 *out_u_next = u_next;
 return GSRVQ_OK;
}

static int build_cascade_table(const int8_t *src, int32_t R, int32_t D,
 int32_t r_max, float deadzone, float eps_dict_db, int32_t min_savings,
 int32_t use_sparse, int32_t zstd_level, uint64_t *rng,
 CascadeTable *ct) {
 memset(ct, 0, sizeof(*ct));
 ct->orig_rows = R;
 ct->cols = D;
 ct->base_rows = R;
 ct->use_sparse = use_sparse;
 if (R == 0 || D == 0) return GSRVQ_OK;

 size_t raw_len = (size_t)R * D;
 ct->raw_base = (int8_t *)malloc(raw_len);
 if (!ct->raw_base) return GSRVQ_ERR_OOM;
 memcpy(ct->raw_base, src, raw_len);

 ByteBuf raw_bb = {0};
 if (cascade_serialize_payload(ct, &raw_bb, NULL, NULL) != 0) { bb_free(&raw_bb); return GSRVQ_ERR_OOM; }
 size_t cur_best_z = zstd_bound_size(raw_bb.data, raw_bb.len, zstd_level);
 ct->raw_zstd_bytes = cur_best_z;
 ct->comp_zstd_bytes = cur_best_z;
 bb_free(&raw_bb);

 if (r_max <= 0 || R < 16) return GSRVQ_OK;

 for (int r = 0; r < r_max && r < 4; r++) {
 if (ct->base_rows < 16) break;
 CascadeLevel lv;
 int8_t *u_next = NULL;
 int st = build_one_cascade_level(ct->raw_base, ct->base_rows, D, deadzone, rng, &lv, &u_next);
 if (st != GSRVQ_OK) break;

 /* Tentatively attach and measure real Zstd compressed payload size */
 CascadeTable cand = *ct;
 cand.levels[cand.num_levels] = lv;
 cand.num_levels++;
 cand.raw_base = u_next;
 cand.base_rows = lv.k_meta;

 ByteBuf cand_bb = {0};
 if (cascade_serialize_payload(&cand, &cand_bb, NULL, NULL) != 0) {
 bb_free(&cand_bb);
 free(u_next);
 free(lv.mu_q); free(lv.g_q); free(lv.ids); free(lv.res_q);
 break;
 }
 size_t cand_z = zstd_bound_size(cand_bb.data, cand_bb.len, zstd_level);
 bb_free(&cand_bb);

 int dist_ok = 1;
 if (deadzone > 0.0f && eps_dict_db >= 0.0f) {
 int8_t *exp_tmp = NULL;
 if (cascade_expand(&cand, &exp_tmp) == GSRVQ_OK && exp_tmp) {
 double sse = 0.0;
 size_t total = (size_t)R * D;
 for (size_t ii = 0; ii < total; ii++) {
 double dv = (double)src[ii] - (double)exp_tmp[ii];
 sse += dv * dv;
 }
 free(exp_tmp);
 double mse = total ? (sse / (double)total) : 0.0;
 /* Gate: extra table distortion relative to 8-bit floor must stay bounded by eps_dict_db */
 double max_mse = (pow(10.0, (double)eps_dict_db / 10.0) - 1.0) * 16.0;
 if (mse > max_mse) dist_ok = 0;
 }
 }
 if (dist_ok && cand_z + (size_t)(min_savings > 0 ? min_savings : 1) < cur_best_z) {
 /* Accept level r! */
 free(ct->raw_base);
 *ct = cand;
 ct->comp_zstd_bytes = cand_z;
 cur_best_z = cand_z;
 } else {
 /* Reject level r and stop cascading */
 free(u_next);
 free(lv.mu_q); free(lv.g_q); free(lv.ids); free(lv.res_q);
 break;
 }
 }
 return GSRVQ_OK;
}

static int cascade_deserialize_payload(ByteReader *r, CascadeTable *ct) {
 memset(ct, 0, sizeof(*ct));
 if (br_i32(r, &ct->orig_rows) || br_i32(r, &ct->cols) ||
 br_i32(r, &ct->num_levels) || br_i32(r, &ct->base_rows))
 return GSRVQ_ERR_FORMAT;
 if (ct->num_levels < 0 || ct->num_levels > 4 || ct->orig_rows < 0 || ct->cols < 0 || ct->base_rows < 0 ||
 ct->orig_rows > GSRVQ_MAX_TABLE_ROWS || ct->base_rows > GSRVQ_MAX_TABLE_ROWS || ct->cols > 256 ||
 (ct->orig_rows > 0 && ct->cols > 0 && ct->base_rows == 0)) {
 memset(ct, 0, sizeof(*ct)); /* nothing allocated: a bad num_levels must not reach cascade_free */
 return GSRVQ_ERR_FORMAT;
 }
 if (ct->base_rows > 0 && ct->cols > 0) {
 size_t n = (size_t)ct->base_rows * ct->cols;
 ct->raw_base = (int8_t *)malloc(n);
 if (!ct->raw_base) return GSRVQ_ERR_OOM;
 if (br_read_i8_matrix(r, ct->raw_base, n) != GSRVQ_OK) { cascade_free(ct); return GSRVQ_ERR_FORMAT; }
 }
 for (int l = 0; l < ct->num_levels; l++) {
 CascadeLevel *lv = &ct->levels[l];
 if (br_i32(r, &lv->rows) || br_i32(r, &lv->cols) ||
 br_i32(r, &lv->k_meta) || br_f32(r, &lv->scale_meta) ||
 br_f32(r, &lv->log_g_min) || br_f32(r, &lv->log_g_max)) {
 cascade_free(ct);
 return GSRVQ_ERR_FORMAT;
 }
 if (lv->rows <= 0 || lv->rows > GSRVQ_MAX_TABLE_ROWS || lv->cols != ct->cols || lv->k_meta < 0 || lv->k_meta > 255) {
 cascade_free(ct);
 return GSRVQ_ERR_FORMAT;
 }
 lv->mu_q = (int8_t *)malloc((size_t)lv->rows);
 lv->g_q = (uint8_t *)malloc((size_t)lv->rows);
 lv->ids = (uint8_t *)malloc((size_t)lv->rows);
 lv->res_q = (int8_t *)malloc((size_t)lv->rows * lv->cols);
 if (!lv->mu_q || !lv->g_q || !lv->ids || !lv->res_q) {
 cascade_free(ct);
 return GSRVQ_ERR_OOM;
 }
 if (br_read(r, lv->mu_q, (size_t)lv->rows) ||
 br_read(r, lv->g_q, (size_t)lv->rows) ||
 br_read(r, lv->ids, (size_t)lv->rows) ||
 br_read_i8_matrix(r, lv->res_q, (size_t)lv->rows * lv->cols) != GSRVQ_OK) {
 cascade_free(ct);
 return GSRVQ_ERR_FORMAT;
 }
 }
 return GSRVQ_OK;
}

/* =========================================================================
 * Per-Channel Model (Codebooks, Motifs, Sub-Spectrum Dicts, Expanded Caches)
 * ========================================================================= */

typedef struct ChannelModel {
 int32_t p;
 int32_t P;
 int32_t t_star;
 float tau_stop;

 /* Motif pre-bypass (H_motif) */
 int32_t motif_count;
 float motif_scale;
 int8_t *motif_q; /* expanded [motif_count * P] */
 float *motif_hat; /* 64-byte aligned [motif_count * P] */
 VecTable motif_ht; /* encoder O(1) lookup table */

 /* Stage codebooks C[0..t_star-1] */
 int32_t cb_k[GSRVQ_MAX_STAGES];
 float cb_scale[GSRVQ_MAX_STAGES];
 float logw_min[GSRVQ_MAX_STAGES];
 float logw_max[GSRVQ_MAX_STAGES];
 int8_t *cb_q[GSRVQ_MAX_STAGES]; /* expanded [k * P] */
 float *cb_hat[GSRVQ_MAX_STAGES]; /* 64-byte aligned [k * P] */
 float *cb_norm_sq[GSRVQ_MAX_STAGES]; /* [k] squared norm for GEMM/L2 shortcut */

 /* Sub-spectrum dictionaries S_sub[0..num_bands-1] */
 int32_t num_bands;
 int32_t band_start[GSRVQ_MAX_BANDS];
 int32_t band_end[GSRVQ_MAX_BANDS];
 int32_t spec_k[GSRVQ_MAX_BANDS];
 int8_t *spec_q[GSRVQ_MAX_BANDS]; /* expanded [spec_k * band_len] */
 VecTable spec_ht[GSRVQ_MAX_BANDS]; /* encoder O(1) lookup table */

 /* Serialized r-level cascade metadata for header stats */
 CascadeTable motif_cas;
 CascadeTable cb_cas[GSRVQ_MAX_STAGES];
 CascadeTable spec_cas[GSRVQ_MAX_BANDS];
 int32_t max_accepted_r;
 uint64_t table_raw_zstd;
 uint64_t table_comp_zstd;
 uint64_t table_sparse_blocks;
 uint64_t table_dense_blocks;
} ChannelModel;

static void channel_model_free(ChannelModel *m) {
 free(m->motif_q);
 free(m->motif_hat);
 vt_free(&m->motif_ht);
 cascade_free(&m->motif_cas);
 for (int t = 0; t < GSRVQ_MAX_STAGES; t++) {
 free(m->cb_q[t]);
 free(m->cb_hat[t]);
 free(m->cb_norm_sq[t]);
 cascade_free(&m->cb_cas[t]);
 }
 for (int b = 0; b < GSRVQ_MAX_BANDS; b++) {
 free(m->spec_q[b]);
 vt_free(&m->spec_ht[b]);
 cascade_free(&m->spec_cas[b]);
 }
 memset(m, 0, sizeof(*m));
}

static int rebuild_expanded_caches(ChannelModel *m) {
 int P = m->P;
 if (m->motif_count > 0) {
 m->motif_hat = (float *)aligned_alloc64((size_t)m->motif_count * P * sizeof(float));
 if (!m->motif_hat) return GSRVQ_ERR_OOM;
 for (int i = 0; i < m->motif_count * P; i++)
 m->motif_hat[i] = (float)m->motif_q[i] * m->motif_scale;
 if (vt_init(&m->motif_ht, P, (size_t)m->motif_count * 4 + 64) != 0) return GSRVQ_ERR_OOM;
 for (int i = 0; i < m->motif_count; i++) {
 int32_t idx = 0;
 if (vt_add(&m->motif_ht, m->motif_q + (size_t)i * P, 1, &idx) != 0) return GSRVQ_ERR_OOM;
 }
 }
 for (int t = 0; t < m->t_star; t++) {
 int K = m->cb_k[t];
 if (K <= 0) continue;
 m->cb_hat[t] = (float *)aligned_alloc64((size_t)K * P * sizeof(float));
 m->cb_norm_sq[t] = (float *)malloc((size_t)K * sizeof(float));
 if (!m->cb_hat[t] || !m->cb_norm_sq[t]) return GSRVQ_ERR_OOM;
 for (int k = 0; k < K; k++) {
 float s2 = 0.0f;
 for (int c = 0; c < P; c++) {
 float v = (float)m->cb_q[t][(size_t)k * P + c] * m->cb_scale[t];
 m->cb_hat[t][(size_t)k * P + c] = v;
 s2 += v * v;
 }
 m->cb_norm_sq[t][k] = s2;
 }
 }
 for (int b = 0; b < m->num_bands; b++) {
 int K = m->spec_k[b];
 int L = m->band_end[b] - m->band_start[b];
 if (K <= 0 || L <= 0) continue;
 if (vt_init(&m->spec_ht[b], L, (size_t)K * 4 + 64) != 0) return GSRVQ_ERR_OOM;
 for (int k = 0; k < K; k++) {
 int32_t idx = 0;
 if (vt_add(&m->spec_ht[b], m->spec_q[b] + (size_t)k * L, 1, &idx) != 0) return GSRVQ_ERR_OOM;
 }
 }
 return GSRVQ_OK;
}

static int serialize_channel_model(const ChannelModel *m, ByteBuf *out, uint64_t *n_sparse, uint64_t *n_dense) {
 if (bb_write_i32(out, m->p) ||
 bb_write_i32(out, m->t_star) ||
 bb_write_f32(out, m->tau_stop) ||
 bb_write_i32(out, m->motif_count) ||
 bb_write_f32(out, m->motif_scale) ||
 bb_write_i32(out, m->num_bands))
 return GSRVQ_ERR_OOM;
 if (m->motif_count > 0) {
 if (cascade_serialize_payload(&m->motif_cas, out, n_sparse, n_dense) != 0) return GSRVQ_ERR_OOM;
 }
 for (int t = 0; t < m->t_star; t++) {
 if (bb_write_i32(out, m->cb_k[t]) ||
 bb_write_f32(out, m->cb_scale[t]) ||
 bb_write_f32(out, m->logw_min[t]) ||
 bb_write_f32(out, m->logw_max[t]))
 return GSRVQ_ERR_OOM;
 if (m->cb_k[t] > 0) {
 if (cascade_serialize_payload(&m->cb_cas[t], out, n_sparse, n_dense) != 0) return GSRVQ_ERR_OOM;
 }
 }
 for (int b = 0; b < m->num_bands; b++) {
 if (bb_write_i32(out, m->band_start[b]) ||
 bb_write_i32(out, m->band_end[b]) ||
 bb_write_i32(out, m->spec_k[b]))
 return GSRVQ_ERR_OOM;
 if (m->spec_k[b] > 0) {
 if (cascade_serialize_payload(&m->spec_cas[b], out, n_sparse, n_dense) != 0) return GSRVQ_ERR_OOM;
 }
 }
 return GSRVQ_OK;
}

static int deserialize_channel_model(ByteReader *r, ChannelModel *m, int load_enc_hts) {
 memset(m, 0, sizeof(*m));
 if (br_i32(r, &m->p) || br_i32(r, &m->t_star) || br_f32(r, &m->tau_stop) ||
 br_i32(r, &m->motif_count) || br_f32(r, &m->motif_scale) || br_i32(r, &m->num_bands))
 return GSRVQ_ERR_FORMAT;
 if ((m->p != 4 && m->p != 8 && m->p != 16) || m->t_star < 1 || m->t_star > GSRVQ_MAX_STAGES ||
 m->motif_count < 0 || m->motif_count > 63 || m->num_bands < 0 || m->num_bands > GSRVQ_MAX_BANDS)
 return GSRVQ_ERR_FORMAT;
 m->P = m->p * m->p;

 if (m->motif_count > 0) {
 int st = cascade_deserialize_payload(r, &m->motif_cas);
 if (st != GSRVQ_OK) { channel_model_free(m); return st; }
 if (m->motif_cas.orig_rows != m->motif_count || m->motif_cas.cols != m->P) { channel_model_free(m); return GSRVQ_ERR_FORMAT; }
 st = cascade_expand(&m->motif_cas, &m->motif_q);
 if (st != GSRVQ_OK) { channel_model_free(m); return st; }
 if (m->motif_cas.num_levels > m->max_accepted_r) m->max_accepted_r = m->motif_cas.num_levels;
 }
 for (int t = 0; t < m->t_star; t++) {
 if (br_i32(r, &m->cb_k[t]) || br_f32(r, &m->cb_scale[t]) ||
 br_f32(r, &m->logw_min[t]) || br_f32(r, &m->logw_max[t])) {
 channel_model_free(m); return GSRVQ_ERR_FORMAT;
 }
 if (m->cb_k[t] < 0 || m->cb_k[t] > 255) { channel_model_free(m); return GSRVQ_ERR_FORMAT; }
 if (m->cb_k[t] > 0) {
 int st = cascade_deserialize_payload(r, &m->cb_cas[t]);
 if (st != GSRVQ_OK) { channel_model_free(m); return st; }
 if (m->cb_cas[t].orig_rows != m->cb_k[t] || m->cb_cas[t].cols != m->P) { channel_model_free(m); return GSRVQ_ERR_FORMAT; }
 st = cascade_expand(&m->cb_cas[t], &m->cb_q[t]);
 if (st != GSRVQ_OK) { channel_model_free(m); return st; }
 if (m->cb_cas[t].num_levels > m->max_accepted_r) m->max_accepted_r = m->cb_cas[t].num_levels;
 }
 }
 for (int b = 0; b < m->num_bands; b++) {
 if (br_i32(r, &m->band_start[b]) || br_i32(r, &m->band_end[b]) || br_i32(r, &m->spec_k[b])) {
 channel_model_free(m); return GSRVQ_ERR_FORMAT;
 }
 if (m->band_start[b] < 0 || m->band_end[b] <= m->band_start[b] || m->band_end[b] > m->P ||
 m->spec_k[b] < 0 || m->spec_k[b] > 4095) {
 channel_model_free(m); return GSRVQ_ERR_FORMAT;
 }
 if (m->spec_k[b] > 0) {
 int st = cascade_deserialize_payload(r, &m->spec_cas[b]);
 if (st != GSRVQ_OK) { channel_model_free(m); return st; }
 if (m->spec_cas[b].orig_rows != m->spec_k[b] || m->spec_cas[b].cols != m->band_end[b] - m->band_start[b]) { channel_model_free(m); return GSRVQ_ERR_FORMAT; }
 st = cascade_expand(&m->spec_cas[b], &m->spec_q[b]);
 if (st != GSRVQ_OK) { channel_model_free(m); return st; }
 if (m->spec_cas[b].num_levels > m->max_accepted_r) m->max_accepted_r = m->spec_cas[b].num_levels;
 }
 }

 /* Expand flat aligned lookup caches ONCE at startup (zero pointer hops per image!) */
 int P = m->P;
 if (m->motif_count > 0) {
 m->motif_hat = (float *)aligned_alloc64((size_t)m->motif_count * P * sizeof(float));
 if (!m->motif_hat) { channel_model_free(m); return GSRVQ_ERR_OOM; }
 for (int i = 0; i < m->motif_count * P; i++)
 m->motif_hat[i] = (float)m->motif_q[i] * m->motif_scale;
 }
 for (int t = 0; t < m->t_star; t++) {
 int K = m->cb_k[t];
 if (K <= 0) continue;
 m->cb_hat[t] = (float *)aligned_alloc64((size_t)K * P * sizeof(float));
 m->cb_norm_sq[t] = (float *)malloc((size_t)K * sizeof(float));
 if (!m->cb_hat[t] || !m->cb_norm_sq[t]) { channel_model_free(m); return GSRVQ_ERR_OOM; }
 for (int k = 0; k < K; k++) {
 float s2 = 0.0f;
 for (int c = 0; c < P; c++) {
 float v = (float)m->cb_q[t][(size_t)k * P + c] * m->cb_scale[t];
 m->cb_hat[t][(size_t)k * P + c] = v;
 s2 += v * v;
 }
 m->cb_norm_sq[t][k] = s2;
 }
 }
 if (load_enc_hts) {
 int st = rebuild_expanded_caches(m);
 if (st != GSRVQ_OK) { channel_model_free(m); return st; }
 }
 return GSRVQ_OK;
}

/* =========================================================================
 * Patch Extraction & Untiling (with Replicate Edge Padding)
 * ========================================================================= */

static void extract_patches(const float *plane, uint32_t w, uint32_t h, int p,
 float *out_patches, uint32_t *out_gh, uint32_t *out_gw) {
 uint32_t gh = (h + (uint32_t)p - 1u) / (uint32_t)p;
 uint32_t gw = (w + (uint32_t)p - 1u) / (uint32_t)p;
 *out_gh = gh;
 *out_gw = gw;
 int P = p * p;
 for (uint32_t gy = 0; gy < gh; gy++) {
 for (uint32_t gx = 0; gx < gw; gx++) {
 float *dst = out_patches + ((size_t)gy * gw + gx) * P;
 for (int py = 0; py < p; py++) {
 uint32_t sy = gy * (uint32_t)p + (uint32_t)py;
 if (sy >= h) sy = h - 1;
 for (int px = 0; px < p; px++) {
 uint32_t sx = gx * (uint32_t)p + (uint32_t)px;
 if (sx >= w) sx = w - 1;
 dst[py * p + px] = plane[(size_t)sy * w + sx];
 }
 }
 }
 }
}

static void untile_patches(const float *patches, uint32_t gh, uint32_t gw, int p,
 float *out_plane, uint32_t w, uint32_t h) {
 int P = p * p;
 for (uint32_t gy = 0; gy < gh; gy++) {
 for (uint32_t gx = 0; gx < gw; gx++) {
 const float *src = patches + ((size_t)gy * gw + gx) * P;
 uint32_t y0 = gy * (uint32_t)p;
 uint32_t x0 = gx * (uint32_t)p;
 for (int py = 0; py < p && y0 + (uint32_t)py < h; py++) {
 float *drow = out_plane + (size_t)(y0 + (uint32_t)py) * w + x0;
 for (int px = 0; px < p && x0 + (uint32_t)px < w; px++) {
 drow[px] = src[py * p + px];
 }
 }
 }
 }
}

/* =========================================================================
 * Phase 1: Leader + Weighted K-Means Clustering & Channel Model Training
 * ========================================================================= */

static int cluster_unit_rms_weighted(const int8_t *unique_q, const uint32_t *weights,
 uint32_t num_u, int P, int k_max,
 float tau_sim, int kmeans_iters,
 uint64_t *rng,
 float **out_cents, int32_t *out_k) {
 if (num_u == 0 || k_max <= 0) {
 *out_cents = NULL;
 *out_k = 0;
 return GSRVQ_OK;
 }

 float *u_f = (float *)malloc((size_t)num_u * P * sizeof(float));
 float *cents = (float *)calloc((size_t)k_max * P, sizeof(float));
 uint32_t *order = (uint32_t *)malloc((size_t)num_u * sizeof(uint32_t));
 if (!u_f || !cents || !order) {
 free(u_f); free(cents); free(order);
 return GSRVQ_ERR_OOM;
 }

 /* Convert unique int8 shapes back to zero-mean unit-RMS float */
 for (uint32_t i = 0; i < num_u; i++) {
 float *dst = u_f + (size_t)i * P;
 float m = 0.0f;
 for (int c = 0; c < P; c++) { dst[c] = (float)unique_q[(size_t)i * P + c]; m += dst[c]; }
 m /= (float)P;
 float ss = 0.0f;
 for (int c = 0; c < P; c++) { dst[c] -= m; ss += dst[c] * dst[c]; }
 float rms = sqrtf(ss / (float)P);
 if (rms > 1e-6f) {
 float inv = 1.0f / rms;
 for (int c = 0; c < P; c++) dst[c] *= inv;
 }
 order[i] = i;
 }

 /* Deterministic Fisher-Yates shuffle weighted-friendly via random order */
 for (uint32_t i = num_u - 1; i > 0; i--) {
 uint32_t j = (uint32_t)(splitmix64(rng) % (uint64_t)(i + 1));
 uint32_t tmp = order[i]; order[i] = order[j]; order[j] = tmp;
 }

 /* Step A: Threshold-guided leader seeding (cosine sim < tau_sim grows codebook) */
 int K = 0;
 float thresh_dot = tau_sim * (float)P; /* since ||x||^2 = ||c||^2 = P */
 for (uint32_t idx = 0; idx < num_u && K < k_max; idx++) {
 const float *x = u_f + (size_t)order[idx] * P;
 if (vec_sqnorm(x, P) < 0.25f) continue;
 float best_dot = -1e30f;
 for (int k = 0; k < K; k++) {
 float dot = vec_dot(x, cents + (size_t)k * P, P);
 if (dot > best_dot) best_dot = dot;
 }
 if (K == 0 || best_dot < thresh_dot) {
 memcpy(cents + (size_t)K * P, x, (size_t)P * sizeof(float));
 K++;
 }
 }

 /* Step B: Top up unused centroids if diversity remained below k_max */
 if (K < k_max && (uint32_t)K < num_u) {
 /* Keep seeding farthest-point samples if leader threshold was very loose */
 int target_k = (num_u < (uint32_t)k_max) ? (int)num_u : k_max;
 for (int step = 0; step < target_k - K; step++) {
 /* Pick farthest among random probe of up to 128 vectors */
 float min_best_dot = 1e30f;
 int32_t pick = -1;
 uint32_t probes = (num_u < 128) ? num_u : 128;
 for (uint32_t pr = 0; pr < probes; pr++) {
 uint32_t cand = (uint32_t)(splitmix64(rng) % (uint64_t)num_u);
 const float *x = u_f + (size_t)cand * P;
 if (vec_sqnorm(x, P) < 0.25f) continue;
 float best_dot = -1e30f;
 for (int k = 0; k < K; k++) {
 float dot = vec_dot(x, cents + (size_t)k * P, P);
 if (dot > best_dot) best_dot = dot;
 }
 if (best_dot < min_best_dot) {
 min_best_dot = best_dot;
 pick = (int32_t)cand;
 }
 }
 if (pick < 0 || min_best_dot > 0.995f * (float)P) break;
 memcpy(cents + (size_t)K * P, u_f + (size_t)pick * P, (size_t)P * sizeof(float));
 K++;
 }
 }

 if (K == 0) {
 free(u_f); free(cents); free(order);
 *out_cents = NULL; *out_k = 0;
 return GSRVQ_OK;
 }

 /* Step C: Weighted K-Means refinement (mean-subtracted ONLY, unit-RMS normalized) */
 float *acc = (float *)malloc((size_t)K * P * sizeof(float));
 double *wsum = (double *)malloc((size_t)K * sizeof(double));
 if (!acc || !wsum) {
 free(acc); free(wsum); free(u_f); free(cents); free(order);
 return GSRVQ_ERR_OOM;
 }

 for (int it = 0; it < kmeans_iters; it++) {
 memset(acc, 0, (size_t)K * P * sizeof(float));
 memset(wsum, 0, (size_t)K * sizeof(double));
 for (uint32_t i = 0; i < num_u; i++) {
 const float *x = u_f + (size_t)i * P;
 float w = (float)weights[i];
 int best = 0;
 float best_dot = -1e30f;
 for (int k = 0; k < K; k++) {
 float dot = vec_dot(x, cents + (size_t)k * P, P);
 if (dot > best_dot) { best_dot = dot; best = k; }
 }
 wsum[best] += (double)w;
 float *ak = acc + (size_t)best * P;
 for (int c = 0; c < P; c++) ak[c] += w * x[c];
 }
 for (int k = 0; k < K; k++) {
 float *ck = cents + (size_t)k * P;
 if (wsum[k] > 0.0) {
 float inv = (float)(1.0 / wsum[k]);
 float m = 0.0f;
 for (int c = 0; c < P; c++) { ck[c] = acc[(size_t)k * P + c] * inv; m += ck[c]; }
 m /= (float)P;
 for (int c = 0; c < P; c++) ck[c] -= m;
 float rms = vec_rms(ck, P);
 if (rms > 1e-6f) {
 float invr = 1.0f / rms;
 for (int c = 0; c < P; c++) ck[c] *= invr;
 }
 } else {
 uint32_t pick = (uint32_t)(splitmix64(rng) % (uint64_t)num_u);
 memcpy(ck, u_f + (size_t)pick * P, (size_t)P * sizeof(float));
 }
 }
 }

 free(acc); free(wsum); free(u_f); free(order);
 *out_cents = cents;
 *out_k = K;
 return GSRVQ_OK;
}

/* Nearest quantized centroid via expanded L2: argmin_k (||c_k||^2 - 2 r·c_k) */
static inline int32_t nearest_centroid_l2(const float *r, const ChannelModel *m, int t) {
 int K = m->cb_k[t];
 int P = m->P;
 const float *C = m->cb_hat[t];
 const float *nsq = m->cb_norm_sq[t];
 int32_t best = 0;
 float best_score = 1e30f;
 for (int k = 0; k < K; k++) {
 float dot = vec_dot(r, C + (size_t)k * P, P);
 float score = nsq[k] - 2.0f * dot;
 if (score < best_score) {
 best_score = score;
 best = k;
 }
 }
 return best;
}

/* Helper to quantize residual shape into int8 for exact dedup hashing */
static inline void quant_shape_i8(const float *r, int P, int8_t *out_q) {
 for (int c = 0; c < P; c++) {
 out_q[c] = (int8_t)clampi((int32_t)lrintf(r[c] * 32.0f), -127, 127);
 }
}

/* Helper to quantize zero-mean motif residual into int8 (fixed scale 1.0f for pixel units) */
static inline void quant_motif_i8(const float *d, int P, float motif_scale, int8_t *out_q) {
 float inv = 1.0f / motif_scale;
 for (int c = 0; c < P; c++) {
 out_q[c] = (int8_t)clampi((int32_t)lrintf(d[c] * inv), -127, 127);
 }
}

/* Train one channel model from array of sample channel planes */
static int train_channel_model(const GSRVQConfig *cfg, const DCTContext *dct,
 float tau_stop,
 float *const *planes,
 const uint32_t *ws, const uint32_t *hs,
 uint32_t num_imgs, uint64_t *rng,
 ChannelModel *m) {
 memset(m, 0, sizeof(*m));
 int p = cfg->patch_size;
 int P = p * p;
 m->p = p;
 m->P = P;
 m->t_star = cfg->t_star;
 m->tau_stop = tau_stop;
 m->motif_scale = 1.0f;
 m->num_bands = cfg->use_final_spec ? cfg->num_spec_bands : 0;
 for (int b = 0; b < m->num_bands; b++) {
 m->band_start[b] = cfg->spec_band_start[b];
 m->band_end[b] = cfg->spec_band_end[b];
 }

 /* Count total patches across sample images */
 size_t total_patches = 0;
 for (uint32_t i = 0; i < num_imgs; i++) {
 uint32_t gh = (hs[i] + (uint32_t)p - 1u) / (uint32_t)p;
 uint32_t gw = (ws[i] + (uint32_t)p - 1u) / (uint32_t)p;
 total_patches += (size_t)gh * gw;
 }
 if (total_patches == 0) return GSRVQ_ERR_INVALID_ARG;

 /* Subsample stride if total_patches exceeds max_train_patches */
 size_t cap = (cfg->max_train_patches > 0) ? (size_t)cfg->max_train_patches : 120000;
 double keep_prob = (total_patches > cap) ? ((double)cap / (double)total_patches) : 1.0;

 float *d_buf = (float *)malloc((total_patches < cap ? total_patches : cap + 4096) * P * sizeof(float));
 if (!d_buf) return GSRVQ_ERR_OOM;
 size_t buf_cap = (total_patches < cap ? total_patches : cap + 4096);
 size_t n_active = 0;

 float *tmp_img_patches = NULL;
 size_t tmp_cap = 0;

 for (uint32_t i = 0; i < num_imgs; i++) {
 uint32_t gh = (hs[i] + (uint32_t)p - 1u) / (uint32_t)p;
 uint32_t gw = (ws[i] + (uint32_t)p - 1u) / (uint32_t)p;
 size_t N = (size_t)gh * gw;
 if (N > tmp_cap) {
 float *nt = (float *)realloc(tmp_img_patches, N * P * sizeof(float));
 if (!nt) { free(tmp_img_patches); free(d_buf); return GSRVQ_ERR_OOM; }
 tmp_img_patches = nt;
 tmp_cap = N;
 }
 extract_patches(planes[i], ws[i], hs[i], p, tmp_img_patches, &gh, &gw);
 for (size_t j = 0; j < N; j++) {
 if (keep_prob < 1.0 && rand_uniform(rng) > (float)keep_prob) continue;
 const float *x = tmp_img_patches + j * P;
 float mu_hat = dequant_mu(quant_mu(vec_mean(x, P), cfg->q_mu), cfg->q_mu);
 float ss = 0.0f;
 float tmp_d[256];
 for (int c = 0; c < P; c++) {
 float dv = x[c] - mu_hat;
 tmp_d[c] = dv;
 ss += dv * dv;
 }
 if (sqrtf(ss / (float)P) > tau_stop) {
 if (n_active >= buf_cap) break;
 memcpy(d_buf + n_active * P, tmp_d, (size_t)P * sizeof(float));
 n_active++;
 }
 }
 }
 free(tmp_img_patches);

 /* Track active indices into d_buf */
 size_t *active = (size_t *)malloc((n_active ? n_active : 1) * sizeof(size_t));
 if (!active) { free(d_buf); return GSRVQ_ERR_OOM; }
 for (size_t i = 0; i < n_active; i++) active[i] = i;
 size_t n_cur = n_active;

 /* Step 3b: Motif Pre-Bypass (H_motif) -> true m0 >> m1 collapse */
 if (cfg->m_motif > 0 && n_cur > 0) {
 VecTable mht;
 if (vt_init(&mht, P, n_cur * 2 + 128) != 0) { free(active); free(d_buf); return GSRVQ_ERR_OOM; }
 int8_t qv[256];
 for (size_t a = 0; a < n_cur; a++) {
 const float *d = d_buf + active[a] * P;
 quant_motif_i8(d, P, m->motif_scale, qv);
 int32_t out_idx = 0;
 if (vt_add(&mht, qv, 1, &out_idx) != 0) {
 vt_free(&mht); free(active); free(d_buf); return GSRVQ_ERR_OOM;
 }
 }
 IdxCount *cand = (IdxCount *)malloc((size_t)(mht.num ? mht.num : 1) * sizeof(IdxCount));
 uint32_t nc = 0;
 for (uint32_t i = 0; i < mht.num; i++) {
 if (mht.counts[i] >= (uint32_t)(cfg->min_motif_freq > 1 ? cfg->min_motif_freq : 2)) {
 cand[nc].idx = (int32_t)i;
 cand[nc].count = mht.counts[i];
 nc++;
 }
 }
 qsort(cand, nc, sizeof(IdxCount), cmp_idx_count_desc);
 int32_t keep = (int32_t)((nc < (uint32_t)cfg->m_motif) ? nc : (uint32_t)cfg->m_motif);
 if (keep > 0) {
 m->motif_count = keep;
 m->motif_q = (int8_t *)malloc((size_t)keep * P);
 m->motif_hat = (float *)aligned_alloc64((size_t)keep * P * sizeof(float));
 if (!m->motif_q || !m->motif_hat) {
 free(cand); vt_free(&mht); free(active); free(d_buf); return GSRVQ_ERR_OOM;
 }
 if (vt_init(&m->motif_ht, P, (size_t)keep * 4 + 64) != 0) {
 free(cand); vt_free(&mht); free(active); free(d_buf); return GSRVQ_ERR_OOM;
 }
 for (int k = 0; k < keep; k++) {
 memcpy(m->motif_q + (size_t)k * P, mht.vecs + (size_t)cand[k].idx * P, (size_t)P);
 /* Ensure exact zero mean on motif */
 float mm = 0.0f;
 for (int c = 0; c < P; c++) mm += (float)m->motif_q[(size_t)k * P + c];
 mm = roundf(mm / (float)P);
 for (int c = 0; c < P; c++) {
 int32_t v = (int32_t)m->motif_q[(size_t)k * P + c] - (int32_t)mm;
 m->motif_q[(size_t)k * P + c] = (int8_t)clampi(v, -127, 127);
 m->motif_hat[(size_t)k * P + c] = (float)m->motif_q[(size_t)k * P + c] * m->motif_scale;
 }
 int32_t dummy = 0;
 if (vt_add(&m->motif_ht, m->motif_q + (size_t)k * P, 1, &dummy) != 0) {
 free(cand); vt_free(&mht); free(active); free(d_buf); return GSRVQ_ERR_OOM;
 }
 }
 /* Filter out motif hits from B_1 */
 size_t write_pos = 0;
 for (size_t a = 0; a < n_cur; a++) {
 size_t pi = active[a];
 const float *d = d_buf + pi * P;
 quant_motif_i8(d, P, m->motif_scale, qv);
 int32_t mid = vt_find_1based(&m->motif_ht, qv);
 int matched = 0;
 if (mid > 0) {
 const float *mh = m->motif_hat + (size_t)(mid - 1) * P;
 float ss = 0.0f;
 for (int c = 0; c < P; c++) { float dv = d[c] - mh[c]; ss += dv * dv; }
 if (sqrtf(ss / (float)P) <= tau_stop) matched = 1;
 }
 if (!matched) active[write_pos++] = pi;
 }
 n_cur = write_pos;
 }
 free(cand);
 vt_free(&mht);
 }

 /* Step 4: Global Pooled GS-RVQ Stages t = 0..t_star-1 */
 for (int t = 0; t < cfg->t_star && n_cur > 0; t++) {
 float lmin = 1e9f, lmax = -1e9f;
 for (size_t a = 0; a < n_cur; a++) {
 float rms = vec_rms(d_buf + active[a] * P, P);
 float lw = logf(rms > tau_stop ? rms : tau_stop);
 if (lw < lmin) lmin = lw;
 if (lw > lmax) lmax = lw;
 }
 if (lmax < lmin + 0.01f) lmax = lmin + 0.01f;
 m->logw_min[t] = lmin;
 m->logw_max[t] = lmax;

 /* Normalize residuals by decoded w_hat, dedup quantized shapes via hash */
 VecTable sht;
 if (vt_init(&sht, P, n_cur * 2 + 128) != 0) { free(active); free(d_buf); return GSRVQ_ERR_OOM; }
 float rtmp[256];
 int8_t qv[256];
 for (size_t a = 0; a < n_cur; a++) {
 const float *d = d_buf + active[a] * P;
 float rms = vec_rms(d, P);
 uint8_t wq = quant_logw(logf(rms > 1e-6f ? rms : 1e-6f), lmin, lmax, cfg->q_w);
 float what = expf(dequant_logw(wq, lmin, lmax, cfg->q_w));
 float inv = 1.0f / what;
 for (int c = 0; c < P; c++) rtmp[c] = d[c] * inv;
 quant_shape_i8(rtmp, P, qv);
 int32_t out_idx = 0;
 if (vt_add(&sht, qv, 1, &out_idx) != 0) {
 vt_free(&sht); free(active); free(d_buf); return GSRVQ_ERR_OOM;
 }
 }

 float *cents = NULL;
 int32_t K = 0;
 int st = cluster_unit_rms_weighted(sht.vecs, sht.counts, sht.num, P,
 cfg->k_max[t], cfg->tau_sim[t],
 cfg->kmeans_iters, rng, &cents, &K);
 vt_free(&sht);
 if (st != GSRVQ_OK) { free(cents); free(active); free(d_buf); return st; }
 if (K == 0) { free(cents); break; }

 /* Quantize codebook to int8 + per-stage scale, build decoded aligned cache */
 float max_abs = 0.0f;
 for (int i = 0; i < K * P; i++) {
 float av = fabsf(cents[i]);
 if (av > max_abs) max_abs = av;
 }
 float alpha = (max_abs > 1e-6f) ? (max_abs / 127.0f) : 1.0f;
 m->cb_k[t] = K;
 m->cb_scale[t] = alpha;
 m->cb_q[t] = (int8_t *)malloc((size_t)K * P);
 m->cb_hat[t] = (float *)aligned_alloc64((size_t)K * P * sizeof(float));
 m->cb_norm_sq[t] = (float *)malloc((size_t)K * sizeof(float));
 if (!m->cb_q[t] || !m->cb_hat[t] || !m->cb_norm_sq[t]) {
 free(cents); free(active); free(d_buf); return GSRVQ_ERR_OOM;
 }
 for (int k = 0; k < K; k++) {
 float s2 = 0.0f;
 for (int c = 0; c < P; c++) {
 int8_t q = (int8_t)clampi((int32_t)lrintf(cents[(size_t)k * P + c] / alpha), -127, 127);
 m->cb_q[t][(size_t)k * P + c] = q;
 float hv = (float)q * alpha;
 m->cb_hat[t][(size_t)k * P + c] = hv;
 s2 += hv * hv;
 }
 m->cb_norm_sq[t][k] = s2;
 }
 free(cents);

 /* Closed-loop residual update in pixel space using QUANTIZED centroids & gains */
 size_t write_pos = 0;
 for (size_t a = 0; a < n_cur; a++) {
 size_t pi = active[a];
 float *d = d_buf + pi * P;
 float rms = vec_rms(d, P);
 uint8_t wq = quant_logw(logf(rms > 1e-6f ? rms : 1e-6f), lmin, lmax, cfg->q_w);
 float what = expf(dequant_logw(wq, lmin, lmax, cfg->q_w));
 float inv = 1.0f / what;
 for (int c = 0; c < P; c++) rtmp[c] = d[c] * inv;
 int32_t best = nearest_centroid_l2(rtmp, m, t);
 const float *ch = m->cb_hat[t] + (size_t)best * P;
 float ss = 0.0f;
 for (int c = 0; c < P; c++) {
 d[c] -= what * ch[c];
 ss += d[c] * d[c];
 }
 if (sqrtf(ss / (float)P) > tau_stop) active[write_pos++] = pi;
 }
 n_cur = write_pos;
 }

 /* Step 5: Filter-Before-Dedup Sub-Spectrum Dictionary S_sub[b] (with Zstd cost-gate!) */
 if (cfg->use_final_spec && n_cur > 0) {
 float spec_buf[256];
 for (int b = 0; b < m->num_bands; b++) {
 int bs = m->band_start[b];
 int be = m->band_end[b];
 int L = be - bs;
 VecTable bht;
 if (vt_init(&bht, L, n_cur * 2 + 64) != 0) { free(active); free(d_buf); return GSRVQ_ERR_OOM; }
 int8_t qband[256];

 /* Gather raw filtered-quantized bands */
 int8_t *all_q = (int8_t *)malloc(n_cur * (size_t)L);
 if (!all_q) { vt_free(&bht); free(active); free(d_buf); return GSRVQ_ERR_OOM; }
 for (size_t a = 0; a < n_cur; a++) {
 dct2d_patch(dct, d_buf + active[a] * P, spec_buf);
 for (int j = 0; j < L; j++) {
 int zidx = bs + j;
 if (zidx >= cfg->f_cut) qband[j] = 0;
 else qband[j] = quant_deadzone_i8(spec_buf[dct->zigzag[zidx]], cfg->q_spec);
 }
 memcpy(all_q + a * L, qband, (size_t)L);
 int32_t out_idx = 0;
 if (vt_add(&bht, qband, 1, &out_idx) != 0) {
 free(all_q); vt_free(&bht); free(active); free(d_buf); return GSRVQ_ERR_OOM;
 }
 }

 /* Keep entries with count >= min_spec_freq, sort descending by freq */
 IdxCount *cand = (IdxCount *)malloc((size_t)(bht.num ? bht.num : 1) * sizeof(IdxCount));
 uint32_t nc = 0;
 uint32_t minf = (uint32_t)(cfg->min_spec_freq > 1 ? cfg->min_spec_freq : 2);
 for (uint32_t i = 0; i < bht.num; i++) {
 if (bht.counts[i] >= minf) {
 cand[nc].idx = (int32_t)i;
 cand[nc].count = bht.counts[i];
 nc++;
 }
 }
 qsort(cand, nc, sizeof(IdxCount), cmp_idx_count_desc);
 int32_t keep = (int32_t)((nc < (uint32_t)cfg->k_spec_max) ? nc : (uint32_t)cfg->k_spec_max);

 /* Cost-gate: compare Zstd(all_inline) vs Zstd(dict + ids + remaining_inline) */
 if (keep > 0) {
 int8_t *dict_tmp = (int8_t *)malloc((size_t)keep * L);
 VecTable tmp_ht;
 if (!dict_tmp || vt_init(&tmp_ht, L, (size_t)keep * 4 + 64) != 0) {
 free(dict_tmp); free(cand); free(all_q); vt_free(&bht); free(active); free(d_buf);
 return GSRVQ_ERR_OOM;
 }
 for (int k = 0; k < keep; k++) {
 memcpy(dict_tmp + (size_t)k * L, bht.vecs + (size_t)cand[k].idx * L, (size_t)L);
 int32_t dummy = 0;
 vt_add(&tmp_ht, dict_tmp + (size_t)k * L, 1, &dummy);
 }
 /* Transposed all_inline size */
 ByteBuf bb_inl = {0}, bb_dict = {0};
 bb_reserve(&bb_inl, n_cur * (size_t)L);
 for (int j = 0; j < L; j++)
 for (size_t a = 0; a < n_cur; a++)
 bb_write_u8(&bb_inl, (uint8_t)all_q[a * L + j]);
 size_t z_inl = zstd_bound_size(bb_inl.data, bb_inl.len, cfg->zstd_level);

 /* Dict + ids + fallback inline size */
 bb_write(&bb_dict, dict_tmp, (size_t)keep * L);
 int id_bytes = (keep <= 255) ? 1 : 2;
 int8_t *fb_buf = (int8_t *)malloc(n_cur * (size_t)L);
 size_t n_fb = 0;
 for (size_t a = 0; a < n_cur; a++) {
 int32_t id = vt_find_1based(&tmp_ht, all_q + a * L);
 if (id_bytes == 1) bb_write_u8(&bb_dict, (uint8_t)id);
 else bb_write_u16(&bb_dict, (uint16_t)id);
 if (id == 0) {
 memcpy(fb_buf + n_fb * L, all_q + a * L, (size_t)L);
 n_fb++;
 }
 }
 for (int j = 0; j < L; j++)
 for (size_t f = 0; f < n_fb; f++)
 bb_write_u8(&bb_dict, (uint8_t)fb_buf[f * L + j]);
 size_t z_dict = zstd_bound_size(bb_dict.data, bb_dict.len, cfg->zstd_level);
 free(fb_buf); bb_free(&bb_inl); bb_free(&bb_dict);

 if (z_dict < z_inl) {
 m->spec_k[b] = keep;
 m->spec_q[b] = dict_tmp;
 m->spec_ht[b] = tmp_ht;
 } else {
 free(dict_tmp);
 vt_free(&tmp_ht);
 }
 }
 free(cand);
 free(all_q);
 vt_free(&bht);
 }
 }

 /* Step 6: Cost-Gated r-Level Recursive Codebook Cascade (Shared Tables Only) */
 m->max_accepted_r = 0;
 m->table_raw_zstd = 0;
 m->table_comp_zstd = 0;

 if (m->motif_count > 0) {
 int st = build_cascade_table(m->motif_q, m->motif_count, P, cfg->dict_r_max,
 cfg->dict_res_deadzone, cfg->eps_dict_db, cfg->dict_min_savings_bytes,
 cfg->use_sparse_final, cfg->zstd_level, rng, &m->motif_cas);
 if (st != GSRVQ_OK) { free(active); free(d_buf); return st; }
 m->table_raw_zstd += m->motif_cas.raw_zstd_bytes;
 m->table_comp_zstd += m->motif_cas.comp_zstd_bytes;
 if (m->motif_cas.num_levels > m->max_accepted_r) m->max_accepted_r = m->motif_cas.num_levels;
 if (m->motif_cas.num_levels > 0 && cfg->dict_res_deadzone > 0.0f) {
 /* Update in-memory expanded motif cache AND lookup hash table to match cascaded lossy table */
 int8_t *exp_m = NULL;
 if (cascade_expand(&m->motif_cas, &exp_m) == GSRVQ_OK && exp_m) {
 free(m->motif_q); m->motif_q = exp_m;
 vt_free(&m->motif_ht);
 vt_init(&m->motif_ht, P, (size_t)m->motif_count * 4 + 64);
 for (int i = 0; i < m->motif_count * P; i++) m->motif_hat[i] = (float)m->motif_q[i] * m->motif_scale;
 for (int i = 0; i < m->motif_count; i++) {
 int32_t dmy = 0;
 vt_add(&m->motif_ht, m->motif_q + (size_t)i * P, 1, &dmy);
 }
 }
 }
 }
 for (int t = 0; t < m->t_star; t++) {
 if (m->cb_k[t] <= 0) continue;
 int st = build_cascade_table(m->cb_q[t], m->cb_k[t], P, cfg->dict_r_max,
 cfg->dict_res_deadzone, cfg->eps_dict_db, cfg->dict_min_savings_bytes,
 cfg->use_sparse_final, cfg->zstd_level, rng, &m->cb_cas[t]);
 if (st != GSRVQ_OK) { free(active); free(d_buf); return st; }
 m->table_raw_zstd += m->cb_cas[t].raw_zstd_bytes;
 m->table_comp_zstd += m->cb_cas[t].comp_zstd_bytes;
 if (m->cb_cas[t].num_levels > m->max_accepted_r) m->max_accepted_r = m->cb_cas[t].num_levels;
 if (m->cb_cas[t].num_levels > 0 && cfg->dict_res_deadzone > 0.0f) {
 int8_t *exp_c = NULL;
 if (cascade_expand(&m->cb_cas[t], &exp_c) == GSRVQ_OK && exp_c) {
 free(m->cb_q[t]); m->cb_q[t] = exp_c;
 for (int k = 0; k < m->cb_k[t]; k++) {
 float s2 = 0.0f;
 for (int c = 0; c < P; c++) {
 float hv = (float)m->cb_q[t][(size_t)k * P + c] * m->cb_scale[t];
 m->cb_hat[t][(size_t)k * P + c] = hv;
 s2 += hv * hv;
 }
 m->cb_norm_sq[t][k] = s2;
 }
 }
 }
 }
 for (int b = 0; b < m->num_bands; b++) {
 if (m->spec_k[b] <= 0) continue;
 int L = m->band_end[b] - m->band_start[b];
 int st = build_cascade_table(m->spec_q[b], m->spec_k[b], L, cfg->dict_r_max,
 cfg->dict_res_deadzone, cfg->eps_dict_db, cfg->dict_min_savings_bytes,
 cfg->use_sparse_final, cfg->zstd_level, rng, &m->spec_cas[b]);
 if (st != GSRVQ_OK) { free(active); free(d_buf); return st; }
 m->table_raw_zstd += m->spec_cas[b].raw_zstd_bytes;
 m->table_comp_zstd += m->spec_cas[b].comp_zstd_bytes;
 if (m->spec_cas[b].num_levels > m->max_accepted_r) m->max_accepted_r = m->spec_cas[b].num_levels;
 if (m->spec_cas[b].num_levels > 0 && cfg->dict_res_deadzone > 0.0f) {
 int8_t *exp_s = NULL;
 if (cascade_expand(&m->spec_cas[b], &exp_s) == GSRVQ_OK && exp_s) {
 free(m->spec_q[b]); m->spec_q[b] = exp_s;
 vt_free(&m->spec_ht[b]);
 vt_init(&m->spec_ht[b], L, (size_t)m->spec_k[b] * 4 + 64);
 for (int k = 0; k < m->spec_k[b]; k++) {
 int32_t dmy = 0;
 vt_add(&m->spec_ht[b], m->spec_q[b] + (size_t)k * L, 1, &dmy);
 }
 }
 }
 }

 free(active);
 free(d_buf);
 return GSRVQ_OK;
}

/* =========================================================================
 * Phase 2: Fast Frozen Encoding (Single Channel -> Planar Frame Bytes)
 * ========================================================================= */

static int encode_logw_stream(const GSRVQConfig *cfg, const ChannelModel *m, int t,
 const float *logw_true, const uint32_t *B_idx, size_t n_B,
 uint32_t gh, uint32_t gw,
 ByteBuf *out, float *out_what) {
 float lmin = m->logw_min[t];
 float lmax = m->logw_max[t];

 if (!cfg->use_grid_dct || n_B < 16 || gh * gw > 65536u) {
 /* Default scalar quantized log(w) */
 uint8_t *wq = (uint8_t *)malloc(n_B);
 if (!wq) return GSRVQ_ERR_OOM;
 for (size_t a = 0; a < n_B; a++) {
 wq[a] = quant_logw(logw_true[a], lmin, lmax, cfg->q_w);
 out_what[a] = expf(dequant_logw(wq[a], lmin, lmax, cfg->q_w));
 }
 int st = bb_write_packed(out, wq, n_B, cfg->q_w);
 free(wq);
 return st;
 }

 /* Optional use_grid_dct: 2D DCT over spatial patch grid with mean-padding */
 size_t N = (size_t)gh * gw;
 float *grid = (float *)malloc(N * sizeof(float));
 float *spec = (float *)malloc(N * sizeof(float));
 float *recon = (float *)malloc(N * sizeof(float));
 float *tmp = (float *)malloc(N * sizeof(float));
 int16_t *qspec = (int16_t *)malloc(N * sizeof(int16_t));
 uint8_t *lo_b = (uint8_t *)malloc(N);
 uint8_t *hi_b = (uint8_t *)malloc(N);
 if (!grid || !spec || !recon || !tmp || !qspec || !lo_b || !hi_b) {
 free(grid); free(spec); free(recon); free(tmp); free(qspec); free(lo_b); free(hi_b);
 return GSRVQ_ERR_OOM;
 }

 float mean_lw = 0.0f;
 for (size_t a = 0; a < n_B; a++) mean_lw += logw_true[a];
 mean_lw /= (float)n_B;
 for (size_t i = 0; i < N; i++) grid[i] = mean_lw;
 for (size_t a = 0; a < n_B; a++) grid[B_idx[a]] = logw_true[a];

 int st = dct2d_rect(grid, (int)gh, (int)gw, spec, 0, tmp);
 if (st == GSRVQ_OK) {
 for (size_t i = 0; i < N; i++) {
 qspec[i] = quant_deadzone_i16(spec[i], cfg->grid_dct_q);
 spec[i] = (float)qspec[i] * cfg->grid_dct_q;
 uint16_t uv = (uint16_t)qspec[i];
 lo_b[i] = (uint8_t)(uv & 0xFFu);
 hi_b[i] = (uint8_t)(uv >> 8);
 }
 st = dct2d_rect(spec, (int)gh, (int)gw, recon, 1, tmp);
 }
 if (st != GSRVQ_OK) {
 free(grid); free(spec); free(recon); free(tmp); free(qspec); free(lo_b); free(hi_b);
 return st;
 }

 /* Sparse exceptions for relative error > grid_dct_exc_rel */
 uint32_t *exc_pos = (uint32_t *)malloc(n_B * sizeof(uint32_t));
 uint8_t *exc_wq = (uint8_t *)malloc(n_B);
 uint32_t n_exc = 0;
 if (!exc_pos || !exc_wq) {
 free(exc_pos); free(exc_wq);
 free(grid); free(spec); free(recon); free(tmp); free(qspec); free(lo_b); free(hi_b);
 return GSRVQ_ERR_OOM;
 }
 for (size_t a = 0; a < n_B; a++) {
 float w_true = expf(logw_true[a]);
 float lw_est = clampf(recon[B_idx[a]], lmin, lmax);
 float w_est = expf(lw_est);
 if (fabsf(w_est - w_true) / (w_true > 1e-6f ? w_true : 1e-6f) > cfg->grid_dct_exc_rel) {
 uint8_t wq = quant_logw(logw_true[a], lmin, lmax, cfg->q_w);
 exc_pos[n_exc] = (uint32_t)a;
 exc_wq[n_exc] = wq;
 n_exc++;
 out_what[a] = expf(dequant_logw(wq, lmin, lmax, cfg->q_w));
 } else {
 out_what[a] = w_est;
 }
 }

 st = bb_write(out, lo_b, N) || bb_write(out, hi_b, N) || bb_write_u32(out, n_exc);
 if (st == GSRVQ_OK && n_exc > 0) {
 st = bb_write(out, exc_pos, (size_t)n_exc * sizeof(uint32_t)) ||
 bb_write_packed(out, exc_wq, n_exc, cfg->q_w);
 }

 free(exc_pos); free(exc_wq);
 free(grid); free(spec); free(recon); free(tmp); free(qspec); free(lo_b); free(hi_b);
 return st;
}

static int decode_logw_stream(const GSRVQConfig *cfg, const ChannelModel *m, int t,
 const uint32_t *B_idx, size_t n_B,
 uint32_t gh, uint32_t gw,
 ByteReader *r, float *out_what) {
 float lmin = m->logw_min[t];
 float lmax = m->logw_max[t];

 if (!cfg->use_grid_dct || n_B < 16 || gh * gw > 65536u) {
 uint8_t *wq = (uint8_t *)malloc(n_B);
 if (!wq) return GSRVQ_ERR_OOM;
 int st = br_read_packed(r, wq, n_B, cfg->q_w);
 if (st == GSRVQ_OK) {
 for (size_t a = 0; a < n_B; a++)
 out_what[a] = expf(dequant_logw(wq[a], lmin, lmax, cfg->q_w));
 }
 free(wq);
 return st;
 }

 size_t N = (size_t)gh * gw;
 uint8_t *lo_b = (uint8_t *)malloc(N);
 uint8_t *hi_b = (uint8_t *)malloc(N);
 float *spec = (float *)malloc(N * sizeof(float));
 float *recon = (float *)malloc(N * sizeof(float));
 float *tmp = (float *)malloc(N * sizeof(float));
 if (!lo_b || !hi_b || !spec || !recon || !tmp) {
 free(lo_b); free(hi_b); free(spec); free(recon); free(tmp);
 return GSRVQ_ERR_OOM;
 }
 int st = br_read(r, lo_b, N) || br_read(r, hi_b, N);
 uint32_t n_exc = 0;
 if (st == GSRVQ_OK) st = br_u32(r, &n_exc);
 if (st == GSRVQ_OK) {
 for (size_t i = 0; i < N; i++) {
 int16_t qv = (int16_t)((uint16_t)lo_b[i] | ((uint16_t)hi_b[i] << 8));
 spec[i] = (float)qv * cfg->grid_dct_q;
 }
 st = dct2d_rect(spec, (int)gh, (int)gw, recon, 1, tmp);
 }
 if (st == GSRVQ_OK) {
 for (size_t a = 0; a < n_B; a++) {
 float lw_est = clampf(recon[B_idx[a]], lmin, lmax);
 out_what[a] = expf(lw_est);
 }
 if (n_exc > 0) {
 if (n_exc > n_B) st = GSRVQ_ERR_FORMAT;
 else {
 uint32_t *exc_pos = (uint32_t *)malloc((size_t)n_exc * sizeof(uint32_t));
 uint8_t *exc_wq = (uint8_t *)malloc(n_exc);
 if (!exc_pos || !exc_wq) st = GSRVQ_ERR_OOM;
 else {
 st = br_read(r, exc_pos, (size_t)n_exc * sizeof(uint32_t)) ||
 br_read_packed(r, exc_wq, n_exc, cfg->q_w);
 if (st == GSRVQ_OK) {
 for (uint32_t e = 0; e < n_exc; e++) {
 if (exc_pos[e] >= n_B) { st = GSRVQ_ERR_FORMAT; break; }
 out_what[exc_pos[e]] = expf(dequant_logw(exc_wq[e], lmin, lmax, cfg->q_w));
 }
 }
 }
 free(exc_pos); free(exc_wq);
 }
 }
 }
 free(lo_b); free(hi_b); free(spec); free(recon); free(tmp);
 return st;
}

static int encode_channel_frame(const GSRVQConfig *cfg, const DCTContext *dct,
 const ChannelModel *m,
 const float *plane, uint32_t w, uint32_t h,
 int record_ch0_stats, GSRVQStats *stats,
 ByteBuf *out, float *out_recon_plane) {
 int p = m->p, P = m->P;
 uint32_t gh = (h + (uint32_t)p - 1u) / (uint32_t)p;
 uint32_t gw = (w + (uint32_t)p - 1u) / (uint32_t)p;
 size_t N = (size_t)gh * gw;
 float tau_stop = m->tau_stop;

 float *patches = (float *)malloc(N * P * sizeof(float));
 float *d = (float *)malloc(N * P * sizeof(float));
 float *x_hat = (float *)malloc(N * P * sizeof(float));
 uint8_t *mu_q = (uint8_t *)malloc(N);
 uint8_t *k_arr = (uint8_t *)malloc(N);
 uint32_t *A_idx = (uint32_t *)malloc(N * sizeof(uint32_t));
 uint32_t *B_idx = (uint32_t *)malloc(N * sizeof(uint32_t));
 float *logw_buf = (float *)malloc(N * sizeof(float));
 float *what_buf = (float *)malloc(N * sizeof(float));
 if (!patches || !d || !x_hat || !mu_q || !k_arr || !A_idx || !B_idx || !logw_buf || !what_buf) {
 free(patches); free(d); free(x_hat); free(mu_q); free(k_arr);
 free(A_idx); free(B_idx); free(logw_buf); free(what_buf);
 return GSRVQ_ERR_OOM;
 }

 extract_patches(plane, w, h, p, patches, &gh, &gw);
 if (record_ch0_stats && stats) stats->ch0_total_patches += N;

 /* Quantize mu_hat & initialize d and x_hat */
 for (size_t i = 0; i < N; i++) {
 const float *xp = patches + i * P;
 uint8_t mq = quant_mu(vec_mean(xp, P), cfg->q_mu);
 mu_q[i] = mq;
 float mh = dequant_mu(mq, cfg->q_mu);
 float *dp = d + i * P;
 float *xh = x_hat + i * P;
 for (int c = 0; c < P; c++) { dp[c] = xp[c] - mh; xh[c] = mh; }
 }

 /* Stage 0 (t=0): flat STOP + motif pre-bypass + codebook 0 */
 memset(k_arr, 0, N);
 size_t n_B = 0;
 int8_t qv[256];
 float rtmp[256];

 for (size_t i = 0; i < N; i++) {
 float *dp = d + i * P;
 if (vec_rms(dp, P) <= tau_stop) {
 if (record_ch0_stats && stats) stats->ch0_flat_patches++;
 continue; /* k_arr[i] = 0 */
 }
 int matched = 0;
 if (m->motif_count > 0) {
 quant_motif_i8(dp, P, m->motif_scale, qv);
 int32_t mid = vt_find_1based(&m->motif_ht, qv);
 if (mid > 0) {
 const float *mh = m->motif_hat + (size_t)(mid - 1) * P;
 float ss = 0.0f;
 for (int c = 0; c < P; c++) { float dv = dp[c] - mh[c]; ss += dv * dv; }
 if (sqrtf(ss / (float)P) <= tau_stop) {
 k_arr[i] = (uint8_t)mid;
 float *xh = x_hat + i * P;
 for (int c = 0; c < P; c++) { dp[c] -= mh[c]; xh[c] += mh[c]; }
 if (record_ch0_stats && stats) stats->ch0_motif_hits++;
 matched = 1;
 }
 }
 }
 if (!matched && m->cb_k[0] > 0) {
 B_idx[n_B++] = (uint32_t)i;
 }
 }

 /* Reserve 1 byte for channel frame header [num_stages:4 | has_final_spec:1] */
 size_t hdr_pos = out->len;
 if (bb_write_u8(out, 0) != 0) goto oom;
 if (bb_write_packed(out, mu_q, N, cfg->q_mu) != 0) goto oom;

 uint8_t num_stages = 0;
 size_t n_A = 0;

 if (n_B > 0) {
 if (record_ch0_stats && stats) stats->ch0_stage_active[0] += n_B;
 ByteBuf w_stream = {0};
 for (size_t a = 0; a < n_B; a++) {
 float rms = vec_rms(d + (size_t)B_idx[a] * P, P);
 logw_buf[a] = logf(rms > 1e-6f ? rms : 1e-6f);
 }
 if (encode_logw_stream(cfg, m, 0, logw_buf, B_idx, n_B, gh, gw, &w_stream, what_buf) != 0) {
 bb_free(&w_stream); goto oom;
 }
 for (size_t a = 0; a < n_B; a++) {
 uint32_t pi = B_idx[a];
 float *dp = d + (size_t)pi * P;
 float *xh = x_hat + (size_t)pi * P;
 float what = what_buf[a];
 float inv = 1.0f / what;
 for (int c = 0; c < P; c++) rtmp[c] = dp[c] * inv;
 int32_t best = nearest_centroid_l2(rtmp, m, 0);
 k_arr[pi] = (uint8_t)(m->motif_count + 1 + best);
 const float *ch = m->cb_hat[0] + (size_t)best * P;
 for (int c = 0; c < P; c++) {
 float delta = what * ch[c];
 dp[c] -= delta;
 xh[c] += delta;
 }
 }
 if (bb_write(out, k_arr, N) != 0 || bb_write(out, w_stream.data, w_stream.len) != 0) {
 bb_free(&w_stream); goto oom;
 }
 bb_free(&w_stream);
 num_stages = 1;
 n_A = n_B;
 memcpy(A_idx, B_idx, n_A * sizeof(uint32_t));
 } else {
 /* Still write k[0] (all flats/motifs) */
 if (bb_write(out, k_arr, N) != 0) goto oom;
 num_stages = 0;
 }

 /* Subsequent stages t = 1..m->t_star-1 */
 if (num_stages == 1) {
 for (int t = 1; t < m->t_star; t++) {
 if (m->cb_k[t] <= 0) break;
 size_t new_nB = 0;
 memset(k_arr, 0, n_A);
 for (size_t pos = 0; pos < n_A; pos++) {
 uint32_t pi = A_idx[pos];
 if (vec_rms(d + (size_t)pi * P, P) > tau_stop) {
 B_idx[new_nB++] = pi;
 }
 }
 if (new_nB == 0) break;
 if (record_ch0_stats && stats) stats->ch0_stage_active[t] += new_nB;

 ByteBuf w_stream = {0};
 for (size_t a = 0; a < new_nB; a++) {
 float rms = vec_rms(d + (size_t)B_idx[a] * P, P);
 logw_buf[a] = logf(rms > 1e-6f ? rms : 1e-6f);
 }
 if (encode_logw_stream(cfg, m, t, logw_buf, B_idx, new_nB, gh, gw, &w_stream, what_buf) != 0) {
 bb_free(&w_stream); goto oom;
 }
 size_t a_ptr = 0;
 for (size_t pos = 0; pos < n_A; pos++) {
 uint32_t pi = A_idx[pos];
 if (a_ptr < new_nB && B_idx[a_ptr] == pi) {
 float *dp = d + (size_t)pi * P;
 float *xh = x_hat + (size_t)pi * P;
 float what = what_buf[a_ptr];
 float inv = 1.0f / what;
 for (int c = 0; c < P; c++) rtmp[c] = dp[c] * inv;
 int32_t best = nearest_centroid_l2(rtmp, m, t);
 k_arr[pos] = (uint8_t)(best + 1);
 const float *ch = m->cb_hat[t] + (size_t)best * P;
 for (int c = 0; c < P; c++) {
 float delta = what * ch[c];
 dp[c] -= delta;
 xh[c] += delta;
 }
 a_ptr++;
 }
 }
 if (bb_write(out, k_arr, n_A) != 0 || bb_write(out, w_stream.data, w_stream.len) != 0) {
 bb_free(&w_stream); goto oom;
 }
 bb_free(&w_stream);
 num_stages = (uint8_t)(t + 1);
 n_A = new_nB;
 memcpy(A_idx, B_idx, n_A * sizeof(uint32_t));
 }
 }

 /* Post-T* Sub-Spectrum Dict + Inline Transposed Fallback */
 uint8_t has_final_spec = 0;
 if (cfg->use_final_spec && num_stages == (uint8_t)m->t_star && n_A > 0) {
 size_t mask_bytes = (n_A + 7u) / 8u;
 uint8_t *rmask = (uint8_t *)calloc(mask_bytes, 1);
 uint32_t *F_idx = (uint32_t *)malloc(n_A * sizeof(uint32_t));
 if (!rmask || !F_idx) { free(rmask); free(F_idx); goto oom; }
 size_t n_F = 0;
 for (size_t pos = 0; pos < n_A; pos++) {
 uint32_t pi = A_idx[pos];
 if (vec_rms(d + (size_t)pi * P, P) > tau_stop) {
 rmask[pos >> 3] |= (uint8_t)(1u << (pos & 7u));
 F_idx[n_F++] = pi;
 }
 }
 if (n_F > 0) {
 has_final_spec = 1;
 if (record_ch0_stats && stats) stats->ch0_final_spec_patches += n_F;
 if (bb_write(out, rmask, mask_bytes) != 0) { free(rmask); free(F_idx); goto oom; }

 /* Compute 2D DCT of flagged residual patches once */
 float *specs = (float *)malloc(n_F * P * sizeof(float));
 float *recon_specs = (float *)calloc(n_F * P, sizeof(float));
 if (!specs || !recon_specs) { free(specs); free(recon_specs); free(rmask); free(F_idx); goto oom; }
 for (size_t f = 0; f < n_F; f++) {
 dct2d_patch(dct, d + (size_t)F_idx[f] * P, specs + f * P);
 }

 for (int b = 0; b < m->num_bands; b++) {
 int bs = m->band_start[b], be = m->band_end[b], L = be - bs;
 int id_bytes = (m->spec_k[b] > 255) ? 2 : 1;
 int8_t *fb_vecs = (int8_t *)malloc(n_F * (size_t)L);
 uint8_t *ids8 = (m->spec_k[b] > 0 && id_bytes == 1) ? (uint8_t *)malloc(n_F) : NULL;
 uint16_t *ids16 = (m->spec_k[b] > 0 && id_bytes == 2) ? (uint16_t *)malloc(n_F * sizeof(uint16_t)) : NULL;
 size_t n_fb = 0;
 int8_t qband[256];
 if (!fb_vecs || (m->spec_k[b] > 0 && id_bytes == 1 && !ids8) ||
 (m->spec_k[b] > 0 && id_bytes == 2 && !ids16)) {
 free(fb_vecs); free(ids8); free(ids16); free(specs); free(recon_specs); free(rmask); free(F_idx);
 goto oom;
 }
 for (size_t f = 0; f < n_F; f++) {
 const float *sp = specs + f * P;
 for (int j = 0; j < L; j++) {
 int zidx = bs + j;
 if (zidx >= cfg->f_cut) qband[j] = 0;
 else qband[j] = quant_deadzone_i8(sp[dct->zigzag[zidx]], cfg->q_spec);
 }
 int32_t id = (m->spec_k[b] > 0) ? vt_find_1based(&m->spec_ht[b], qband) : 0;
 if (m->spec_k[b] > 0) {
 if (id_bytes == 1) ids8[f] = (uint8_t)id;
 else ids16[f] = (uint16_t)id;
 if (id > 0 && record_ch0_stats && stats) stats->ch0_spec_dict_hits++;
 }
 if (id == 0) {
 memcpy(fb_vecs + n_fb * L, qband, (size_t)L);
 n_fb++;
 if (record_ch0_stats && stats) stats->ch0_spec_inline_fallbacks++;
 }
 /* Closed-loop reconstruction of this band */
 float *rs = recon_specs + f * P;
 for (int j = 0; j < L; j++) {
 rs[dct->zigzag[bs + j]] = (float)qband[j] * cfg->q_spec;
 }
 }
 if (m->spec_k[b] > 0) {
 if (id_bytes == 1) bb_write(out, ids8, n_F);
 else bb_write(out, ids16, n_F * sizeof(uint16_t));
 }
 bb_write_u32(out, (uint32_t)n_fb);
 if (n_fb > 0) {
 size_t fb_total = (size_t)n_fb * (size_t)L;
 int8_t *fb_tr = (int8_t *)malloc(fb_total);
 if (!fb_tr) { free(fb_vecs); free(ids8); free(ids16); free(specs); free(recon_specs); free(rmask); free(F_idx); goto oom; }
 /* Transpose inline fallback by frequency bin so trailing zeros cluster */
 for (int j = 0; j < L; j++) {
 for (size_t fb = 0; fb < n_fb; fb++) {
 fb_tr[(size_t)j * n_fb + fb] = fb_vecs[fb * L + j];
 }
 }
 if (record_ch0_stats && stats) {
 stats->ch0_sparse_elems += fb_total;
 record_i8_sparse_hist(fb_tr, fb_total, stats->ch0_sparse_tag_hist, &stats->ch0_sparse_nnz);
 }
 uint64_t *sp_cnt = (record_ch0_stats && stats) ? &stats->ch0_sparse_blocks : NULL;
 uint64_t *dn_cnt = (record_ch0_stats && stats) ? &stats->ch0_dense_blocks : NULL;
 int wsp = bb_write_i8_matrix(out, fb_tr, fb_total, cfg->use_sparse_final, sp_cnt, dn_cnt);
 free(fb_tr);
 if (wsp != GSRVQ_OK) { free(fb_vecs); free(ids8); free(ids16); free(specs); free(recon_specs); free(rmask); free(F_idx); goto oom; }
 }
 free(fb_vecs); free(ids8); free(ids16);
 }

 /* Apply IDCT back into x_hat */
 float idct_patch[256];
 for (size_t f = 0; f < n_F; f++) {
 idct2d_patch(dct, recon_specs + f * P, idct_patch);
 float *xh = x_hat + (size_t)F_idx[f] * P;
 for (int c = 0; c < P; c++) xh[c] += idct_patch[c];
 }
 free(specs);
 free(recon_specs);
 }
 free(rmask);
 free(F_idx);
 }

 out->data[hdr_pos] = (uint8_t)((num_stages & 0x0Fu) | (has_final_spec ? 0x10u : 0x00u));

 if (out_recon_plane) {
 untile_patches(x_hat, gh, gw, p, out_recon_plane, w, h);
 }

 free(patches); free(d); free(x_hat); free(mu_q); free(k_arr);
 free(A_idx); free(B_idx); free(logw_buf); free(what_buf);
 return GSRVQ_OK;

oom:
 free(patches); free(d); free(x_hat); free(mu_q); free(k_arr);
 free(A_idx); free(B_idx); free(logw_buf); free(what_buf);
 return GSRVQ_ERR_OOM;
}

/* =========================================================================
 * Phase 3: Hyperfast Decoding (Zero Recursive Hops Per Image)
 * ========================================================================= */

static int decode_channel_frame(const GSRVQConfig *cfg, const DCTContext *dct,
 const ChannelModel *m,
 ByteReader *r, uint32_t w, uint32_t h,
 float *out_plane) {
 int p = m->p, P = m->P;
 uint32_t gh = (h + (uint32_t)p - 1u) / (uint32_t)p;
 uint32_t gw = (w + (uint32_t)p - 1u) / (uint32_t)p;
 size_t N = (size_t)gh * gw;

 uint8_t hdr = 0;
 if (br_u8(r, &hdr) != 0) return GSRVQ_ERR_FORMAT;
 uint8_t num_stages = hdr & 0x0Fu;
 int has_final_spec = (hdr & 0x10u) != 0;
 if (num_stages > (uint8_t)m->t_star) return GSRVQ_ERR_FORMAT;

 float *x_hat = (float *)malloc(N * P * sizeof(float));
 uint8_t *mu_q = (uint8_t *)malloc(N);
 uint8_t *k_arr = (uint8_t *)malloc(N);
 uint32_t *A_idx = (uint32_t *)malloc(N * sizeof(uint32_t));
 uint32_t *B_idx = (uint32_t *)malloc(N * sizeof(uint32_t));
 float *what_buf = (float *)malloc(N * sizeof(float));
 if (!x_hat || !mu_q || !k_arr || !A_idx || !B_idx || !what_buf) {
 free(x_hat); free(mu_q); free(k_arr); free(A_idx); free(B_idx); free(what_buf);
 return GSRVQ_ERR_OOM;
 }

 if (br_read_packed(r, mu_q, N, cfg->q_mu) != 0) goto fmt_err;
 for (size_t i = 0; i < N; i++) {
 float mh = dequant_mu(mu_q[i], cfg->q_mu);
 float *xh = x_hat + i * P;
 for (int c = 0; c < P; c++) xh[c] = mh;
 }

 /* Stage 0: flat / motif / codebook 0 */
 if (br_read(r, k_arr, N) != 0) goto fmt_err;
 size_t n_B = 0;
 for (size_t i = 0; i < N; i++) {
 uint8_t k = k_arr[i];
 if (k == 0) continue;
 if (k <= (uint8_t)m->motif_count) {
 const float *mh = m->motif_hat + (size_t)(k - 1) * P;
 float *xh = x_hat + i * P;
 for (int c = 0; c < P; c++) xh[c] += mh[c];
 } else {
 B_idx[n_B++] = (uint32_t)i;
 }
 }

 size_t n_A = 0;
 if (num_stages >= 1) {
 if (n_B == 0) goto fmt_err;
 if (decode_logw_stream(cfg, m, 0, B_idx, n_B, gh, gw, r, what_buf) != 0) goto fmt_err;
 for (size_t a = 0; a < n_B; a++) {
 uint32_t pi = B_idx[a];
 int32_t cid = (int32_t)k_arr[pi] - m->motif_count - 1;
 if (cid < 0 || cid >= m->cb_k[0]) goto fmt_err;
 float what = what_buf[a];
 const float *ch = m->cb_hat[0] + (size_t)cid * P;
 float *xh = x_hat + (size_t)pi * P;
 for (int c = 0; c < P; c++) xh[c] += what * ch[c];
 }
 n_A = n_B;
 memcpy(A_idx, B_idx, n_A * sizeof(uint32_t));
 }

 /* Stages 1..num_stages-1 */
 for (uint8_t t = 1; t < num_stages; t++) {
 if (br_read(r, k_arr, n_A) != 0) goto fmt_err;
 size_t new_nB = 0;
 for (size_t pos = 0; pos < n_A; pos++) {
 if (k_arr[pos] != 0) B_idx[new_nB++] = A_idx[pos];
 }
 if (new_nB == 0) goto fmt_err;
 if (decode_logw_stream(cfg, m, (int)t, B_idx, new_nB, gh, gw, r, what_buf) != 0) goto fmt_err;
 size_t a_ptr = 0;
 for (size_t pos = 0; pos < n_A; pos++) {
 uint8_t k = k_arr[pos];
 if (k != 0) {
 int32_t cid = (int32_t)k - 1;
 if (cid < 0 || cid >= m->cb_k[t]) goto fmt_err;
 uint32_t pi = A_idx[pos];
 float what = what_buf[a_ptr++];
 const float *ch = m->cb_hat[t] + (size_t)cid * P;
 float *xh = x_hat + (size_t)pi * P;
 for (int c = 0; c < P; c++) xh[c] += what * ch[c];
 }
 }
 n_A = new_nB;
 memcpy(A_idx, B_idx, n_A * sizeof(uint32_t));
 }

 /* Post-T* Sub-Spectrum Dict + Inline Fallback */
 if (has_final_spec && num_stages == (uint8_t)m->t_star) {
 size_t mask_bytes = (n_A + 7u) / 8u;
 uint8_t *rmask = (uint8_t *)malloc(mask_bytes);
 uint32_t *F_idx = (uint32_t *)malloc(n_A * sizeof(uint32_t));
 if (!rmask || !F_idx) { free(rmask); free(F_idx); goto oom; }
 if (br_read(r, rmask, mask_bytes) != 0) { free(rmask); free(F_idx); goto fmt_err; }
 size_t n_F = 0;
 for (size_t pos = 0; pos < n_A; pos++) {
 if ((rmask[pos >> 3] >> (pos & 7u)) & 1u) F_idx[n_F++] = A_idx[pos];
 }
 free(rmask);
 if (n_F > 0) {
 float *recon_specs = (float *)calloc(n_F * P, sizeof(float));
 if (!recon_specs) { free(F_idx); goto oom; }
 for (int b = 0; b < m->num_bands; b++) {
 int bs = m->band_start[b], be = m->band_end[b], L = be - bs;
 int id_bytes = (m->spec_k[b] > 255) ? 2 : 1;
 uint8_t *ids8 = (m->spec_k[b] > 0 && id_bytes == 1) ? (uint8_t *)malloc(n_F) : NULL;
 uint16_t *ids16 = (m->spec_k[b] > 0 && id_bytes == 2) ? (uint16_t *)malloc(n_F * sizeof(uint16_t)) : NULL;
 if (m->spec_k[b] > 0) {
 if ((id_bytes == 1 && !ids8) || (id_bytes == 2 && !ids16)) {
 free(ids8); free(ids16); free(recon_specs); free(F_idx); goto oom;
 }
 int st = (id_bytes == 1) ? br_read(r, ids8, n_F) : br_read(r, ids16, n_F * sizeof(uint16_t));
 if (st != GSRVQ_OK) { free(ids8); free(ids16); free(recon_specs); free(F_idx); goto fmt_err; }
 }
 uint32_t n_fb = 0;
 if (br_u32(r, &n_fb) != 0 || n_fb > n_F) {
 free(ids8); free(ids16); free(recon_specs); free(F_idx); goto fmt_err;
 }
 int8_t *fb_tr = (n_fb > 0) ? (int8_t *)malloc((size_t)n_fb * L) : NULL;
 if (n_fb > 0 && (!fb_tr || br_read_i8_matrix(r, fb_tr, (size_t)n_fb * L) != GSRVQ_OK)) {
 free(fb_tr); free(ids8); free(ids16); free(recon_specs); free(F_idx); goto fmt_err;
 }
 size_t fb_ptr = 0;
 for (size_t f = 0; f < n_F; f++) {
 int32_t id = 0;
 if (m->spec_k[b] > 0) id = (id_bytes == 1) ? (int32_t)ids8[f] : (int32_t)ids16[f];
 float *rs = recon_specs + f * P;
 if (id > 0) {
 if (id > m->spec_k[b]) {
 free(fb_tr); free(ids8); free(ids16); free(recon_specs); free(F_idx); goto fmt_err;
 }
 const int8_t *sv = m->spec_q[b] + (size_t)(id - 1) * L;
 for (int j = 0; j < L; j++) rs[dct->zigzag[bs + j]] = (float)sv[j] * cfg->q_spec;
 } else {
 if (fb_ptr >= n_fb) {
 free(fb_tr); free(ids8); free(ids16); free(recon_specs); free(F_idx); goto fmt_err;
 }
 for (int j = 0; j < L; j++) {
 rs[dct->zigzag[bs + j]] = (float)fb_tr[(size_t)j * n_fb + fb_ptr] * cfg->q_spec;
 }
 fb_ptr++;
 }
 }
 free(fb_tr); free(ids8); free(ids16);
 }
 float idct_patch[256];
 for (size_t f = 0; f < n_F; f++) {
 idct2d_patch(dct, recon_specs + f * P, idct_patch);
 float *xh = x_hat + (size_t)F_idx[f] * P;
 for (int c = 0; c < P; c++) xh[c] += idct_patch[c];
 }
 free(recon_specs);
 }
 free(F_idx);
 }

 untile_patches(x_hat, gh, gw, p, out_plane, w, h);
 free(x_hat); free(mu_q); free(k_arr); free(A_idx); free(B_idx); free(what_buf);
 return GSRVQ_OK;

fmt_err:
 free(x_hat); free(mu_q); free(k_arr); free(A_idx); free(B_idx); free(what_buf);
 return GSRVQ_ERR_FORMAT;
oom:
 free(x_hat); free(mu_q); free(k_arr); free(A_idx); free(B_idx); free(what_buf);
 return GSRVQ_ERR_OOM;
}

/* =========================================================================
 * Full Image Frame Encode / Decode (Multi-Channel + Lossless RGB Tail)
 * ========================================================================= */

static int encode_full_image_frame(const GSRVQConfig *cfg, const DCTContext *dct,
 const ChannelModel models[GSRVQ_MAX_CHANNELS],
 const uint8_t *img, uint32_t w, uint32_t h,
 GSRVQStats *stats, ByteBuf *out_frame) {
 size_t npx = (size_t)w * h;
 int ch = cfg->channels;
 uint8_t flags = (uint8_t)(cfg->lossless_mode ? 1u : 0u);
 if (bb_write_u8(out_frame, flags) != 0) return GSRVQ_ERR_OOM;

 if (ch == 1) {
 float *y = (float *)malloc(npx * sizeof(float));
 float *ry = cfg->lossless_mode ? (float *)malloc(npx * sizeof(float)) : NULL;
 if (!y || (cfg->lossless_mode && !ry)) { free(y); free(ry); return GSRVQ_ERR_OOM; }
 for (size_t i = 0; i < npx; i++) y[i] = (float)img[i];
 int st = encode_channel_frame(cfg, dct, &models[0], y, w, h, 1, stats, out_frame, ry);
 if (st == GSRVQ_OK && cfg->lossless_mode) {
 uint8_t *err_z = (uint8_t *)malloc(npx);
 if (!err_z) st = GSRVQ_ERR_OOM;
 else {
 for (size_t i = 0; i < npx; i++) {
 uint8_t r8 = clamp_u8_f(ry[i]);
 err_z[i] = zigzag_encode_i8((int8_t)(img[i] - r8));
 }
 st = bb_write(out_frame, err_z, npx);
 free(err_z);
 }
 }
 free(y); free(ry);
 return st;
 }

 /* 3-channel RGB -> YCbCr */
 float *y = (float *)malloc(npx * sizeof(float));
 float *cb = (float *)malloc(npx * sizeof(float));
 float *cr = (float *)malloc(npx * sizeof(float));
 float *ry = cfg->lossless_mode ? (float *)malloc(npx * sizeof(float)) : NULL;
 float *rcb = cfg->lossless_mode ? (float *)malloc(npx * sizeof(float)) : NULL;
 float *rcr = cfg->lossless_mode ? (float *)malloc(npx * sizeof(float)) : NULL;
 if (!y || !cb || !cr || (cfg->lossless_mode && (!ry || !rcb || !rcr))) {
 free(y); free(cb); free(cr); free(ry); free(rcb); free(rcr);
 return GSRVQ_ERR_OOM;
 }
 gs_rvq_rgb_to_ycbcr(img, w, h, y, cb, cr);

 int st = encode_channel_frame(cfg, dct, &models[0], y, w, h, 1, stats, out_frame, ry);
 if (st == GSRVQ_OK) {
 if (cfg->chroma_420) {
 uint32_t cw = (w + 1u) / 2u, chh = (h + 1u) / 2u;
 size_t cnpx = (size_t)cw * chh;
 float *cb_ds = (float *)malloc(cnpx * sizeof(float));
 float *cr_ds = (float *)malloc(cnpx * sizeof(float));
 float *rcb_ds = cfg->lossless_mode ? (float *)malloc(cnpx * sizeof(float)) : NULL;
 float *rcr_ds = cfg->lossless_mode ? (float *)malloc(cnpx * sizeof(float)) : NULL;
 if (!cb_ds || !cr_ds || (cfg->lossless_mode && (!rcb_ds || !rcr_ds))) st = GSRVQ_ERR_OOM;
 else {
 downsample_420(cb, w, h, cb_ds, cw, chh);
 downsample_420(cr, w, h, cr_ds, cw, chh);
 st = encode_channel_frame(cfg, dct, &models[1], cb_ds, cw, chh, 0, NULL, out_frame, rcb_ds);
 if (st == GSRVQ_OK)
 st = encode_channel_frame(cfg, dct, &models[2], cr_ds, cw, chh, 0, NULL, out_frame, rcr_ds);
 if (st == GSRVQ_OK && cfg->lossless_mode) {
 upsample_420_bilinear(rcb_ds, cw, chh, rcb, w, h);
 upsample_420_bilinear(rcr_ds, cw, chh, rcr, w, h);
 }
 }
 free(cb_ds); free(cr_ds); free(rcb_ds); free(rcr_ds);
 } else {
 st = encode_channel_frame(cfg, dct, &models[1], cb, w, h, 0, NULL, out_frame, rcb);
 if (st == GSRVQ_OK)
 st = encode_channel_frame(cfg, dct, &models[2], cr, w, h, 0, NULL, out_frame, rcr);
 }
 }

 /* Exact planar zigzagged mod-256 RGB residual tail for 100% bit-exact lossless mode */
 if (st == GSRVQ_OK && cfg->lossless_mode) {
 uint8_t *recon_rgb = (uint8_t *)malloc(npx * 3);
 uint8_t *err_p = (uint8_t *)malloc(npx * 3);
 if (!recon_rgb || !err_p) st = GSRVQ_ERR_OOM;
 else {
 gs_rvq_ycbcr_to_rgb(ry, rcb, rcr, w, h, recon_rgb);
 for (size_t i = 0; i < npx; i++) {
 err_p[i] = zigzag_encode_i8((int8_t)(img[3 * i + 0] - recon_rgb[3 * i + 0]));
 err_p[npx + i] = zigzag_encode_i8((int8_t)(img[3 * i + 1] - recon_rgb[3 * i + 1]));
 err_p[2 * npx + i] = zigzag_encode_i8((int8_t)(img[3 * i + 2] - recon_rgb[3 * i + 2]));
 }
 st = bb_write(out_frame, err_p, npx * 3);
 }
 free(recon_rgb); free(err_p);
 }

 free(y); free(cb); free(cr); free(ry); free(rcb); free(rcr);
 return st;
}

static int decode_full_image_frame(const GSRVQConfig *cfg, const DCTContext *dct,
 const ChannelModel models[GSRVQ_MAX_CHANNELS],
 const uint8_t *frame_bytes, size_t frame_len,
 uint32_t w, uint32_t h, uint8_t *out_img) {
 ByteReader r = { frame_bytes, frame_len, 0 };
 uint8_t flags = 0;
 if (br_u8(&r, &flags) != 0) return GSRVQ_ERR_FORMAT;
 int has_lossless = (flags & 1u) != 0;
 size_t npx = (size_t)w * h;

 if (cfg->channels == 1) {
 float *y = (float *)malloc(npx * sizeof(float));
 if (!y) return GSRVQ_ERR_OOM;
 int st = decode_channel_frame(cfg, dct, &models[0], &r, w, h, y);
 if (st == GSRVQ_OK) {
 for (size_t i = 0; i < npx; i++) out_img[i] = clamp_u8_f(y[i]);
 if (has_lossless) {
 uint8_t *err_z = (uint8_t *)malloc(npx);
 if (!err_z) st = GSRVQ_ERR_OOM;
 else {
 st = br_read(&r, err_z, npx);
 if (st == GSRVQ_OK) {
 for (size_t i = 0; i < npx; i++)
 out_img[i] = (uint8_t)(out_img[i] + zigzag_decode_i8(err_z[i]));
 }
 free(err_z);
 }
 }
 }
 free(y);
 return st;
 }

 float *y = (float *)malloc(npx * sizeof(float));
 float *cb = (float *)malloc(npx * sizeof(float));
 float *cr = (float *)malloc(npx * sizeof(float));
 if (!y || !cb || !cr) { free(y); free(cb); free(cr); return GSRVQ_ERR_OOM; }

 int st = decode_channel_frame(cfg, dct, &models[0], &r, w, h, y);
 if (st == GSRVQ_OK) {
 if (cfg->chroma_420) {
 uint32_t cw = (w + 1u) / 2u, chh = (h + 1u) / 2u;
 size_t cnpx = (size_t)cw * chh;
 float *cb_ds = (float *)malloc(cnpx * sizeof(float));
 float *cr_ds = (float *)malloc(cnpx * sizeof(float));
 if (!cb_ds || !cr_ds) st = GSRVQ_ERR_OOM;
 else {
 st = decode_channel_frame(cfg, dct, &models[1], &r, cw, chh, cb_ds);
 if (st == GSRVQ_OK)
 st = decode_channel_frame(cfg, dct, &models[2], &r, cw, chh, cr_ds);
 if (st == GSRVQ_OK) {
 upsample_420_bilinear(cb_ds, cw, chh, cb, w, h);
 upsample_420_bilinear(cr_ds, cw, chh, cr, w, h);
 }
 }
 free(cb_ds); free(cr_ds);
 } else {
 st = decode_channel_frame(cfg, dct, &models[1], &r, w, h, cb);
 if (st == GSRVQ_OK)
 st = decode_channel_frame(cfg, dct, &models[2], &r, w, h, cr);
 }
 }
 if (st == GSRVQ_OK) {
 gs_rvq_ycbcr_to_rgb(y, cb, cr, w, h, out_img);
 if (has_lossless) {
 uint8_t *err_p = (uint8_t *)malloc(npx * 3);
 if (!err_p) st = GSRVQ_ERR_OOM;
 else {
 st = br_read(&r, err_p, npx * 3);
 if (st == GSRVQ_OK) {
 for (size_t i = 0; i < npx; i++) {
 out_img[3 * i + 0] = (uint8_t)(out_img[3 * i + 0] + zigzag_decode_i8(err_p[i]));
 out_img[3 * i + 1] = (uint8_t)(out_img[3 * i + 1] + zigzag_decode_i8(err_p[npx + i]));
 out_img[3 * i + 2] = (uint8_t)(out_img[3 * i + 2] + zigzag_decode_i8(err_p[2 * npx + i]));
 }
 }
 free(err_p);
 }
 }
 }
 free(y); free(cb); free(cr);
 return st;
}

/* =========================================================================
 * Archive Binary Format Header & Index Entry
 * ========================================================================= */

typedef struct ArchiveHeader {
 char magic[8];
 uint32_t version;
 uint32_t reserved;
 uint64_t num_images;
 uint64_t models_offset;
 uint64_t models_size;
 uint64_t dict_offset;
 uint64_t dict_size;
 uint64_t frames_offset;
 uint64_t index_offset;
 uint64_t file_size;
 GSRVQConfig cfg;
 GSRVQStats stats;
} ArchiveHeader;

typedef struct IndexEntry {
 uint64_t offset;
 uint32_t comp_bytes;
 uint32_t raw_bytes;
 uint32_t width;
 uint32_t height;
} IndexEntry;

/* =========================================================================
 * High-Level Writer / Encoder: Phase 1 + Phase 2 -> .gsrvq File
 * ========================================================================= */

int32_t gs_rvq_encode_archive(
 uint8_t **out_buf, size_t *out_len,
 const GSRVQConfig *cfg_in,
 const uint8_t *const *imgs,
 const uint32_t *widths,
 const uint32_t *heights,
 uint32_t num_images,
 uint32_t num_train_images,
 GSRVQStats *out_stats
) {
 if (!out_buf || !out_len) return GSRVQ_ERR_INVALID_ARG;
 *out_buf = NULL; *out_len = 0;
 if (!cfg_in || !imgs || !widths || !heights || num_images == 0)
 return GSRVQ_ERR_INVALID_ARG;
 GSRVQConfig cfg = *cfg_in;
 if (cfg.tau_stop_chroma <= 0.0f) cfg.tau_stop_chroma = cfg.tau_stop;
 int st = validate_config(&cfg);
 if (st != GSRVQ_OK) return st;

 uint64_t rng = (uint64_t)(cfg.seed ? cfg.seed : 42u);
 GSRVQStats stats;
 memset(&stats, 0, sizeof(stats));
 stats.num_images = num_images;
 stats.channels = cfg.channels;
 stats.t_star = cfg.t_star;
 stats.patch_size = cfg.patch_size;
 stats.lossless_mode = cfg.lossless_mode;
 stats.header_bytes = sizeof(ArchiveHeader);

 DCTContext dct;
 st = dct_init(&dct, cfg.patch_size);
 if (st != GSRVQ_OK) return st;

 /* Select training subset */
 uint32_t n_train = num_train_images;
 if (n_train == 0 || n_train > num_images) {
 n_train = (num_images < 64u) ? num_images : 64u;
 }
 uint32_t *train_idx = (uint32_t *)malloc((size_t)n_train * sizeof(uint32_t));
 if (!train_idx) { dct_free(&dct); return GSRVQ_ERR_OOM; }
 for (uint32_t i = 0; i < n_train; i++) {
 train_idx[i] = (uint32_t)(((uint64_t)i * num_images) / n_train);
 }

 double t0 = now_ms();

 /* Prepare sample channel planes */
 float *tr_planes[3] = {NULL};
 float **ch_planes[3] = {NULL};
 uint32_t *ch_ws[3] = {NULL};
 uint32_t *ch_hs[3] = {NULL};
 for (int c = 0; c < cfg.channels; c++) {
 ch_planes[c] = (float **)calloc(n_train, sizeof(float *));
 ch_ws[c] = (uint32_t *)calloc(n_train, sizeof(uint32_t));
 ch_hs[c] = (uint32_t *)calloc(n_train, sizeof(uint32_t));
 if (!ch_planes[c] || !ch_ws[c] || !ch_hs[c]) { st = GSRVQ_ERR_OOM; goto cleanup_tr; }
 }
 (void)tr_planes;

 for (uint32_t i = 0; i < n_train; i++) {
 uint32_t ii = train_idx[i];
 uint32_t w = widths[ii], h = heights[ii];
 if (w == 0 || h == 0) { st = GSRVQ_ERR_INVALID_ARG; goto cleanup_tr; }
 size_t npx = (size_t)w * h;
 if (cfg.channels == 1) {
 ch_planes[0][i] = (float *)malloc(npx * sizeof(float));
 if (!ch_planes[0][i]) { st = GSRVQ_ERR_OOM; goto cleanup_tr; }
 for (size_t k = 0; k < npx; k++) ch_planes[0][i][k] = (float)imgs[ii][k];
 ch_ws[0][i] = w; ch_hs[0][i] = h;
 } else {
 float *y = (float *)malloc(npx * sizeof(float));
 float *cb = (float *)malloc(npx * sizeof(float));
 float *cr = (float *)malloc(npx * sizeof(float));
 if (!y || !cb || !cr) { free(y); free(cb); free(cr); st = GSRVQ_ERR_OOM; goto cleanup_tr; }
 gs_rvq_rgb_to_ycbcr(imgs[ii], w, h, y, cb, cr);
 ch_planes[0][i] = y; ch_ws[0][i] = w; ch_hs[0][i] = h;
 if (cfg.chroma_420) {
 uint32_t cw = (w + 1u) / 2u, chh = (h + 1u) / 2u;
 ch_planes[1][i] = (float *)malloc((size_t)cw * chh * sizeof(float));
 ch_planes[2][i] = (float *)malloc((size_t)cw * chh * sizeof(float));
 if (!ch_planes[1][i] || !ch_planes[2][i]) { free(cb); free(cr); st = GSRVQ_ERR_OOM; goto cleanup_tr; }
 downsample_420(cb, w, h, ch_planes[1][i], cw, chh);
 downsample_420(cr, w, h, ch_planes[2][i], cw, chh);
 free(cb); free(cr);
 ch_ws[1][i] = cw; ch_hs[1][i] = chh;
 ch_ws[2][i] = cw; ch_hs[2][i] = chh;
 } else {
 ch_planes[1][i] = cb; ch_ws[1][i] = w; ch_hs[1][i] = h;
 ch_planes[2][i] = cr; ch_ws[2][i] = w; ch_hs[2][i] = h;
 }
 }
 }

 ChannelModel models[GSRVQ_MAX_CHANNELS];
 memset(models, 0, sizeof(models));
 for (int c = 0; c < cfg.channels; c++) {
 float ts = (c == 0) ? cfg.tau_stop : cfg.tau_stop_chroma;
 st = train_channel_model(&cfg, &dct, ts, ch_planes[c], ch_ws[c], ch_hs[c], n_train, &rng, &models[c]);
 if (st != GSRVQ_OK) goto cleanup_tr;
 stats.motif_count[c] = models[c].motif_count;
 for (int t = 0; t < cfg.t_star; t++) stats.codebook_k[c][t] = models[c].cb_k[t];
 for (int b = 0; b < models[c].num_bands; b++) stats.spec_dict_k[c][b] = models[c].spec_k[b];
 stats.dict_accepted_levels[c] = models[c].max_accepted_r;
 stats.table_raw_bytes[c] = models[c].table_raw_zstd;
 stats.table_saved_bytes[c] = (models[c].table_raw_zstd > models[c].table_comp_zstd)
 ? (models[c].table_raw_zstd - models[c].table_comp_zstd) : 0;
 }

 /* Free sample planes before dict training */
 for (int c = 0; c < cfg.channels; c++) {
 if (ch_planes[c]) {
 for (uint32_t i = 0; i < n_train; i++) free(ch_planes[c][i]);
 free(ch_planes[c]); ch_planes[c] = NULL;
 }
 free(ch_ws[c]); ch_ws[c] = NULL;
 free(ch_hs[c]); ch_hs[c] = NULL;
 }

 /* Train ONE shared Zstd dictionary over sample uncompressed frames */
 uint8_t *zstd_dict = NULL;
 size_t zstd_dict_len = 0;
 if (cfg.zstd_dict_bytes > 0 && n_train >= 5) {
 size_t *s_sizes = (size_t *)calloc(n_train, sizeof(size_t));
 ByteBuf sample_concat = {0};
 if (s_sizes) {
 int ok = 1;
 for (uint32_t i = 0; i < n_train; i++) {
 uint32_t ii = train_idx[i];
 ByteBuf fr = {0};
 if (encode_full_image_frame(&cfg, &dct, models, imgs[ii], widths[ii], heights[ii], NULL, &fr) != GSRVQ_OK) {
 bb_free(&fr); ok = 0; break;
 }
 if (bb_write(&sample_concat, fr.data, fr.len) != GSRVQ_OK) {
 bb_free(&fr); ok = 0; break;
 }
 s_sizes[i] = fr.len;
 bb_free(&fr);
 /* Cap sample buffer to ~16 MB so dict training stays fast */
 if (sample_concat.len >= 16u * 1024u * 1024u) {
 n_train = i + 1;
 break;
 }
 }
 if (ok && sample_concat.len >= 2048u && n_train >= 5) {
 size_t target = (size_t)cfg.zstd_dict_bytes;
 if (target > sample_concat.len / 2u) target = sample_concat.len / 2u;
 if (target >= 256u) {
 zstd_dict = (uint8_t *)malloc(target);
 if (zstd_dict) {
 size_t dsz = ZDICT_trainFromBuffer(zstd_dict, target,
 sample_concat.data, s_sizes, n_train);
 if (!ZDICT_isError(dsz) && dsz > 0) zstd_dict_len = dsz;
 else { free(zstd_dict); zstd_dict = NULL; }
 }
 }
 }
 bb_free(&sample_concat);
 free(s_sizes);
 }
 }
 stats.train_ms = now_ms() - t0;

 /* Serialize models (Zstd-compressed inside models section) */
 ByteBuf models_raw = {0};
 for (int c = 0; c < cfg.channels; c++) {
 st = serialize_channel_model(&models[c], &models_raw, &stats.table_sparse_blocks, &stats.table_dense_blocks);
 if (st != GSRVQ_OK) { bb_free(&models_raw); free(zstd_dict); goto cleanup_models; }
 }
 size_t mb = ZSTD_compressBound(models_raw.len);
 uint8_t *models_comp = (uint8_t *)malloc(mb + 8);
 if (!models_comp) { bb_free(&models_raw); free(zstd_dict); st = GSRVQ_ERR_OOM; goto cleanup_models; }
 uint64_t models_uncomp_len = (uint64_t)models_raw.len;
 memcpy(models_comp, &models_uncomp_len, 8);
 size_t m_csz = ZSTD_compress(models_comp + 8, mb, models_raw.data, models_raw.len, cfg.zstd_level);
 bb_free(&models_raw);
 if (ZSTD_isError(m_csz)) { free(models_comp); free(zstd_dict); st = GSRVQ_ERR_ZSTD; goto cleanup_models; }
 size_t models_total_len = m_csz + 8;

 /* Open archive file and stream Zstd-compressed image frames */
 ByteBuf out = {0};

 ArchiveHeader hdr;
 memset(&hdr, 0, sizeof(hdr));
 if (bb_write(&out, &hdr, sizeof(hdr)) != 0) {
 bb_free(&out); free(models_comp); free(zstd_dict); st = GSRVQ_ERR_IO; goto cleanup_models;
 }

 uint64_t models_offset = sizeof(hdr);
 if (bb_write(&out, models_comp, models_total_len) != 0) {
 bb_free(&out); free(models_comp); free(zstd_dict); st = GSRVQ_ERR_IO; goto cleanup_models;
 }
 free(models_comp);

 uint64_t dict_offset = models_offset + models_total_len;
 if (zstd_dict_len > 0) {
 if (bb_write(&out, zstd_dict, zstd_dict_len) != 0) {
 bb_free(&out); free(zstd_dict); st = GSRVQ_ERR_IO; goto cleanup_models;
 }
 }

 uint64_t frames_offset = dict_offset + zstd_dict_len;
 uint64_t cur_offset = frames_offset;

 IndexEntry *index = (IndexEntry *)calloc(num_images, sizeof(IndexEntry));
 ZSTD_CCtx *cctx = ZSTD_createCCtx();
 ZSTD_CDict *cdict = (zstd_dict_len > 0) ? ZSTD_createCDict(zstd_dict, zstd_dict_len, cfg.zstd_level) : NULL;
 if (!index || !cctx) {
 if (cdict) ZSTD_freeCDict(cdict);
 if (cctx) ZSTD_freeCCtx(cctx);
 free(index); bb_free(&out); free(zstd_dict); st = GSRVQ_ERR_OOM; goto cleanup_models;
 }

 double t_enc0 = now_ms();
 uint8_t *comp_buf = NULL;
 size_t comp_cap = 0;

 for (uint32_t i = 0; i < num_images; i++) {
 uint32_t w = widths[i], h = heights[i];
 ByteBuf fr = {0};
 st = encode_full_image_frame(&cfg, &dct, models, imgs[i], w, h, &stats, &fr);
 if (st != GSRVQ_OK) { bb_free(&fr); break; }

 size_t need = ZSTD_compressBound(fr.len);
 if (need > comp_cap) {
 uint8_t *nc = (uint8_t *)realloc(comp_buf, need);
 if (!nc) { bb_free(&fr); st = GSRVQ_ERR_OOM; break; }
 comp_buf = nc;
 comp_cap = need;
 }
 size_t csz;
 if (cdict) csz = ZSTD_compress_usingCDict(cctx, comp_buf, comp_cap, fr.data, fr.len, cdict);
 else csz = ZSTD_compressCCtx(cctx, comp_buf, comp_cap, fr.data, fr.len, cfg.zstd_level);

 if (ZSTD_isError(csz)) { bb_free(&fr); st = GSRVQ_ERR_ZSTD; break; }
 if (bb_write(&out, comp_buf, csz) != 0) { bb_free(&fr); st = GSRVQ_ERR_IO; break; }

 index[i].offset = cur_offset;
 index[i].comp_bytes = (uint32_t)csz;
 index[i].raw_bytes = (uint32_t)fr.len;
 index[i].width = w;
 index[i].height = h;
 cur_offset += csz;

 stats.total_pixels += (uint64_t)w * h * (uint64_t)cfg.channels;
 stats.raw_bytes += (uint64_t)w * h * (uint64_t)cfg.channels;
 stats.raw_frame_bytes += (uint64_t)fr.len;
 stats.frame_bytes += (uint64_t)csz;
 bb_free(&fr);
 }

 stats.encode_ms = now_ms() - t_enc0;
 free(comp_buf);
 if (cdict) ZSTD_freeCDict(cdict);
 ZSTD_freeCCtx(cctx);
 free(zstd_dict);

 if (st == GSRVQ_OK) {
 uint64_t index_offset = cur_offset;
 size_t idx_bytes = (size_t)num_images * sizeof(IndexEntry);
 if (bb_write(&out, index, idx_bytes) != 0) st = GSRVQ_ERR_IO;
 else {
 uint64_t file_size = index_offset + idx_bytes;
 stats.model_bytes = models_total_len;
 stats.zstd_dict_bytes = zstd_dict_len;
 stats.index_bytes = idx_bytes;
 stats.file_bytes = file_size;

 memcpy(hdr.magic, GSRVQ_MAGIC, 8);
 hdr.version = GSRVQ_FILE_VERSION;
 hdr.num_images = num_images;
 hdr.models_offset = models_offset;
 hdr.models_size = models_total_len;
 hdr.dict_offset = dict_offset;
 hdr.dict_size = zstd_dict_len;
 hdr.frames_offset = frames_offset;
 hdr.index_offset = index_offset;
 hdr.file_size = file_size;
 hdr.cfg = cfg;
 hdr.stats = stats;

 memcpy(out.data, &hdr, sizeof(hdr));
 }
 }

 free(index);
 if (st == GSRVQ_OK) { *out_buf = out.data; *out_len = out.len; }
 else bb_free(&out);
 if (st == GSRVQ_OK && out_stats) *out_stats = stats;

cleanup_models:
 for (int c = 0; c < cfg.channels; c++) channel_model_free(&models[c]);
cleanup_tr:
 for (int c = 0; c < cfg.channels; c++) {
 if (ch_planes[c]) {
 for (uint32_t i = 0; i < n_train; i++) free(ch_planes[c][i]);
 free(ch_planes[c]);
 }
 free(ch_ws[c]);
 free(ch_hs[c]);
 }
 free(train_idx);
 dct_free(&dct);
 return st;
}

/* =========================================================================
 * Reader / Dataset Handle (mmap + Once-At-Startup Table Expansion)
 * ========================================================================= */

struct GSRVQDataset {
 ArchiveHeader hdr;
 DCTContext dct;
 ChannelModel models[GSRVQ_MAX_CHANNELS];
 IndexEntry *index;

 uint8_t *zstd_dict;
 ZSTD_DDict *ddict;
 ZSTD_DCtx *dctx;

 const uint8_t *map_ptr; /* the caller's buffer, kept alive until close */
 size_t map_len;
};

static int in_range(uint64_t off, uint64_t n, uint64_t total) { return off <= total && n <= total - off; }

int32_t gs_rvq_dataset_open_memory(const uint8_t *buf, size_t len, GSRVQDataset **out_ds) {
 if (!buf || !out_ds) return GSRVQ_ERR_INVALID_ARG;
 *out_ds = NULL;

 GSRVQDataset *ds = (GSRVQDataset *)calloc(1, sizeof(*ds));
 if (!ds) return GSRVQ_ERR_OOM;
 ds->map_ptr = buf;
 ds->map_len = len;
 int st = GSRVQ_OK;
 if (len >= sizeof(ArchiveHeader)) memcpy(&ds->hdr, buf, sizeof(ArchiveHeader));
 if (len < sizeof(ArchiveHeader) || memcmp(ds->hdr.magic, GSRVQ_MAGIC, 8) != 0 ||
 ds->hdr.version != GSRVQ_FILE_VERSION || ds->hdr.file_size > len ||
 ds->hdr.cfg.channels < 1 || ds->hdr.cfg.channels > 3 ||
 (ds->hdr.cfg.patch_size != 4 && ds->hdr.cfg.patch_size != 8 && ds->hdr.cfg.patch_size != 16) ||
 ds->hdr.models_size < 8 || !in_range(ds->hdr.models_offset, ds->hdr.models_size, len) ||
 !in_range(ds->hdr.dict_offset, ds->hdr.dict_size, len) ||
 ds->hdr.num_images > len / sizeof(IndexEntry) ||
 !in_range(ds->hdr.index_offset, ds->hdr.num_images * sizeof(IndexEntry), len)) {
 gs_rvq_dataset_close(ds);
 return GSRVQ_ERR_FORMAT;
 }

 if (validate_config(&ds->hdr.cfg) != GSRVQ_OK) { gs_rvq_dataset_close(ds); return GSRVQ_ERR_FORMAT; }

 st = dct_init(&ds->dct, ds->hdr.cfg.patch_size);
 if (st != GSRVQ_OK) { gs_rvq_dataset_close(ds); return st; }

 /* Load & decompress models section, expanding r-level tables ONCE */
 const uint8_t *mptr = ds->map_ptr + ds->hdr.models_offset;
 uint64_t m_raw_sz = 0;
 memcpy(&m_raw_sz, mptr, 8);
 if (m_raw_sz == 0 || m_raw_sz > GSRVQ_MAX_MODEL_BYTES) { gs_rvq_dataset_close(ds); return GSRVQ_ERR_FORMAT; }
 uint8_t *mraw = (uint8_t *)malloc((size_t)m_raw_sz);
 if (!mraw) { gs_rvq_dataset_close(ds); return GSRVQ_ERR_OOM; }
 size_t dsz = ZSTD_decompress(mraw, (size_t)m_raw_sz, mptr + 8, (size_t)ds->hdr.models_size - 8);
 if (ZSTD_isError(dsz) || dsz != (size_t)m_raw_sz) {
 free(mraw); gs_rvq_dataset_close(ds); return GSRVQ_ERR_ZSTD;
 }

 ByteReader mr = { mraw, dsz, 0 };
 for (int c = 0; c < ds->hdr.cfg.channels; c++) {
 st = deserialize_channel_model(&mr, &ds->models[c], 0);
 if (st == GSRVQ_OK && ds->models[c].p != ds->hdr.cfg.patch_size) st = GSRVQ_ERR_FORMAT;
 if (st != GSRVQ_OK) { free(mraw); gs_rvq_dataset_close(ds); return st; }
 }
 free(mraw);

 /* Load Zstd dict */
 if (ds->hdr.dict_size > 0) {
 ds->zstd_dict = (uint8_t *)malloc((size_t)ds->hdr.dict_size);
 if (!ds->zstd_dict) { gs_rvq_dataset_close(ds); return GSRVQ_ERR_OOM; }
 memcpy(ds->zstd_dict, ds->map_ptr + ds->hdr.dict_offset, (size_t)ds->hdr.dict_size);
 ds->ddict = ZSTD_createDDict(ds->zstd_dict, (size_t)ds->hdr.dict_size);
 if (!ds->ddict) { gs_rvq_dataset_close(ds); return GSRVQ_ERR_ZSTD; }
 }
 ds->dctx = ZSTD_createDCtx();
 if (!ds->dctx) { gs_rvq_dataset_close(ds); return GSRVQ_ERR_OOM; }

 /* Load offset index table */
 size_t idx_bytes = (size_t)ds->hdr.num_images * sizeof(IndexEntry);
 ds->index = (IndexEntry *)malloc(idx_bytes ? idx_bytes : 1);
 if (!ds->index) { gs_rvq_dataset_close(ds); return GSRVQ_ERR_OOM; }
 if (idx_bytes) memcpy(ds->index, ds->map_ptr + ds->hdr.index_offset, idx_bytes);

 *out_ds = ds;
 return GSRVQ_OK;
}

void gs_rvq_dataset_close(GSRVQDataset *ds) {
 if (!ds) return;
 for (int c = 0; c < GSRVQ_MAX_CHANNELS; c++) channel_model_free(&ds->models[c]);
 dct_free(&ds->dct);
 free(ds->index);
 if (ds->ddict) ZSTD_freeDDict(ds->ddict);
 if (ds->dctx) ZSTD_freeDCtx(ds->dctx);
 free(ds->zstd_dict);
 free(ds);
}

uint64_t gs_rvq_dataset_num_images(const GSRVQDataset *ds) {
 return ds ? ds->hdr.num_images : 0;
}

int32_t gs_rvq_dataset_get_info(const GSRVQDataset *ds, uint64_t idx, GSRVQImageInfo *out_info) {
 if (!ds || !out_info || idx >= ds->hdr.num_images) return GSRVQ_ERR_INVALID_ARG;
 const IndexEntry *ie = &ds->index[idx];
 out_info->width = ie->width;
 out_info->height = ie->height;
 out_info->channels = (uint32_t)ds->hdr.cfg.channels;
 out_info->comp_bytes = ie->comp_bytes;
 out_info->raw_frame_bytes = ie->raw_bytes;
 out_info->file_offset = ie->offset;
 return GSRVQ_OK;
}

int32_t gs_rvq_dataset_get_stats(const GSRVQDataset *ds, GSRVQStats *out_stats) {
 if (!ds || !out_stats) return GSRVQ_ERR_INVALID_ARG;
 *out_stats = ds->hdr.stats;
 return GSRVQ_OK;
}

int32_t gs_rvq_dataset_get_config(const GSRVQDataset *ds, GSRVQConfig *out_cfg) {
 if (!ds || !out_cfg) return GSRVQ_ERR_INVALID_ARG;
 *out_cfg = ds->hdr.cfg;
 return GSRVQ_OK;
}

int32_t gs_rvq_dataset_get_table_sparse(const GSRVQDataset *ds, int32_t channel,
                                        int32_t table_kind, int32_t stage_or_band,
                                        GSRVQSparseIndex *out_idx) {
    if (!ds || !out_idx || channel < 0 || channel >= ds->hdr.cfg.channels)
        return GSRVQ_ERR_INVALID_ARG;
    const ChannelModel *m = &ds->models[channel];
    const int8_t *tbl = NULL;
    uint64_t rows = 0, cols = 0;

    if (table_kind == GSRVQ_TABLE_MOTIF) {
        if (m->motif_count <= 0 || !m->motif_q) return GSRVQ_ERR_INVALID_ARG;
        tbl = m->motif_q; rows = (uint64_t)m->motif_count; cols = (uint64_t)m->P;
    } else if (table_kind == GSRVQ_TABLE_CODEBOOK) {
        if (stage_or_band < 0 || stage_or_band >= m->t_star || m->cb_k[stage_or_band] <= 0)
            return GSRVQ_ERR_INVALID_ARG;
        tbl = m->cb_q[stage_or_band];
        rows = (uint64_t)m->cb_k[stage_or_band];
        cols = (uint64_t)m->P;
    } else if (table_kind == GSRVQ_TABLE_SPECDICT) {
        if (stage_or_band < 0 || stage_or_band >= m->num_bands || m->spec_k[stage_or_band] <= 0)
            return GSRVQ_ERR_INVALID_ARG;
        tbl = m->spec_q[stage_or_band];
        rows = (uint64_t)m->spec_k[stage_or_band];
        cols = (uint64_t)(m->band_end[stage_or_band] - m->band_start[stage_or_band]);
    } else {
        return GSRVQ_ERR_INVALID_ARG;
    }

    uint8_t *sp = NULL;
    size_t sp_len = 0;
    int32_t st = gs_rvq_sparse_encode_i8(tbl, rows * cols, &sp, &sp_len);
    if (st != GSRVQ_OK) return st;
    st = gs_rvq_sparse_index_from_bytes(sp, sp_len, rows, cols, out_idx);
    free(sp);
    return st;
}


int32_t gs_rvq_dataset_read_image(const GSRVQDataset *ds, uint64_t idx,
 uint8_t *out_buf, size_t out_buf_bytes) {
 if (!ds || !out_buf || idx >= ds->hdr.num_images) return GSRVQ_ERR_INVALID_ARG;
 const IndexEntry *ie = &ds->index[idx];
 if (ie->width == 0 || ie->height == 0 || (uint64_t)ie->width * ie->height > GSRVQ_MAX_PIXELS) return GSRVQ_ERR_FORMAT;
 size_t need_out = (size_t)ie->width * ie->height * (size_t)ds->hdr.cfg.channels;
 if (out_buf_bytes < need_out) return GSRVQ_ERR_INVALID_ARG;

 if (!in_range(ie->offset, ie->comp_bytes, ds->map_len) || ie->raw_bytes == 0 || ie->raw_bytes > GSRVQ_MAX_FRAME_BYTES)
 return GSRVQ_ERR_FORMAT;
 const uint8_t *cptr = ds->map_ptr + ie->offset;

 uint8_t *raw = (uint8_t *)malloc(ie->raw_bytes);
 if (!raw) { return GSRVQ_ERR_OOM; }
 size_t dsz;
 if (ds->ddict)
 dsz = ZSTD_decompress_usingDDict(ds->dctx, raw, ie->raw_bytes, cptr, ie->comp_bytes, ds->ddict);
 else
 dsz = ZSTD_decompressDCtx(ds->dctx, raw, ie->raw_bytes, cptr, ie->comp_bytes);
 if (ZSTD_isError(dsz) || dsz != ie->raw_bytes) { free(raw); return GSRVQ_ERR_ZSTD; }

 int st = decode_full_image_frame(&ds->hdr.cfg, &ds->dct, ds->models,
 raw, ie->raw_bytes, ie->width, ie->height, out_buf);
 free(raw);
 return st;
}

int32_t gs_rvq_dataset_read_batch(const GSRVQDataset *ds, const uint64_t *indices,
 uint32_t count, uint8_t *const *out_bufs,
 const size_t *out_buf_bytes) {
 if (!ds || (!indices && count > 0) || (!out_bufs && count > 0) || (!out_buf_bytes && count > 0))
 return GSRVQ_ERR_INVALID_ARG;
 for (uint32_t i = 0; i < count; i++) {
 int st = gs_rvq_dataset_read_image(ds, indices[i], out_bufs[i], out_buf_bytes[i]);
 if (st != GSRVQ_OK) return st;
 }
 return GSRVQ_OK;
}

/* =========================================================================
 * Metrics (MSE, PSNR, MAE, Exact Mismatches)
 * ========================================================================= */

int32_t gs_rvq_compute_metrics(const uint8_t *orig, const uint8_t *recon,
 size_t num_samples, GSRVQMetrics *out_metrics) {
 if (!orig || !recon || !out_metrics || num_samples == 0) return GSRVQ_ERR_INVALID_ARG;
 double sse = 0.0, sae = 0.0;
 uint64_t max_e = 0, mm = 0;
 for (size_t i = 0; i < num_samples; i++) {
 int32_t d = (int32_t)orig[i] - (int32_t)recon[i];
 uint64_t ad = (uint64_t)(d < 0 ? -d : d);
 if (ad > 0) mm++;
 if (ad > max_e) max_e = ad;
 sse += (double)ad * (double)ad;
 sae += (double)ad;
 }
 double mse = sse / (double)num_samples;
 out_metrics->mse = mse;
 out_metrics->mae = sae / (double)num_samples;
 out_metrics->psnr_db = (mse == 0.0) ? INFINITY : (10.0 * log10((255.0 * 255.0) / mse));
 out_metrics->max_abs_err = max_e;
 out_metrics->mismatched_samples = mm;
 out_metrics->total_samples = (uint64_t)num_samples;
 return GSRVQ_OK;
}

/* =========================================================================
 * Phase 4: Offline RDC Parameter Tuner (in C)
 * ========================================================================= */

/* =========================================================================
 * Pure-C Standalone PNM (PPM/PGM) Reader / Exporter / Directory Converter
 * ========================================================================= */

