#ifndef VCOL_CORE_H
#define VCOL_CORE_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VCOL_MAGIC_0 'V'
#define VCOL_MAGIC_1 'C'
#define VCOL_MAGIC_2 'L'
#define VCOL_MAGIC_3 '7'
#define VCOL_FORMAT_MAJOR 7
#define VCOL_PREFIX_SIZE 32
#define VCOL_FLAG_PARQUET 1
#define VCOL_MAX_HEADER_BYTES (64ULL * 1024ULL * 1024ULL)

/* Multi-Row-Group Streaming Container (VCL8) */
#define VCOL_STREAM_MAGIC_0 'V'
#define VCOL_STREAM_MAGIC_1 'C'
#define VCOL_STREAM_MAGIC_2 'L'
#define VCOL_STREAM_MAGIC_3 '8'
#define VCOL_STREAM_END_0   '8'
#define VCOL_STREAM_END_1   'L'
#define VCOL_STREAM_END_2   'C'
#define VCOL_STREAM_END_3   'V'
#define VCOL_STREAM_VER     8
#define VCOL_TRAILER_SIZE   32

#define VCOL_CODEC_NONE 0
#define VCOL_CODEC_ZSTD 1
#define VCOL_CODEC_ZLIB 2

typedef struct VcolMmapReader {
    int fd;
    uint8_t *base;
    uint64_t file_size;
    uint16_t version;        /* minor version from the prefix */
    uint8_t backend_flag;    /* prefix flags (bit0: parquet fallback) */
    uint8_t codec_flag;
    uint64_t header_len;
    uint64_t data_len;
    uint64_t data_base;
    uint8_t *map_base;       /* start of the whole-file mapping (base may point inside it) */
    uint64_t map_len;
} VcolMmapReader;

/* Dynamic Resource-Aware Stream Window Tuner (AIMD + /proc/meminfo) */
typedef struct VcolStreamTuner {
    uint64_t min_window_bytes;
    uint64_t max_window_bytes;
    uint64_t current_window_bytes;
    uint64_t target_batch_us;
    double   ewma_batch_us;
    double   mem_high_water_pct;   /* Shrink window when RAM usage >= this % */
    double   mem_low_water_pct;    /* Grow window when RAM usage <= this %   */
    uint64_t last_mem_avail_bytes;
    uint64_t last_mem_total_bytes;
    uint64_t batches_processed;
} VcolStreamTuner;

/* Stateful Disk-Streaming Cursor (pread + POSIX_FADV_DONTNEED + Dynamic Tuner) */
typedef struct VcolStreamCursor {
    int fd;
    uint8_t codec_flag;
    uint32_t num_chunks;
    uint32_t cur_chunk_idx;
    uint64_t cur_row_in_chunk;

    uint64_t *chunk_abs_offsets;
    uint64_t *chunk_lens;
    uint32_t *chunk_start_rows;
    uint32_t *chunk_n_rows;
    uint32_t *chunk_crcs;

    uint32_t num_tables;
    uint8_t  *table_bit_widths;

    uint32_t num_preds;
    uint32_t *pred_dim_indices;
    uint32_t *pred_target_lsbs;

    uint8_t  *io_buf;
    uint64_t io_buf_cap;
    uint32_t loaded_chunk_idx;
    int      has_loaded_chunk;

    VcolStreamTuner tuner;
} VcolStreamCursor;

/* Streaming Multi-Row-Group Writer (VCL6) */
typedef struct VcolRGStreamWriter {
    FILE *fp;
    uint64_t bytes_written;
    uint32_t num_row_groups;
    VcolStreamTuner tuner;
} VcolRGStreamWriter;

/* === System Resource Probe & Dynamic Tuner === */
int vcol_get_system_memory(uint64_t *out_avail_bytes, uint64_t *out_total_bytes);
void vcol_tuner_init(
    VcolStreamTuner *tuner,
    uint64_t min_window_bytes,
    uint64_t max_window_bytes,
    uint64_t target_batch_us,
    double mem_high_water_pct,
    double mem_low_water_pct
);
uint64_t vcol_tuner_update(
    VcolStreamTuner *tuner,
    uint64_t last_batch_bytes,
    uint64_t last_batch_us
);
uint64_t vcol_tuner_recommend_rows(
    const VcolStreamTuner *tuner,
    uint64_t est_bytes_per_row,
    uint64_t min_rows,
    uint64_t max_rows
);

/* CRC32 (IEEE 802.3, as zlib) and strict RFC 3629 UTF-8 validation, shared with the C reader */
uint32_t vcol_crc32(const uint8_t *data, uint64_t len);
int vcol_valid_utf8(const uint8_t *s, uint64_t n);

/* === VCL7 Mmap Reader Lifecycle === */
VcolMmapReader* vcol_open(const char *filepath, int *out_err);
/* Opens the VCL7 file that occupies [offset, offset+length) of `filepath` (a row group of a
 * VCL8 container). offset must be 8-aligned. length == 0 means "to the end of the file". */
VcolMmapReader* vcol_open_at(const char *filepath, uint64_t offset, uint64_t length, int *out_err);
void vcol_close(VcolMmapReader *reader);

const uint8_t* vcol_get_header_ptr(const VcolMmapReader *reader, uint64_t *out_len);
const uint8_t* vcol_get_data_ptr(const VcolMmapReader *reader, uint64_t rel_off, uint64_t len);
uint64_t vcol_get_file_size(const VcolMmapReader *reader);
uint8_t vcol_get_backend_flag(const VcolMmapReader *reader);
uint8_t vcol_get_codec_flag(const VcolMmapReader *reader);

/* === VCL5 Single-File Writer === */
int64_t vcol_write_file(
    const char *filepath,
    uint8_t flags,
    uint8_t codec_flag,
    const uint8_t *header,
    uint64_t header_len,
    const uint8_t *const *blobs,
    const uint64_t *blob_lens,
    uint64_t num_blobs
);

/* === VCL6 Multi-Row-Group Streaming Writer === */
VcolRGStreamWriter* vcol_rg_writer_open(
    const char *filepath,
    uint64_t min_window_bytes,
    uint64_t max_window_bytes,
    uint64_t target_batch_us
);
int64_t vcol_rg_writer_append_blob(
    VcolRGStreamWriter *w,
    const uint8_t *rg_bytes,
    uint64_t rg_len,
    uint64_t *out_offset,
    uint64_t *out_next_window_bytes
);
int64_t vcol_rg_writer_finalize(
    VcolRGStreamWriter *w,
    const uint8_t *dir_json,
    uint64_t dir_len
);
void vcol_rg_writer_abort(VcolRGStreamWriter *w);

/* === VCL6 Row-Group Directory Reader === */
int64_t vcol_rg_read_directory(
    const char *filepath,
    uint8_t **out_dir_buf,
    uint64_t *out_dir_len
);
void vcol_free_buffer(void *ptr);

/* === Dynamic Disk-Streaming Read Cursor (pread + POSIX_FADV_DONTNEED) === */
VcolStreamCursor* vcol_stream_open(
    const char *filepath,
    uint8_t codec_flag,
    uint32_t num_chunks,
    const uint64_t *chunk_abs_offsets,
    const uint64_t *chunk_lens,
    const uint32_t *chunk_start_rows,
    const uint32_t *chunk_n_rows,
    const uint32_t *chunk_crcs,
    uint32_t num_tables,
    const uint8_t *table_bit_widths,
    uint32_t num_preds,
    const uint32_t *pred_dim_indices,
    const uint32_t *pred_target_lsbs,
    uint64_t min_window_bytes,
    uint64_t max_window_bytes,
    uint64_t target_batch_us
);
/* Returns the number of hits written, 0 at EOF, or a negative error:
 *   -1 bad args, -2 codec not NONE, -3 out of memory, -4 short read,
 *   -5/-6 malformed chunk, -7 chunk CRC mismatch. */
int64_t vcol_stream_next_zc(
    VcolStreamCursor *cursor,
    uint32_t *out_rows,
    uint64_t out_capacity,
    uint64_t *out_cur_window_bytes,
    uint64_t *out_mem_avail_bytes
);
void vcol_stream_close(VcolStreamCursor *cursor);

/* === Fast C Primitives === */
void vcol_pack_nibbles(const uint8_t *src, uint64_t n, uint8_t *dst);
void vcol_unpack_nibbles(const uint8_t *src, uint64_t n, uint8_t *dst);
void vcol_bss_encode(const uint8_t *src, uint64_t count, uint32_t itemsize, uint8_t *dst);
void vcol_bss_decode(const uint8_t *src, uint64_t count, uint32_t itemsize, uint8_t *dst);

int64_t vcol_filter_chunk_zc(
    const uint8_t *chunk_buf,
    uint64_t chunk_len,
    uint32_t num_tables,
    const uint8_t *table_bit_widths,
    uint32_t num_preds,
    const uint32_t *pred_dim_indices,
    const uint32_t *pred_target_lsbs,
    uint32_t start_row,
    uint32_t *out_rows,
    uint64_t out_capacity
);

int64_t vcol_bsearch_u8(const uint8_t *arr, uint64_t n, uint8_t target);
int64_t vcol_bsearch_u16(const uint16_t *arr, uint64_t n, uint16_t target);
int64_t vcol_bsearch_u32(const uint32_t *arr, uint64_t n, uint32_t target);
int64_t vcol_bsearch_i64(const int64_t *arr, uint64_t n, int64_t target);
int64_t vcol_bsearch_f64(const double *arr, uint64_t n, double target);

#ifdef __cplusplus
}
#endif

#endif /* VCOL_CORE_H */
