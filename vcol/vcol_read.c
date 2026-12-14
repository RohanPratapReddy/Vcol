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
    size_t (*decompress_ctx)(ZDCtx *, void *, size_t, const void *, size_t);   /* optional */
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
            *(void **)&Z.decompress_ctx = dlsym(Z.h, "ZSTD_decompressDCtx");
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
enum { CODEC_NONE = 0, CODEC_ZSTD = 1, CODEC_ZLIB = 2, CODEC_BSS = 16, CODEC_NIBBLE = 17, CODEC_TEXT = 18, CODEC_BLOCKED = 19 };
enum { BLK_F_BSS = 1, BLK_F_FIRST = 2, BLK_F_PREFIX = 4 };
#define BLK_HEAD 20u
#define BLK_BYTES 65536u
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

/* An open blocked column (codec 19): parsed index plus a one-block decode cache. */
typedef struct {
    uint32_t bv, nb, flags;
    int isz, apply_prefix;
    uint64_t nvals;
    const uint8_t *offs, *crcs, *keys, *payload;
    uint64_t payload_len;
    uint8_t *cache, *tmp;
    int64_t cached;                     /* block held in `cache`, or -1 */
    ZDCtx *ctx;
} Blk;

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
    const uint8_t *msb, *refs; uint64_t n_msb, n_refs;
    int has_perm; uint32_t perm_col; uint8_t perm_mode;
    uint64_t rows;
    char **tz_names; char **tz_labels; uint32_t n_tz;   /* META_JSON tz map */

    uint32_t *linked;                   /* table indices (into tabs) of linked tables, ascending table id */
    uint32_t n_linked;
    int32_t *tab_linked_ix;             /* tabs index -> linked index or -1 */

    Dec *dec;                           /* per stored column */
    Blk **blks;                         /* per stored column: open blocked column or NULL */
    int qerr; char qmsg[160];           /* error raised while a query callback could not return one */
    uint32_t **ids;                     /* per linked table: dictionary id of every physical row */
    uint32_t *max_id;
    int ids_done;
    uint32_t *perm_inv;                 /* original row -> physical row (NULL = identity) */
    uint32_t *perm_fwd;                 /* physical row -> original row (NULL = identity) */
    int perm_done, fwd_done;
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
    if (f->blks) {
        for (uint32_t i = 0; i < f->n_cols; ++i) {
            Blk *k = f->blks[i];
            if (!k) continue;
            free(k->cache); free(k->tmp);
            if (k->ctx) Z.release(k->ctx);
            free(k);
        }
        free(f->blks);
    }
    if (f->ids) {
        for (uint32_t i = 0; i < f->n_linked; ++i) free(f->ids[i]);
        free(f->ids);
    }
    for (uint32_t i = 0; i < f->n_tz; ++i) { free(f->tz_names[i]); free(f->tz_labels[i]); }
    free(f->tz_names); free(f->tz_labels);
    free(f->max_id); free(f->perm_inv); free(f->perm_fwd); free(f->linked); free(f->tab_linked_ix);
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
    f->blks = (Blk **)xcalloc(cnt, sizeof(Blk *));
    if (!f->cols || !f->dec || !f->blks) goto oom;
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
    f->refs = f->h + off; f->n_refs = cnt;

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

static int build_perm_fwd(VcolFile *f, char *err, size_t errlen);

int vcolf_verify(VcolFile *f, char *err, size_t errlen) {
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
    if (f->has_perm && build_perm_fwd(f, err, errlen) != 0) return -1;      /* in range and a bijection */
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

/* ------------------------------------------------------------------ blocked columns */

static uint32_t blk_values(int isz) { return isz > 0 ? BLK_BYTES / (uint32_t)isz : 0; }

/* Decompresses `slen` bytes into exactly `dlen` bytes with the file codec. */
static int inflate_into(VcolFile *f, ZDCtx **ctx, const uint8_t *src, uint64_t slen, uint8_t *dst, uint64_t dlen,
                        char *err, size_t errlen) {
    if (f->file_codec == CODEC_NONE) {
        if (slen != dlen) { errf(err, errlen, "block length mismatch"); return -1; }
        memcpy(dst, src, (size_t)dlen);
        return 0;
    }
    if (f->file_codec == CODEC_ZLIB) return zlib_exact(src, slen, dst, dlen, err, errlen);
    if (f->file_codec != CODEC_ZSTD) { errf(err, errlen, "unsupported file codec"); return -1; }
    if (zstd_load(err, errlen) != 0) return -1;
    if (Z.content_size(src, (size_t)slen) != (unsigned long long)dlen) { errf(err, errlen, "zstd frame size mismatch"); return -1; }
    if (!*ctx) *ctx = Z.create();
    size_t got = (*ctx && Z.decompress_ctx) ? Z.decompress_ctx(*ctx, dst, (size_t)dlen, src, (size_t)slen)
                                            : Z.decompress(dst, (size_t)dlen, src, (size_t)slen);
    if (Z.is_error(got) || got != (size_t)dlen) { errf(err, errlen, "corrupt zstd data"); return -1; }
    return 0;
}

/* Parses and checks the index of blocked column `gid` (cached on the file). The whole-blob CRC is NOT
 * checked here: a query verifies only the index (below) and the blocks it reads. */
static int blk_open(VcolFile *f, uint32_t gid, int apply_prefix, Blk **out, char *err, size_t errlen) {
    if (f->blks[gid]) { *out = f->blks[gid]; return 0; }
    const ColRec *c = &f->cols[gid];
    const uint8_t *blob = blob_ptr(f, c->boff, c->blen);
    int isz = itemsize_of(c);
    if (!blob || isz == 0 || c->ltype == LT_UTF8 || c->ltype == LT_VALIDITY) { errf(err, errlen, "column %u: not a blocked numeric column", gid); return -1; }
    if (c->raw_len % (uint64_t)isz != 0 || c->raw_len / (uint64_t)isz != c->nvals || c->raw_len > f->max_bytes) {
        errf(err, errlen, "column %u: raw_len does not match n_values", gid); return -1;
    }
    if (c->blen < BLK_HEAD) { errf(err, errlen, "column %u: truncated blocked column", gid); return -1; }
    uint32_t version = rd32(blob), bv = rd32(blob + 4), nb = rd32(blob + 8), flags = rd32(blob + 12), icrc = rd32(blob + 16);
    uint32_t want_bv = blk_values(isz);                              /* the block size is fixed by the format */
    uint64_t want_nb = c->nvals / want_bv + (c->nvals % want_bv != 0);
    if (version != 1 || (flags & ~7u) != 0 || bv == 0 || bv != blk_values(isz) || nb != want_nb ||
        ((flags & BLK_F_FIRST) && (flags & BLK_F_PREFIX))) {
        errf(err, errlen, "column %u: bad block geometry", gid); return -1;
    }
    if ((uint64_t)nb > c->blen / 12) { errf(err, errlen, "column %u: truncated block index", gid); return -1; }
    uint64_t keyb = (flags & (BLK_F_FIRST | BLK_F_PREFIX)) ? 8ull * nb : 0;
    uint64_t pay = BLK_HEAD + 4ull * (nb + 1) + 4ull * nb + keyb;
    if (pay > c->blen) { errf(err, errlen, "column %u: truncated block index", gid); return -1; }
    if (CRC_BAD(blob + BLK_HEAD, pay - BLK_HEAD, icrc)) { errf(err, errlen, "column %u: block index CRC mismatch", gid); return -1; }
    const uint8_t *offs = blob + BLK_HEAD;
    uint64_t plen = c->blen - pay, prev = 0;
    if (rd32(offs) != 0) { errf(err, errlen, "column %u: bad block offsets", gid); return -1; }
    for (uint32_t b = 1; b <= nb; ++b) {
        uint64_t o = rd32(offs + 4 * b);
        if (o < prev || o > plen) { errf(err, errlen, "column %u: bad block offsets", gid); return -1; }
        prev = o;
    }
    if (prev != plen) { errf(err, errlen, "column %u: bad block offsets", gid); return -1; }
    Blk *k = (Blk *)calloc(1, sizeof(Blk));
    if (!k) { errf(err, errlen, "out of memory"); return -1; }
    k->bv = bv; k->nb = nb; k->flags = flags; k->isz = isz; k->nvals = c->nvals; k->apply_prefix = apply_prefix && (flags & BLK_F_PREFIX);
    k->offs = offs; k->crcs = offs + 4ull * (nb + 1); k->keys = keyb ? k->crcs + 4ull * nb : NULL;
    k->payload = blob + pay; k->payload_len = plen; k->cached = -1;
    f->blks[gid] = k;
    *out = k;
    return 0;
}

/* Decodes block b into dst (count * isz bytes); applies the running-sum key when the column asks for it. */
static int blk_decode_into(VcolFile *f, Blk *k, uint32_t b, uint8_t *dst, char *err, size_t errlen) {
    uint64_t count = (b + 1 == k->nb) ? k->nvals - (uint64_t)b * k->bv : k->bv;
    uint64_t dlen = count * (uint64_t)k->isz;
    uint64_t a = rd32(k->offs + 4ull * b), e = rd32(k->offs + 4ull * (b + 1));
    const uint8_t *comp = k->payload + a;
    if (CRC_BAD(comp, e - a, rd32(k->crcs + 4ull * b))) { errf(err, errlen, "block %u CRC mismatch", b); return -1; }
    if (k->flags & BLK_F_BSS) {
        if (!k->tmp) { k->tmp = (uint8_t *)malloc(BLK_BYTES); if (!k->tmp) { errf(err, errlen, "out of memory"); return -1; } }
        if (inflate_into(f, &k->ctx, comp, e - a, k->tmp, dlen, err, errlen) != 0) return -1;
        for (int p = 0; p < k->isz; ++p)
            for (uint64_t i = 0; i < count; ++i) dst[i * (uint64_t)k->isz + (uint64_t)p] = k->tmp[(uint64_t)p * count + i];
    } else if (inflate_into(f, &k->ctx, comp, e - a, dst, dlen, err, errlen) != 0) return -1;
    if (k->apply_prefix && k->isz == 4) {
        uint32_t acc = (uint32_t)rd64(k->keys + 8ull * b);
        for (uint64_t i = 0; i < count; ++i) {
            acc += rd32(dst + 4 * i);
            dst[4 * i] = (uint8_t)acc; dst[4 * i + 1] = (uint8_t)(acc >> 8); dst[4 * i + 2] = (uint8_t)(acc >> 16); dst[4 * i + 3] = (uint8_t)(acc >> 24);
        }
    }
    return 0;
}

/* Block b of the column through the one-block cache. */
static const uint8_t *blk_block(VcolFile *f, Blk *k, uint32_t b, char *err, size_t errlen) {
    if (b >= k->nb) { errf(err, errlen, "block index out of range"); return NULL; }
    if (k->cached == (int64_t)b) return k->cache;
    if (!k->cache) { k->cache = (uint8_t *)malloc(BLK_BYTES); if (!k->cache) { errf(err, errlen, "out of memory"); return NULL; } }
    k->cached = -1;
    if (blk_decode_into(f, k, b, k->cache, err, errlen) != 0) return NULL;
    k->cached = (int64_t)b;
    return k->cache;
}

/* One value of a blocked column; sets the file's query error on failure. */
static const uint8_t *blk_value(VcolFile *f, Blk *k, uint64_t row) {
    uint32_t b = (uint32_t)(row / k->bv);
    const uint8_t *blk = blk_block(f, k, b, f->qmsg, sizeof f->qmsg);
    if (!blk) { f->qerr = 1; return NULL; }
    return blk + (row - (uint64_t)b * k->bv) * (uint64_t)k->isz;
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
        if (c->raw_len < 4 || c->nvals > c->raw_len / 4 - 1) { errf(err, errlen, "column %u: bad decoded text size", gid); return -1; }
        uint64_t need = 4 * (c->nvals + 1);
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
        if (c->raw_len != c->nvals / 8 + (c->nvals % 8 != 0)) { errf(err, errlen, "column %u: validity size mismatch", gid); return -1; }
        uint8_t *buf = inflate_new(f, c->codec, blob, c->blen, c->raw_len, err, errlen);
        if (!buf) return -1;
        if (c->nvals % 8 && (buf[c->raw_len - 1] >> (c->nvals % 8)) != 0) {
            errf(err, errlen, "column %u: non-zero padding bits in validity bitmap", gid); free(buf); return -1;
        }
        d->owned = buf; d->p = buf; d->n = c->nvals; d->done = 1;
        return 0;
    }

    int isz = itemsize_of(c);
    if (isz == 0 || c->raw_len % (uint64_t)isz != 0 || c->raw_len / (uint64_t)isz != c->nvals) {   /* division: no overflow */ errf(err, errlen, "column %u: raw_len does not match n_values", gid); return -1; }
    if (c->codec == CODEC_BLOCKED) {
        Blk *k;
        if (blk_open(f, gid, 0, &k, err, errlen) != 0) return -1;
        k->apply_prefix = 0; k->cached = -1;
        uint8_t *buf = (uint8_t *)xmalloc(c->raw_len, 1);
        if (!buf) { errf(err, errlen, "out of memory"); return -1; }
        for (uint32_t b = 0; b < k->nb; ++b)
            if (blk_decode_into(f, k, b, buf + (uint64_t)b * k->bv * (uint64_t)isz, err, errlen) != 0) { free(buf); return -1; }
        d->owned = buf; d->p = buf; d->n = c->nvals; d->done = 1;
        return 0;
    }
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

/* ------------------------------------------------------------------ chunks */

typedef struct { uint8_t *buf; uint64_t cap; ZDCtx *ctx; } ChunkBuf;

static void chunkbuf_free(ChunkBuf *cb) {
    free(cb->buf);
    if (cb->ctx) Z.release(cb->ctx);
    memset(cb, 0, sizeof *cb);
}

/* Width code of a linked table's per-row ids inside a chunk: 0 = nibble (two per byte), else 1, 2 or 4 bytes. */
static int tab_width(const TabRec *t) { return t->brk[t->nbrk - 1] == 4 ? 0 : t->index_bytes; }

static uint64_t tab_bytes(const TabRec *t, uint64_t n) { return tab_width(t) == 0 ? (n + 1) / 2 : n * t->index_bytes; }

/*
 * Makes chunk `cid` readable: checks its CRC and row count, decompresses it into `cb` when the file codec
 * needs that, and returns in offs[k] the byte offset of the id array of linked table k inside *raw.
 */
static int chunk_load(VcolFile *f, uint32_t cid, ChunkBuf *cb, const uint8_t **raw, uint64_t *offs, char *err,
                      size_t errlen) {
    const ChunkRec *c = &f->chunks[cid];
    const uint8_t *blob = blob_ptr(f, c->boff, c->blen);
    if (!blob || CRC_BAD(blob, c->blen, c->crc)) { errf(err, errlen, "CRC mismatch in chunk %u", cid); return -1; }
    uint64_t n = c->n_rows;
    if (c->start > f->rows || n > f->rows - c->start) { errf(err, errlen, "chunk %u: rows out of range", cid); return -1; }
    int none = f->file_codec == CODEC_NONE;
    uint64_t cur = none ? 8 : 4;
    for (uint32_t k = 0; k < f->n_linked; ++k) {
        uint64_t bytes = tab_bytes(&f->tabs[f->linked[k]], n);
        offs[k] = cur;
        cur += none ? align8(bytes) : bytes;
    }
    if (none) {
        if (c->blen < cur) { errf(err, errlen, "chunk %u too short", cid); return -1; }
        *raw = blob;
    } else {
        if (cur > f->max_bytes) { errf(err, errlen, "chunk %u: declared size exceeds --max-column-bytes", cid); return -1; }
        if (cb->cap < cur) {
            uint8_t *nb = (uint8_t *)realloc(cb->buf, (size_t)cur);
            if (!nb) { errf(err, errlen, "out of memory"); return -1; }
            cb->buf = nb; cb->cap = cur;
        }
        if (f->file_codec == CODEC_ZSTD) {
            if (zstd_load(err, errlen) != 0) return -1;
            if (Z.content_size(blob, (size_t)c->blen) != (unsigned long long)cur) { errf(err, errlen, "chunk %u: zstd frame size mismatch", cid); return -1; }
            if (!cb->ctx) cb->ctx = Z.create();
            size_t got = (cb->ctx && Z.decompress_ctx) ? Z.decompress_ctx(cb->ctx, cb->buf, (size_t)cur, blob, (size_t)c->blen)
                                                       : Z.decompress(cb->buf, (size_t)cur, blob, (size_t)c->blen);
            if (Z.is_error(got) || got != (size_t)cur) { errf(err, errlen, "chunk %u: corrupt zstd data", cid); return -1; }
        } else if (f->file_codec == CODEC_ZLIB) {
            if (zlib_exact(blob, c->blen, cb->buf, cur, err, errlen) != 0) return -1;
        } else { errf(err, errlen, "unsupported file codec"); return -1; }
        *raw = cb->buf;
    }
    uint64_t got = none ? rd64(*raw) : rd32(*raw);
    if (got != n) { errf(err, errlen, "chunk %u: row count mismatch", cid); return -1; }
    return 0;
}

/* Reads the id of row j from an id array of width code w. */
static inline uint32_t id_at(const uint8_t *s, int w, uint64_t j) {
    switch (w) {
        case 0: return (j & 1) ? (uint32_t)(s[j >> 1] & 0x0Fu) : (uint32_t)(s[j >> 1] >> 4);
        case 1: return s[j];
        case 2: return rd16(s + 2 * j);
        default: return rd32(s + 4 * j);
    }
}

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
    uint64_t *offs = (uint64_t *)xmalloc(nl, sizeof(uint64_t));
    ChunkBuf cb;
    memset(&cb, 0, sizeof cb);
    int rc = -1;
    if (!base || !offs) { errf(err, errlen, "out of memory"); goto done; }
    for (uint64_t i = 0; i < (uint64_t)f->n_chunks * nl; ++i) base[i] = 0xFFFFFFFFu;

    for (uint64_t e = 0; e < f->n_msb; ++e) {              /* chunk -> MSB part of each table's dictionary id */
        const uint8_t *q = f->msb + e * 32;
        uint32_t tid = rd32(q), nmsb = rd32(q + 4);
        int li = -1;
        for (uint32_t i = 0; i < f->n_tabs; ++i) if (f->tabs[i].tid == tid) li = f->tab_linked_ix[i];
        if (li < 0) continue;
        const TabRec *t = &f->tabs[f->linked[li]];
        if (nmsb != (uint32_t)t->nbrk - 1) { errf(err, errlen, "MSB entry does not match the table's bit breaks"); goto done; }
        uint64_t val = 0; uint32_t shift = t->brk[t->nbrk - 1];
        for (int k = (int)nmsb - 1; k >= 0; --k) {
            uint32_t bits = t->brk[k], m = rd32(q + 8 + 4 * (uint32_t)k);
            if (bits < 32 && (m >> bits) != 0) { errf(err, errlen, "MSB value exceeds its bit width"); goto done; }
            val |= (uint64_t)m << shift;
            shift += bits;
        }
        if (val > 0xFFFFFFFFull) { errf(err, errlen, "dictionary id overflow"); goto done; }
        uint64_t first = rd32(q + 24), nref = rd32(q + 28);
        if (first > f->n_refs || nref > f->n_refs - first) { errf(err, errlen, "chunk reference list out of range"); goto done; }
        for (uint64_t i = 0; i < nref; ++i) {
            uint32_t cid = rd32(f->refs + 4 * (first + i));
            if (cid >= f->n_chunks) { errf(err, errlen, "chunk reference out of range"); goto done; }
            base[(uint64_t)cid * nl + (uint32_t)li] = (uint32_t)val;
        }
    }

    for (uint32_t cid = 0; cid < f->n_chunks; ++cid) {
        const ChunkRec *c = &f->chunks[cid];
        const uint8_t *raw;
        if (chunk_load(f, cid, &cb, &raw, offs, err, errlen) != 0) goto done;
        uint64_t n = c->n_rows;
        for (uint32_t k = 0; k < nl; ++k) {
            const TabRec *t = &f->tabs[f->linked[k]];
            uint32_t lsb_bits = t->brk[t->nbrk - 1], b = base[(uint64_t)cid * nl + k];
            int w = tab_width(t);
            if (b == 0xFFFFFFFFu && t->nbrk > 1) { errf(err, errlen, "chunk %u: missing MSB entry for table %u", cid, t->tid); goto done; }
            if (b == 0xFFFFFFFFu) b = 0;
            const uint8_t *s = raw + offs[k];
            uint32_t *dst = f->ids[k] + c->start, mx = f->max_id[k];
            for (uint64_t j = 0; j < n; ++j) {
                uint32_t v = id_at(s, w, j);
                if (lsb_bits < 32 && (v >> lsb_bits) != 0) { errf(err, errlen, "chunk %u: id exceeds its bit width", cid); goto done; }
                v |= b;
                dst[j] = v;
                if (v > mx) mx = v;
            }
            f->max_id[k] = mx;
        }
    }
    f->ids_done = 1;
    rc = 0;
done:
    chunkbuf_free(&cb);
    free(offs);
    free(base);
    return rc;
}

/* Forward row permutation: perm_fwd[physical] = original row. Range and bijection are checked here. */
static int build_perm_fwd(VcolFile *f, char *err, size_t errlen) {
    if (f->fwd_done) return 0;
    if (!f->has_perm || f->perm_mode == 0) { f->fwd_done = 1; return 0; }
    if (f->perm_mode > 2) { errf(err, errlen, "unknown row permutation mode"); return -1; }
    if (load_col(f, f->perm_col, err, errlen) != 0) return -1;
    const ColRec *pc = &f->cols[f->perm_col];
    if (pc->ltype != LT_UINT32 || pc->nvals != f->rows) { errf(err, errlen, "bad row permutation column"); return -1; }
    uint64_t n = f->rows;
    uint32_t *fwd = (uint32_t *)xmalloc(n, sizeof(uint32_t));
    uint8_t *seen = (uint8_t *)xcalloc(n, 1);
    if (!fwd || !seen) { free(fwd); free(seen); errf(err, errlen, "out of memory"); return -1; }
    const uint8_t *p = f->dec[f->perm_col].p;
    uint32_t acc = 0;
    for (uint64_t i = 0; i < n; ++i) {
        uint32_t v = rd32(p + 4 * i);
        if (f->perm_mode == 2) { acc += v; v = acc; }              /* delta-coded, wraps mod 2^32 */
        if (v >= n || seen[v]) { free(fwd); free(seen); errf(err, errlen, "row permutation is not a bijection"); return -1; }
        seen[v] = 1;
        fwd[i] = v;
    }
    free(seen);
    f->perm_fwd = fwd;
    f->fwd_done = 1;
    return 0;
}

/* Inverse permutation (original row -> physical row), used by dump. NULL means identity. */
static int build_perm(VcolFile *f, char *err, size_t errlen) {
    if (f->perm_done) return 0;
    if (build_perm_fwd(f, err, errlen) != 0) return -1;
    f->perm_done = 1;
    if (!f->perm_fwd) return 0;
    uint32_t *inv = (uint32_t *)xmalloc(f->rows, sizeof(uint32_t));
    if (!inv) { errf(err, errlen, "out of memory"); f->perm_done = 0; return -1; }
    for (uint64_t i = 0; i < f->rows; ++i) inv[f->perm_fwd[i]] = (uint32_t)i;
    f->perm_inv = inv;
    return 0;
}

static int u32_sort_cmp(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

int vcolf_to_original(VcolFile *f, uint32_t *rows, uint64_t n, char *err, size_t errlen) {
    if (n == 0) return 0;
    if (f->has_perm && f->perm_mode != 0 && f->perm_mode <= 2 && !f->fwd_done && f->cols[f->perm_col].codec == CODEC_BLOCKED) {
        /* blocked permutation: decode only the blocks the hits fall in (bijection is checked by verify, not here) */
        const ColRec *pc = &f->cols[f->perm_col];
        Blk *k = NULL;
        if (pc->ltype != LT_UINT32 || pc->nvals != f->rows) { errf(err, errlen, "bad row permutation column"); return -1; }
        if (blk_open(f, f->perm_col, f->perm_mode == 2, &k, err, errlen) != 0) return -1;
        if (f->perm_mode == 1 || (k->flags & BLK_F_PREFIX)) {
            k->apply_prefix = f->perm_mode == 2; k->cached = -1;
            int asc = 1;
            for (uint64_t i = 1; i < n && asc; ++i) if (rows[i] < rows[i - 1]) asc = 0;
            if (!asc) qsort(rows, (size_t)n, sizeof(uint32_t), u32_sort_cmp);
            for (uint64_t i = 0; i < n; ++i) {
                if (rows[i] >= f->rows) { errf(err, errlen, "row number out of range"); return -1; }
                const uint8_t *q = blk_value(f, k, rows[i]);
                if (!q) { errf(err, errlen, "%s", f->qmsg); f->qerr = 0; return -1; }
                uint32_t v = rd32(q);
                if (v >= f->rows) { errf(err, errlen, "row permutation out of range"); return -1; }
                rows[i] = v;
            }
            qsort(rows, (size_t)n, sizeof(uint32_t), u32_sort_cmp);
            return 0;
        }
    }
    if (build_perm_fwd(f, err, errlen) != 0) return -1;
    if (!f->perm_fwd) return 0;                                     /* rows already are in input order */
    for (uint64_t i = 0; i < n; ++i) {
        if (rows[i] >= f->rows) { errf(err, errlen, "row number out of range"); return -1; }
        rows[i] = f->perm_fwd[rows[i]];
    }
    qsort(rows, (size_t)n, sizeof(uint32_t), u32_sort_cmp);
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

/* ------------------------------------------------------------------ fetch path */

/* A predicate normalised to the domain of the column it is compared against. */
typedef struct {
    int cls;                            /* CL_INT / CL_UINT / CL_FLOAT, or -1 = text */
    int isz;
    int64_t i; uint64_t u; double d;
    const uint8_t *s; uint64_t slen;
    int nomatch;
} Norm;

static int is_integral(double d) { return isfinite(d) && d == floor(d); }

static void norm_make(const ColRec *c, const VcolPred *p, Norm *n) {
    memset(n, 0, sizeof *n);
    if (c->ltype == LT_UTF8) {
        n->cls = -1;
        n->nomatch = p->kind != VCOLF_P_TEXT;
        n->s = p->s; n->slen = p->slen;
        return;
    }
    n->isz = itemsize_of(c);
    if (p->kind == VCOLF_P_TEXT || n->isz == 0) { n->nomatch = 1; return; }
    int cls;
    switch (c->ltype) {
        case LT_FLOAT32: case LT_FLOAT64: cls = CL_FLOAT; break;
        case LT_UINT8: case LT_UINT16: case LT_UINT32: case LT_UINT64: case LT_BOOL: cls = CL_UINT; break;
        default: cls = CL_INT;
    }
    n->cls = cls;
    if (cls == CL_FLOAT) {
        double t = p->kind == VCOLF_P_FLOAT ? p->d : p->kind == VCOLF_P_INT ? (double)p->i : (double)p->u;
        n->d = n->isz == 4 ? (double)(float)t : t;                  /* numpy compares a float32 column in float32 */
    } else if (cls == CL_INT) {
        if (p->kind == VCOLF_P_INT) n->i = p->i;
        else if (p->kind == VCOLF_P_UINT) { if (p->u > (uint64_t)INT64_MAX) n->nomatch = 1; else n->i = (int64_t)p->u; }
        else if (is_integral(p->d) && p->d >= -9223372036854775808.0 && p->d < 9223372036854775808.0) n->i = (int64_t)p->d;
        else n->nomatch = 1;
        if (!n->nomatch && n->isz < 8) {                            /* out of the column's range: nothing can equal it */
            int64_t lim = (int64_t)1 << (8 * n->isz - 1);
            if (n->i < -lim || n->i >= lim) n->nomatch = 1;
        }
    } else {
        if (p->kind == VCOLF_P_UINT) n->u = p->u;
        else if (p->kind == VCOLF_P_INT) { if (p->i < 0) n->nomatch = 1; else n->u = (uint64_t)p->i; }
        else if (is_integral(p->d) && p->d >= 0 && p->d < 18446744073709551616.0) n->u = (uint64_t)p->d;
        else n->nomatch = 1;
        if (!n->nomatch && n->isz < 8 && (n->u >> (8 * n->isz)) != 0) n->nomatch = 1;
    }
}

/* Element idx of a numeric column compared with the normalised predicate: -1 less, 0 equal, 1 greater/unordered. */
static inline int norm_cmp(const Norm *n, const uint8_t *q) {
    uint64_t raw = n->isz == 1 ? q[0] : n->isz == 2 ? rd16(q) : n->isz == 4 ? rd32(q) : rd64(q);
    if (n->cls == CL_FLOAT) {
        double v;
        if (n->isz == 4) { uint32_t b = (uint32_t)raw; float x; memcpy(&x, &b, 4); v = (double)x; }
        else memcpy(&v, &raw, 8);
        if (isnan(n->d)) return isnan(v) ? 0 : -1;                  /* NaN matches NaN and sorts last */
        if (isnan(v)) return 1;
        return v < n->d ? -1 : v > n->d ? 1 : 0;
    }
    if (n->cls == CL_UINT) return raw < n->u ? -1 : raw > n->u ? 1 : 0;
    int64_t s = n->isz == 1 ? (int8_t)raw : n->isz == 2 ? (int16_t)raw : n->isz == 4 ? (int32_t)raw : (int64_t)raw;
    return s < n->i ? -1 : s > n->i ? 1 : 0;
}

static inline int text_eq(const Dec *d, uint64_t idx, const Norm *n) {
    uint64_t a = rd32(d->offs + 4 * idx), b = rd32(d->offs + 4 * (idx + 1));
    return b - a == n->slen && (n->slen == 0 || memcmp(d->body + a, n->s, (size_t)n->slen) == 0);
}

/* Sorted blocked dictionary: binary search over the per-block first values, then inside one block.
 * Returns 1 found, 0 absent, -1 error. */
static int dict_find_blocked(VcolFile *f, Blk *k, const Norm *n, uint64_t *pos, char *err, size_t errlen) {
    if (n->nomatch) return 0;
    uint32_t lo = 0, hi = k->nb;                                    /* first block whose first value is greater than the target */
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (norm_cmp(n, k->keys + 8ull * mid) <= 0) lo = mid + 1; else hi = mid;
    }
    if (lo == 0) return 0;                                          /* below the smallest value */
    uint32_t b = lo - 1;
    const uint8_t *blk = blk_block(f, k, b, err, errlen);
    if (!blk) return -1;
    uint64_t cnt = (b + 1 == k->nb) ? k->nvals - (uint64_t)b * k->bv : k->bv, l = 0, h = cnt;
    while (l < h) {
        uint64_t mid = l + ((h - l) >> 1);
        if (norm_cmp(n, blk + mid * (uint64_t)k->isz) < 0) l = mid + 1; else h = mid;
    }
    if (l < cnt && norm_cmp(n, blk + l * (uint64_t)k->isz) == 0) { *pos = (uint64_t)b * k->bv + l; return 1; }
    return 0;
}

/* Position of the predicate's value in a dictionary column; 1 found, 0 absent. */
static int dict_find(const VcolFile *f, uint32_t gid, const Norm *n, uint64_t *pos) {
    const ColRec *c = &f->cols[gid];
    const Dec *d = &f->dec[gid];
    uint64_t cnt = c->nvals;
    if (n->nomatch) return 0;
    if (n->cls == -1) {
        for (uint64_t i = 0; i < cnt; ++i) if (text_eq(d, i, n)) { *pos = i; return 1; }
        return 0;
    }
    if (c->flags & 1) {                 /* sorted: lower bound */
        uint64_t lo = 0, hi = cnt;
        while (lo < hi) {
            uint64_t mid = lo + ((hi - lo) >> 1);
            if (norm_cmp(n, d->p + mid * (uint64_t)n->isz) < 0) lo = mid + 1; else hi = mid;
        }
        if (lo < cnt && norm_cmp(n, d->p + lo * (uint64_t)n->isz) == 0) { *pos = lo; return 1; }
        return 0;
    }
    for (uint64_t i = 0; i < cnt; ++i) if (norm_cmp(n, d->p + i * (uint64_t)n->isz) == 0) { *pos = i; return 1; }
    return 0;
}

typedef struct { uint32_t *a; uint64_t n, cap; } RowVec;

static int rowvec_push(RowVec *v, uint32_t x) {
    if (v->n == v->cap) {
        uint64_t nc = v->cap ? v->cap * 2 : 256;
        uint32_t *na = (uint32_t *)realloc(v->a, (size_t)nc * sizeof(uint32_t));
        if (!na) return -1;
        v->a = na; v->cap = nc;
    }
    v->a[v->n++] = x;
    return 0;
}

typedef struct { uint32_t tab, li, lsb; uint64_t sid; int w; } TPred;            /* a predicate on a linked table */
typedef struct { uint32_t gid; Norm n; Blk *bk; } FPred;                         /* a predicate on a per-row column (bk: blocked) */

static int u32_cmp(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

/* MSB-directory entry for (tid, msb tuple), or NULL. The directory is strictly sorted (checked on open). */
static const uint8_t *msb_find(const VcolFile *f, uint32_t tid, const uint32_t *msb, uint32_t nmsb) {
    uint64_t lo = 0, hi = f->n_msb;
    while (lo < hi) {
        uint64_t mid = lo + ((hi - lo) >> 1);
        const uint8_t *e = f->msb + mid * 32;
        uint32_t et = rd32(e), en = rd32(e + 4);
        int cmp = (et > tid) - (et < tid);
        for (uint32_t k = 0; cmp == 0 && k < en && k < nmsb; ++k) {
            uint32_t x = rd32(e + 8 + 4 * k);
            cmp = (x > msb[k]) - (x < msb[k]);
        }
        if (cmp == 0) cmp = (en > nmsb) - (en < nmsb);
        if (cmp == 0) return e;
        if (cmp < 0) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

void vcolf_free_rows(uint32_t *rows) { free(rows); }

uint32_t vcolf_stored_columns(const VcolFile *f) { return f->n_cols; }

const uint8_t *vcolf_stored_column_name(const VcolFile *f, uint32_t i, uint32_t *len) {
    if (i >= f->n_cols) { *len = 0; return NULL; }
    *len = f->cols[i].name_len;
    return f->cols[i].name;
}

/* Per-row filters of one row: every per-row (table 0) predicate must hold. */
static inline int fp_ok(VcolFile *f, const FPred *fp, uint32_t nfp, uint64_t row) {
    for (uint32_t k = 0; k < nfp; ++k) {
        if (fp[k].bk) {
            const uint8_t *q = blk_value(f, fp[k].bk, row);
            if (!q || norm_cmp(&fp[k].n, q) != 0) return 0;
            continue;
        }
        const Dec *d = &f->dec[fp[k].gid];
        if (fp[k].n.cls == -1) { if (!text_eq(d, row, &fp[k].n)) return 0; }
        else if (norm_cmp(&fp[k].n, d->p + row * (uint64_t)fp[k].n.isz) != 0) return 0;
    }
    return 1;
}

typedef struct {
    VcolFile *f;
    const TPred *tp; uint32_t ntp;
    const FPred *fp; uint32_t nfp;
    const uint8_t *raw; const uint64_t *offs;
    uint64_t start; uint64_t n;
    RowVec *out; uint32_t last; int unsorted;
} Scan;

static int scan_emit(Scan *s, uint64_t j) {
    uint32_t row = (uint32_t)(s->start + j);
    if (s->out->n && row < s->last) s->unsorted = 1;
    s->last = row;
    return rowvec_push(s->out, row);
}

static inline int scan_rest(const Scan *s, uint64_t j) {
    for (uint32_t k = 1; k < s->ntp; ++k)
        if (id_at(s->raw + s->offs[s->tp[k].li], s->tp[k].w, j) != s->tp[k].lsb) return 0;
    return s->nfp == 0 || fp_ok(s->f, s->fp, s->nfp, s->start + j);
}

/* The first predicate drives the loop (one specialised loop per id width); the others and the per-row filters follow. */
static int scan_chunk(Scan *s) {
    const uint8_t *p0 = s->raw + s->offs[s->tp[0].li];
    uint32_t t0 = s->tp[0].lsb;
    uint64_t n = s->n;
    switch (s->tp[0].w) {
        case 0:
            for (uint64_t j = 0; j < n; ++j)
                if ((((j & 1) ? (uint32_t)(p0[j >> 1] & 0x0Fu) : (uint32_t)(p0[j >> 1] >> 4)) == t0) && scan_rest(s, j))
                    if (scan_emit(s, j) != 0) return -1;
            break;
        case 1:
            for (uint64_t j = 0; j < n; ++j)
                if (p0[j] == t0 && scan_rest(s, j))
                    if (scan_emit(s, j) != 0) return -1;
            break;
        case 2:
            for (uint64_t j = 0; j < n; ++j)
                if (rd16(p0 + 2 * j) == t0 && scan_rest(s, j))
                    if (scan_emit(s, j) != 0) return -1;
            break;
        default:
            for (uint64_t j = 0; j < n; ++j)
                if (rd32(p0 + 4 * j) == t0 && scan_rest(s, j))
                    if (scan_emit(s, j) != 0) return -1;
    }
    return 0;
}

int64_t vcolf_query(VcolFile *f, const VcolPred *preds, uint32_t np, uint32_t **rows_out, char *err, size_t errlen) {
    *rows_out = NULL;
    int64_t result = -1;
    TPred *tp = (TPred *)xcalloc(np ? np : 1, sizeof(TPred));
    FPred *fp = (FPred *)xcalloc(np ? np : 1, sizeof(FPred));
    uint32_t ntp = 0, nfp = 0, *cnt = NULL;
    uint64_t *offs = NULL;
    ChunkBuf cb;
    RowVec out = {0, 0, 0};
    memset(&cb, 0, sizeof cb);
    if (!tp || !fp) { errf(err, errlen, "out of memory"); goto done; }

    /* 1. classify the predicates and resolve each value on a dictionary to its id */
    for (uint32_t k = 0; k < np; ++k) {
        uint32_t gid = NO_COLUMN;
        for (uint32_t g = 0; g < f->n_cols; ++g)
            if (f->cols[g].name_len == preds[k].column_len && memcmp(f->cols[g].name, preds[k].column, preds[k].column_len) == 0) { gid = g; break; }
        if (gid == NO_COLUMN || f->cols[gid].tid == NO_TABLE) { result = 0; goto done; }       /* no such stored column */
        const ColRec *c = &f->cols[gid];
        Blk *bk = NULL;
        if (c->codec == CODEC_BLOCKED) {                              /* random access: no whole-column decode */
            if (blk_open(f, gid, 0, &bk, err, errlen) != 0) goto done;
            if (c->tid != 0 && !((c->flags & 1) && (bk->flags & BLK_F_FIRST))) bk = NULL;     /* needs the whole dictionary */
            else { bk->apply_prefix = 0; bk->cached = -1; }
        }
        if (!bk && load_col(f, gid, err, errlen) != 0) goto done;
        Norm n;
        norm_make(c, &preds[k], &n);
        if (n.nomatch) { result = 0; goto done; }
        if (c->tid == 0) {
            if (c->nvals != f->rows) { errf(err, errlen, "column %u: n_values does not match the row count", gid); goto done; }
            fp[nfp].gid = gid; fp[nfp].n = n; fp[nfp].bk = bk; ++nfp;
            continue;
        }
        int ti = -1;
        for (uint32_t i = 0; i < f->n_tabs; ++i) if (f->tabs[i].tid == c->tid) ti = (int)i;
        if (ti < 0 || f->tab_linked_ix[ti] < 0) { errf(err, errlen, "column %u: table is not linked", gid); goto done; }
        uint64_t sid;
        if (bk) {
            int found = dict_find_blocked(f, bk, &n, &sid, err, errlen);
            if (found < 0) goto done;
            if (!found) { result = 0; goto done; }
        } else if (!dict_find(f, gid, &n, &sid)) { result = 0; goto done; }
        if (sid > 0xFFFFFFFFull) { result = 0; goto done; }
        int seen = 0;
        for (uint32_t j = 0; j < ntp; ++j)
            if (tp[j].tab == (uint32_t)ti) {                      /* two columns of one table: their ids must agree */
                if (tp[j].sid != sid) { result = 0; goto done; }
                seen = 1;
            }
        if (seen) continue;
        const TabRec *t = &f->tabs[ti];
        uint32_t lsb_bits = t->brk[t->nbrk - 1];
        tp[ntp].tab = (uint32_t)ti; tp[ntp].li = (uint32_t)f->tab_linked_ix[ti]; tp[ntp].sid = sid;
        tp[ntp].w = tab_width(t);
        tp[ntp].lsb = (uint32_t)(sid & (lsb_bits >= 32 ? 0xFFFFFFFFull : ((1ull << lsb_bits) - 1)));
        ++ntp;
    }

    /* 2. no predicates at all: every row */
    if (ntp == 0 && nfp == 0) {
        uint32_t *all = (uint32_t *)xmalloc(f->rows, sizeof(uint32_t));
        if (!all) { errf(err, errlen, "out of memory"); goto done; }
        for (uint64_t i = 0; i < f->rows; ++i) all[i] = (uint32_t)i;
        *rows_out = f->rows ? all : (free(all), NULL);
        result = (int64_t)f->rows;
        goto done;
    }

    /* 3. only per-row filters: scan the columns */
    if (ntp == 0) {
        for (uint64_t r = 0; r < f->rows; ++r)
            if (fp_ok(f, fp, nfp, r) && rowvec_push(&out, (uint32_t)r) != 0) { errf(err, errlen, "out of memory"); goto done; }
        if (f->qerr) { errf(err, errlen, "%s", f->qmsg); f->qerr = 0; goto done; }
        goto finish;
    }

    /* 4. prune chunks through the MSB directory: a chunk must carry the target's MSB tuple for every table */
    uint32_t constrained = 0;
    cnt = (uint32_t *)xcalloc(f->n_chunks ? f->n_chunks : 1, sizeof(uint32_t));
    offs = (uint64_t *)xmalloc(f->n_linked ? f->n_linked : 1, sizeof(uint64_t));
    if (!cnt || !offs) { errf(err, errlen, "out of memory"); goto done; }
    for (uint32_t j = 0; j < ntp; ++j) {
        const TabRec *t = &f->tabs[tp[j].tab];
        if (t->nbrk <= 1) continue;                                   /* no MSB part: every chunk may hold the id */
        uint32_t nmsb = (uint32_t)t->nbrk - 1, msb[8];
        uint64_t rest = tp[j].sid >> t->brk[t->nbrk - 1];
        for (int k = (int)nmsb - 1; k >= 0; --k) {
            msb[k] = (uint32_t)(rest & (t->brk[k] >= 32 ? 0xFFFFFFFFull : ((1ull << t->brk[k]) - 1)));
            rest >>= t->brk[k];
        }
        if (rest != 0) { result = 0; goto done; }
        const uint8_t *e = msb_find(f, t->tid, msb, nmsb);
        if (!e) { result = 0; goto done; }
        uint64_t first = rd32(e + 24), nref = rd32(e + 28);
        if (first > f->n_refs || nref > f->n_refs - first) { errf(err, errlen, "chunk reference list out of range"); goto done; }
        for (uint64_t i = 0; i < nref; ++i) {
            uint32_t cid = rd32(f->refs + 4 * (first + i));
            if (cid >= f->n_chunks) { errf(err, errlen, "chunk reference out of range"); goto done; }
            if (cnt[cid] == constrained) cnt[cid] = constrained + 1;  /* counted once per predicate, in order */
        }
        ++constrained;
    }

    /* 5. scan the surviving chunks */
    {
        Scan s;
        memset(&s, 0, sizeof s);
        s.f = f; s.tp = tp; s.ntp = ntp; s.fp = fp; s.nfp = nfp; s.offs = offs; s.out = &out;
        for (uint32_t cid = 0; cid < f->n_chunks; ++cid) {
            if (cnt[cid] != constrained) continue;
            const ChunkRec *c = &f->chunks[cid];
            if (c->n_rows == 0) continue;
            if (chunk_load(f, cid, &cb, &s.raw, offs, err, errlen) != 0) goto done;
            s.start = c->start; s.n = c->n_rows;
            if (scan_chunk(&s) != 0) { errf(err, errlen, "out of memory"); goto done; }
        }
        if (s.unsorted && out.n > 1) qsort(out.a, (size_t)out.n, sizeof(uint32_t), u32_cmp);
    }
    if (f->qerr) { errf(err, errlen, "%s", f->qmsg); f->qerr = 0; goto done; }

finish:
    result = (int64_t)out.n;
    *rows_out = out.n ? out.a : NULL;
    if (!out.n) free(out.a);
    out.a = NULL;
done:
    chunkbuf_free(&cb);
    free(cnt); free(offs); free(tp); free(fp); free(out.a);
    return result;
}

/* ------------------------------------------------------------------ catalogue + complete fetch */

int32_t vcolf_transform_index(const VcolFile *f, const uint8_t *name, uint32_t len) {
    for (uint32_t i = 0; i < f->n_trs; ++i)
        if (f->trs[i].name_len == len && memcmp(f->trs[i].name, name, len) == 0) return (int32_t)i;
    return -1;
}

int vcolf_transform_info(const VcolFile *f, int32_t idx, VcolTransformInfo *out) {
    if (idx < 0 || (uint32_t)idx >= f->n_trs) return -1;
    const TrRec *t = &f->trs[idx];
    const ColRec *c0 = &f->cols[rd32(t->tcols)];
    out->kind = t->kind; out->param = t->param; out->nsub = t->nsub; out->scale_exp = c0->dexp;
    out->nullable = c0->vcol != NO_COLUMN;
    return 0;
}

const uint8_t *vcolf_transform_sub_name(const VcolFile *f, int32_t idx, uint32_t k, uint32_t *len) {
    if (idx < 0 || (uint32_t)idx >= f->n_trs || k >= f->trs[idx].nsub) { *len = 0; return NULL; }
    const ColRec *c = &f->cols[rd32(f->trs[idx].tcols + 4 * k)];
    *len = c->name_len;
    return c->name;
}

/* Validity column of the raw column that owns stored column `gid` (NO_COLUMN when it cannot be null). */
static uint32_t validity_of(const VcolFile *f, uint32_t gid) {
    for (uint32_t i = 0; i < f->n_trs; ++i)
        for (uint32_t k = 0; k < f->trs[i].nsub; ++k)
            if (rd32(f->trs[i].tcols + 4 * k) == gid) return f->cols[rd32(f->trs[i].tcols)].vcol;
    return NO_COLUMN;
}

int64_t vcolf_fetch(VcolFile *f, const VcolPred *preds, uint32_t np, uint32_t **rows_out, char *err, size_t errlen) {
    uint32_t *rows = NULL;
    int64_t n = vcolf_query(f, preds, np, &rows, err, errlen);
    *rows_out = NULL;
    if (n <= 0) { vcolf_free_rows(rows); return n; }
    /* null semantics: drop rows where any queried raw column is NULL (bitmaps are in physical order) */
    uint32_t *seen = (uint32_t *)xmalloc(np ? np : 1, sizeof(uint32_t));
    if (!seen) { free(rows); errf(err, errlen, "out of memory"); return -1; }
    uint32_t nseen = 0;
    for (uint32_t k = 0; k < np && n > 0; ++k) {
        uint32_t gid = NO_COLUMN;
        for (uint32_t g = 0; g < f->n_cols; ++g)
            if (f->cols[g].name_len == preds[k].column_len && memcmp(f->cols[g].name, preds[k].column, preds[k].column_len) == 0) { gid = g; break; }
        if (gid == NO_COLUMN) continue;
        uint32_t vg = validity_of(f, gid);
        if (vg == NO_COLUMN) continue;
        int dup = 0;
        for (uint32_t j = 0; j < nseen; ++j) if (seen[j] == vg) dup = 1;
        if (dup) continue;
        seen[nseen++] = vg;
        if (vg >= f->n_cols || load_col(f, vg, err, errlen) != 0) { free(rows); free(seen); return -1; }
        if (f->cols[vg].nvals != f->rows) { errf(err, errlen, "validity bitmap size mismatch"); free(rows); free(seen); return -1; }
        const uint8_t *bits = f->dec[vg].p;
        int64_t w = 0;
        for (int64_t i = 0; i < n; ++i)
            if ((bits[rows[i] >> 3] >> (rows[i] & 7)) & 1) rows[w++] = rows[i];
        n = w;
    }
    free(seen);
    if (n > 0 && vcolf_to_original(f, rows, (uint64_t)n, err, errlen) != 0) { free(rows); return -1; }
    if (n == 0) { free(rows); return 0; }
    *rows_out = rows;
    return n;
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
