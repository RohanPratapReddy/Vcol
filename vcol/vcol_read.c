/*
 * vcol_read.c - pure-C VCL7 reader (full decode, projection, filtered scan, inspect, verify).
 *
 * Trust model: vcol_open_at() has already checked the prefix, the header CRC and the structure of every
 * section. This file still bounds-checks everything it derives from the file (sizes, ids, offsets,
 * decompressed lengths) and never trusts a declared length for an allocation without a cap.
 */
#define _GNU_SOURCE
#include "vcol_read.h"

#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

/* Fuzz builds (-DVCOL_FUZZ_SKIP_CRC) skip checksum comparison so mutated bytes reach the decoders. Never for release. */
#ifdef VCOL_FUZZ_SKIP_CRC
#define CRC_BAD(buf, len, exp) (((void)(buf), (void)(len), (void)(exp), 0))
#else
#define CRC_BAD(buf, len, exp) (vcol_crc32((buf), (len)) != (exp))
#endif

/* ------------------------------------------------------------------ small helpers */

static void errf(char *err, size_t n, const char *fmt, ...) {
    if (!err || n == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }
static uint64_t align8(uint64_t n) { return (n + 7) & ~(uint64_t)7; }

static void *xcalloc(uint64_t n, uint64_t sz) {
    if (sz != 0 && n > (uint64_t)-1 / sz) return NULL;
    if (n == 0 || sz == 0) return calloc(1, 1);
    return calloc((size_t)n, (size_t)sz);
}
static void *xmalloc(uint64_t n, uint64_t sz) {
    if (sz != 0 && n > (uint64_t)-1 / sz) return NULL;
    uint64_t t = n * sz;
    return malloc(t ? (size_t)t : 1);
}

/* ------------------------------------------------------------------ libzstd via dlopen */

typedef struct ZDCtx ZDCtx;
static struct {
    int tried;
    void *h;
    size_t (*decompress)(void *, size_t, const void *, size_t);
    ZDCtx *(*create)(void);
    size_t (*release)(ZDCtx *);
    size_t (*decompress_dict)(ZDCtx *, void *, size_t, const void *, size_t, const void *, size_t);
    unsigned (*is_error)(size_t);
    unsigned long long (*content_size)(const void *, size_t);
} Z;

static int zstd_load(char *err, size_t errlen) {
    if (!Z.tried) {
        Z.tried = 1;
        Z.h = dlopen("libzstd.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!Z.h) Z.h = dlopen("libzstd.so", RTLD_NOW | RTLD_LOCAL);
        if (Z.h) {
            *(void **)&Z.decompress = dlsym(Z.h, "ZSTD_decompress");
            *(void **)&Z.create = dlsym(Z.h, "ZSTD_createDCtx");
            *(void **)&Z.release = dlsym(Z.h, "ZSTD_freeDCtx");
            *(void **)&Z.decompress_dict = dlsym(Z.h, "ZSTD_decompress_usingDict");
            *(void **)&Z.is_error = dlsym(Z.h, "ZSTD_isError");
            *(void **)&Z.content_size = dlsym(Z.h, "ZSTD_getFrameContentSize");
            if (!Z.decompress || !Z.create || !Z.release || !Z.decompress_dict || !Z.is_error || !Z.content_size) {
                dlclose(Z.h);
                Z.h = NULL;
            }
        }
    }
    if (!Z.h) {
        errf(err, errlen, "this file needs zstd but libzstd.so.1 could not be loaded");
        return -1;
    }
    return 0;
}

/* Decompresses a zstd frame into exactly `dlen` bytes (`dict` may be empty). */
static int zstd_exact(const uint8_t *src, uint64_t slen, uint8_t *dst, uint64_t dlen, const uint8_t *dict,
                      uint64_t dict_len, char *err, size_t errlen) {
    if (zstd_load(err, errlen) != 0) return -1;
    unsigned long long cs = Z.content_size(src, (size_t)slen);
    if (cs != (unsigned long long)dlen) {
        errf(err, errlen, "zstd frame size does not match the declared size");
        return -1;
    }
    size_t got;
    if (dict_len) {
        ZDCtx *ctx = Z.create();
        if (!ctx) { errf(err, errlen, "out of memory"); return -1; }
        got = Z.decompress_dict(ctx, dst, (size_t)dlen, src, (size_t)slen, dict, (size_t)dict_len);
        Z.release(ctx);
    } else {
        got = Z.decompress(dst, (size_t)dlen, src, (size_t)slen);
    }
    if (Z.is_error(got) || got != (size_t)dlen) {
        errf(err, errlen, "corrupt zstd data");
        return -1;
    }
    return 0;
}

static int zlib_exact(const uint8_t *src, uint64_t slen, uint8_t *dst, uint64_t dlen, char *err, size_t errlen) {
    uLongf out = (uLongf)dlen;
    if (uncompress(dst, &out, src, (uLong)slen) != Z_OK || out != (uLongf)dlen) {
        errf(err, errlen, "corrupt zlib data or size mismatch");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ file model */

enum { LT_INT8 = 1, LT_INT16, LT_INT32, LT_INT64, LT_UINT8, LT_UINT16, LT_UINT32, LT_UINT64, LT_FLOAT32,
       LT_FLOAT64, LT_BOOL, LT_UTF8, LT_TIMESTAMP, LT_DECIMAL, LT_VALIDITY };
enum { CODEC_NONE = 0, CODEC_ZSTD = 1, CODEC_ZLIB = 2, CODEC_BSS = 16, CODEC_NIBBLE = 17, CODEC_TEXT = 18 };
enum { TK_DATETIME = 0, TK_FLOAT_SCALED, TK_INT_DELTA, TK_RAW, TK_TEXT, TK_FLOAT_BSS, TK_FLOAT_SCALED_BSS };
#define NO_COLUMN 0xFFFFFFFFu
#define NO_TABLE 0xFFFFFFFFu
#define MAX_DICT_BYTES (128u * 1024u)

typedef struct {
    const uint8_t *name; uint32_t name_len;
    uint32_t tid, local, crc, vcol;
    uint8_t ltype, codec, flags, dexp;
    uint64_t boff, blen, nvals, raw_len;
} ColRec;

typedef struct {
    uint32_t tid, first, ncols;
    uint8_t mode, index_bytes, nbrk, linked, brk[8];
    uint64_t n_unique;
} TabRec;

typedef struct { uint32_t n_rows, crc; uint64_t boff, blen, start; } ChunkRec;

typedef struct {
    const uint8_t *name; uint32_t name_len;
    uint8_t kind, nsub; uint16_t param;
    const uint8_t *tcols;               /* nsub little-endian u32 column indices */
    const char *tz;                     /* label or NULL */
} TrRec;

typedef struct {
    uint8_t *owned;                     /* heap buffer, or NULL when `p` points into the mapping */
    const uint8_t *p;                   /* decoded bytes (numeric / validity / text raw) */
    uint64_t n;
    const uint8_t *offs;                /* text: n + 1 little-endian u32 offsets */
    const uint8_t *body;
    int done;
} Dec;

struct VcolFile {
    VcolMmapReader *r;
    const uint8_t *h;                   /* header bytes (inside the mapping) */
    uint64_t hl, data_len;
    uint8_t file_codec, minor_lo;
    uint16_t minor;
    uint64_t max_bytes;
    uint64_t file_size;

    const uint8_t *str; uint64_t str_len;
    ColRec *cols; uint32_t n_cols;
    TabRec *tabs; uint32_t n_tabs;
    ChunkRec *chunks; uint32_t n_chunks;
    TrRec *trs; uint32_t n_trs;
    uint32_t msb_off_count; const uint8_t *msb, *refs; uint64_t n_msb;
    int has_perm; uint32_t perm_col; uint8_t perm_mode;
    uint64_t rows;
    char **tz_names; char **tz_labels; uint32_t n_tz;   /* META_JSON tz map */

    uint32_t *linked;                   /* table indices (into tabs) of linked tables, ascending table id */
    uint32_t n_linked;
    int32_t *tab_linked_ix;             /* tabs index -> linked index or -1 */

    Dec *dec;                           /* per stored column */
    uint32_t **ids;                     /* per linked table: dictionary id of every physical row */
    uint32_t *max_id;
    int ids_done;
    uint32_t *perm_inv;                 /* original row -> physical row (NULL = identity) */
    int perm_done;
};

/* ------------------------------------------------------------------ META_JSON (tz labels only) */

typedef struct { const char *p, *end; int depth; } Jp;

static void jws(Jp *j) { while (j->p < j->end && (*j->p == ' ' || *j->p == '\n' || *j->p == '\t' || *j->p == '\r')) ++j->p; }

static int hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (uint32_t)(c - 'A' + 10);
        else return -1;
    }
    *out = v;
    return 0;
}

static size_t put_utf8(uint32_t cp, char *o) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) { o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F)); return 3; }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Parses a JSON string at j->p (after the opening quote is verified); returns a malloc'd NUL-terminated copy. */
static char *jstring(Jp *j) {
    if (j->p >= j->end || *j->p != '"') return NULL;
    ++j->p;
    char *out = (char *)malloc((size_t)(j->end - j->p) + 5);
    if (!out) return NULL;
    size_t n = 0;
    while (j->p < j->end && *j->p != '"') {
        unsigned char c = (unsigned char)*j->p++;
        if (c < 0x20) goto bad;
        if (c != '\\') { out[n++] = (char)c; continue; }
        if (j->p >= j->end) goto bad;
        char e = *j->p++;
        switch (e) {
            case '"': out[n++] = '"'; break;
            case '\\': out[n++] = '\\'; break;
            case '/': out[n++] = '/'; break;
            case 'b': out[n++] = '\b'; break;
            case 'f': out[n++] = '\f'; break;
            case 'n': out[n++] = '\n'; break;
            case 'r': out[n++] = '\r'; break;
            case 't': out[n++] = '\t'; break;
            case 'u': {
                uint32_t cp;
                if (j->end - j->p < 4 || hex4(j->p, &cp) != 0) goto bad;
                j->p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t lo;
                    if (j->end - j->p < 6 || j->p[0] != '\\' || j->p[1] != 'u' || hex4(j->p + 2, &lo) != 0 ||
                        lo < 0xDC00 || lo > 0xDFFF) goto bad;
                    j->p += 6;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) goto bad;
                if (cp == 0) goto bad;
                n += put_utf8(cp, out + n);
                break;
            }
            default: goto bad;
        }
    }
    if (j->p >= j->end) goto bad;
    ++j->p;
    out[n] = 0;
    return out;
bad:
    free(out);
    return NULL;
}

static int jskip(Jp *j) {
    if (++j->depth > 16) return -1;
    jws(j);
    if (j->p >= j->end) return -1;
    int rc = 0;
    char c = *j->p;
    if (c == '"') { char *s = jstring(j); if (!s) rc = -1; free(s); }
    else if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        ++j->p; jws(j);
        if (j->p < j->end && *j->p == close) { ++j->p; }
        else for (;;) {
            if (c == '{') { char *k = jstring(j); if (!k) { rc = -1; break; } free(k); jws(j); if (j->p >= j->end || *j->p++ != ':') { rc = -1; break; } }
            if (jskip(j) != 0) { rc = -1; break; }
            jws(j);
            if (j->p >= j->end) { rc = -1; break; }
            if (*j->p == ',') { ++j->p; jws(j); continue; }
            if (*j->p == close) { ++j->p; break; }
            rc = -1; break;
        }
    } else {
        const char *s = j->p;
        while (j->p < j->end && strchr("+-.eE0123456789truefalsn", *j->p)) ++j->p;
        if (j->p == s) rc = -1;
    }
    --j->depth;
    return rc;
}

static int parse_meta(VcolFile *f, const uint8_t *raw, uint64_t len) {
    Jp j = { (const char *)raw, (const char *)raw + len, 0 };
    jws(&j);
    if (j.p >= j.end || *j.p++ != '{') return -1;
    jws(&j);
    if (j.p < j.end && *j.p == '}') return 0;
    for (;;) {
        char *key = jstring(&j);
        if (!key) return -1;
        jws(&j);
        if (j.p >= j.end || *j.p++ != ':') { free(key); return -1; }
        jws(&j);
        if (strcmp(key, "tz") == 0) {
            free(key);
            if (j.p >= j.end || *j.p++ != '{') return -1;
            jws(&j);
            if (j.p < j.end && *j.p == '}') ++j.p;
            else for (;;) {
                char *name = jstring(&j);
                if (!name) return -1;
                jws(&j);
                if (j.p >= j.end || *j.p++ != ':') { free(name); return -1; }
                jws(&j);
                char *label = jstring(&j);
                if (!label || strlen(label) > 64) { free(name); free(label); return -1; }
                char **nn = (char **)realloc(f->tz_names, ((size_t)f->n_tz + 1) * sizeof(char *));
                if (nn) f->tz_names = nn;
                char **nl = (char **)realloc(f->tz_labels, ((size_t)f->n_tz + 1) * sizeof(char *));
                if (nl) f->tz_labels = nl;
                if (!nn || !nl) { free(name); free(label); return -1; }
                f->tz_names[f->n_tz] = name;
                f->tz_labels[f->n_tz] = label;
                ++f->n_tz;
                jws(&j);
                if (j.p < j.end && *j.p == ',') { ++j.p; jws(&j); continue; }
                if (j.p < j.end && *j.p == '}') { ++j.p; break; }
                return -1;
            }
        } else {
            free(key);
            if (jskip(&j) != 0) return -1;
        }
        jws(&j);
        if (j.p < j.end && *j.p == ',') { ++j.p; jws(&j); continue; }
        if (j.p < j.end && *j.p == '}') { ++j.p; break; }
        return -1;
    }
    jws(&j);
    return j.p == j.end ? 0 : -1;
}

/* ------------------------------------------------------------------ open / close */

static int find_section(const uint8_t *h, uint64_t hl, uint32_t kind, uint64_t *off, uint64_t *len, uint32_t *count) {
    uint32_t n = rd32(h);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *e = h + 8 + (uint64_t)i * 32;
        if (rd32(e) == kind) {
            *off = rd64(e + 8); *len = rd64(e + 16); *count = rd32(e + 24);
            return (*off <= hl && *len <= hl - *off) ? 1 : 0;
        }
    }
    return 0;
}

void vcolf_close(VcolFile *f) {
    if (!f) return;
    if (f->dec) {
        for (uint32_t i = 0; i < f->n_cols; ++i) free(f->dec[i].owned);
        free(f->dec);
    }
    if (f->ids) {
        for (uint32_t i = 0; i < f->n_linked; ++i) free(f->ids[i]);
        free(f->ids);
    }
    for (uint32_t i = 0; i < f->n_tz; ++i) { free(f->tz_names[i]); free(f->tz_labels[i]); }
    free(f->tz_names); free(f->tz_labels);
    free(f->max_id); free(f->perm_inv); free(f->linked); free(f->tab_linked_ix);
    free(f->cols); free(f->tabs); free(f->chunks);
    if (f->trs) free(f->trs);
    if (f->r) vcol_close(f->r);
    free(f);
}

VcolFile *vcolf_open(const char *path, uint64_t offset, uint64_t length, uint64_t max_column_bytes, char *err,
                     size_t errlen) {
    int e = 0;
    VcolMmapReader *r = vcol_open_at(path, offset, length, &e);
    if (!r) {
        if (e == EPROTO || e == EBADMSG) errf(err, errlen, "not a valid VCL7 file (prefix, CRC or structure check failed)");
        else errf(err, errlen, "cannot open %s: %s", path, strerror(e ? e : EIO));
        return NULL;
    }
    if (vcol_get_backend_flag(r) & VCOL_FLAG_PARQUET) {
        errf(err, errlen, "this file embeds Parquet (fallback layout); the C reader does not decode it");
        vcol_close(r);
        return NULL;
    }
    VcolFile *f = (VcolFile *)calloc(1, sizeof(VcolFile));
    if (!f) { errf(err, errlen, "out of memory"); vcol_close(r); return NULL; }
    f->r = r;
    f->max_bytes = max_column_bytes ? max_column_bytes : VCOLF_DEFAULT_MAX_COLUMN_BYTES;
    f->file_codec = vcol_get_codec_flag(r);
    f->file_size = vcol_get_file_size(r);
    uint64_t hl = 0;
    f->h = vcol_get_header_ptr(r, &hl);
    f->hl = hl;
    f->minor = (uint16_t)(rd16(f->h - 32 + 4));
    f->data_len = f->file_size - 32 - hl;

    uint64_t off, len; uint32_t cnt;
    if (!find_section(f->h, hl, 1, &off, &len, &cnt)) goto bad;
    f->str = f->h + off; f->str_len = len;

    if (!find_section(f->h, hl, 3, &off, &len, &cnt)) goto bad;
    f->n_cols = cnt;
    f->cols = (ColRec *)xcalloc(cnt, sizeof(ColRec));
    f->dec = (Dec *)xcalloc(cnt, sizeof(Dec));
    if (!f->cols || !f->dec) goto oom;
    for (uint32_t i = 0; i < cnt; ++i) {
        const uint8_t *q = f->h + off + (uint64_t)i * 64;
        ColRec *c = &f->cols[i];
        uint64_t no = rd32(q), nl = rd32(q + 4);
        if (no > f->str_len || nl > f->str_len - no) goto bad;
        c->name = f->str + no; c->name_len = (uint32_t)nl;
        c->tid = rd32(q + 8); c->local = rd32(q + 12);
        c->ltype = q[16]; c->codec = q[17]; c->flags = q[18]; c->dexp = q[19];
        c->crc = rd32(q + 20); c->boff = rd64(q + 24); c->blen = rd64(q + 32);
        c->nvals = rd64(q + 40); c->raw_len = rd64(q + 48); c->vcol = rd32(q + 56);
    }

    if (!find_section(f->h, hl, 2, &off, &len, &cnt)) goto bad;
    f->n_tabs = cnt;
    f->tabs = (TabRec *)xcalloc(cnt, sizeof(TabRec));
    f->tab_linked_ix = (int32_t *)xmalloc(cnt, sizeof(int32_t));
    f->linked = (uint32_t *)xmalloc(cnt, sizeof(uint32_t));
    if (!f->tabs || !f->tab_linked_ix || !f->linked) goto oom;
    for (uint32_t i = 0; i < cnt; ++i) {
        const uint8_t *q = f->h + off + (uint64_t)i * 32;
        TabRec *t = &f->tabs[i];
        t->tid = rd32(q); t->mode = q[4]; t->index_bytes = q[5]; t->nbrk = q[6]; t->linked = q[7];
        memcpy(t->brk, q + 8, 8);
        t->first = rd32(q + 16); t->ncols = rd32(q + 20); t->n_unique = rd64(q + 24);
        uint32_t sum = 0;
        for (uint32_t k = 0; k < t->nbrk; ++k) sum += t->brk[k];
        if (sum > 32 || t->brk[t->nbrk - 1] == 0) goto bad;
        f->tab_linked_ix[i] = -1;
    }
    for (uint32_t i = 0; i < f->n_tabs; ++i)           /* linked tables in ascending table id */
        if (f->tabs[i].linked) f->linked[f->n_linked++] = i;
    for (uint32_t a = 1; a < f->n_linked; ++a)
        for (uint32_t b = a; b > 0 && f->tabs[f->linked[b]].tid < f->tabs[f->linked[b - 1]].tid; --b) {
            uint32_t t = f->linked[b]; f->linked[b] = f->linked[b - 1]; f->linked[b - 1] = t;
        }
    for (uint32_t k = 0; k < f->n_linked; ++k) f->tab_linked_ix[f->linked[k]] = (int32_t)k;

    if (!find_section(f->h, hl, 4, &off, &len, &cnt)) goto bad;
    f->n_chunks = cnt;
    f->chunks = (ChunkRec *)xcalloc(cnt, sizeof(ChunkRec));
    if (!f->chunks) goto oom;
    uint64_t total = 0;
    for (uint32_t i = 0; i < cnt; ++i) {
        const uint8_t *q = f->h + off + (uint64_t)i * 40;
        ChunkRec *c = &f->chunks[i];
        c->n_rows = rd32(q + 4); c->boff = rd64(q + 8); c->blen = rd64(q + 16); c->start = rd64(q + 24);
        c->crc = rd32(q + 32);
        total += c->n_rows;
    }
    for (uint32_t i = 0; i < f->n_tabs; ++i)
        if (f->tabs[i].tid == 0) { if (total && f->tabs[i].n_unique != total) goto bad; total = f->tabs[i].n_unique; }
    f->rows = total;

    if (!find_section(f->h, hl, 5, &off, &len, &cnt)) goto bad;
    f->msb = f->h + off; f->n_msb = cnt;
    if (!find_section(f->h, hl, 6, &off, &len, &cnt)) goto bad;
    f->refs = f->h + off;

    uint64_t tr_off = 0, tr_len = 0, tc_off = 0, tc_len = 0; uint32_t tr_n = 0, tc_n = 0;
    if (find_section(f->h, hl, 7, &tr_off, &tr_len, &tr_n) && find_section(f->h, hl, 8, &tc_off, &tc_len, &tc_n)) {
        f->n_trs = tr_n;
        f->trs = (TrRec *)xcalloc(tr_n, sizeof(TrRec));
        if (!f->trs) goto oom;
        for (uint32_t i = 0; i < tr_n; ++i) {
            const uint8_t *q = f->h + tr_off + (uint64_t)i * 16;
            TrRec *t = &f->trs[i];
            uint64_t no = rd32(q), nl = rd32(q + 4);
            uint32_t first = rd32(q + 12);
            if (no > f->str_len || nl > f->str_len - no) goto bad;
            t->name = f->str + no; t->name_len = (uint32_t)nl;
            t->kind = q[8]; t->nsub = q[9]; t->param = rd16(q + 10);
            if (t->nsub == 0 || (uint64_t)first + t->nsub > tc_n) goto bad;
            t->tcols = f->h + tc_off + (uint64_t)first * 4;
            for (uint32_t k = 0; k < t->nsub; ++k) {
                uint32_t gi = rd32(t->tcols + 4 * k);
                if (gi >= f->n_cols || f->cols[gi].tid == NO_TABLE) goto bad;
            }
        }
    }
    if (find_section(f->h, hl, 9, &off, &len, &cnt) && cnt == 1) {
        f->has_perm = 1;
        f->perm_col = rd32(f->h + off);
        f->perm_mode = f->h[off + 4];
        if (f->perm_col >= f->n_cols) goto bad;
    }
    if (find_section(f->h, hl, 0x80000001u, &off, &len, &cnt) && len) {
        if (parse_meta(f, f->h + off, len) != 0) { errf(err, errlen, "invalid META_JSON"); vcolf_close(f); return NULL; }
    }
    for (uint32_t i = 0; i < f->n_trs; ++i) {              /* tz labels attach to existing columns only */
        TrRec *t = &f->trs[i];
        for (uint32_t k = 0; k < f->n_tz; ++k)
            if (strlen(f->tz_names[k]) == t->name_len && memcmp(f->tz_names[k], t->name, t->name_len) == 0)
                t->tz = f->tz_labels[k];
    }
    return f;
oom:
    errf(err, errlen, "out of memory");
    vcolf_close(f);
    return NULL;
bad:
    errf(err, errlen, "inconsistent header");
    vcolf_close(f);
    return NULL;
}

uint64_t vcolf_rows(const VcolFile *f) { return f ? f->rows : 0; }

/* ------------------------------------------------------------------ blob access / decode */

static const uint8_t *blob_ptr(const VcolFile *f, uint64_t off, uint64_t len) {
    return vcol_get_data_ptr(f->r, off, len);
}

int vcolf_verify(const VcolFile *f, char *err, size_t errlen) {
    for (uint32_t i = 0; i < f->n_cols; ++i) {
        const ColRec *c = &f->cols[i];
        const uint8_t *b = blob_ptr(f, c->boff, c->blen);
        if (!b || CRC_BAD(b, c->blen, c->crc)) {
            errf(err, errlen, "CRC mismatch in column %u (%.*s)", i, (int)c->name_len, (const char *)c->name);
            return -1;
        }
    }
    for (uint32_t i = 0; i < f->n_chunks; ++i) {
        const ChunkRec *c = &f->chunks[i];
        const uint8_t *b = blob_ptr(f, c->boff, c->blen);
        if (!b || CRC_BAD(b, c->blen, c->crc)) {
            errf(err, errlen, "CRC mismatch in chunk %u", i);
            return -1;
        }
    }
    return 0;
}

static int itemsize_of(const ColRec *c) {
    switch (c->ltype) {
        case LT_INT8: case LT_UINT8: case LT_BOOL: return 1;
        case LT_INT16: case LT_UINT16: return 2;
        case LT_INT32: case LT_UINT32: case LT_FLOAT32: return 4;
        case LT_INT64: case LT_UINT64: case LT_FLOAT64: case LT_TIMESTAMP: return 8;
        case LT_DECIMAL:
            if (c->nvals == 0 || c->raw_len % c->nvals != 0) return 0;
            return (c->raw_len / c->nvals == 4 || c->raw_len / c->nvals == 8) ? (int)(c->raw_len / c->nvals) : 0;
        default: return 0;
    }
}

/* Inflates `blob` with codec `codec` into a fresh buffer of exactly `dlen` bytes. */
static uint8_t *inflate_new(const VcolFile *f, int codec, const uint8_t *blob, uint64_t blen, uint64_t dlen,
                            char *err, size_t errlen) {
    if (dlen > f->max_bytes) {
        errf(err, errlen, "declared size %llu exceeds --max-column-bytes", (unsigned long long)dlen);
        return NULL;
    }
    uint8_t *buf = (uint8_t *)xmalloc(dlen, 1);
    if (!buf) { errf(err, errlen, "out of memory"); return NULL; }
    int rc;
    if (codec == CODEC_ZSTD) rc = zstd_exact(blob, blen, buf, dlen, NULL, 0, err, errlen);
    else if (codec == CODEC_ZLIB) rc = zlib_exact(blob, blen, buf, dlen, err, errlen);
    else if (codec == CODEC_NONE) {
        if (blen != dlen) { errf(err, errlen, "uncompressed blob length mismatch"); rc = -1; }
        else { memcpy(buf, blob, (size_t)dlen); rc = 0; }
    } else { errf(err, errlen, "unsupported codec %d", codec); rc = -1; }
    if (rc != 0) { free(buf); return NULL; }
    return buf;
}

static int load_col(VcolFile *f, uint32_t gid, char *err, size_t errlen) {
    Dec *d = &f->dec[gid];
    if (d->done) return 0;
    const ColRec *c = &f->cols[gid];
    const uint8_t *blob = blob_ptr(f, c->boff, c->blen);
    if (!blob) { errf(err, errlen, "column %u: blob out of bounds", gid); return -1; }
    if (CRC_BAD(blob, c->blen, c->crc)) {
        errf(err, errlen, "CRC mismatch in column %u (%.*s)", gid, (int)c->name_len, (const char *)c->name);
        return -1;
    }
    if (c->raw_len > f->max_bytes) {
        errf(err, errlen, "column %u: declared size %llu exceeds --max-column-bytes", gid, (unsigned long long)c->raw_len);
        return -1;
    }
    if ((c->codec == CODEC_TEXT) != (c->ltype == LT_UTF8)) { errf(err, errlen, "column %u: text codec / type mismatch", gid); return -1; }

    if (c->ltype == LT_UTF8) {
        if (c->blen < 4) { errf(err, errlen, "column %u: bad text blob", gid); return -1; }
        uint32_t dl = rd32(blob);
        if (dl > MAX_DICT_BYTES || 4 + (uint64_t)dl > c->blen) { errf(err, errlen, "column %u: bad text dictionary length", gid); return -1; }
        uint64_t need = 4 * (c->nvals + 1);
        if (c->raw_len < need) { errf(err, errlen, "column %u: bad decoded text size", gid); return -1; }
        uint8_t *raw = (uint8_t *)xmalloc(c->raw_len, 1);
        if (!raw) { errf(err, errlen, "out of memory"); return -1; }
        if (zstd_exact(blob + 4 + dl, c->blen - 4 - dl, raw, c->raw_len, blob + 4, dl, err, errlen) != 0) { free(raw); return -1; }
        uint64_t last = 0;
        for (uint64_t i = 0; i <= c->nvals; ++i) {
            uint64_t o = rd32(raw + 4 * i);
            if ((i == 0 && o != 0) || o < last) { errf(err, errlen, "column %u: bad text offsets", gid); free(raw); return -1; }
            last = o;
        }
        if (last != c->raw_len - need) { errf(err, errlen, "column %u: bad text offsets", gid); free(raw); return -1; }
        for (uint64_t i = 0; i < c->nvals; ++i) {
            uint64_t a = rd32(raw + 4 * i), b = rd32(raw + 4 * (i + 1));
            if (!vcol_valid_utf8(raw + need + a, b - a)) { errf(err, errlen, "column %u: invalid UTF-8 in text", gid); free(raw); return -1; }
        }
        d->owned = raw; d->p = raw; d->n = c->nvals; d->offs = raw; d->body = raw + need;
        d->done = 1;
        return 0;
    }

    if (c->ltype == LT_VALIDITY) {
        if (c->raw_len != (c->nvals + 7) / 8) { errf(err, errlen, "column %u: validity size mismatch", gid); return -1; }
        uint8_t *buf = inflate_new(f, c->codec, blob, c->blen, c->raw_len, err, errlen);
        if (!buf) return -1;
        if (c->nvals % 8 && (buf[c->raw_len - 1] >> (c->nvals % 8)) != 0) {
            errf(err, errlen, "column %u: non-zero padding bits in validity bitmap", gid); free(buf); return -1;
        }
        d->owned = buf; d->p = buf; d->n = c->nvals; d->done = 1;
        return 0;
    }

    int isz = itemsize_of(c);
    if (isz == 0 || c->raw_len != c->nvals * (uint64_t)isz) { errf(err, errlen, "column %u: raw_len does not match n_values", gid); return -1; }
    if (c->codec == CODEC_NONE) {
        if (c->blen != c->raw_len) { errf(err, errlen, "column %u: blob length mismatch", gid); return -1; }
        d->p = blob; d->n = c->nvals; d->done = 1;                    /* zero-copy: points into the mapping */
        return 0;
    }
    if (c->codec == CODEC_ZSTD || c->codec == CODEC_ZLIB) {
        uint8_t *buf = inflate_new(f, c->codec, blob, c->blen, c->raw_len, err, errlen);
        if (!buf) return -1;
        d->owned = buf; d->p = buf; d->n = c->nvals; d->done = 1;
        return 0;
    }
    if (c->codec == CODEC_BSS) {
        uint8_t *planes = inflate_new(f, f->file_codec, blob, c->blen, c->raw_len, err, errlen);
        if (!planes) return -1;
        uint8_t *out = (uint8_t *)xmalloc(c->raw_len, 1);
        if (!out) { free(planes); errf(err, errlen, "out of memory"); return -1; }
        for (int b = 0; b < isz; ++b)
            for (uint64_t i = 0; i < c->nvals; ++i) out[i * (uint64_t)isz + (uint64_t)b] = planes[(uint64_t)b * c->nvals + i];
        free(planes);
        d->owned = out; d->p = out; d->n = c->nvals; d->done = 1;
        return 0;
    }
    errf(err, errlen, "column %u: unsupported codec %u", gid, c->codec);
    return -1;
}

/* ------------------------------------------------------------------ chunks -> dictionary ids */

static int build_ids(VcolFile *f, char *err, size_t errlen) {
    if (f->ids_done) return 0;
    uint32_t nl = f->n_linked;
    if (nl == 0) { f->ids_done = 1; return 0; }
    if (f->ids) {                       /* a previous attempt failed part-way: release it before retrying */
        for (uint32_t k = 0; k < nl; ++k) free(f->ids[k]);
        free(f->ids); f->ids = NULL;
    }
    free(f->max_id); f->max_id = NULL;
    f->ids = (uint32_t **)xcalloc(nl, sizeof(uint32_t *));
    f->max_id = (uint32_t *)xcalloc(nl, sizeof(uint32_t));
    if (!f->ids || !f->max_id) { errf(err, errlen, "out of memory"); return -1; }
    for (uint32_t k = 0; k < nl; ++k) {
        f->ids[k] = (uint32_t *)xmalloc(f->rows, sizeof(uint32_t));
        if (!f->ids[k]) { errf(err, errlen, "out of memory"); return -1; }
    }
    uint32_t *base = (uint32_t *)xmalloc((uint64_t)f->n_chunks * nl, sizeof(uint32_t));
    if (!base) { errf(err, errlen, "out of memory"); return -1; }
    for (uint64_t i = 0; i < (uint64_t)f->n_chunks * nl; ++i) base[i] = 0xFFFFFFFFu;

    for (uint64_t e = 0; e < f->n_msb; ++e) {              /* chunk -> MSB part of each table's dictionary id */
        const uint8_t *q = f->msb + e * 32;
        uint32_t tid = rd32(q), nmsb = rd32(q + 4);
        int li = -1;
        for (uint32_t i = 0; i < f->n_tabs; ++i) if (f->tabs[i].tid == tid) li = f->tab_linked_ix[i];
        if (li < 0) continue;
        const TabRec *t = &f->tabs[f->linked[li]];
        if (nmsb != (uint32_t)t->nbrk - 1) { errf(err, errlen, "MSB entry does not match the table's bit breaks"); free(base); return -1; }
        uint64_t val = 0; uint32_t shift = t->brk[t->nbrk - 1];
        for (int k = (int)nmsb - 1; k >= 0; --k) {
            uint32_t bits = t->brk[k], m = rd32(q + 8 + 4 * (uint32_t)k);
            if (bits < 32 && (m >> bits) != 0) { errf(err, errlen, "MSB value exceeds its bit width"); free(base); return -1; }
            val |= (uint64_t)m << shift;
            shift += bits;
        }
        if (val > 0xFFFFFFFFull) { errf(err, errlen, "dictionary id overflow"); free(base); return -1; }
        uint32_t first = rd32(q + 24), nref = rd32(q + 28);
        for (uint32_t i = 0; i < nref; ++i) base[(uint64_t)rd32(f->refs + 4 * ((uint64_t)first + i)) * nl + (uint32_t)li] = (uint32_t)val;
    }

    for (uint32_t cid = 0; cid < f->n_chunks; ++cid) {
        const ChunkRec *c = &f->chunks[cid];
        const uint8_t *blob = blob_ptr(f, c->boff, c->blen);
        if (!blob || CRC_BAD(blob, c->blen, c->crc)) { errf(err, errlen, "CRC mismatch in chunk %u", cid); free(base); return -1; }
        uint64_t n = c->n_rows;
        if (c->start > f->rows || n > f->rows - c->start) { errf(err, errlen, "chunk %u: rows out of range", cid); free(base); return -1; }
        uint64_t expect = (f->file_codec == CODEC_NONE) ? 8 : 4;
        for (uint32_t k = 0; k < nl; ++k) {
            const TabRec *t = &f->tabs[f->linked[k]];
            uint64_t bytes = (t->brk[t->nbrk - 1] == 4) ? (n + 1) / 2 : n * t->index_bytes;
            expect += (f->file_codec == CODEC_NONE) ? align8(bytes) : bytes;
        }
        const uint8_t *raw = blob; uint8_t *owned = NULL; uint64_t rlen = c->blen;
        if (f->file_codec != CODEC_NONE) {
            owned = inflate_new(f, f->file_codec, blob, c->blen, expect, err, errlen);
            if (!owned) { free(base); return -1; }
            raw = owned; rlen = expect;
        } else if (c->blen < expect) { errf(err, errlen, "chunk %u too short", cid); free(base); return -1; }
        uint64_t got = (f->file_codec == CODEC_NONE) ? rd64(raw) : rd32(raw);
        if (got != n) { errf(err, errlen, "chunk %u: row count mismatch", cid); free(owned); free(base); return -1; }
        uint64_t cur = (f->file_codec == CODEC_NONE) ? 8 : 4;
        for (uint32_t k = 0; k < nl; ++k) {
            const TabRec *t = &f->tabs[f->linked[k]];
            uint32_t lsb_bits = t->brk[t->nbrk - 1], b = base[(uint64_t)cid * nl + k];
            int nib = (lsb_bits == 4);
            uint64_t bytes = nib ? (n + 1) / 2 : n * t->index_bytes;
            if (b == 0xFFFFFFFFu && t->nbrk > 1) { errf(err, errlen, "chunk %u: missing MSB entry for table %u", cid, t->tid); free(owned); free(base); return -1; }
            if (b == 0xFFFFFFFFu) b = 0;
            if (cur > rlen || bytes > rlen - cur) { errf(err, errlen, "chunk %u: section out of bounds", cid); free(owned); free(base); return -1; }
            const uint8_t *s = raw + cur;
            uint32_t *dst = f->ids[k] + c->start, mx = f->max_id[k];
            for (uint64_t j = 0; j < n; ++j) {
                uint32_t v;
                if (nib) v = (j & 1) ? (s[j >> 1] & 0x0Fu) : (uint32_t)(s[j >> 1] >> 4);
                else if (t->index_bytes == 1) v = s[j];
                else if (t->index_bytes == 2) v = rd16(s + 2 * j);
                else v = rd32(s + 4 * j);
                if (lsb_bits < 32 && (v >> lsb_bits) != 0) { errf(err, errlen, "chunk %u: id exceeds its bit width", cid); free(owned); free(base); return -1; }
                v |= b;
                dst[j] = v;
                if (v > mx) mx = v;
            }
            f->max_id[k] = mx;
            cur += (f->file_codec == CODEC_NONE) ? align8(bytes) : bytes;
        }
        free(owned);
    }
    free(base);
    f->ids_done = 1;
    return 0;
}

static int build_perm(VcolFile *f, char *err, size_t errlen) {
    if (f->perm_done) return 0;
    f->perm_done = 1;
    if (!f->has_perm || f->perm_mode == 0) return 0;
    if (f->perm_mode > 2) { errf(err, errlen, "unknown row permutation mode"); return -1; }
    if (load_col(f, f->perm_col, err, errlen) != 0) return -1;
    const ColRec *pc = &f->cols[f->perm_col];
    if (pc->ltype != LT_UINT32 || pc->nvals != f->rows) { errf(err, errlen, "bad row permutation column"); return -1; }
    uint64_t n = f->rows;
    uint32_t *inv = (uint32_t *)xmalloc(n, sizeof(uint32_t));
    uint8_t *seen = (uint8_t *)xcalloc(n, 1);
    if (!inv || !seen) { free(inv); free(seen); errf(err, errlen, "out of memory"); return -1; }
    const uint8_t *p = f->dec[f->perm_col].p;
    uint32_t acc = 0;
    for (uint64_t i = 0; i < n; ++i) {
        uint32_t v = rd32(p + 4 * i);
        if (f->perm_mode == 2) { acc += v; v = acc; }              /* delta-coded, wraps mod 2^32 */
        if (v >= n || seen[v]) { free(inv); free(seen); errf(err, errlen, "row permutation is not a bijection"); return -1; }
        seen[v] = 1;
        inv[v] = (uint32_t)i;
    }
    free(seen);
    f->perm_inv = inv;
    return 0;
}

/* ------------------------------------------------------------------ cells */

enum { CT_INT, CT_UINT, CT_FLOAT, CT_BOOL, CT_TEXT, CT_TS };
enum { CL_INT, CL_UINT, CL_FLOAT };
static const char *DT_PARTS[8] = {"year", "month", "day", "hour", "minute", "second", "ms", "us"};
static const double POW10[19] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14,
                                 1e15, 1e16, 1e17, 1e18};

typedef struct { const Dec *d; int32_t lix; uint8_t cls, isz, text; } Sub;

typedef struct {
    uint32_t tr;                        /* index into trs */
    const TrRec *t;
    int out;                            /* projected to the output */
    int ctype;                          /* CT_* of the produced cell */
    int f32, tz;                        /* float32 formatting / timezone-aware datetime */
    uint8_t kind;
    Sub sub[8];                         /* datetime: indexed by part; others: [0], [1] */
    double divisor;
    const uint8_t *valid;               /* physical-order present bitmap or NULL */
} Plan;

typedef struct {
    int null, type;
    int64_t i; uint64_t u; double d;
    const uint8_t *s; uint64_t slen;
    int64_t dt[8];
} Cell;

static int name_is(const TrRec *t, const char *s) { return strlen(s) == t->name_len && memcmp(s, t->name, t->name_len) == 0; }

static int sub_prepare(VcolFile *f, uint32_t gid, Sub *s, char *err, size_t errlen) {
    const ColRec *c = &f->cols[gid];
    if (load_col(f, gid, err, errlen) != 0) return -1;
    s->d = &f->dec[gid];
    if (c->tid == 0) {
        s->lix = -1;
        if (c->nvals != f->rows) { errf(err, errlen, "column %u: n_values does not match the row count", gid); return -1; }
    } else {
        int ti = -1;
        for (uint32_t i = 0; i < f->n_tabs; ++i) if (f->tabs[i].tid == c->tid) ti = (int)i;
        if (ti < 0 || f->tab_linked_ix[ti] < 0) { errf(err, errlen, "column %u: table is not linked", gid); return -1; }
        s->lix = f->tab_linked_ix[ti];
        if (build_ids(f, err, errlen) != 0) return -1;
        if (f->rows && (uint64_t)f->max_id[s->lix] >= c->nvals) { errf(err, errlen, "column %u: dictionary id out of range", gid); return -1; }
    }
    s->text = c->ltype == LT_UTF8;
    s->isz = (uint8_t)(s->text ? 0 : itemsize_of(c));
    switch (c->ltype) {
        case LT_FLOAT32: case LT_FLOAT64: s->cls = CL_FLOAT; break;
        case LT_UINT8: case LT_UINT16: case LT_UINT32: case LT_UINT64: case LT_BOOL: s->cls = CL_UINT; break;
        default: s->cls = CL_INT;
    }
    return 0;
}

static inline uint64_t sub_index(const VcolFile *f, const Sub *s, uint64_t p) { return s->lix < 0 ? p : f->ids[s->lix][p]; }

static inline void sub_num(const VcolFile *f, const Sub *s, uint64_t p, int64_t *i, uint64_t *u, double *d) {
    const uint8_t *q = s->d->p + sub_index(f, s, p) * s->isz;
    uint64_t v = s->isz == 1 ? q[0] : s->isz == 2 ? rd16(q) : s->isz == 4 ? rd32(q) : rd64(q);
    if (s->cls == CL_FLOAT) {
        if (s->isz == 4) { uint32_t b = (uint32_t)v; float x; memcpy(&x, &b, 4); *d = (double)x; }
        else memcpy(d, &v, 8);
    } else if (s->cls == CL_UINT) { *u = v; *i = (int64_t)v; }
    else {
        *i = s->isz == 1 ? (int8_t)v : s->isz == 2 ? (int16_t)v : s->isz == 4 ? (int32_t)v : (int64_t)v;
        *u = (uint64_t)*i;
    }
}

static int plan_make(VcolFile *f, uint32_t tr, Plan *pl, char *err, size_t errlen) {
    const TrRec *t = &f->trs[tr];
    memset(pl, 0, sizeof(*pl));
    pl->tr = tr; pl->t = t; pl->kind = t->kind;
    uint32_t g0 = rd32(t->tcols);
    uint8_t orig = (uint8_t)((t->param >> 8) & 0xF);
    pl->f32 = orig == LT_FLOAT32;
    pl->tz = (t->param & 0x1000) != 0;
    switch (t->kind) {
        case TK_DATETIME: {
            int have[8] = {0};
            for (uint32_t k = 0; k < t->nsub; ++k) {
                uint32_t g = rd32(t->tcols + 4 * k);
                const ColRec *c = &f->cols[g];
                int part = -1;
                for (int j = 0; j < 8; ++j) {
                    size_t pn = strlen(DT_PARTS[j]);
                    if (c->name_len == t->name_len + 2 + pn && memcmp(c->name, t->name, t->name_len) == 0 &&
                        memcmp(c->name + t->name_len, "__", 2) == 0 && memcmp(c->name + t->name_len + 2, DT_PARTS[j], pn) == 0) part = j;
                }
                if (part < 0 || have[part] || c->ltype == LT_UTF8 || c->ltype == LT_FLOAT32 || c->ltype == LT_FLOAT64) { errf(err, errlen, "bad datetime sub-column"); return -1; }
                have[part] = 1;
                if (sub_prepare(f, g, &pl->sub[part], err, errlen) != 0) return -1;
            }
            if (!have[0] || !have[1] || !have[2]) { errf(err, errlen, "datetime column lacks year/month/day"); return -1; }
            pl->ctype = CT_TS;
            break;
        }
        case TK_INT_DELTA: {
            if (t->nsub != 2) { errf(err, errlen, "int_delta needs two sub-columns"); return -1; }
            for (uint32_t k = 0; k < 2; ++k) {
                uint32_t g = rd32(t->tcols + 4 * k);
                const ColRec *c = &f->cols[g];
                int is_base = c->name_len == t->name_len + 6 && memcmp(c->name + t->name_len, "__base", 6) == 0;
                int is_delta = c->name_len == t->name_len + 7 && memcmp(c->name + t->name_len, "__delta", 7) == 0;
                if ((!is_base && !is_delta) || c->ltype == LT_UTF8 || c->ltype == LT_FLOAT32 || c->ltype == LT_FLOAT64) { errf(err, errlen, "bad int_delta sub-column"); return -1; }
                if (sub_prepare(f, g, &pl->sub[is_base ? 0 : 1], err, errlen) != 0) return -1;
            }
            pl->ctype = CT_INT;
            break;
        }
        case TK_FLOAT_SCALED: case TK_FLOAT_SCALED_BSS: {
            const ColRec *c = &f->cols[g0];
            if (t->nsub != 1 || c->ltype != LT_DECIMAL || c->dexp > 18) { errf(err, errlen, "bad scaled-float column"); return -1; }
            if (sub_prepare(f, g0, &pl->sub[0], err, errlen) != 0) return -1;
            pl->divisor = POW10[c->dexp];
            pl->ctype = CT_FLOAT;
            break;
        }
        case TK_RAW: case TK_FLOAT_BSS: case TK_TEXT: {
            if (t->nsub != 1) { errf(err, errlen, "transform needs one sub-column"); return -1; }
            if (sub_prepare(f, g0, &pl->sub[0], err, errlen) != 0) return -1;
            const Sub *s = &pl->sub[0];
            pl->ctype = s->text ? CT_TEXT : (orig == LT_BOOL || f->cols[g0].ltype == LT_BOOL) ? CT_BOOL
                        : s->cls == CL_FLOAT ? CT_FLOAT : s->cls == CL_UINT ? CT_UINT : f->cols[g0].ltype == LT_TIMESTAMP ? CT_TS : CT_INT;
            if (pl->ctype == CT_TS) { errf(err, errlen, "raw timestamp columns are not produced by the writer"); return -1; }
            if (t->kind == TK_TEXT && !s->text) { errf(err, errlen, "text transform over a non-text column"); return -1; }
            break;
        }
        default:
            errf(err, errlen, "unknown transform kind %u", t->kind);
            return -1;
    }
    uint32_t vg = f->cols[g0].vcol;
    if (vg != NO_COLUMN) {
        if (vg >= f->n_cols || load_col(f, vg, err, errlen) != 0) return -1;
        pl->valid = f->dec[vg].p;
        if (f->cols[vg].nvals != f->rows) { errf(err, errlen, "validity bitmap size mismatch"); return -1; }
    }
    return 0;
}

static int eval_cell(const VcolFile *f, const Plan *pl, uint64_t p, Cell *c) {
    memset(c, 0, sizeof(*c));
    c->type = pl->ctype;
    if (pl->valid && !((pl->valid[p >> 3] >> (p & 7)) & 1)) { c->null = 1; return 0; }
    int64_t i = 0, i2 = 0; uint64_t u = 0; double d = 0;
    switch (pl->kind) {
        case TK_DATETIME:
            for (int k = 0; k < 8; ++k) {
                if (!pl->sub[k].d) continue;
                sub_num(f, &pl->sub[k], p, &i, &u, &d);
                c->dt[k] = i;
            }
            if (c->dt[1] < 1 || c->dt[1] > 12 || c->dt[2] < 1 || c->dt[2] > 31 || c->dt[3] < 0 || c->dt[3] > 23 ||
                c->dt[4] < 0 || c->dt[4] > 59 || c->dt[5] < 0 || c->dt[5] > 59 || c->dt[6] < 0 || c->dt[6] > 999 ||
                c->dt[7] < 0 || c->dt[7] > 999) return -1;
            return 0;
        case TK_INT_DELTA:
            sub_num(f, &pl->sub[0], p, &i, &u, &d);
            sub_num(f, &pl->sub[1], p, &i2, &u, &d);
            c->i = (int64_t)((uint64_t)i + (uint64_t)i2);
            return 0;
        case TK_FLOAT_SCALED: case TK_FLOAT_SCALED_BSS:
            sub_num(f, &pl->sub[0], p, &i, &u, &d);
            c->d = (double)i / pl->divisor;
            return 0;
        default: break;
    }
    const Sub *s = &pl->sub[0];
    if (s->text) {
        uint64_t idx = sub_index(f, s, p), a = rd32(s->d->offs + 4 * idx), b = rd32(s->d->offs + 4 * (idx + 1));
        c->s = s->d->body + a; c->slen = b - a;
        return 0;
    }
    sub_num(f, s, p, &i, &u, &d);
    c->i = i; c->u = u; c->d = d;
    if (pl->ctype == CT_BOOL) c->i = (s->cls == CL_FLOAT) ? d != 0 : (u != 0);
    return 0;
}

/* ------------------------------------------------------------------ formatting */

static void fmt_float(char *buf, size_t cap, double d, int f32, int json) {
    if (isnan(d)) { snprintf(buf, cap, json ? "NaN" : "nan"); return; }
    if (isinf(d)) { snprintf(buf, cap, "%s", d > 0 ? (json ? "Infinity" : "inf") : (json ? "-Infinity" : "-inf")); return; }
    int lo = f32 ? 6 : 15, hi = f32 ? 9 : 17;
    for (int prec = lo; prec <= hi; ++prec) {
        snprintf(buf, cap, "%.*g", prec, d);
        double back = strtod(buf, NULL);
        if (f32 ? (float)back == (float)d : back == d) break;
    }
    if (!strpbrk(buf, ".eE")) { size_t n = strlen(buf); if (n + 3 < cap) memcpy(buf + n, ".0", 3); }   /* keep it float-looking */
}

static void fmt_ts(char *buf, size_t cap, const Cell *c, int tz) {
    int64_t y = c->dt[0];
    snprintf(buf, cap, "%s%04lld-%02lld-%02lldT%02lld:%02lld:%02lld.%06lld%s", y < 0 ? "-" : "", (long long)(y < 0 ? -y : y),
             (long long)c->dt[1], (long long)c->dt[2], (long long)c->dt[3], (long long)c->dt[4], (long long)c->dt[5],
             (long long)(c->dt[6] * 1000 + c->dt[7]), tz ? "Z" : "");
}

static void put_json_str(FILE *o, const uint8_t *s, uint64_t n) {
    fputc('"', o);
    for (uint64_t i = 0; i < n; ++i) {
        uint8_t c = s[i];
        if (c == '"') fputs("\\\"", o);
        else if (c == '\\') fputs("\\\\", o);
        else if (c == '\n') fputs("\\n", o);
        else if (c == '\r') fputs("\\r", o);
        else if (c == '\t') fputs("\\t", o);
        else if (c < 0x20) fprintf(o, "\\u%04x", c);
        else fputc(c, o);
    }
    fputc('"', o);
}

static void put_csv_str(FILE *o, const uint8_t *s, uint64_t n) {
    int quote = n > 0 && (s[0] == ' ' || s[n - 1] == ' ');
    for (uint64_t i = 0; i < n && !quote; ++i) quote = s[i] == ',' || s[i] == '"' || s[i] == '\n' || s[i] == '\r';
    if (!quote) { fwrite(s, 1, (size_t)n, o); return; }
    fputc('"', o);
    for (uint64_t i = 0; i < n; ++i) { if (s[i] == '"') fputc('"', o); fputc(s[i], o); }
    fputc('"', o);
}

static void put_cell(FILE *o, const Plan *pl, const Cell *c, int json) {
    char buf[96];
    if (c->null) { fputs(json ? "null" : "", o); return; }
    switch (c->type) {
        case CT_INT: fprintf(o, "%lld", (long long)c->i); break;
        case CT_UINT: fprintf(o, "%llu", (unsigned long long)c->u); break;
        case CT_BOOL: fputs(c->i ? "true" : "false", o); break;
        case CT_FLOAT: fmt_float(buf, sizeof buf, c->d, pl->f32, json); fputs(buf, o); break;
        case CT_TS: fmt_ts(buf, sizeof buf, c, pl->tz); if (json) fprintf(o, "\"%s\"", buf); else fputs(buf, o); break;
        default: if (json) put_json_str(o, c->s, c->slen); else put_csv_str(o, c->s, c->slen);
    }
}

/* ------------------------------------------------------------------ where */

typedef struct { int plan; const char *val; } Where;

static int cell_matches(const Plan *pl, const Cell *c, const char *val) {
    if (strcmp(val, "null") == 0 && c->null) return 1;
    if (c->null) return 0;
    char buf[96], *end;
    switch (c->type) {
        case CT_INT: { long long v = strtoll(val, &end, 10); return *val && !*end && v == (long long)c->i; }
        case CT_UINT: { unsigned long long v = strtoull(val, &end, 10); return *val && !*end && v == (unsigned long long)c->u; }
        case CT_BOOL: return (c->i && (!strcmp(val, "true") || !strcmp(val, "1"))) || (!c->i && (!strcmp(val, "false") || !strcmp(val, "0")));
        case CT_FLOAT: {
            double v = strtod(val, &end);
            if (!*val || *end) return 0;
            return isnan(c->d) ? isnan(v) : (pl->f32 ? (float)v == (float)c->d : v == c->d);
        }
        case CT_TS: fmt_ts(buf, sizeof buf, c, pl->tz); return strcmp(buf, val) == 0;
        default: return strlen(val) == c->slen && memcmp(val, c->s, (size_t)c->slen) == 0;
    }
}

/* ------------------------------------------------------------------ dump */

int64_t vcolf_dump(VcolFile *f, FILE *out, const VcolDumpOpts *o, uint64_t row_base, int header, char *err,
                   size_t errlen) {
    uint32_t nplan = 0;
    Plan *plans = (Plan *)xcalloc(f->n_trs ? f->n_trs : 1, sizeof(Plan));
    Where *wh = (Where *)xcalloc(o->n_where ? o->n_where : 1, sizeof(Where));
    int *order = (int *)xcalloc(f->n_trs ? f->n_trs : 1, sizeof(int));     /* output column -> plan */
    int64_t result = -1;
    uint32_t n_out = 0;
    if (!plans || !wh || !order) { errf(err, errlen, "out of memory"); goto done; }

    /* decide the projection (input order) and the predicate columns */
    for (uint32_t i = 0; i < f->n_trs; ++i) {
        const TrRec *t = &f->trs[i];
        int selected = o->columns == NULL;
        for (uint32_t k = 0; !selected && k < o->n_columns; ++k) if (name_is(t, o->columns[k])) selected = 1;
        int wanted = 0;
        for (uint32_t k = 0; k < o->n_where; ++k) if (name_is(t, o->where_cols[k])) wanted = 1;
        if (!selected && !wanted) continue;
        if (plan_make(f, i, &plans[nplan], err, errlen) != 0) goto done;
        plans[nplan].out = selected;
        if (selected) order[n_out++] = (int)nplan;
        ++nplan;
    }
    for (uint32_t k = 0; o->columns && k < o->n_columns; ++k) {
        int found = 0;
        for (uint32_t i = 0; i < f->n_trs; ++i) if (name_is(&f->trs[i], o->columns[k])) found = 1;
        if (!found) { errf(err, errlen, "no such column: %s", o->columns[k]); goto done; }
    }
    for (uint32_t k = 0; k < o->n_where; ++k) {
        wh[k].plan = -1; wh[k].val = o->where_vals[k];
        for (uint32_t i = 0; i < nplan; ++i) if (name_is(plans[i].t, o->where_cols[k])) wh[k].plan = (int)i;
        if (wh[k].plan < 0) { errf(err, errlen, "no such column in --where: %s", o->where_cols[k]); goto done; }
    }
    if (build_perm(f, err, errlen) != 0) goto done;

    int json = o->format == VCOLF_JSONL;
    if (!json && header) {
        int first = 1;
        if (o->row_id) { fputs("_row", out); first = 0; }
        for (uint32_t k = 0; k < n_out; ++k) {
            if (!first) fputc(',', out);
            first = 0;
            put_csv_str(out, plans[order[k]].t->name, plans[order[k]].t->name_len);
        }
        fputc('\n', out);
    }
    int64_t emitted = 0;
    for (uint64_t r = 0; r < f->rows; ++r) {
        uint64_t p = f->perm_inv ? f->perm_inv[r] : r;
        Cell c;
        int ok = 1;
        for (uint32_t k = 0; k < o->n_where && ok; ++k) {
            if (eval_cell(f, &plans[wh[k].plan], p, &c) != 0) { errf(err, errlen, "invalid datetime field in the file"); goto done; }
            ok = cell_matches(&plans[wh[k].plan], &c, wh[k].val);
        }
        if (!ok) continue;
        if (json) fputc('{', out);
        int first = 1;
        if (o->row_id) { if (json) fprintf(out, "\"_row\":%llu", (unsigned long long)(row_base + r)); else fprintf(out, "%llu", (unsigned long long)(row_base + r)); first = 0; }
        for (uint32_t k = 0; k < n_out; ++k) {
            const Plan *pl = &plans[order[k]];
            if (eval_cell(f, pl, p, &c) != 0) { errf(err, errlen, "invalid datetime field in the file"); goto done; }
            if (!first) fputc(',', out);
            first = 0;
            if (json) { put_json_str(out, pl->t->name, pl->t->name_len); fputc(':', out); }
            put_cell(out, pl, &c, json);
        }
        fputs(json ? "}\n" : "\n", out);
        if (ferror(out)) { errf(err, errlen, "write error"); goto done; }
        ++emitted;
        if (o->limit && (uint64_t)emitted >= o->limit) break;
    }
    result = emitted;
done:
    free(plans); free(wh); free(order);
    return result;
}

/* ------------------------------------------------------------------ inspect */

static const char *CODEC_NAMES(int c) {
    switch (c) { case 0: return "none"; case 1: return "zstd"; case 2: return "zlib"; case 16: return "bss"; case 17: return "nibble"; case 18: return "text_zstd_dict"; default: return "?"; }
}
static const char *LT_NAME(int t) {
    static const char *n[] = {"?", "int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "float32", "float64", "bool", "utf8", "timestamp", "decimal", "validity"};
    return t >= 0 && t <= 15 ? n[t] : "?";
}
static const char *LOOKUP_NAME(int m) { static const char *n[] = {"nibble", "vector", "volumetric", "unique"}; return m >= 0 && m < 4 ? n[m] : "?"; }
static const char *KIND_NAME(int k) {
    static const char *n[] = {"datetime", "float_scaled", "int_delta", "raw_numeric", "text", "float_bss", "float_scaled_bss"};
    return k >= 0 && k < 7 ? n[k] : "?";
}

/* logical dtype a column reads back as */
static const char *logical_dtype(const VcolFile *f, const TrRec *t, char *buf, size_t cap) {
    uint8_t orig = (uint8_t)((t->param >> 8) & 0xF);
    if (t->kind == TK_DATETIME) return "datetime64[us]";
    if (t->kind == TK_TEXT) return "str";
    if (orig == LT_BOOL) return "bool";
    static const char *nm[] = {"", "int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "float32", "float64"};
    if (orig >= 1 && orig <= 10) return nm[orig];
    uint32_t g = rd32(t->tcols);
    int lt = f->cols[g].ltype;
    if (t->kind == TK_FLOAT_SCALED || t->kind == TK_FLOAT_SCALED_BSS || t->kind == TK_FLOAT_BSS || lt == LT_FLOAT32 || lt == LT_FLOAT64) return "float64";
    if (lt == LT_UTF8) return "str";
    (void)buf; (void)cap;
    return "int64";
}

int vcolf_inspect(const VcolFile *f, FILE *out, int json) {
    char tmp[32];
    int n_perm_mode = f->has_perm ? f->perm_mode : 0;
    uint64_t perm_bytes = f->has_perm ? f->cols[f->perm_col].blen : 0;
    if (json) {
        fprintf(out, "{\"format\":\"VCL7\",\"minor\":%u,\"codec\":\"%s\",\"file_bytes\":%llu,\"header_bytes\":%llu,\"data_bytes\":%llu,"
                     "\"rows\":%llu,\"chunks\":%u,\"tables\":%u,\"stored_columns\":%u,\"row_perm_mode\":%d,\"row_perm_bytes\":%llu,\"columns\":[",
                f->minor, CODEC_NAMES(f->file_codec), (unsigned long long)f->file_size, (unsigned long long)f->hl,
                (unsigned long long)f->data_len, (unsigned long long)f->rows, f->n_chunks, f->n_tabs, f->n_cols, n_perm_mode,
                (unsigned long long)perm_bytes);
        for (uint32_t i = 0; i < f->n_trs; ++i) {
            const TrRec *t = &f->trs[i];
            uint32_t g = rd32(t->tcols);
            if (i) fputc(',', out);
            fputs("{\"name\":", out);
            put_json_str(out, t->name, t->name_len);
            fprintf(out, ",\"dtype\":\"%s\",\"transform\":\"%s\",\"nullable\":%s,\"tz\":", logical_dtype(f, t, tmp, sizeof tmp),
                    KIND_NAME(t->kind), f->cols[g].vcol != NO_COLUMN ? "true" : "false");
            if (t->tz && (t->param & 0x1000)) put_json_str(out, (const uint8_t *)t->tz, strlen(t->tz)); else fputs("null", out);
            fputc('}', out);
        }
        fputs("]}\n", out);
        return 0;
    }
    fprintf(out, "format      VCL7 (minor %u)\ncodec       %s\nfile size   %llu bytes (header %llu, data %llu)\nrows        %llu\n",
            f->minor, CODEC_NAMES(f->file_codec), (unsigned long long)f->file_size, (unsigned long long)f->hl,
            (unsigned long long)f->data_len, (unsigned long long)f->rows);
    fprintf(out, "layout      %u chunk(s), %u table(s), %u stored column(s)\n", f->n_chunks, f->n_tabs, f->n_cols);
    fprintf(out, "row order   %s", n_perm_mode == 0 ? "input order (no permutation)" : n_perm_mode == 1 ? "permutation" : "delta-coded permutation");
    if (perm_bytes) fprintf(out, ", %llu bytes", (unsigned long long)perm_bytes);
    fputs("\n\ncolumns\n", out);
    for (uint32_t i = 0; i < f->n_trs; ++i) {
        const TrRec *t = &f->trs[i];
        uint32_t g = rd32(t->tcols);
        fprintf(out, "  %-24.*s %-15s %-17s%s", (int)t->name_len, (const char *)t->name, logical_dtype(f, t, tmp, sizeof tmp),
                KIND_NAME(t->kind), f->cols[g].vcol != NO_COLUMN ? "  nullable" : "");
        if (t->tz && (t->param & 0x1000)) fprintf(out, "  tz=%s", t->tz);
        fputc('\n', out);
    }
    fputs("\ntables\n", out);
    for (uint32_t i = 0; i < f->n_tabs; ++i) {
        const TabRec *t = &f->tabs[i];
        fprintf(out, "  table %-3u %-10s index %uB  breaks [", t->tid, LOOKUP_NAME(t->mode), t->index_bytes);
        for (uint32_t k = 0; k < t->nbrk; ++k) fprintf(out, "%s%u", k ? "," : "", t->brk[k]);
        fprintf(out, "]  unique %llu  columns %u%s\n", (unsigned long long)t->n_unique, t->ncols, t->linked ? "" : "  (per-row)");
    }
    fputs("\nstored columns\n", out);
    for (uint32_t i = 0; i < f->n_cols; ++i) {
        const ColRec *c = &f->cols[i];
        fprintf(out, "  %-4u %-26.*s %-10s %-15s values %-8llu stored %-9llu raw %llu\n", i, (int)c->name_len, (const char *)c->name,
                LT_NAME(c->ltype), CODEC_NAMES(c->codec), (unsigned long long)c->nvals, (unsigned long long)c->blen,
                (unsigned long long)c->raw_len);
    }
    return 0;
}
