#define _POSIX_C_SOURCE 200809L
#include "vcol_core.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static inline uint64_t align8(uint64_t n) {
    return (n + 7ULL) & ~7ULL;
}

static inline uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static inline uint64_t read_u64_le(const uint8_t *p) {
    return (uint64_t)read_u32_le(p) | ((uint64_t)read_u32_le(p + 4) << 32);
}

static inline void write_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static inline void write_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static inline void write_u64_le(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        p[i] = (uint8_t)((v >> (8 * i)) & 0xFFULL);
    }
}

static inline uint64_t now_monotonic_us(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000L);
}

static uint32_t crc32_simple(const uint8_t *data, uint64_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (uint64_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = -(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

/* =====================================================================
 * 0. System Memory Probe & Dynamic Stream Window Tuner (AIMD)
 * ===================================================================== */

int vcol_get_system_memory(uint64_t *out_avail_bytes, uint64_t *out_total_bytes) {
    uint64_t total_kb = 0, avail_kb = 0;
    FILE *fp = fopen("/proc/meminfo", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "MemTotal:", 9) == 0) {
                (void)sscanf(line + 9, "%lu", (unsigned long *)&total_kb);
            } else if (strncmp(line, "MemAvailable:", 13) == 0) {
                (void)sscanf(line + 13, "%lu", (unsigned long *)&avail_kb);
            }
            if (total_kb > 0 && avail_kb > 0) break;
        }
        fclose(fp);
        if (total_kb > 0) {
            if (out_total_bytes) *out_total_bytes = total_kb * 1024ULL;
            if (out_avail_bytes) *out_avail_bytes = (avail_kb > 0 ? avail_kb : total_kb / 2ULL) * 1024ULL;
            return 0;
        }
    }

    /* POSIX fallback via sysconf */
    long page_sz = sysconf(_SC_PAGESIZE);
    long phys_pages = sysconf(_SC_PHYS_PAGES);
    long av_pages = sysconf(_SC_AVPHYS_PAGES);
    if (page_sz > 0 && phys_pages > 0) {
        uint64_t tot = (uint64_t)page_sz * (uint64_t)phys_pages;
        uint64_t av  = (av_pages > 0) ? ((uint64_t)page_sz * (uint64_t)av_pages) : (tot / 2ULL);
        if (out_total_bytes) *out_total_bytes = tot;
        if (out_avail_bytes) *out_avail_bytes = av;
        return 0;
    }

    if (out_total_bytes) *out_total_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
    if (out_avail_bytes) *out_avail_bytes = 1ULL * 1024ULL * 1024ULL * 1024ULL;
    return -1;
}

void vcol_tuner_init(
    VcolStreamTuner *tuner,
    uint64_t min_window_bytes,
    uint64_t max_window_bytes,
    uint64_t target_batch_us,
    double mem_high_water_pct,
    double mem_low_water_pct
) {
    if (!tuner) return;
    memset(tuner, 0, sizeof(*tuner));

    if (min_window_bytes < 4096ULL) min_window_bytes = 4096ULL;
    if (max_window_bytes < min_window_bytes) max_window_bytes = min_window_bytes;

    tuner->min_window_bytes = min_window_bytes;
    tuner->max_window_bytes = max_window_bytes;
    tuner->target_batch_us = (target_batch_us > 0) ? target_batch_us : 15000ULL;
    tuner->mem_high_water_pct = (mem_high_water_pct > 10.0 && mem_high_water_pct < 99.0) ? mem_high_water_pct : 75.0;
    tuner->mem_low_water_pct  = (mem_low_water_pct  > 5.0  && mem_low_water_pct  < tuner->mem_high_water_pct) ? mem_low_water_pct : 55.0;

    vcol_get_system_memory(&tuner->last_mem_avail_bytes, &tuner->last_mem_total_bytes);

    /* Start conservatively at min(max_window/4, avail/32), clamped to [min, max] */
    uint64_t safe_start = tuner->last_mem_avail_bytes / 32ULL;
    uint64_t init_win = max_window_bytes / 4ULL;
    if (init_win > safe_start && safe_start > 0) init_win = safe_start;
    if (init_win < min_window_bytes) init_win = min_window_bytes;
    if (init_win > max_window_bytes) init_win = max_window_bytes;
    tuner->current_window_bytes = init_win;
}

uint64_t vcol_tuner_update(
    VcolStreamTuner *tuner,
    uint64_t last_batch_bytes,
    uint64_t last_batch_us
) {
    (void)last_batch_bytes;
    if (!tuner) return 0;

    vcol_get_system_memory(&tuner->last_mem_avail_bytes, &tuner->last_mem_total_bytes);
    tuner->batches_processed++;

    if (tuner->batches_processed == 1) {
        tuner->ewma_batch_us = (double)last_batch_us;
    } else {
        tuner->ewma_batch_us = 0.7 * tuner->ewma_batch_us + 0.3 * (double)last_batch_us;
    }

    double used_pct = 50.0;
    if (tuner->last_mem_total_bytes > 0) {
        used_pct = 100.0 * (1.0 - ((double)tuner->last_mem_avail_bytes / (double)tuner->last_mem_total_bytes));
    }

    uint64_t cur = tuner->current_window_bytes;
    uint64_t hard_mem_cap = tuner->last_mem_avail_bytes / 16ULL;
    if (hard_mem_cap < tuner->min_window_bytes) hard_mem_cap = tuner->min_window_bytes;

    /* Multiplicative Decrease (Autoshrink) under RAM pressure or latency spike */
    if (used_pct >= tuner->mem_high_water_pct ||
        tuner->ewma_batch_us > (double)tuner->target_batch_us * 1.75) {
        cur = cur / 2ULL;
    }
    /* Gentle Autoscale when RAM is plentiful and batch latency has headroom */
    else if (used_pct <= tuner->mem_low_water_pct &&
             tuner->ewma_batch_us < (double)tuner->target_batch_us * 0.85) {
        cur = (cur * 3ULL) / 2ULL;
    }

    if (cur > hard_mem_cap) cur = hard_mem_cap;
    if (cur < tuner->min_window_bytes) cur = tuner->min_window_bytes;
    if (cur > tuner->max_window_bytes) cur = tuner->max_window_bytes;

    tuner->current_window_bytes = cur;
    return cur;
}

uint64_t vcol_tuner_recommend_rows(
    const VcolStreamTuner *tuner,
    uint64_t est_bytes_per_row,
    uint64_t min_rows,
    uint64_t max_rows
) {
    if (!tuner) return min_rows;
    if (est_bytes_per_row == 0) est_bytes_per_row = 1;
    uint64_t rows = tuner->current_window_bytes / est_bytes_per_row;
    if (rows < min_rows) rows = min_rows;
    if (rows > max_rows) rows = max_rows;
    return rows;
}

/* =====================================================================
 * 1. VCL5 Memory-Mapped Reader (Zero-RCE, Strict Bounds Checking, Zero Leaks)
 * ===================================================================== */

VcolMmapReader* vcol_open(const char *filepath, int *out_err) {
    if (out_err) *out_err = 0;
    if (!filepath) {
        if (out_err) *out_err = EINVAL;
        return NULL;
    }

    int fd = open(filepath, O_RDONLY);
    if (fd < 0) {
        if (out_err) *out_err = errno;
        return NULL;
    }

    struct stat st;
    if (fstat(fd, &st) != 0) {
        int err = errno;
        close(fd);
        if (out_err) *out_err = err;
        return NULL;
    }

    if (st.st_size < (off_t)VCOL_PREFIX_SIZE) {
        close(fd);
        if (out_err) *out_err = EBADMSG;
        return NULL;
    }

    uint64_t file_size = (uint64_t)st.st_size;
    void *mapped = mmap(NULL, (size_t)file_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) {
        int err = errno;
        close(fd);
        if (out_err) *out_err = err;
        return NULL;
    }

    const uint8_t *base = (const uint8_t *)mapped;
    if (base[0] != VCOL_MAGIC_0 || base[1] != VCOL_MAGIC_1 ||
        base[2] != VCOL_MAGIC_2 || base[3] != VCOL_MAGIC_3) {
        munmap(mapped, (size_t)file_size);
        close(fd);
        if (out_err) *out_err = EPROTO;
        return NULL;
    }

    uint16_t version = read_u16_le(base + 4);
    uint8_t backend_flag = base[6];
    uint8_t codec_flag = base[7];
    uint64_t header_len = read_u64_le(base + 8);

    if (version != VCOL_FORMAT_VER || header_len > VCOL_MAX_HEADER_BYTES ||
        header_len > file_size - VCOL_PREFIX_SIZE) {
        munmap(mapped, (size_t)file_size);
        close(fd);
        if (out_err) *out_err = EPROTO;
        return NULL;
    }

    VcolMmapReader *r = (VcolMmapReader *)calloc(1, sizeof(VcolMmapReader));
    if (!r) {
        munmap(mapped, (size_t)file_size);
        close(fd);
        if (out_err) *out_err = ENOMEM;
        return NULL;
    }

    r->fd = fd;
    r->base = (uint8_t *)mapped;
    r->file_size = file_size;
    r->version = version;
    r->backend_flag = backend_flag;
    r->codec_flag = codec_flag;
    r->header_len = header_len;
    r->data_base = VCOL_PREFIX_SIZE + header_len;
    return r;
}

void vcol_close(VcolMmapReader *reader) {
    if (!reader) return;
    if (reader->base && reader->file_size > 0) {
        munmap(reader->base, (size_t)reader->file_size);
        reader->base = NULL;
    }
    if (reader->fd >= 0) {
        close(reader->fd);
        reader->fd = -1;
    }
    free(reader);
}

const uint8_t* vcol_get_header_ptr(const VcolMmapReader *reader, uint64_t *out_len) {
    if (!reader || !reader->base) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    if (out_len) *out_len = reader->header_len;
    return reader->base + VCOL_PREFIX_SIZE;
}

const uint8_t* vcol_get_data_ptr(const VcolMmapReader *reader, uint64_t rel_off, uint64_t len) {
    if (!reader || !reader->base) return NULL;
    uint64_t avail = reader->file_size - reader->data_base;
    if (rel_off > avail || len > avail - rel_off) {
        return NULL;
    }
    return reader->base + reader->data_base + rel_off;
}

uint64_t vcol_get_file_size(const VcolMmapReader *reader) { return reader ? reader->file_size : 0; }
uint8_t  vcol_get_backend_flag(const VcolMmapReader *reader) { return reader ? reader->backend_flag : 0; }
uint8_t  vcol_get_codec_flag(const VcolMmapReader *reader) { return reader ? reader->codec_flag : 0; }

/* =====================================================================
 * 2. VCL5 Single-File 8-Byte Aligned Binary Writer
 * ===================================================================== */

int64_t vcol_write_file(
    const char *filepath,
    uint8_t backend_flag,
    uint8_t codec_flag,
    const uint8_t *header_json,
    uint64_t header_len,
    const uint8_t *const *blobs,
    const uint64_t *blob_lens,
    uint64_t num_blobs
) {
    if (!filepath) return -1;
    if (header_len > VCOL_MAX_HEADER_BYTES) return -2;

    FILE *fp = fopen(filepath, "wb");
    if (!fp) return -3;

    uint64_t aligned_hdr_len = (backend_flag == 0) ? align8(header_len) : 0;
    uint64_t hdr_pad = aligned_hdr_len - header_len;

    uint8_t prefix[VCOL_PREFIX_SIZE];
    prefix[0] = VCOL_MAGIC_0;
    prefix[1] = VCOL_MAGIC_1;
    prefix[2] = VCOL_MAGIC_2;
    prefix[3] = VCOL_MAGIC_3;
    write_u16_le(prefix + 4, (uint16_t)VCOL_FORMAT_VER);
    prefix[6] = backend_flag;
    prefix[7] = codec_flag;
    write_u64_le(prefix + 8, aligned_hdr_len);

    if (fwrite(prefix, 1, VCOL_PREFIX_SIZE, fp) != VCOL_PREFIX_SIZE) { fclose(fp); return -4; }

    static const uint8_t SPACES[8] = {' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    static const uint8_t ZEROS[8]  = {0, 0, 0, 0, 0, 0, 0, 0};

    if (backend_flag == 0 && header_len > 0) {
        if (!header_json || fwrite(header_json, 1, (size_t)header_len, fp) != (size_t)header_len) {
            fclose(fp); return -5;
        }
        if (hdr_pad > 0 && fwrite(SPACES, 1, (size_t)hdr_pad, fp) != (size_t)hdr_pad) {
            fclose(fp); return -6;
        }
    }

    uint64_t total_written = VCOL_PREFIX_SIZE + aligned_hdr_len;
    for (uint64_t i = 0; i < num_blobs; ++i) {
        uint64_t blen = blob_lens[i];
        if (blen > 0) {
            if (!blobs[i] || fwrite(blobs[i], 1, (size_t)blen, fp) != (size_t)blen) {
                fclose(fp); return -7;
            }
        }
        if (backend_flag == 0) {
            uint64_t bpad = align8(blen) - blen;
            if (bpad > 0 && fwrite(ZEROS, 1, (size_t)bpad, fp) != (size_t)bpad) {
                fclose(fp); return -8;
            }
            total_written += blen + bpad;
        } else {
            total_written += blen;
        }
    }

    if (fclose(fp) != 0) return -9;
    return (int64_t)total_written;
}

/* =====================================================================
 * 3. VCL6 Multi-Row-Group Streaming Writer & Directory Reader
 * ===================================================================== */

VcolRGStreamWriter* vcol_rg_writer_open(
    const char *filepath,
    uint64_t min_window_bytes,
    uint64_t max_window_bytes,
    uint64_t target_batch_us
) {
    if (!filepath) return NULL;
    FILE *fp = fopen(filepath, "wb");
    if (!fp) return NULL;

    uint8_t prefix[VCOL_PREFIX_SIZE];
    memset(prefix, 0, sizeof(prefix));
    prefix[0] = VCOL_STREAM_MAGIC_0;
    prefix[1] = VCOL_STREAM_MAGIC_1;
    prefix[2] = VCOL_STREAM_MAGIC_2;
    prefix[3] = VCOL_STREAM_MAGIC_3;
    write_u16_le(prefix + 4, (uint16_t)VCOL_STREAM_VER);

    if (fwrite(prefix, 1, VCOL_PREFIX_SIZE, fp) != VCOL_PREFIX_SIZE) {
        fclose(fp);
        return NULL;
    }

    VcolRGStreamWriter *w = (VcolRGStreamWriter *)calloc(1, sizeof(VcolRGStreamWriter));
    if (!w) {
        fclose(fp);
        return NULL;
    }
    w->fp = fp;
    w->bytes_written = VCOL_PREFIX_SIZE;
    w->num_row_groups = 0;
    vcol_tuner_init(&w->tuner, min_window_bytes, max_window_bytes, target_batch_us, 75.0, 55.0);
    return w;
}

int64_t vcol_rg_writer_append_blob(
    VcolRGStreamWriter *w,
    const uint8_t *rg_bytes,
    uint64_t rg_len,
    uint64_t *out_offset,
    uint64_t *out_next_window_bytes
) {
    if (!w || !w->fp || !rg_bytes || rg_len == 0) return -1;

    uint64_t t0 = now_monotonic_us();
    uint64_t offset = w->bytes_written;
    if (out_offset) *out_offset = offset;

    if (fwrite(rg_bytes, 1, (size_t)rg_len, w->fp) != (size_t)rg_len) return -2;

    static const uint8_t ZEROS[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint64_t pad = align8(rg_len) - rg_len;
    if (pad > 0 && fwrite(ZEROS, 1, (size_t)pad, w->fp) != (size_t)pad) return -3;

    /* Flush OS buffers so multi-GB streaming writes keep RSS flat */
    fflush(w->fp);

    w->bytes_written += rg_len + pad;
    w->num_row_groups++;

    uint64_t elapsed_us = now_monotonic_us() - t0;
    uint64_t next_win = vcol_tuner_update(&w->tuner, rg_len, elapsed_us);
    if (out_next_window_bytes) *out_next_window_bytes = next_win;
    return (int64_t)(rg_len + pad);
}

int64_t vcol_rg_writer_finalize(
    VcolRGStreamWriter *w,
    const uint8_t *dir_json,
    uint64_t dir_len
) {
    if (!w || !w->fp) return -1;
    if (dir_len > VCOL_MAX_HEADER_BYTES) {
        vcol_rg_writer_abort(w);
        return -2;
    }

    uint64_t dir_offset = w->bytes_written;
    if (dir_len > 0) {
        if (!dir_json || fwrite(dir_json, 1, (size_t)dir_len, w->fp) != (size_t)dir_len) {
            vcol_rg_writer_abort(w);
            return -3;
        }
    }

    uint32_t crc = (dir_len > 0) ? crc32_simple(dir_json, dir_len) : 0;
    uint8_t trailer[16];
    write_u64_le(trailer, dir_offset);
    write_u32_le(trailer + 8, crc);
    trailer[12] = VCOL_STREAM_END_0;
    trailer[13] = VCOL_STREAM_END_1;
    trailer[14] = VCOL_STREAM_END_2;
    trailer[15] = VCOL_STREAM_END_3;

    if (fwrite(trailer, 1, 16, w->fp) != 16) {
        vcol_rg_writer_abort(w);
        return -4;
    }

    int64_t final_size = (int64_t)(w->bytes_written + dir_len + 16ULL);
    int rc = fclose(w->fp);
    w->fp = NULL;
    free(w);
    return (rc == 0) ? final_size : -5;
}

void vcol_rg_writer_abort(VcolRGStreamWriter *w) {
    if (!w) return;
    if (w->fp) {
        fclose(w->fp);
        w->fp = NULL;
    }
    free(w);
}

int64_t vcol_rg_read_directory(
    const char *filepath,
    uint8_t **out_dir_buf,
    uint64_t *out_dir_len
) {
    if (!filepath || !out_dir_buf || !out_dir_len) return -1;
    *out_dir_buf = NULL;
    *out_dir_len = 0;

    int fd = open(filepath, O_RDONLY);
    if (fd < 0) return -2;

    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 32) {
        close(fd);
        return -3;
    }
    uint64_t file_size = (uint64_t)st.st_size;

    uint8_t prefix[16], trailer[16];
    if (pread(fd, prefix, 16, 0) != 16 ||
        pread(fd, trailer, 16, (off_t)(file_size - 16)) != 16) {
        close(fd);
        return -4;
    }

    if (prefix[0] != VCOL_STREAM_MAGIC_0 || prefix[1] != VCOL_STREAM_MAGIC_1 ||
        prefix[2] != VCOL_STREAM_MAGIC_2 || prefix[3] != VCOL_STREAM_MAGIC_3 ||
        trailer[12] != VCOL_STREAM_END_0 || trailer[13] != VCOL_STREAM_END_1 ||
        trailer[14] != VCOL_STREAM_END_2 || trailer[15] != VCOL_STREAM_END_3) {
        close(fd);
        return -5;
    }

    uint64_t dir_offset = read_u64_le(trailer);
    uint32_t expected_crc = read_u32_le(trailer + 8);
    if (dir_offset < 16 || dir_offset > file_size - 16) {
        close(fd);
        return -6;
    }
    uint64_t dir_len = (file_size - 16ULL) - dir_offset;
    if (dir_len > VCOL_MAX_HEADER_BYTES) {
        close(fd);
        return -7;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)(dir_len > 0 ? dir_len : 1));
    if (!buf) {
        close(fd);
        return -8;
    }

    if (dir_len > 0 && pread(fd, buf, (size_t)dir_len, (off_t)dir_offset) != (ssize_t)dir_len) {
        free(buf);
        close(fd);
        return -9;
    }
    close(fd);

    if (dir_len > 0 && crc32_simple(buf, dir_len) != expected_crc) {
        free(buf);
        return -10;
    }

    *out_dir_buf = buf;
    *out_dir_len = dir_len;
    return (int64_t)dir_len;
}

void vcol_free_buffer(void *ptr) {
    free(ptr);
}

/* =====================================================================
 * 4. Dynamic Disk-Streaming Read Cursor (pread + POSIX_FADV_DONTNEED)
 * ===================================================================== */

VcolStreamCursor* vcol_stream_open(
    const char *filepath,
    uint8_t codec_flag,
    uint32_t num_chunks,
    const uint64_t *chunk_abs_offsets,
    const uint64_t *chunk_lens,
    const uint32_t *chunk_start_rows,
    const uint32_t *chunk_n_rows,
    uint32_t num_tables,
    const uint8_t *table_bit_widths,
    uint32_t num_preds,
    const uint32_t *pred_dim_indices,
    const uint32_t *pred_target_lsbs,
    uint64_t min_window_bytes,
    uint64_t max_window_bytes,
    uint64_t target_batch_us
) {
    if (!filepath || num_tables == 0 || !table_bit_widths) return NULL;
    if (num_chunks > 0 && (!chunk_abs_offsets || !chunk_lens || !chunk_start_rows || !chunk_n_rows)) return NULL;
    if (num_preds > 0 && (!pred_dim_indices || !pred_target_lsbs)) return NULL;

    int fd = open(filepath, O_RDONLY);
    if (fd < 0) return NULL;

    VcolStreamCursor *c = (VcolStreamCursor *)calloc(1, sizeof(VcolStreamCursor));
    if (!c) { close(fd); return NULL; }

    c->fd = fd;
    c->codec_flag = codec_flag;
    c->num_chunks = num_chunks;
    c->num_tables = num_tables;
    c->num_preds = num_preds;

    if (num_chunks > 0) {
        c->chunk_abs_offsets = (uint64_t *)malloc(num_chunks * sizeof(uint64_t));
        c->chunk_lens        = (uint64_t *)malloc(num_chunks * sizeof(uint64_t));
        c->chunk_start_rows  = (uint32_t *)malloc(num_chunks * sizeof(uint32_t));
        c->chunk_n_rows      = (uint32_t *)malloc(num_chunks * sizeof(uint32_t));
        if (!c->chunk_abs_offsets || !c->chunk_lens || !c->chunk_start_rows || !c->chunk_n_rows) {
            vcol_stream_close(c);
            return NULL;
        }
        memcpy(c->chunk_abs_offsets, chunk_abs_offsets, num_chunks * sizeof(uint64_t));
        memcpy(c->chunk_lens,        chunk_lens,        num_chunks * sizeof(uint64_t));
        memcpy(c->chunk_start_rows,  chunk_start_rows,  num_chunks * sizeof(uint32_t));
        memcpy(c->chunk_n_rows,      chunk_n_rows,      num_chunks * sizeof(uint32_t));
    }

    c->table_bit_widths = (uint8_t *)malloc(num_tables * sizeof(uint8_t));
    if (!c->table_bit_widths) { vcol_stream_close(c); return NULL; }
    memcpy(c->table_bit_widths, table_bit_widths, num_tables * sizeof(uint8_t));

    if (num_preds > 0) {
        c->pred_dim_indices = (uint32_t *)malloc(num_preds * sizeof(uint32_t));
        c->pred_target_lsbs = (uint32_t *)malloc(num_preds * sizeof(uint32_t));
        if (!c->pred_dim_indices || !c->pred_target_lsbs) { vcol_stream_close(c); return NULL; }
        memcpy(c->pred_dim_indices, pred_dim_indices, num_preds * sizeof(uint32_t));
        memcpy(c->pred_target_lsbs, pred_target_lsbs, num_preds * sizeof(uint32_t));
    }

    vcol_tuner_init(&c->tuner, min_window_bytes, max_window_bytes, target_batch_us, 75.0, 55.0);
    return c;
}

int64_t vcol_stream_next_zc(
    VcolStreamCursor *c,
    uint32_t *out_rows,
    uint64_t out_capacity,
    uint64_t *out_cur_window_bytes,
    uint64_t *out_mem_avail_bytes
) {
    if (!c || !out_rows || out_capacity == 0) return -1;
    if (c->codec_flag != VCOL_CODEC_NONE) return -2;
    if (c->cur_chunk_idx >= c->num_chunks) {
        if (out_cur_window_bytes) *out_cur_window_bytes = c->tuner.current_window_bytes;
        if (out_mem_avail_bytes)  *out_mem_avail_bytes  = c->tuner.last_mem_avail_bytes;
        return 0; /* EOF */
    }

    uint64_t t0 = now_monotonic_us();
    uint64_t budget_bytes = c->tuner.current_window_bytes;
    uint64_t bytes_scanned = 0;
    uint64_t emitted = 0;

    while (c->cur_chunk_idx < c->num_chunks && emitted < out_capacity) {
        uint32_t ci = c->cur_chunk_idx;
        uint64_t clen = c->chunk_lens[ci];
        uint64_t coff = c->chunk_abs_offsets[ci];

        if (!c->has_loaded_chunk || c->loaded_chunk_idx != ci) {
            if (clen > c->io_buf_cap) {
                uint8_t *nbuf = (uint8_t *)realloc(c->io_buf, (size_t)clen);
                if (!nbuf) return -3;
                c->io_buf = nbuf;
                c->io_buf_cap = clen;
            }
            ssize_t nread = pread(c->fd, c->io_buf, (size_t)clen, (off_t)coff);
            if (nread != (ssize_t)clen) return -4;

            /* Advise kernel we don't need this disk page cached after streaming it */
            #ifdef POSIX_FADV_DONTNEED
            (void)posix_fadvise(c->fd, (off_t)coff, (off_t)clen, POSIX_FADV_DONTNEED);
            #endif

            c->loaded_chunk_idx = ci;
            c->has_loaded_chunk = 1;
            c->cur_row_in_chunk = 0;
        }

        if (clen < 8 || c->num_tables > 1024) return -5;
        uint64_t n_rows = read_u64_le(c->io_buf);
        uint64_t dim_offsets[1024];
        uint64_t pos = 8;
        for (uint32_t d = 0; d < c->num_tables; ++d) {
            uint8_t bw = c->table_bit_widths[d];
            uint64_t blen = (bw == 4) ? ((n_rows + 1ULL) / 2ULL) : (n_rows * (uint64_t)(bw / 8U));
            uint64_t alen = align8(blen);
            if (pos > clen || alen > clen - pos) return -6;
            dim_offsets[d] = pos;
            pos += alen;
        }

        uint64_t row = c->cur_row_in_chunk;
        uint32_t start_row = c->chunk_start_rows[ci];
        for (; row < n_rows && emitted < out_capacity; ++row) {
            int ok = 1;
            for (uint32_t p = 0; p < c->num_preds; ++p) {
                uint32_t d = c->pred_dim_indices[p];
                uint32_t target = c->pred_target_lsbs[p];
                uint8_t bw = c->table_bit_widths[d];
                const uint8_t *col_ptr = c->io_buf + dim_offsets[d];
                uint32_t val = 0;
                if (bw == 4) {
                    uint8_t b = col_ptr[row >> 1];
                    val = (row & 1ULL) ? (uint32_t)(b & 0x0FU) : (uint32_t)(b >> 4);
                } else if (bw == 8) {
                    val = (uint32_t)col_ptr[row];
                } else if (bw == 16) {
                    val = (uint32_t)((const uint16_t *)col_ptr)[row];
                } else {
                    val = ((const uint32_t *)col_ptr)[row];
                }
                if (val != target) { ok = 0; break; }
            }
            if (ok) {
                out_rows[emitted++] = start_row + (uint32_t)row;
            }
        }

        if (row >= n_rows) {
            c->cur_chunk_idx++;
            c->cur_row_in_chunk = 0;
            c->has_loaded_chunk = 0;
            bytes_scanned += clen;
            if (bytes_scanned >= budget_bytes) break;
        } else {
            c->cur_row_in_chunk = row;
            break; /* Output buffer full */
        }
    }

    uint64_t elapsed_us = now_monotonic_us() - t0;
    uint64_t next_win = vcol_tuner_update(&c->tuner, bytes_scanned, elapsed_us);

    /* Shrink reusable io_buf if it grew far larger than the autoshrunk window */
    if (c->io_buf && c->io_buf_cap > next_win * 2ULL && !c->has_loaded_chunk) {
        free(c->io_buf);
        c->io_buf = NULL;
        c->io_buf_cap = 0;
    }

    if (out_cur_window_bytes) *out_cur_window_bytes = next_win;
    if (out_mem_avail_bytes)  *out_mem_avail_bytes  = c->tuner.last_mem_avail_bytes;
    return (int64_t)emitted;
}

void vcol_stream_close(VcolStreamCursor *c) {
    if (!c) return;
    if (c->fd >= 0) { close(c->fd); c->fd = -1; }
    free(c->chunk_abs_offsets);
    free(c->chunk_lens);
    free(c->chunk_start_rows);
    free(c->chunk_n_rows);
    free(c->table_bit_widths);
    free(c->pred_dim_indices);
    free(c->pred_target_lsbs);
    free(c->io_buf);
    free(c);
}

/* =====================================================================
 * 5. Fast C Primitives & Zero-Copy Chunk Scanner & BSearch
 * ===================================================================== */

void vcol_pack_nibbles(const uint8_t *src, uint64_t n, uint8_t *dst) {
    if (!src || !dst || n == 0) return;
    uint64_t pairs = n / 2;
    for (uint64_t i = 0; i < pairs; ++i) {
        dst[i] = (uint8_t)((src[2 * i] << 4) | (src[2 * i + 1] & 0x0FU));
    }
    if (n & 1ULL) dst[pairs] = (uint8_t)(src[n - 1] << 4);
}

void vcol_unpack_nibbles(const uint8_t *src, uint64_t n, uint8_t *dst) {
    if (!src || !dst || n == 0) return;
    uint64_t pairs = n / 2;
    for (uint64_t i = 0; i < pairs; ++i) {
        uint8_t b = src[i];
        dst[2 * i]     = (uint8_t)(b >> 4);
        dst[2 * i + 1] = (uint8_t)(b & 0x0FU);
    }
    if (n & 1ULL) dst[n - 1] = (uint8_t)(src[pairs] >> 4);
}

void vcol_bss_encode(const uint8_t *src, uint64_t count, uint32_t itemsize, uint8_t *dst) {
    if (!src || !dst || count == 0 || itemsize == 0) return;
    for (uint32_t b = 0; b < itemsize; ++b) {
        uint8_t *out_plane = dst + (uint64_t)b * count;
        for (uint64_t i = 0; i < count; ++i) out_plane[i] = src[i * itemsize + b];
    }
}

void vcol_bss_decode(const uint8_t *src, uint64_t count, uint32_t itemsize, uint8_t *dst) {
    if (!src || !dst || count == 0 || itemsize == 0) return;
    for (uint32_t b = 0; b < itemsize; ++b) {
        const uint8_t *in_plane = src + (uint64_t)b * count;
        for (uint64_t i = 0; i < count; ++i) dst[i * itemsize + b] = in_plane[i];
    }
}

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
) {
    if (!chunk_buf || chunk_len < 8 || !table_bit_widths || !out_rows) return -1;
    if (num_preds > 0 && (!pred_dim_indices || !pred_target_lsbs)) return -1;

    uint64_t n_rows = read_u64_le(chunk_buf);
    if (n_rows == 0) return 0;

    if (num_tables > 1024) return -2;
    uint64_t dim_offsets[1024];
    uint64_t cursor = 8;

    for (uint32_t d = 0; d < num_tables; ++d) {
        uint8_t bw = table_bit_widths[d];
        uint64_t byte_len = 0;
        if (bw == 4) byte_len = (n_rows + 1ULL) / 2ULL;
        else if (bw == 8 || bw == 16 || bw == 32) byte_len = n_rows * (uint64_t)(bw / 8U);
        else return -3;

        uint64_t aligned_len = align8(byte_len);
        if (cursor > chunk_len || aligned_len > chunk_len - cursor) return -4;
        dim_offsets[d] = cursor;
        cursor += aligned_len;
    }

    for (uint32_t p = 0; p < num_preds; ++p) {
        if (pred_dim_indices[p] >= num_tables) return -5;
    }

    uint64_t matched = 0;
    for (uint64_t row = 0; row < n_rows; ++row) {
        int ok = 1;
        for (uint32_t p = 0; p < num_preds; ++p) {
            uint32_t d = pred_dim_indices[p];
            uint32_t target = pred_target_lsbs[p];
            uint8_t bw = table_bit_widths[d];
            const uint8_t *col_ptr = chunk_buf + dim_offsets[d];
            uint32_t val = 0;

            if (bw == 4) {
                uint8_t byte = col_ptr[row >> 1];
                val = (row & 1ULL) ? (uint32_t)(byte & 0x0FU) : (uint32_t)(byte >> 4);
            } else if (bw == 8) {
                val = (uint32_t)col_ptr[row];
            } else if (bw == 16) {
                val = (uint32_t)((const uint16_t *)col_ptr)[row];
            } else {
                val = ((const uint32_t *)col_ptr)[row];
            }

            if (val != target) { ok = 0; break; }
        }
        if (ok) {
            if (matched >= out_capacity) return -6;
            out_rows[matched++] = start_row + (uint32_t)row;
        }
    }
    return (int64_t)matched;
}

#define DEFINE_BSEARCH(FN_NAME, TYPE) \
int64_t FN_NAME(const TYPE *arr, uint64_t n, TYPE target) { \
    if (!arr || n == 0) return -1; \
    uint64_t lo = 0, hi = n; \
    while (lo < hi) { \
        uint64_t mid = lo + ((hi - lo) >> 1); \
        if (arr[mid] < target) lo = mid + 1; \
        else hi = mid; \
    } \
    if (lo < n && arr[lo] == target) return (int64_t)lo; \
    return -1; \
}

DEFINE_BSEARCH(vcol_bsearch_u8,  uint8_t)
DEFINE_BSEARCH(vcol_bsearch_u16, uint16_t)
DEFINE_BSEARCH(vcol_bsearch_u32, uint32_t)
DEFINE_BSEARCH(vcol_bsearch_i64, int64_t)
DEFINE_BSEARCH(vcol_bsearch_f64, double)
