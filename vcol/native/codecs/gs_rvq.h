#ifndef GS_RVQ_H
#define GS_RVQ_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GSRVQ_MAX_STAGES  8
#define GSRVQ_MAX_BANDS   4
#define GSRVQ_ABI_VERSION 2
#define GSRVQ_SP_HIST_BINS 8

/* Return / error codes */
typedef enum GSRVQStatus {
    GSRVQ_OK              =  0,
    GSRVQ_ERR_INVALID_ARG = -1,
    GSRVQ_ERR_OOM         = -2,
    GSRVQ_ERR_IO          = -3,
    GSRVQ_ERR_FORMAT      = -4,
    GSRVQ_ERR_ZSTD        = -5,
    GSRVQ_ERR_INTERNAL    = -6
} GSRVQStatus;

/* Canonical value tags for value-indexed sparse final patches.
 * Tag 0 (0.0) is implicit background and is omitted from stored sparse buckets.
 * Small signed integers +-2..+-124 occupy tags 6..251 with zero extra payload bytes:
 *   +k (k in 2..124) -> 6 + 2 * (k - 2)  (6, 8, ..., 250)
 *   -k (k in 2..124) -> 7 + 2 * (k - 2)  (7, 9, ..., 251)
 */
typedef enum GSRVQSparseTag {
    GSRVQ_SP_ZERO      =   0,  /*  0.0 (implicit; omitted from wire buckets) */
    GSRVQ_SP_POS1      =   1,  /* +1.0 */
    GSRVQ_SP_NEG1      =   2,  /* -1.0 */
    GSRVQ_SP_POS_INF   =   3,  /* +INFINITY */
    GSRVQ_SP_NEG_INF   =   4,  /* -INFINITY */
    GSRVQ_SP_NAN       =   5,  /*  NaN (canonical quiet NaN) */
    GSRVQ_SP_POS2      =   6,  /* +2.0 */
    GSRVQ_SP_NEG2      =   7,  /* -2.0 */
    GSRVQ_SP_SMALL_MAX = 124,  /* max magnitude encoded inline in tags 6..251 */
    GSRVQ_SP_EXT_I8    = 252,  /* 1-byte signed int8 (-128..-125, +125..+127) */
    GSRVQ_SP_EXT_I32   = 253,  /* 4-byte LE int32 exact integer */
    GSRVQ_SP_EXT_F32   = 254,  /* 4-byte LE IEEE-754 float32 */
    GSRVQ_SP_RESERVED  = 255   /* reserved for future extended palettes */
} GSRVQSparseTag;

/* Table selector for gs_rvq_dataset_get_table_sparse() */
typedef enum GSRVQTableKind {
    GSRVQ_TABLE_MOTIF    = 0,  /* H_motif (stage_or_band ignored) */
    GSRVQ_TABLE_CODEBOOK = 1,  /* C[stage_or_band] */
    GSRVQ_TABLE_SPECDICT = 2   /* S_sub[stage_or_band] */
} GSRVQTableKind;

/* One inverted value bucket: sorted flat indices holding one exact non-zero value */
typedef struct GSRVQSparseBucket {
    uint8_t   tag;             /* GSRVQSparseTag (1..254) */
    uint8_t   pad[3];
    int32_t   ext_i32;         /* payload for GSRVQ_SP_EXT_I8 / GSRVQ_SP_EXT_I32 */
    float     value_f32;       /* decoded float value (+1, -1, +Inf, -Inf, NaN, ...) */
    uint32_t  count;           /* number of indices in this bucket */
    uint32_t *indices;         /* strictly sorted flat coords in [0, num_elems) */
} GSRVQSparseBucket;

/* Value-indexed sparse patch table (inverted value lists; 0 is implicit) */
typedef struct GSRVQSparseIndex {
    uint64_t           num_rows;
    uint64_t           cols;
    uint64_t           num_elems;
    uint64_t           nnz;
    uint32_t           num_buckets;
    uint64_t           tag_hist[GSRVQ_SP_HIST_BINS]; /* [0, +1, -1, +Inf, -Inf, NaN, +-2..124, ext] */
    GSRVQSparseBucket *buckets;
} GSRVQSparseIndex;

/* Configuration matching Hierarchical Closed-Loop GS-RVQ (Phases 1-4 + Sparse Final Patches) */
typedef struct GSRVQConfig {
    int32_t patch_size;                  /* p: 4, 8, or 16 (default 8) */
    int32_t channels;                    /* 1 (grayscale) or 3 (RGB -> YCbCr) */
    int32_t chroma_420;                  /* 0 = 4:4:4, 1 = 4:2:0 (for 3-ch) */

    int32_t t_star;                      /* max GS-RVQ stages (1..8, typical 2..4) */
    int32_t m_motif;                     /* exact zero-mean motif cap (0..63; 0 disables) */
    int32_t min_motif_freq;              /* min occurrences in sample to keep motif */
    int32_t k_max[GSRVQ_MAX_STAGES];     /* max centroids per stage (<= 255 - m_motif for t=0) */
    float   tau_sim[GSRVQ_MAX_STAGES];   /* cosine similarity threshold per stage */
    int32_t kmeans_iters;                /* refinement iterations after leader seeding */

    float   tau_stop;                    /* pixel-space RMSE stop threshold (luma / gray) */
    float   tau_stop_chroma;             /* <= 0 means reuse tau_stop */
    int32_t q_mu;                        /* quantizer bits for patch mean (4..8, default 8) */
    int32_t q_w;                         /* quantizer bits for log-RMS gain (4..8, default 8) */

    int32_t use_grid_dct;                /* 1 = compress log(w) via 2D spatial DCT + exceptions */
    float   grid_dct_q;                  /* dead-zone quant step for spatial log(w) DCT */
    float   grid_dct_exc_rel;            /* exception trigger relative gain error (e.g. 0.10) */

    int32_t use_final_spec;              /* 1 = sub-spectrum dict + inline fallback on post-T* tail */
    int32_t num_spec_bands;              /* 1..4 (default 2: LF + MF) */
    int32_t spec_band_start[GSRVQ_MAX_BANDS];
    int32_t spec_band_end[GSRVQ_MAX_BANDS]; /* exclusive zigzag index */
    float   q_spec;                      /* dead-zone quant step for DCT coefficients */
    int32_t f_cut;                       /* zero out zigzag bins >= f_cut */
    int32_t min_spec_freq;               /* min sample occurrences to promote to S_sub */
    int32_t k_spec_max;                  /* max dictionary entries per band (<= 255 or <= 4095) */

    int32_t dict_r_max;                  /* max recursive GS-RVQ passes on shared tables (0..4) */
    float   eps_dict_db;                 /* max allowed PSNR drop (dB) from table cascade */
    float   dict_res_deadzone;           /* dead-zone on cascade table residuals (int8 units) */
    int32_t dict_min_savings_bytes;      /* minimum Zstd byte saving to accept cascade level r */

    int32_t lossless_mode;               /* 1 = append zigzag mod-256 exact RGB tail */

    int32_t zstd_level;                  /* 1..19 (default 3 for speed, 6-9 for ratio) */
    int32_t zstd_dict_bytes;             /* target shared Zstd dict size (0 disables, e.g. 65536) */
    int32_t max_train_patches;           /* subsample cap per channel during training (e.g. 150000) */
    int32_t use_mmap;                    /* 1 = mmap archive on open, 0 = fread fallback */
    uint32_t seed;                       /* deterministic PRNG seed */

    /* v2: value-indexed sparse storage for final patches (inline_spec & cascade base/res tables) */
    int32_t use_sparse_final;            /* 0 = dense transposed, 1 = auto cost-gated, 2 = force sparse */
    float   sparse_zero_tol;             /* values with |v| <= tol snap to 0.0 (NaN/+-Inf preserved) */
} GSRVQConfig;

/* Detailed archive byte ledger & diagnostics */
typedef struct GSRVQStats {
    uint64_t num_images;
    uint64_t total_pixels;               /* sum(w * h * c) */
    uint64_t raw_bytes;                  /* uncompressed pixel bytes */
    uint64_t file_bytes;                 /* total .gsrvq file size on disk */
    uint64_t header_bytes;               /* fixed header */
    uint64_t model_bytes;                /* serialized (r-level) tables */
    uint64_t zstd_dict_bytes;            /* shared Zstd dictionary size */
    uint64_t frame_bytes;                /* sum of Zstd-compressed image frames */
    uint64_t raw_frame_bytes;            /* sum of uncompressed planar image frames */
    uint64_t index_bytes;                /* offset table bytes */

    /* Stage / feature diagnostics across channels */
    int32_t  channels;
    int32_t  t_star;
    int32_t  patch_size;
    int32_t  lossless_mode;
    int32_t  motif_count[3];
    int32_t  codebook_k[3][GSRVQ_MAX_STAGES];
    int32_t  spec_dict_k[3][GSRVQ_MAX_BANDS];
    int32_t  dict_accepted_levels[3];    /* max r accepted on channel tables */
    uint64_t table_raw_bytes[3];
    uint64_t table_saved_bytes[3];       /* bytes saved by gated r-level cascade */

    /* Encode-time patch funnel (summed over encoded images, channel 0 = Y/gray) */
    uint64_t ch0_total_patches;
    uint64_t ch0_flat_patches;
    uint64_t ch0_motif_hits;
    uint64_t ch0_stage_active[GSRVQ_MAX_STAGES];
    uint64_t ch0_final_spec_patches;
    uint64_t ch0_spec_dict_hits;
    uint64_t ch0_spec_inline_fallbacks;

    double   encode_ms;                  /* total encode time (ms) */
    double   train_ms;                   /* total Phase 1 train time (ms) */

    /* v2: sparse final-patch diagnostics */
    uint64_t ch0_sparse_blocks;          /* inline_spec blocks emitted as value-indexed sparse */
    uint64_t ch0_dense_blocks;           /* inline_spec blocks emitted dense transposed */
    uint64_t ch0_sparse_nnz;             /* non-zero entries across ch0 inline_spec blocks */
    uint64_t ch0_sparse_elems;           /* total elements across ch0 inline_spec blocks */
    uint64_t ch0_sparse_tag_hist[GSRVQ_SP_HIST_BINS]; /* [0, +1, -1, +Inf, -Inf, NaN, +-2..124, ext] */
    uint64_t table_sparse_blocks;        /* final table/res blocks stored sparse */
    uint64_t table_dense_blocks;         /* final table/res blocks stored dense */
} GSRVQStats;

typedef struct GSRVQImageInfo {
    uint32_t width;
    uint32_t height;
    uint32_t channels;
    uint32_t comp_bytes;
    uint32_t raw_frame_bytes;
    uint64_t file_offset;
} GSRVQImageInfo;

typedef struct GSRVQMetrics {
    double mse;
    double psnr_db;                      /* INFINITY if mse == 0 */
    double mae;
    uint64_t max_abs_err;
    uint64_t mismatched_samples;
    uint64_t total_samples;
} GSRVQMetrics;

typedef struct GSRVQRDCResult {
    int32_t t_star;
    int32_t k_max;
    float   tau_stop;
    float   q_spec;
    int32_t m_motif;
    int32_t use_final_spec;
    int32_t dict_r_max;
    double  psnr_db;
    double  bpp;                         /* total bits per pixel (all overhead included) */
    double  encode_ms_per_img;
    double  decode_ms_per_img;
    double  objective_j;
    uint64_t file_bytes;
} GSRVQRDCResult;

/* Opaque reader handle */
typedef struct GSRVQDataset GSRVQDataset;

/* Fill config with sensible defaults */
void gs_rvq_default_config(GSRVQConfig *cfg);

/* ABI / backend info */
int32_t gs_rvq_abi_version(void);
const char *gs_rvq_zstd_version(void);
const char *gs_rvq_strerror(int32_t status);

/* High-level C converter/writer: train Phase 1 and write random-access .gsrvq archive (v2). */
int32_t gs_rvq_encode_archive(
    uint8_t **out_buf, size_t *out_len, /* malloc'd archive, release with gs_rvq_free */
    const GSRVQConfig *cfg,
    const uint8_t *const *imgs,
    const uint32_t *widths,
    const uint32_t *heights,
    uint32_t num_images,
    uint32_t num_train_images, /* 0 -> automatic subsample up to min(num_images, 64) */
    GSRVQStats *out_stats
);

/* Open .gsrvq archive for hyperfast random-access reading (Phase 3 startup). */
/* vcol: borrows buf, which must stay unchanged until gs_rvq_dataset_close */
int32_t gs_rvq_dataset_open_memory(const uint8_t *buf, size_t len, GSRVQDataset **out_ds);
void    gs_rvq_free(void *ptr);
void    gs_rvq_dataset_close(GSRVQDataset *ds);

/* Metadata & stats accessors */
uint64_t gs_rvq_dataset_num_images(const GSRVQDataset *ds);
int32_t  gs_rvq_dataset_get_info(const GSRVQDataset *ds, uint64_t idx, GSRVQImageInfo *out_info);
int32_t  gs_rvq_dataset_get_stats(const GSRVQDataset *ds, GSRVQStats *out_stats);
int32_t  gs_rvq_dataset_get_config(const GSRVQDataset *ds, GSRVQConfig *out_cfg);

/* Decode single image at index idx into caller-allocated out_buf (W*H*C bytes). */
int32_t gs_rvq_dataset_read_image(
    const GSRVQDataset *ds,
    uint64_t idx,
    uint8_t *out_buf,
    size_t out_buf_bytes
);

/* Batch decode indices[0..count-1] into out_bufs[0..count-1] (zero Python loop). */
int32_t gs_rvq_dataset_read_batch(
    const GSRVQDataset *ds,
    const uint64_t *indices,
    uint32_t count,
    uint8_t *const *out_bufs,
    const size_t *out_buf_bytes
);

/* Export one final stored table from an opened archive as a value-indexed sparse table */
int32_t gs_rvq_dataset_get_table_sparse(
    const GSRVQDataset *ds,
    int32_t channel,
    int32_t table_kind,       /* GSRVQ_TABLE_MOTIF / CODEBOOK / SPECDICT */
    int32_t stage_or_band,
    GSRVQSparseIndex *out_idx
);

/* Quality metrics helper computed strictly in C */
int32_t gs_rvq_compute_metrics(
    const uint8_t *orig,
    const uint8_t *recon,
    size_t num_samples,
    GSRVQMetrics *out_metrics
);

/* Phase 4: Offline RDC Parameter Tuner executed entirely in C. */

/* Pure-C standalone file utilities (PPM/PGM directory converter & exporter) */


/* Color space conversion utilities */
void gs_rvq_rgb_to_ycbcr(const uint8_t *rgb, uint32_t w, uint32_t h, float *y, float *cb, float *cr);
void gs_rvq_ycbcr_to_rgb(const float *y, const float *cb, const float *cr, uint32_t w, uint32_t h, uint8_t *rgb);

/* =========================================================================
 * Value-Indexed Sparse Final-Patch API (0, +1.0, -1.0, +Inf, -Inf, NaN, ...)
 * ========================================================================= */

/* Map float <-> canonical sparse tag (returns tag 0..254; ext fields set when tag >= 252) */
uint8_t     gs_rvq_sparse_tag_from_float(float v, int32_t *out_ext_i32, uint32_t *out_ext_f32_bits);
float       gs_rvq_sparse_tag_to_float(uint8_t tag, int32_t ext_i32, uint32_t ext_f32_bits);
const char *gs_rvq_sparse_tag_name(uint8_t tag);
int32_t     gs_rvq_sparse_tag_hist_bin(uint8_t tag);

/* Encode / decode flattened float32 final patches (preserves 0, +1, -1, +Inf, -Inf, NaN, arbitrary floats) */
int32_t gs_rvq_sparse_encode_f32(
    const float *data,
    uint64_t num_elems,
    float zero_tol,
    uint8_t **out_bytes,
    size_t *out_len
);
int32_t gs_rvq_sparse_decode_f32(
    const uint8_t *bytes,
    size_t len,
    float *out_data,
    uint64_t num_elems
);

/* Encode / decode flattened int8 final patches (O(N) counting-bucket fast path) */
int32_t gs_rvq_sparse_encode_i8(
    const int8_t *data,
    uint64_t num_elems,
    uint8_t **out_bytes,
    size_t *out_len
);
int32_t gs_rvq_sparse_decode_i8(
    const uint8_t *bytes,
    size_t len,
    int8_t *out_data,
    uint64_t num_elems
);

/* Build / deserialize / materialize in-memory inverted value index */
int32_t gs_rvq_sparse_index_build_f32(
    const float *data,
    uint64_t num_rows,
    uint64_t cols,
    float zero_tol,
    GSRVQSparseIndex *out_idx
);
int32_t gs_rvq_sparse_index_from_bytes(
    const uint8_t *bytes,
    size_t len,
    uint64_t num_rows,
    uint64_t cols,
    GSRVQSparseIndex *out_idx
);
int32_t gs_rvq_sparse_index_to_dense_f32(
    const GSRVQSparseIndex *idx,
    float *out_data,
    uint64_t max_elems
);

/* Look up sorted element indices for a specific value (NULL if absent or tag == 0) */
const GSRVQSparseBucket *gs_rvq_sparse_index_find_bucket(
    const GSRVQSparseIndex *idx,
    uint8_t tag,
    int32_t ext_i32,
    float ext_f32
);

/* Allocate sorted array of implicit zero-valued indices (caller frees via gs_rvq_sparse_free_u32) */
int32_t gs_rvq_sparse_index_get_zeros(
    const GSRVQSparseIndex *idx,
    uint32_t **out_indices,
    uint64_t *out_count
);

/* Standalone .gsrvqsp file writer / reader (optional Zstd compression) */

/* Free library-allocated memory safely across FFI boundaries */
void gs_rvq_sparse_index_free(GSRVQSparseIndex *idx);
void gs_rvq_sparse_free_buffer(uint8_t *ptr);
void gs_rvq_sparse_free_u32(uint32_t *ptr);

#ifdef __cplusplus
}
#endif

#endif /* GS_RVQ_H */
