#define _POSIX_C_SOURCE 200809L
#include "vcol_core.h"

#include <errno.h>
#include <pthread.h>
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

static uint32_t g_crc_table[256];
static pthread_once_t g_crc_once = PTHREAD_ONCE_INIT;

static void crc32_init_table(void) {
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
        g_crc_table[i] = c;
    }
}

uint32_t vcol_crc32(const uint8_t *data, uint64_t len);
#ifdef VCOL_FUZZ_SKIP_CRC
#define VCOL_HDR_CRC_OK(p, n, c) (((void)(p), (void)(n), (void)(c), 1))
#else
#define VCOL_HDR_CRC_OK(p, n, c) (crc32_simple((p), (n)) == (c))
#endif
static uint32_t crc32_simple(const uint8_t *data, uint64_t len) {
    pthread_once(&g_crc_once, crc32_init_table);
    uint32_t crc = 0xFFFFFFFFU;
    for (uint64_t i = 0; i < len; ++i) crc = g_crc_table[(crc ^ data[i]) & 0xFFU] ^ (crc >> 8);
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
 * Header validation (VCL7). Mirrors vcol_format.parse_header; every offset,
 * length and count is bounds-checked with overflow-safe comparisons.
 * ===================================================================== */

#define VCOL_MAX_SECTIONS 32
#define VCOL_MAX_COLUMNS  65535ULL
#define VCOL_MAX_CHUNKS   (1ULL << 28)

typedef struct { uint32_t kind; uint64_t off, len, count; } VcolSection;

static int in_range(uint64_t off, uint64_t len, uint64_t total) {
    return off <= total && len <= total - off;
}

static const VcolSection* find_sec(const VcolSection *s, uint32_t n, uint32_t kind) {
    for (uint32_t i = 0; i < n; ++i) if (s[i].kind == kind) return &s[i];
    return NULL;
}

/* Strict UTF-8 (RFC 3629): no overlong forms, no surrogates, nothing above U+10FFFF. */
int vcol_valid_utf8(const uint8_t *s, uint64_t n);
static int valid_utf8(const uint8_t *s, uint64_t n) {
    uint64_t i = 0;
    while (i < n) {
        uint8_t b = s[i];
        if (b < 0x80) { ++i; continue; }
        uint32_t cp; uint64_t need;
        if (b >= 0xC2 && b <= 0xDF)      { need = 1; cp = b & 0x1FU; }
        else if (b >= 0xE0 && b <= 0xEF) { need = 2; cp = b & 0x0FU; }
        else if (b >= 0xF0 && b <= 0xF4) { need = 3; cp = b & 0x07U; }
        else return 0;
        if (need > n - i - 1) return 0;
        for (uint64_t k = 1; k <= need; ++k) {
            if ((s[i + k] & 0xC0U) != 0x80U) return 0;
            cp = (cp << 6) | (s[i + k] & 0x3FU);
        }
        if ((need == 2 && cp < 0x800U) || (need == 3 && (cp < 0x10000U || cp > 0x10FFFFU)) ||
            (cp >= 0xD800U && cp <= 0xDFFFU)) return 0;
        i += need + 1;
    }
    return 1;
}

static int validate_header(const uint8_t *h, uint64_t hl, uint64_t data_len) {
    static const struct { uint32_t kind; uint32_t rec; } KNOWN[] = {
        {1, 1}, {2, 32}, {3, 64}, {4, 40}, {5, 32}, {6, 4}, {7, 16}, {8, 4}, {9, 32}, {0x80000001U, 1}
    };
    if (hl < 8) return 0;
    uint32_t n = read_u32_le(h);
    if (n > VCOL_MAX_SECTIONS) return 0;
    uint64_t dir_end = 8 + (uint64_t)n * 32;
    if (dir_end > hl) return 0;

    VcolSection secs[VCOL_MAX_SECTIONS];
    uint32_t ns = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *e = h + 8 + (uint64_t)i * 32;
        uint32_t kind = read_u32_le(e), flags = read_u32_le(e + 4);
        uint64_t off = read_u64_le(e + 8), len = read_u64_le(e + 16);
        uint32_t count = read_u32_le(e + 24), rec = read_u32_le(e + 28);
        if (flags != 0) return 0;
        int known = 0;
        for (size_t k = 0; k < sizeof(KNOWN) / sizeof(KNOWN[0]); ++k) {
            if (KNOWN[k].kind == kind) {
                if (KNOWN[k].rec != rec) return 0;
                known = 1;
            }
        }
        if (!known) {
            if (kind & 0x80000000U) continue;      /* unknown optional section */
            return 0;
        }
        if (find_sec(secs, ns, kind)) return 0;    /* duplicate */
        if ((off & 7) || off < dir_end || !in_range(off, len, hl)) return 0;
        if (len != (uint64_t)count * rec) return 0;
        secs[ns].kind = kind; secs[ns].off = off; secs[ns].len = len; secs[ns].count = count;
        ++ns;
    }
    for (uint32_t i = 0; i < ns; ++i)
        for (uint32_t j = i + 1; j < ns; ++j)
            if (secs[i].off < secs[j].off + secs[j].len && secs[j].off < secs[i].off + secs[i].len &&
                secs[i].len && secs[j].len) return 0;      /* overlap */

    const VcolSection *str = find_sec(secs, ns, 1), *tab = find_sec(secs, ns, 2);
    const VcolSection *col = find_sec(secs, ns, 3), *chk = find_sec(secs, ns, 4);
    const VcolSection *msb = find_sec(secs, ns, 5), *ref = find_sec(secs, ns, 6);
    if (!str || !tab || !col || !chk || !msb || !ref) return 0;
    if (col->count > VCOL_MAX_COLUMNS || chk->count > VCOL_MAX_CHUNKS) return 0;

    for (uint64_t i = 0; i < col->count; ++i) {
        const uint8_t *r = h + col->off + i * 64;
        uint64_t name_off = read_u32_le(r), name_len = read_u32_le(r + 4);
        uint64_t boff = read_u64_le(r + 24), blen = read_u64_le(r + 32);
        if (!in_range(name_off, name_len, str->len)) return 0;
        if (!valid_utf8(h + str->off + name_off, name_len)) return 0;
        if ((boff & 7) || !in_range(boff, blen, data_len)) return 0;
        if (r[17] != 0 && r[17] != 1 && r[17] != 2 && r[17] != 16 && r[17] != 17 && r[17] != 18) return 0;   /* codec */
        if (r[16] < 1 || r[16] > 15) return 0;                         /* logical type */
        if (r[18] & ~3U) return 0;                                     /* col_flags */
        if (r[19] > 18 || (r[19] && r[16] != 14)) return 0;            /* decimal_exp */
        uint32_t vcol = read_u32_le(r + 56);
        int has_validity = (r[18] & 2U) != 0;
        if (has_validity != (vcol != 0xFFFFFFFFU)) return 0;
        if (has_validity && vcol >= col->count) return 0;
        if (has_validity && h[col->off + (uint64_t)vcol * 64 + 16] != 15) return 0;   /* must be a validity column */
        if (r[16] == 15 && (read_u32_le(r + 8) != 0xFFFFFFFFU || has_validity)) return 0;
    }
    uint64_t expect_start = 0;
    for (uint64_t i = 0; i < chk->count; ++i) {
        const uint8_t *r = h + chk->off + i * 40;
        uint64_t nrows = read_u32_le(r + 4), boff = read_u64_le(r + 8), blen = read_u64_le(r + 16);
        if (read_u32_le(r) != (uint32_t)i) return 0;
        if ((boff & 7) || !in_range(boff, blen, data_len)) return 0;
        if (read_u64_le(r + 24) != expect_start) return 0;
        expect_start += nrows;
    }
    for (uint64_t i = 0; i < tab->count; ++i) {
        const uint8_t *r = h + tab->off + i * 32;
        uint32_t first = read_u32_le(r + 16), ncols = read_u32_le(r + 20);
        if (r[4] > 3 || (r[5] != 1 && r[5] != 2 && r[5] != 4) || r[6] < 1 || r[6] > 8 || r[7] > 1) return 0;
        if (!in_range(first, ncols, col->count)) return 0;
        uint32_t tid = read_u32_le(r);
        if (tid == 0xFFFFFFFFU) return 0;                              /* reserved for auxiliary columns */
        for (uint32_t j = 0; j < i; ++j)
            if (read_u32_le(h + tab->off + (uint64_t)j * 32) == tid) return 0;   /* duplicate table id */
        for (uint64_t j = first; j < (uint64_t)first + ncols; ++j)
            if (read_u32_le(h + col->off + j * 64 + 8) != tid) return 0;         /* column owned by another table */
    }
    /* row-count consistency: chunk total vs table 0 vs per-row columns */
    uint64_t total_rows = expect_start;
    for (uint64_t i = 0; i < tab->count; ++i) {
        const uint8_t *r = h + tab->off + i * 32;
        if (read_u32_le(r) != 0) continue;
        uint64_t nuniq = read_u64_le(r + 24);
        if (total_rows && nuniq != total_rows) return 0;
        total_rows = nuniq;
        uint32_t first = read_u32_le(r + 16), ncols = read_u32_le(r + 20);
        for (uint64_t j = first; j < (uint64_t)first + ncols; ++j)
            if (read_u64_le(h + col->off + j * 64 + 40) != total_rows) return 0;
    }
    for (uint64_t i = 0; i < col->count; ++i) {
        const uint8_t *r = h + col->off + i * 64;
        if (r[16] != 15) continue;                                     /* validity bitmap column */
        if (read_u64_le(r + 40) != total_rows || read_u64_le(r + 48) != (total_rows + 7) / 8) return 0;
        if (r[17] == 16 || r[17] == 17 || r[17] == 18) return 0;
    }
    /* MSB directory: strictly sorted by (table_id, msb tuple) so readers can binary-search it */
    for (uint64_t i = 1; i < msb->count; ++i) {
        const uint8_t *a = h + msb->off + (i - 1) * 32, *b = a + 32;
        uint32_t ta = read_u32_le(a), tb = read_u32_le(b), na = read_u32_le(a + 4), nb = read_u32_le(b + 4);
        int cmp = (ta > tb) - (ta < tb);
        for (uint32_t k = 0; cmp == 0 && k < na && k < nb; ++k) {
            uint32_t xa = read_u32_le(a + 8 + 4 * k), xb = read_u32_le(b + 8 + 4 * k);
            cmp = (xa > xb) - (xa < xb);
        }
        if (cmp == 0) cmp = (na > nb) - (na < nb);
        if (cmp >= 0) return 0;
    }
    const VcolSection *trn = find_sec(secs, ns, 7), *tcs = find_sec(secs, ns, 8), *rpm = find_sec(secs, ns, 9);
    if ((trn != NULL) != (tcs != NULL) && (trn ? trn->count : tcs->count) != 0) return 0;
    if (trn && tcs) {
        for (uint64_t i = 0; i < trn->count; ++i) {
            const uint8_t *r = h + trn->off + i * 16;
            uint64_t nm_off = read_u32_le(r), nm_len = read_u32_le(r + 4);
            uint32_t kind = r[8], nsub = r[9], param = read_u16_le(r + 10), first = read_u32_le(r + 12);
            if (!in_range(nm_off, nm_len, str->len) || !valid_utf8(h + str->off + nm_off, nm_len)) return 0;
            if (kind > 6 || nsub == 0 || !in_range(first, nsub, tcs->count)) return 0;
            if ((param & ~0x1FFFU) != 0 || ((param >> 8) & 0xFU) > 13U) return 0;
            for (uint32_t k = 0; k < nsub; ++k)
                if (read_u32_le(h + tcs->off + ((uint64_t)first + k) * 4) >= col->count) return 0;
        }
    }
    if (rpm && rpm->count) {
        const uint8_t *r = h + rpm->off;
        if (rpm->count != 1 || read_u32_le(r) >= col->count || r[4] > 2) return 0;
        if (read_u64_le(r + 8) != total_rows) return 0;
    }
    for (uint64_t i = 0; i < msb->count; ++i) {
        const uint8_t *r = h + msb->off + i * 32;
        if (read_u32_le(r + 4) > 4) return 0;
        if (!in_range(read_u32_le(r + 24), read_u32_le(r + 28), ref->count)) return 0;
    }
    for (uint64_t i = 0; i < ref->count; ++i)
        if (read_u32_le(h + ref->off + i * 4) >= chk->count) return 0;
    return 1;
}

uint32_t vcol_crc32(const uint8_t *data, uint64_t len) { return crc32_simple(data, len); }
int vcol_valid_utf8(const uint8_t *s, uint64_t n) { return valid_utf8(s, n); }

/* =====================================================================
 * 1. VCL7 Memory-Mapped Reader (Zero-RCE, Strict Bounds Checking, Zero Leaks)
 * ===================================================================== */

VcolMmapReader* vcol_open(const char *filepath, int *out_err) {
    return vcol_open_at(filepath, 0, 0, out_err);
}

VcolMmapReader* vcol_open_at(const char *filepath, uint64_t offset, uint64_t length, int *out_err) {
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

    uint64_t map_len = (uint64_t)st.st_size;
    if (offset > map_len || (offset & 7) != 0) {
        close(fd);
        if (out_err) *out_err = EINVAL;
        return NULL;
    }
    if (length == 0) length = map_len - offset;
    if (length < VCOL_PREFIX_SIZE || length > map_len - offset) {
        close(fd);
        if (out_err) *out_err = EBADMSG;
        return NULL;
    }
    uint64_t file_size = length;
    void *mapped = mmap(NULL, (size_t)map_len, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) {
        int err = errno;
        close(fd);
        if (out_err) *out_err = err;
        return NULL;
    }

    const uint8_t *base = (const uint8_t *)mapped + offset;
    if (base[0] != VCOL_MAGIC_0 || base[1] != VCOL_MAGIC_1 ||
        base[2] != VCOL_MAGIC_2 || base[3] != VCOL_MAGIC_3) {
        munmap(mapped, (size_t)map_len);
        close(fd);
        if (out_err) *out_err = EPROTO;
        return NULL;
    }

    uint16_t version = read_u16_le(base + 4);
    uint8_t codec_flag = base[6];
    uint8_t flags = base[7];
    uint64_t header_len = read_u64_le(base + 8);
    uint64_t data_len = read_u64_le(base + 16);
    uint32_t header_crc = read_u32_le(base + 24);

    int ok = codec_flag <= 2 && (flags & ~VCOL_FLAG_PARQUET) == 0 &&
             (header_len & 7) == 0 && header_len <= VCOL_MAX_HEADER_BYTES &&
             header_len <= file_size - VCOL_PREFIX_SIZE &&
             data_len == file_size - VCOL_PREFIX_SIZE - header_len;
    if (ok) {
        if (flags & VCOL_FLAG_PARQUET) {
            ok = (header_len == 0);
        } else {
            ok = header_len > 0 &&
                 VCOL_HDR_CRC_OK(base + VCOL_PREFIX_SIZE, header_len, header_crc) &&
                 validate_header(base + VCOL_PREFIX_SIZE, header_len, data_len);
        }
    }
    if (!ok) {
        munmap(mapped, (size_t)map_len);
        close(fd);
        if (out_err) *out_err = EPROTO;
        return NULL;
    }
    uint8_t backend_flag = flags;

    VcolMmapReader *r = (VcolMmapReader *)calloc(1, sizeof(VcolMmapReader));
    if (!r) {
        munmap(mapped, (size_t)map_len);
        close(fd);
        if (out_err) *out_err = ENOMEM;
        return NULL;
    }

    r->fd = fd;
    r->base = (uint8_t *)mapped + offset;
    r->map_base = (uint8_t *)mapped;
    r->map_len = map_len;
    r->file_size = file_size;
    r->version = version;
    r->backend_flag = backend_flag;
    r->codec_flag = codec_flag;
    r->header_len = header_len;
    r->data_len = data_len;
    r->data_base = VCOL_PREFIX_SIZE + header_len;
    return r;
}

void vcol_close(VcolMmapReader *reader) {
    if (!reader) return;
    if (reader->map_base && reader->map_len > 0) {
        munmap(reader->map_base, (size_t)reader->map_len);
        reader->map_base = NULL;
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
    uint64_t avail = reader->data_len;
    if (rel_off > avail || len > avail - rel_off) {
        return NULL;
    }
    return reader->base + reader->data_base + rel_off;
}

uint64_t vcol_get_file_size(const VcolMmapReader *reader) { return reader ? reader->file_size : 0; }
uint8_t  vcol_get_backend_flag(const VcolMmapReader *reader) { return reader ? reader->backend_flag : 0; }
uint8_t  vcol_get_codec_flag(const VcolMmapReader *reader) { return reader ? reader->codec_flag : 0; }

/* =====================================================================
 * 2. VCL7 Single-File 8-Byte Aligned Binary Writer
 * ===================================================================== */

int64_t vcol_write_file(
    const char *filepath,
    uint8_t flags,
    uint8_t codec_flag,
    const uint8_t *header,
    uint64_t header_len,
    const uint8_t *const *blobs,
    const uint64_t *blob_lens,
    uint64_t num_blobs
) {
    if (!filepath) return -1;
    int parquet = (flags & VCOL_FLAG_PARQUET) != 0;
    if ((flags & ~VCOL_FLAG_PARQUET) != 0 || codec_flag > 2) return -2;
    if (header_len > VCOL_MAX_HEADER_BYTES || (header_len & 7) != 0) return -2;
    if (parquet ? header_len != 0 : (header_len == 0 || !header)) return -2;
    if (num_blobs > 0 && (!blobs || !blob_lens)) return -2;

    uint64_t data_len = 0;
    for (uint64_t i = 0; i < num_blobs; ++i) {
        uint64_t add = parquet ? blob_lens[i] : align8(blob_lens[i]);
        if (add < blob_lens[i] || data_len + add < data_len) return -2;   /* overflow */
        data_len += add;
    }

    FILE *fp = fopen(filepath, "wb");
    if (!fp) return -3;

    uint8_t prefix[VCOL_PREFIX_SIZE];
    memset(prefix, 0, sizeof(prefix));
    prefix[0] = VCOL_MAGIC_0; prefix[1] = VCOL_MAGIC_1; prefix[2] = VCOL_MAGIC_2; prefix[3] = VCOL_MAGIC_3;
    write_u16_le(prefix + 4, 0);                      /* minor version */
    prefix[6] = codec_flag;
    prefix[7] = flags;
    write_u64_le(prefix + 8, header_len);
    write_u64_le(prefix + 16, data_len);
    write_u32_le(prefix + 24, header_len ? crc32_simple(header, header_len) : 0);

    static const uint8_t ZEROS[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    int64_t rc = 0;
    if (fwrite(prefix, 1, VCOL_PREFIX_SIZE, fp) != VCOL_PREFIX_SIZE) rc = -4;
    if (!rc && header_len > 0 && fwrite(header, 1, (size_t)header_len, fp) != (size_t)header_len) rc = -5;
    for (uint64_t i = 0; !rc && i < num_blobs; ++i) {
        uint64_t blen = blob_lens[i];
        if (blen > 0 && (!blobs[i] || fwrite(blobs[i], 1, (size_t)blen, fp) != (size_t)blen)) { rc = -7; break; }
        uint64_t pad = parquet ? 0 : align8(blen) - blen;
        if (pad > 0 && fwrite(ZEROS, 1, (size_t)pad, fp) != (size_t)pad) { rc = -8; break; }
    }
    if (fclose(fp) != 0 && !rc) rc = -9;
    if (rc) {
        remove(filepath);                              /* never leave a truncated file behind */
        return rc;
    }
    return (int64_t)(VCOL_PREFIX_SIZE + header_len + data_len);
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
    uint8_t trailer[VCOL_TRAILER_SIZE];
    memset(trailer, 0, sizeof(trailer));
    write_u64_le(trailer, dir_offset);
    write_u64_le(trailer + 8, dir_len);
    write_u32_le(trailer + 16, crc);
    write_u32_le(trailer + 20, w->num_row_groups);
    trailer[28] = VCOL_STREAM_END_0;
    trailer[29] = VCOL_STREAM_END_1;
    trailer[30] = VCOL_STREAM_END_2;
    trailer[31] = VCOL_STREAM_END_3;

    if (fwrite(trailer, 1, VCOL_TRAILER_SIZE, w->fp) != VCOL_TRAILER_SIZE) {
        vcol_rg_writer_abort(w);
        return -4;
    }

    int64_t final_size = (int64_t)(w->bytes_written + dir_len + VCOL_TRAILER_SIZE);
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
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)(VCOL_PREFIX_SIZE + VCOL_TRAILER_SIZE)) {
        close(fd);
        return -3;
    }
    uint64_t file_size = (uint64_t)st.st_size;

    uint8_t prefix[16], trailer[VCOL_TRAILER_SIZE];
    if (pread(fd, prefix, 16, 0) != 16 ||
        pread(fd, trailer, VCOL_TRAILER_SIZE, (off_t)(file_size - VCOL_TRAILER_SIZE)) != (ssize_t)VCOL_TRAILER_SIZE) {
        close(fd);
        return -4;
    }

    if (prefix[0] != VCOL_STREAM_MAGIC_0 || prefix[1] != VCOL_STREAM_MAGIC_1 ||
        prefix[2] != VCOL_STREAM_MAGIC_2 || prefix[3] != VCOL_STREAM_MAGIC_3 ||
        trailer[28] != VCOL_STREAM_END_0 || trailer[29] != VCOL_STREAM_END_1 ||
        trailer[30] != VCOL_STREAM_END_2 || trailer[31] != VCOL_STREAM_END_3) {
        close(fd);
        return -5;
    }

    uint64_t dir_offset = read_u64_le(trailer);
    uint64_t dir_len = read_u64_le(trailer + 8);
    uint32_t expected_crc = read_u32_le(trailer + 16);
    uint64_t body_end = file_size - VCOL_TRAILER_SIZE;
    if (dir_offset < VCOL_PREFIX_SIZE || dir_offset > body_end || dir_len != body_end - dir_offset) {
        close(fd);
        return -6;
    }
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
    const uint32_t *chunk_crcs,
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
    if (num_chunks > 0 && (!chunk_abs_offsets || !chunk_lens || !chunk_start_rows || !chunk_n_rows || !chunk_crcs)) return NULL;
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
        c->chunk_crcs        = (uint32_t *)malloc(num_chunks * sizeof(uint32_t));
        if (!c->chunk_abs_offsets || !c->chunk_lens || !c->chunk_start_rows || !c->chunk_n_rows || !c->chunk_crcs) {
            vcol_stream_close(c);
            return NULL;
        }
        memcpy(c->chunk_abs_offsets, chunk_abs_offsets, num_chunks * sizeof(uint64_t));
        memcpy(c->chunk_lens,        chunk_lens,        num_chunks * sizeof(uint64_t));
        memcpy(c->chunk_start_rows,  chunk_start_rows,  num_chunks * sizeof(uint32_t));
        memcpy(c->chunk_n_rows,      chunk_n_rows,      num_chunks * sizeof(uint32_t));
        memcpy(c->chunk_crcs,        chunk_crcs,        num_chunks * sizeof(uint32_t));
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
            if (crc32_simple(c->io_buf, clen) != c->chunk_crcs[ci]) return -7;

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
    free(c->chunk_crcs);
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
