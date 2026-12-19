/*
 * gs_rvq_t.h — GS-RVQ-T: Complete C11 Backend for Efficient Tensor, Matrix,
 *              and Vector Storage & Cache-Hot Fetching.
 *
 * Architecture:
 *   - Slim 128-byte explicit Little-Endian header + CRC32C + header-first
 *     (N+1) u32/u64 offset table (4-8 B/super-block) + lazy EOF stats tail.
 *   - Tiny L1-pinned atomic codebook (ternary bitmasks, INT8, or FP16) +
 *     capped depth-2 intermediate arena (frequency-sorted M_hot slab in L2/L3,
 *     1-level cold recipes over L1 atoms) with factored outer magnitude + sign.
 *   - Closed-loop Gain-Shape RVQ stages in raw value space (zero drift).
 *   - Disjoint canonical value-indexed sparse codec (.gsrvqsp-T): implicit 0,
 *     inline +-1..+-121, +Inf, -Inf, qNaN, -0.0, ext_i8/i32/i64/f32/f64,
 *     exact raw NaN/f16/bf16 tags, ULEB128 gap lists, strict bounds checks.
 *   - Pre-stripped non-finite & extreme-outlier exception lane (finite math!).
 *   - Bit-exact lossless engine using wrapping mod-2^W integer deltas and
 *     order-preserving IEEE-754 float bijection (preserving -0.0, +-Inf, all NaNs).
 *   - Adaptive per-super-block routing: RAW_SHUFFLE, GROUP_QUANT, PALETTE,
 *     SPARSE, HIER_DICT, DIRECT_LL.
 *   - Optional 2D DCT-II spectrum tail (exact-first S_exact -> filtered S_sub)
 *     for spatial grids (is_spatial_grid == 1).
 *   - Cost-gated r-level shared-table cascade (re-expanded once at reader open).
 *   - Auto-gated shared Zstd dictionary (ZDICT_trainFromBuffer).
 *   - Ordered sequence modes: DPCM_K1 (closed-loop GOP keyframes + SKIP) and
 *     orthogonal 1D Haar GOP (HAAR_GOP).
 *   - Zero-materialization MatVec (y = W x) directly over HIER_DICT slabs.
 *
 * Only external dependency: libzstd (+ libm).
 */
#ifndef GS_RVQ_T_H
#define GS_RVQ_T_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GSRVT_ABI_VERSION   1
#define GSRVT_FILE_VERSION  1
#define GSRVT_MAX_RANK      8
#define GSRVT_MAX_STAGES    4
#define GSRVT_MAX_DICT_R    3
#define GSRVT_MAGIC         "GSRVT001"
#define GSRVT_SP_MAGIC      "GSP00001"

/* Error codes */
typedef enum {
    GSRVT_OK              =  0,
    GSRVT_ERR_ARG         = -1,
    GSRVT_ERR_IO          = -2,
    GSRVT_ERR_MEM         = -3,
    GSRVT_ERR_FORMAT      = -4,
    GSRVT_ERR_CORRUPT     = -5,
    GSRVT_ERR_ZSTD        = -6,
    GSRVT_ERR_BOUNDS      = -7,
    GSRVT_ERR_OVERFLOW    = -8,
    GSRVT_ERR_UNSUPPORTED = -9
} GSRVTError;

/* Element data types */
typedef enum {
    GSRVT_DTYPE_F16  = 0,
    GSRVT_DTYPE_BF16 = 1,
    GSRVT_DTYPE_F32  = 2,
    GSRVT_DTYPE_F64  = 3,
    GSRVT_DTYPE_I8   = 4,
    GSRVT_DTYPE_I16  = 5,
    GSRVT_DTYPE_I32  = 6,
    GSRVT_DTYPE_I64  = 7,
    GSRVT_DTYPE_U8   = 8,
    GSRVT_DTYPE_U16  = 9,
    GSRVT_DTYPE_U32  = 10,
    GSRVT_DTYPE_U64  = 11
} GSRVTDType;

/* Atomic codebook storage format */
typedef enum {
    GSRVT_ATOM_TERNARY_MASK = 0,
    GSRVT_ATOM_INT8         = 1,
    GSRVT_ATOM_FP16         = 2
} GSRVTAtomFmt;

/* Padding mode for partial boundary tiles */
typedef enum {
    GSRVT_PAD_ZERO      = 0,
    GSRVT_PAD_TILE_MEAN = 1
} GSRVTPadMode;

/* Super-block encoding modes */
typedef enum {
    GSRVT_MODE_AUTO        = 0,
    GSRVT_MODE_RAW_SHUFFLE = 1,
    GSRVT_MODE_GROUP_QUANT = 2,
    GSRVT_MODE_PALETTE     = 3,
    GSRVT_MODE_SPARSE      = 4,
    GSRVT_MODE_HIER_DICT   = 5,
    GSRVT_MODE_DIRECT_LL   = 6,
    GSRVT_MODE_SEQ_SKIP    = 7
} GSRVTMode;

/* Ordered sequence coding modes */
typedef enum {
    GSRVT_SEQ_NONE     = 0,
    GSRVT_SEQ_DPCM_K1  = 1,
    GSRVT_SEQ_HAAR_GOP = 2
} GSRVTSeqMode;

/* Header flag bits */
#define GSRVT_FLAG_HAS_ZDICT       (1u << 0)
#define GSRVT_FLAG_U32_OFFSETS     (1u << 1)
#define GSRVT_FLAG_HAS_MODELS      (1u << 2)
#define GSRVT_FLAG_HAS_EXC_ANY     (1u << 3)
#define GSRVT_FLAG_LOSSLESS        (1u << 4)
#define GSRVT_FLAG_SIGN_CANON      (1u << 5)
#define GSRVT_FLAG_DC_REMOVAL      (1u << 6)
#define GSRVT_FLAG_SPATIAL_GRID    (1u << 7)
#define GSRVT_FLAG_HAS_STATS_TAIL  (1u << 8)
#define GSRVT_FLAG_HAS_KEYFRAMES   (1u << 9)
#define GSRVT_FLAG_SEQ_SHIFT       10
#define GSRVT_FLAG_SEQ_MASK        (3u << GSRVT_FLAG_SEQ_SHIFT)

/* Disjoint canonical value-indexed sparse tag space (0..255) */
typedef enum {
    GSRVT_SP_ZERO     = 0,   /* implicit +0.0 / 0 (omitted) */
    GSRVT_SP_POS1     = 1,   /* +1.0 / +1 */
    GSRVT_SP_NEG1     = 2,   /* -1.0 / -1 */
    GSRVT_SP_POS_INF  = 3,   /* +Inf */
    GSRVT_SP_NEG_INF  = 4,   /* -Inf */
    GSRVT_SP_NAN      = 5,   /* canonical quiet NaN */
    /* 6..245: inline signed integers: +2..+121 (even: 6+2*(k-2)), -2..-121 (odd: 7+2*(|k|-2)) */
    GSRVT_SP_NEG0     = 246, /* -0.0 (lossless float mode) */
    GSRVT_SP_EXT_I8   = 247, /* + 1B int8 */
    GSRVT_SP_EXT_I32  = 248, /* + 4B LE int32 */
    GSRVT_SP_EXT_I64  = 249, /* + 8B LE int64 */
    GSRVT_SP_EXT_F32  = 250, /* + 4B LE finite float32 */
    GSRVT_SP_EXT_F64  = 251, /* + 8B LE finite float64 */
    GSRVT_SP_RAW_F32  = 252, /* + 4B LE exact IEEE-754 bits (non-canonical NaN payload) */
    GSRVT_SP_RAW_F64  = 253, /* + 8B LE exact IEEE-754 bits (non-canonical NaN payload) */
    GSRVT_SP_RAW_U16  = 254, /* + 2B LE exact 16-bit raw pattern (f16/bf16/u16) */
    GSRVT_SP_RESERVED = 255
} GSRVTSparseTag;

/* Fixed 128-byte archive header (explicitly serialized Little-Endian on disk) */
typedef struct {
    char     magic[8];          /* "GSRVT001" */
    uint16_t version;           /* GSRVT_FILE_VERSION */
    uint8_t  dtype;             /* GSRVTDType */
    uint8_t  rank;              /* 1..GSRVT_MAX_RANK */
    uint32_t flags;             /* GSRVT_FLAG_* */
    uint32_t num_super_blocks;  /* total super-blocks across tensor or sequence */
    uint32_t super_block_tiles; /* max tiles per super-block */
    uint32_t tile_elems;        /* P = prod(tile[0..rank-1]) */
    uint32_t num_keyframes;     /* >0 for sequence modes */
    uint32_t header_crc32c;     /* CRC32C of header bytes with this field zeroed */
    uint8_t  atom_fmt;          /* GSRVTAtomFmt */
    uint8_t  pad_mode;          /* GSRVTPadMode */
    uint16_t reserved_u16;
    uint64_t index_off;         /* shape/tile metadata + (N+1) offset table + keyframes */
    uint64_t models_off;        /* shared Zstd-compressed models (0 if none) */
    uint64_t zdict_off;         /* optional Zstd dict (0 if none) */
    uint64_t data_off;          /* super-block payloads */
    uint64_t stats_off;         /* optional Zstd-compressed stats tail at EOF */
    uint64_t file_size;         /* total archive file size */
    uint32_t models_len;
    uint32_t zdict_len;
    uint32_t stats_len;
    uint32_t seq_len;           /* number of sequence steps (1 for static tensor) */
    uint8_t  reserved[24];
} GSRVTHeader;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(GSRVTHeader) == 128, "GSRVTHeader must be exactly 128 bytes");
#endif

/* Writer configuration */
typedef struct {
    uint32_t tile[GSRVT_MAX_RANK];      /* tile dims aligned to fetch axis */
    uint32_t super_block_tiles;         /* tiles per super-block (default 256) */
    uint8_t  pad_mode;                  /* GSRVTPadMode */
    uint8_t  is_spatial_grid;           /* 1 enables DCT-II / causal predictors */
    uint8_t  atom_fmt;                  /* GSRVTAtomFmt */
    uint8_t  use_dc_removal;            /* 0 or 1 */
    uint32_t d_atom;                    /* atomic vector length dividing P (0=auto) */
    uint32_t k0;                        /* atomic codebook cap (e.g. 64..256) */
    uint32_t m_motif;                   /* exact unscaled motif cap (0..63) */
    uint32_t min_motif_freq;            /* min sample frequency for H_motif */
    uint32_t k_inter_max;               /* max depth-2 intermediate blocks */
    uint32_t m_hot;                     /* top M_hot materialized in flat L2/L3 slab */
    uint32_t s_int_max;                 /* max OMP atomic terms per intermediate (1..4) */
    uint8_t  sign_canon;                /* 1: flip atoms/inters so leading nonzero > 0 */
    uint8_t  t_star;                    /* max residual GS-RVQ stages (1..4) */
    uint8_t  q_mu_bits;                 /* bits for tile mean quantization (4..8) */
    uint8_t  q_w_bits;                  /* bits for log-RMS gain quantization (4..8) */
    uint32_t k_stage[GSRVT_MAX_STAGES]; /* direct centroid caps per stage */
    float    tau_sim[GSRVT_MAX_STAGES]; /* cosine sim threshold for leader seeding */
    float    tau_stop;                  /* RMSE stop floor (lossy) */
    float    outlier_sigma;             /* finite spike peel threshold (0=off) */

    /* Post-T* DCT-II spectrum tail (spatial grids only) */
    uint8_t  use_exact_spec;            /* 1: try canonical unfiltered S_exact */
    uint8_t  use_final_spec;            /* 1: filter-before-dedup S_sub + inline */
    uint8_t  f_cut;                     /* zigzag high-freq cutoff (0=all) */
    uint8_t  use_sparse_final;          /* 0=dense, 1=auto, 2=force (.gsrvqsp-T) */
    float    q_spec;                    /* dead-zone quant step for DCT coeffs */
    float    sparse_zero_tol;           /* |v| <= tol snaps to 0 (0 in lossless) */

    /* Cost-gated r-level shared-table cascade */
    uint8_t  dict_r_max;                /* 0..3 */
    uint8_t  dict_res_deadzone;         /* 0 = lossless cascade */
    uint8_t  lossless_mode;             /* 0 = lossy, 1 = bit-exact */
    uint8_t  use_mmap;                  /* 1 = mmap on read, 0 = fread */
    float    eps_dict_db;               /* max table distortion drop (dB) */
    uint32_t dict_min_savings;          /* min Zstd bytes saved to accept level r */

    /* Ordered sequence options */
    uint8_t  seq_mode;                  /* GSRVTSeqMode */
    uint8_t  force_mode;                /* GSRVT_MODE_AUTO or force specific mode */
    uint8_t  zstd_level;                /* 1..19 (default 3) */
    uint8_t  write_stats_tail;          /* 1 = append Zstd stats tail at EOF */
    uint32_t gop_len;                   /* steps between forced keyframes */
    float    cut_sad_thresh;            /* mean abs diff triggering early keyframe */
    float    tau_skip;                  /* step-diff RMSE floor for 0-B SEQ_SKIP */
    uint32_t zstd_dict_cap;             /* max Zstd dict bytes (0=off, auto-gated) */
    uint32_t max_train_tiles;           /* cap on sample tiles for Phase 1 */
} GSRVTConfig;

/* Byte-conservation ledger and diagnostic counters */
typedef struct {
    uint64_t raw_bytes;
    uint64_t total_valid_elems;
    uint64_t file_bytes;
    uint64_t header_bytes;
    uint64_t index_bytes;
    uint64_t models_bytes;
    uint64_t zdict_bytes;
    uint64_t frames_bytes;
    uint64_t stats_tail_bytes;
    uint32_t num_super_blocks;
    uint32_t num_keyframes;
    uint32_t mode_counts[8];
    uint32_t atomic_k;
    uint32_t motif_k;
    uint32_t inter_k;
    uint32_t hot_k;
    uint32_t cold_k;
    uint32_t spec_exact_k;
    uint32_t spec_sub_k;
    uint32_t dict_accepted_levels;
    uint32_t zdict_enabled;
    uint32_t sparse_blocks;
    uint64_t motif_hits;
    uint64_t hot_hits;
    uint64_t cold_hits;
    uint64_t direct_stage_hits;
    uint64_t exc_count;
    uint64_t seq_skip_frames;
    double   encode_ms;
    double   mse;
    double   max_abs_err;
    uint64_t mismatched_elems;
} GSRVTStats;

/* Archive metadata returned by reader */
typedef struct {
    uint8_t  dtype;
    uint8_t  rank;
    uint8_t  lossless_mode;
    uint8_t  seq_mode;
    uint8_t  atom_fmt;
    uint8_t  pad_mode;
    uint8_t  is_spatial_grid;
    uint8_t  reserved;
    uint32_t num_super_blocks;
    uint32_t super_block_tiles;
    uint32_t tile_elems;
    uint32_t seq_len;
    uint32_t num_keyframes;
    uint32_t zdict_len;
    uint64_t file_size;
    uint64_t total_valid_elems;
    uint64_t shape[GSRVT_MAX_RANK];
    uint32_t tile[GSRVT_MAX_RANK];
    uint32_t atomic_k;
    uint32_t motif_k;
    uint32_t inter_k;
    uint32_t hot_k;
    uint32_t cold_k;
} GSRVTInfo;

/* Sparse inverted value bucket */
typedef struct {
    uint8_t  tag;
    uint8_t  reserved[7];
    uint64_t ext_bits;   /* exact LE bits for EXT/RAW tags */
    double   value_f64;  /* decoded numeric value (may be +-Inf, NaN, -0.0) */
    uint64_t count;      /* number of indices in this bucket */
    uint64_t *indices;   /* strictly increasing flat element indices */
} GSRVTSparseBucket;

/* Decoded canonical value-indexed sparse container */
typedef struct {
    uint64_t num_elems;
    uint64_t nnz;
    uint64_t num_buckets;
    uint64_t tag_hist[256];
    GSRVTSparseBucket *buckets;
} GSRVTSparseIndex;

/* RDC tuner result */
typedef struct {
    GSRVTConfig best_cfg;
    GSRVTStats  best_stats;
    double      best_score;
    double      best_rmse;
    double      best_bpe;       /* bytes per valid element */
    uint32_t    candidates_tried;
} GSRVTRDCResult;

/* Opaque reader handle */
typedef struct GSRVTReader GSRVTReader;

/* vcol: archives live in memory, there is no file access. *out_buf is malloc'd (release with gsrvt_free_buf);
   gsrvt_open_memory borrows buf, which must stay unchanged until gsrvt_close. seq_len 1 = a single tensor. */
int gsrvt_write_memory(const void *data, size_t data_nbytes, uint32_t seq_len, uint8_t dtype, uint8_t rank,
                       const uint64_t *frame_shape, const GSRVTConfig *cfg, GSRVTStats *out_stats,
                       uint8_t **out_buf, size_t *out_len);
int gsrvt_open_memory(const uint8_t *buf, size_t len, GSRVTReader **out_reader);

/* General utilities */
int         gsrvt_abi_version(void);
uint32_t    gsrvt_zstd_version(void);
const char *gsrvt_error_string(int code);
size_t      gsrvt_dtype_size(uint8_t dtype);
void        gsrvt_default_config(GSRVTConfig *cfg, uint8_t dtype,
                                 uint8_t rank, const uint64_t *shape);

/* Static tensor writer */

/* Ordered sequence writer (frames contiguous: seq_len * frame_bytes) */

/* Reader & Parser */
void gsrvt_close(GSRVTReader *reader);
int  gsrvt_get_info(const GSRVTReader *reader, GSRVTInfo *out_info);
int  gsrvt_get_stats(GSRVTReader *reader, GSRVTStats *out_stats);

/* Read full tensor (or step 0 for sequence) into caller buffer */
int gsrvt_read_all(GSRVTReader *reader, void *out_buf, size_t out_nbytes);

/* Read arbitrary N-D sub-tensor box [start[d], start[d]+count[d]) */
int gsrvt_read_slice(GSRVTReader *reader,
                     const uint64_t *start,
                     const uint64_t *count,
                     void *out_buf,
                     size_t out_nbytes);

/* Read specific step (0..seq_len-1) from sequence archive (uses GOP keyframe seek) */
int gsrvt_read_step(GSRVTReader *reader, uint32_t step,
                    void *out_buf, size_t out_nbytes);

/* Zero-materialization MatVec y = W * x for 2D rank-2 archive W[M, N] */
int gsrvt_matvec_f32(GSRVTReader *reader,
                     const float *x, size_t x_len,
                     float *y, size_t y_len);

/* Deep archive integrity validator (header CRC32C, offsets, super-blocks, sparse checks) */

/* Standalone .gsrvqsp-T canonical value-indexed sparse API */
int  gsrvt_sparse_encode_f32(const float *arr, uint64_t n, float zero_tol,
                             int preserve_exact_bits,
                             uint8_t **out_bytes, size_t *out_len);
int  gsrvt_sparse_encode_f64(const double *arr, uint64_t n, double zero_tol,
                             int preserve_exact_bits,
                             uint8_t **out_bytes, size_t *out_len);
int  gsrvt_sparse_encode_i8(const int8_t *arr, uint64_t n,
                            uint8_t **out_bytes, size_t *out_len);
int  gsrvt_sparse_decode_to_index(const uint8_t *buf, size_t len,
                                  uint64_t expected_n, GSRVTSparseIndex *out_idx);
int  gsrvt_sparse_decode_f32(const uint8_t *buf, size_t len,
                             float *out_arr, uint64_t n);
int  gsrvt_sparse_decode_f64(const uint8_t *buf, size_t len,
                             double *out_arr, uint64_t n);
int  gsrvt_sparse_decode_i8(const uint8_t *buf, size_t len,
                            int8_t *out_arr, uint64_t n);
void gsrvt_sparse_free_index(GSRVTSparseIndex *idx);
void gsrvt_free_buf(void *ptr);


/* Offline Phase 4 RDC tuner */

#ifdef __cplusplus
}
#endif
#endif /* GS_RVQ_T_H */
