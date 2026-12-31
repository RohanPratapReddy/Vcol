/* partitions.c: a set of partition files, see partitions.h (layout sections 1, 2, 10, 13, 14, 17). To be included by vcol.c after utils/partitions/lookups/lookups.c;
 * compiled by itself it is empty.
 * The 64 bytes of a partition file
 * (w5_write_stamped, w5_append_stamped, vdb_init_stamped) come from table/edit.c and db/db.c, declared in internal.h.
 *
 * What it stands on: parser.c checked the lookup file (section 16), lookups.c finds tiles, gen.c makes ids, salts, header hashes and shuffles. Here: the files on the
 * disk, which file is which (keys, copies, rotations), the open handles, and every change as "the files first, then one record of the lookup file".
 *
 * A partition file is an image (or container), or a database file with one table of rows (VptCut.db). An image or container may have a table list (vpt_write_tables): then its
 * tiles have no number of a database, and that of the table in the list of the file. The map of a group is a database file with the tables 'owner' and
 * 'blocks'. The record "vcol.part" stands in the images of both kinds (section 17), and beside it "vcol.part.table" with the name and the rule of the table. Row ids whose
 * rows are all deleted stand in a file "gone". So vpt_rebuild makes the lookup file again from the files alone. */
#ifndef VCOL_UTILS_INSIDE
typedef int vpt_part_of_vcol_c;
#else
#include "partitions.h"
#include "../recovery/recovery.h"
#include "../cleanup/cleanup.h"

#define VPT_HEAD_MOST (256ull << 20)
#define VPT_BLOCK 65536ull                                            /* rows of 'owner' per block of a map (section 10) */
#define VPT_RANGES_MAX 64u                                            /* ranges of rows per file and batch (section 10) */

enum { VPT_HOW_EXACT = 0, VPT_HOW_AHEAD, VPT_HOW_OLD };               /* a found file against the state the lookup file knows */
enum { VPT_ROT_NONE = 0, VPT_ROT_DONE, VPT_ROT_HALF };                /* rotation: the new salt is in the file / it is half written (the hash with the salt of the record fits) */

/* one table of a file, open: the file itself, a table of its table list, or a table inside a database file */
typedef struct {
    uint32_t db, table;                                               /* as in the tile: both PLK_NONE32: the file is one table. Only db: a table of its table list */
    char *addr;                                                       /* what w5set_open and the w5_ calls take: the path, or the address of the table (vdb_address) */
    W5Many *m;
    uint64_t rows;
    uint64_t *ids;                                                    /* local id of every row; NULL with ident */
    int ident;                                                        /* local id = row in the table */
} VptH;
typedef struct {
    char *path;                                                       /* absolute; NULL: not found */
    int state;                                                        /* VPT_F_* */
    int rot;                                                          /* VPT_ROT_* of an open rotation */
    VptH **h; uint32_t nh;                                            /* its open tables, each opened at its first use */
} VptFile;
typedef struct { char *path; uint64_t current; } VptCopy;
/* what is read of the map file of a group (section 10): owner by block, one row of 'blocks' at a time, 'live' of all blocks */
typedef struct {
    int where;                                                        /* 1: db, blk_tab are known */
    uint32_t db, blk_tab;                                             /* its database in the map file, the number of its table 'blocks' (PLK_NONE32: none) */
    int ready;                                                        /* 1: live_to is known */
    uint64_t nblock;
    uint64_t *live_to;                                                /* live rows in the blocks before block b, nblock + 1 of them */
    uint64_t oblk; uint32_t *own; uint64_t own_n;                     /* owner of block oblk */
    uint64_t bblk; uint64_t *before;                                  /* before[] of block bblk */
    uint64_t gblk; uint16_t *gone; uint32_t ngone;                    /* gone of block gblk, rising */
} VptMap;
static void vpt_map_free(VptMap *m) { free(m->live_to); free(m->own); free(m->before); free(m->gone); memset(m, 0, sizeof *m); }

struct VptSet {
    Plk *p;
    char *lku, *dir, *rdir;                                           /* rdir: the folder, absolute */
    int flags, strict;
    uint32_t depth;
    VptFile *f; uint64_t nf;
    uint64_t *ht; uint64_t hmask;                                     /* absolute path -> file index + 1 */
    VptCopy *copy; uint32_t ncopy;
    char **warn; uint32_t nwarn;
    VptMap *map; uint64_t nmap;                                       /* per group */
    int ready;                                                        /* 1: it was opened whole: closing it may clean up */
    uint32_t changes;                                                 /* updates and deletes since the last clean-up */
};
#define VPT_CHANGES_MAX 64u                                           /* then the files are written anew at once, or every reader plays a long list */
#define VPT_NEW ".new.vcol"                                           /* "<name>.new.vcol": <name>.vcol written anew. It counts from the record on, and then takes the old name */

/* "a.vcol" -> "a.new.vcol"; NULL: another kind of name */
static char *vpt_new_of(const char *path) {
    const size_t n = strlen(path);
    if (n < 6 || strcmp(path + n - 5, ".vcol")) return NULL;
    char *o = (char *)box_xmalloc(n + sizeof VPT_NEW);
    memcpy(o, path, n - 5); memcpy(o + n - 5, VPT_NEW, sizeof VPT_NEW);
    return o;
}
static char *vpt_old_of(const char *path) {                           /* the way back; NULL: it is no such name */
    const size_t n = strlen(path), e = sizeof VPT_NEW - 1;
    if (n <= e || strcmp(path + n - e, VPT_NEW)) return NULL;
    char *o = (char *)box_xmalloc(n + 1);
    memcpy(o, path, n - e); memcpy(o + n - e, ".vcol", 6);
    return o;
}
/* 1: the partition file at path has this id, 0: something else is there, or nothing */
static int vpt_same_id(const char *path, const uint8_t id[32]) {
    uint8_t s[VCOL_STAMP_LEN];
    return stamp_of(path, s) > 0 && !memcmp(s + 32, id, 32);
}

/* ================================================================ small things */

static char *vpt_dup(const char *s, size_t n) { char *o = (char *)box_xmalloc(n + 1); memcpy(o, s, n); o[n] = 0; return o; }
static void vpt_warn(VptSet *s, const char *fmt, ...) {
    char b[600];
    va_list ap;
    va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s", b);
    s->warn = (char **)conv_xrealloc(s->warn, ((size_t)s->nwarn + 1) * sizeof *s->warn);
    s->warn[s->nwarn++] = vpt_dup(b, strlen(b));
}
static int vpt_rd(int fd, void *p, uint64_t n, uint64_t at) {         /* 0, or -1 with errno; the file ended too early: EIO */
    errno = 0;
    if (!fec_read_all(fd, (uint8_t *)p, n, at)) return 0;
    if (!errno) errno = EIO;
    return -1;
}
static int vpt_w5(char *err, int fallback) { const int c = vu_classify(0, err); return c ? c : fallback; }      /* a w5_ call failed with a message in err */
static const PlkFile *vpt_frows(const VptSet *s, uint64_t *n) { return (const PlkFile *)plk_rows(s->p, PLK_SEC_FILES, n); }
static const PlkTile *vpt_trows(const VptSet *s, uint64_t *n) { return (const PlkTile *)plk_rows(s->p, PLK_SEC_TILES, n); }
static const PlkGroup *vpt_grows(const VptSet *s, uint64_t *n) { return (const PlkGroup *)plk_rows(s->p, PLK_SEC_GROUPS, n); }
static const PlkTable *vpt_tab(const VptSet *s, uint32_t table, uint64_t *row) {
    const int64_t r = plk_table(s->p, table);
    if (r < 0) return NULL;
    uint64_t n;
    const PlkTable *t = (const PlkTable *)plk_rows(s->p, PLK_SEC_TABLES, &n);
    if (row) *row = (uint64_t)r;
    return &t[r];
}
static uint64_t vpt_fnv(const char *p) { uint64_t h = 0xcbf29ce484222325ull; for (; *p; p++) { h ^= (uint8_t)*p; h *= 0x100000001b3ull; } return h; }
static void vpt_ht_build(VptSet *s) {
    free(s->ht);
    uint64_t cap = 16;
    while (cap < 2 * s->nf + 2) cap <<= 1;
    s->ht = (uint64_t *)box_xcalloc((size_t)cap * 8); s->hmask = cap - 1;
    for (uint64_t i = 0; i < s->nf; i++) {
        if (!s->f[i].path) continue;
        uint64_t k = vpt_fnv(s->f[i].path) & s->hmask;
        while (s->ht[k]) k = (k + 1) & s->hmask;
        s->ht[k] = i + 1;
    }
}
/* a file name from a table name: letters, digits, '-', '.', '_' only, at most 64, not beginning with '.' or '_' (vu_list leaves those out) */
static void vpt_safe(const char *name, char *o, size_t cap) {
    size_t n = 0;
    for (const char *p = name; *p && n + 1 < cap && n < 64; p++) {
        const char c = *p;
        o[n++] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ? c : '_';
    }
    o[n] = 0;
    if (!n || o[0] == '.' || o[0] == '_') { if (n + 2 < cap) { memmove(o + 1, o, n + 1); o[0] = 't'; } else o[0] = 't'; }
}
/* bytes of a column, about: for the limits and the salt */
static uint64_t vpt_in_bytes(const W5In *c) {
    if (!c->rows) return 0;
    if (c->ends) return c->ends[c->rows - 1] + c->rows * 8;
    if (c->nfield) return in_bytes(c);
    return c->rows * (uint64_t)(c->nw > 0 ? c->nw : 8);
}
static int vpt_text_is(const VptSet *s, uint64_t off, uint64_t len, const char *name) {
    const uint8_t *t;
    return strlen(name) == len && !plk_text(s->p, off, len, &t) && !memcmp(t, name, (size_t)len);
}

/* ================================================================ headers, keys, the state of a file */

typedef struct { uint8_t *p; uint64_t n, cap; } VptBuf;
static void vpt_buf_add(VptBuf *b, const void *p, uint64_t n) {
    if (b->n + n > b->cap) { while (b->n + n > b->cap) b->cap = b->cap ? 2 * b->cap : 1024; b->p = (uint8_t *)conv_xrealloc(b->p, (size_t)b->cap); }
    if (n) memcpy(b->p + b->n, p, (size_t)n);
    b->n += n;
}

/* the registry of a database file with the names of all its tables (vr_look alone reads the names of its databases at most), and, lists, their segments */
static VReg *vpt_reg(const char *path, int lists, char *err, size_t errlen) {
    VReg *r = vr_look(path, err, errlen);
    if (r && vr_all(r, lists, err, errlen)) { vr_free(r); return NULL; }
    return r;
}

/* the header of the image at off, whole, *n its length; free(). NULL: err */
static uint8_t *vpt_head_read(int fd, const char *path, uint64_t off, uint64_t *n, char *err, size_t errlen) {
    uint8_t h[HDR_READ];
    if (vpt_rd(fd, h, sizeof h, off)) { (void)VU_SYS(path); return NULL; }
    if (!vcol_hdr_prefix_ok(h)) { vu_fail(err, errlen, VU_E_CORRUPT, "%s: no image at %llu", path, (unsigned long long)off); return NULL; }
    if (hdr_enc(h)) { vu_fail(err, errlen, VU_E_PERM, "%s: it is encrypted: without its key nobody can say which state it is in", path); return NULL; }
    *n = hdr_g64(h + vcol_hdr_at(h) + VCOL_B_HLEN);
    if (*n < VCOL_HDR_LEAST || *n % 8 || *n > VPT_HEAD_MOST) { vu_fail(err, errlen, VU_E_CORRUPT, "%s: a header of %llu bytes at %llu", path, (unsigned long long)*n, (unsigned long long)off); return NULL; }
    uint8_t *b = (uint8_t *)box_xmalloc((size_t)*n);
    if (vpt_rd(fd, b, *n, off)) { (void)VU_SYS(path); free(b); return NULL; }
    return b;
}
/* header hash and id of the image at byte 0 of a file; the id of a file that is no partition and no version is 32 zeros. salt: hashed in place of the one in the file (an open rotation), or NULL */
static int vpt_head_hash(int fd, const char *path, const uint8_t *salt, uint8_t hash[32], uint8_t id[32], char *err, size_t errlen) {
    uint8_t h[HDR_READ];
    if (vpt_rd(fd, h, sizeof h, 0)) return VU_SYS(path);
    if (!vcol_hdr_prefix_ok(h)) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: no Vcol file", path);
    const int more = vcol_hdr_stamped(h);
    if (id) { if (more) memcpy(id, h + VCOL_OFF_PART_ID, 32); else memset(id, 0, 32); }
    if (h[VCOL_OFF_FLAGS] & VCOL_F_DB) {                              /* a database file: its first bytes and the id of its root (section 2) */
        VReg *r = vr_look(path, err, errlen);
        if (!r) return vpt_w5(err, VU_E_CORRUPT);
        if (salt && more) memcpy(h + VCOL_OFF_SALT, salt, 32);
        ptn_header_hash_db(h, r->id, 0, hash);
        vr_free(r);
        return VU_OK;
    }
    uint64_t n = 0;
    uint8_t *b = vpt_head_read(fd, path, 0, &n, err, errlen);
    if (!b) return vu_classify(0, err);
    if (salt && more) memcpy(b + VCOL_OFF_SALT, salt, 32);
    const int rc = ptn_header_hash(b, n, 0, hash, err, errlen);
    free(b);
    return rc;
}
/* header hash of any image of a file (for the end hash): without a salt */
static int vpt_image_hash(int fd, const char *path, uint64_t off, uint8_t out[32], char *err, size_t errlen) {
    uint64_t n = 0;
    uint8_t *b = vpt_head_read(fd, path, off, &n, err, errlen);
    if (!b) return vu_classify(0, err);
    const int rc = ptn_header_hash(b, n, PTN_HASH_NO_SALT, out, err, errlen);
    free(b);
    return rc;
}
/* the same for a database file: its end is that of its last commit; end hash = last 72 bytes | file root | per table its list and the header hashes of its images.
 * All tables of the file count, not only those with tiles: a change of any of them is a change of the file */
static int vpt_facts_db(const char *path, int fd, PlkFile *f, char *err, size_t errlen) {
    uint8_t t[72];
    f->end = vr_end(fd, path);
    if (f->end < sizeof t || f->end > f->size) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: no finished state at its end", path);
    if (vpt_rd(fd, t, sizeof t, f->end - sizeof t)) return VU_SYS(path);
    f->tail_crc = ptn_tail_crc(t);
    f->gen = pgen_get64(t + 16);
    int rc = vpt_head_hash(fd, path, NULL, f->hash, f->id, err, errlen);
    if (rc) return rc;
    VReg *r = vpt_reg(path, 1, err, errlen);
    if (!r) return vpt_w5(err, VU_E_CORRUPT);
    VptBuf list = {0}, hs = {0};
    for (uint32_t d = 0; d < r->ndb && !rc; d++)
        for (uint32_t k = 0; k < r->db[d].nt && !rc; k++) {
            const VrTab *x = &r->db[d].t[k];
            for (uint32_t q = 0; q < x->nseg && !rc; q++) {
                const W5Seg *g = &x->seg[q];
                uint8_t e[48], h[32];
                if (g->reserved) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s has changes in its write-ahead log: such a file is no part of a set (layout section 18)", path); break; }
                pgen_put64(e, (uint64_t)r->db[d].no << 32 | x->no); pgen_put64(e + 8, g->off); pgen_put64(e + 16, g->len); pgen_put64(e + 24, g->row_start); pgen_put64(e + 32, g->nrows);
                pgen_put64(e + 40, (uint64_t)g->group | (uint64_t)g->flags << 32);
                vpt_buf_add(&list, e, sizeof e);
                if (!(rc = vpt_image_hash(fd, path, g->off, h, err, errlen))) vpt_buf_add(&hs, h, 32);
            }
        }
    if (!rc) { const PtnPiece pc[4] = {{t, 72}, {r->head, r->head_len}, {list.p, list.n}, {hs.p, hs.n}}; ptn_end_hash(pc, 4, f->end_hash); }
    free(list.p); free(hs.p);
    vr_free(r);
    return rc;
}
/* what the row of a file says about it, from the file: key, size, logical end, generation, end hash, CRC of its last 72 bytes. The rest of f is left as it is */
static int vpt_facts(const char *path, PlkFile *f, char *err, size_t errlen) {
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    V9Stat st;
    uint8_t t[72];
    int rc = VU_OK;
    W5Trailer tr;
    memset(&tr, 0, sizeof tr);
    if (v9_fstat(fd, &st)) { rc = VU_SYS(path); goto out; }
    f->size = (uint64_t)st.st_size;
    {
        uint8_t k[VCOL_HDR_PREFIX_LEN];
        if (vpt_rd(fd, k, sizeof k, 0)) { rc = VU_SYS(path); goto out; }
        if (vcol_hdr_prefix_ok(k) && k[VCOL_OFF_FLAGS] & VCOL_F_DB) { rc = vpt_facts_db(path, fd, f, err, errlen); goto out; }
    }
    f->end = w5_content_end_fd(fd, f->size);                          /* without repair bytes and without a seal */
    if (f->end < sizeof t || f->end > f->size) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: no finished state at its end", path); goto out; }
    if (vpt_rd(fd, t, sizeof t, f->end - sizeof t)) { rc = VU_SYS(path); goto out; }
    f->tail_crc = ptn_tail_crc(t);
    if ((rc = vpt_head_hash(fd, path, NULL, f->hash, f->id, err, errlen))) goto out;
    if (!memcmp(t, "VCLT", 4) && !memcmp(t + 64, "TRLCVCLV", 8)) {
        /* a container: the last 72 bytes | the list of its segments | the header hash of every image in it (section 2). The list as off, len, first row, rows (u64),
         * group, flags (u32) of each segment, little endian: the same for a list in pages and for one in one piece. With a table list each entry has 1 + the id of its table (u64)
         * more, and an image that several tables share stands once for each */
        f->gen = pgen_get64(t + 16);
        if (w5box_trailer(path, &tr, err, errlen)) { rc = vpt_w5(err, VU_E_CORRUPT); goto out; }
        const uint32_t one = tr.tabs ? 48 : 40;
        uint8_t *list = (uint8_t *)box_xmalloc((size_t)tr.nseg * one + 8), *hs = (uint8_t *)box_xmalloc((size_t)tr.nseg * 32 + 8);
        for (uint32_t k = 0; k < tr.nseg && !rc; k++) {
            const W5Seg *g = &tr.seg[k];
            uint8_t *e = list + (size_t)k * one;
            pgen_put64(e, g->off); pgen_put64(e + 8, g->len); pgen_put64(e + 16, g->row_start); pgen_put64(e + 24, g->nrows);
            pgen_put64(e + 32, (uint64_t)g->group | (uint64_t)g->flags << 32);
            if (tr.tabs) pgen_put64(e + 40, g->table);
            if (k && g[-1].off == g->off) memcpy(hs + (size_t)k * 32, hs + (size_t)(k - 1) * 32, 32);
            else rc = vpt_image_hash(fd, path, g->off, hs + (size_t)k * 32, err, errlen);
        }
        if (!rc) { const PtnPiece pc[3] = {{t, 72}, {list, (uint64_t)tr.nseg * one}, {hs, (uint64_t)tr.nseg * 32}}; ptn_end_hash(pc, 3, f->end_hash); }
        free(list); free(hs);
    } else {
        f->gen = 0;
        const PtnPiece pc[1] = {{t, 72}};
        ptn_end_hash(pc, 1, f->end_hash);
    }
out:
    w5box_trailer_free(&tr);
    v9_close_fd(fd);
    return rc;
}
/* a file with the key of row r: is it the state the lookup file knows, did it go on from there, or is it older (or damaged)? *end_crc: CRC of its own last 72 bytes */
static int vpt_how(const char *path, const PlkFile *r, uint64_t *size, uint64_t *end, uint32_t *end_crc) {
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), how = VPT_HOW_OLD;
    if (fd < 0) return VPT_HOW_OLD;
    V9Stat st;
    uint8_t t[72];
    if (!v9_fstat(fd, &st)) {
        *size = (uint64_t)st.st_size;
        *end = w5_content_end_fd(fd, *size);
        *end_crc = *end >= 72 && !vpt_rd(fd, t, 72, *end - 72) ? ptn_tail_crc(t) : 0;
        if (r->end >= 72 && *size >= r->end && !vpt_rd(fd, t, 72, r->end - 72) && ptn_tail_crc(t) == r->tail_crc)
            how = *end == r->end ? VPT_HOW_EXACT : *end > r->end ? VPT_HOW_AHEAD : VPT_HOW_OLD;
    }
    v9_close_fd(fd);
    return how;
}
/* the salt of an open rotation into byte 256, which no digest covers (an image and a database file alike), flushed; the time of the file stays */
static int vpt_put_salt(const char *path, const uint8_t salt[32], char *err, size_t errlen) {
    int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY), rc = VU_OK;
    if (fd < 0) return VU_SYS(path);
    V9Stat st;
    uint8_t h[VCOL_HDR_PREFIX_LEN];
    if (v9_fstat(fd, &st) || vpt_rd(fd, h, sizeof h, 0)) rc = VU_SYS(path);
    else if (!vcol_hdr_prefix_ok(h) || !(h[VCOL_OFF_FLAGS] & VCOL_F_PARTITION)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: no partition file", path);
    else if (wall(fd, salt, 32, VCOL_OFF_SALT) || v9_fsync(fd)) rc = VU_SYS(path);
#ifndef _WIN32
    if (!rc) {                                                        /* it still tells when its data changed (section 2, CARE) */
        struct timespec ts[2];
        ts[0].tv_sec = 0; ts[0].tv_nsec = UTIME_OMIT;
        ts[1].tv_sec = (time_t)st.st_mtime; ts[1].tv_nsec = 0;
        if (futimens(fd, ts)) VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: its time could not be put back: %s", path, strerror(errno));
    }
#endif
    v9_close_fd(fd);
    return rc;
}
static int vpt_salt_new(uint64_t size, uint64_t rows, uint64_t cols, uint8_t salt[32], char *err, size_t errlen) {
    PtnSaltIn in;
    memset(&in, 0, sizeof in);
    int rc = ptn_stamp_now(in.t1, err, errlen);
    if (rc) return rc;
    in.size = size; in.rows = rows; in.cols = cols;
    return ptn_salt(&in, 1, (uint8_t(*)[32])salt, NULL, err, errlen);
}
static int vpt_id_new(const VptSet *s, uint64_t number, int kind, int maps, uint8_t id[32], char *err, size_t errlen) {
    PtnId d;
    memset(&d, 0, sizeof d);
    d.number = number; memcpy(d.set, plk_head(s->p)->set, 16);
    d.kind = (uint8_t)kind; d.version = PTN_ID_VERSION; d.flags = maps ? PTN_ID_MAPS : 0;
    return ptn_id_put(&d, id, err, errlen);
}

/* ================================================================ handles, local ids */

static void vpt_h_free(VptH *h) { if (!h) return; if (h->m) w5set_close(h->m); free(h->ids); free(h->addr); free(h); }
static void vpt_drop(VptFile *f) {                                    /* the handles go: the file is changed, or the set is closed */
    for (uint32_t k = 0; k < f->nh; k++) vpt_h_free(f->h[k]);
    free(f->h);
    f->h = NULL; f->nh = 0;
}
/* the names of table `table` of database `db` in a database file, by their numbers; free() both */
static int vpt_db_names(const char *path, uint32_t db, uint32_t table, char **dn, char **tn, char *err, size_t errlen) {
    *dn = *tn = NULL;
    VReg *r = vpt_reg(path, 0, err, errlen);
    if (!r) return vpt_w5(err, VU_E_CORRUPT);
    const VrDb *d = vr_find_db_no(r, db);
    const VrTab *t = d ? vr_find_no(d, table) : NULL;
    if (t) { *dn = vpt_dup(d->name, strlen(d->name)); *tn = vpt_dup(t->name, strlen(t->name)); }
    vr_free(r);
    return *tn ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no table %u in database %u", path, table, db);
}
/* the address of a table inside a file. db PLK_NONE32: a file with a table list, table is the id there */
static int vpt_db_addr(const char *path, uint32_t db, uint32_t table, char **out, char *err, size_t errlen) {
    char *dn, *tn;
    *out = NULL;
    if (db == PLK_NONE32) {
        W5FileTables t;
        if (w5file_tables(path, &t, err, errlen)) return vpt_w5(err, VU_E_CORRUPT);
        for (uint32_t k = 0; k < t.n && t.named && !*out; k++) if (t.t[k].id == table) *out = vdb_address(path, "main", t.t[k].name);
        w5file_tables_free(&t);
        return *out ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no table %u", path, table);
    }
    const int rc = vpt_db_names(path, db, table, &dn, &tn, err, errlen);
    if (!rc) *out = vdb_address(path, dn, tn);
    free(dn); free(tn);
    return rc;
}
/* the numbers of a table by its name, in the first database of the file */
static int vpt_db_numbers(const char *path, const char *name, uint32_t *db, uint32_t *table, char *err, size_t errlen) {
    VReg *r = vpt_reg(path, 0, err, errlen);
    if (!r) return vpt_w5(err, VU_E_CORRUPT);
    int rc = VU_E_NOTFOUND;
    if (r->ndb) for (uint32_t k = 0; k < r->db[0].nt; k++) if (!strcmp(r->db[0].t[k].name, name)) { *db = r->db[0].no; *table = r->db[0].t[k].no; rc = VU_OK; }
    vr_free(r);
    return rc ? vu_fail(err, errlen, rc, "%s has no table '%s'", path, name) : VU_OK;
}
/* opens a table; addr is taken over, also when it fails */
static int vpt_h_open(char *addr, uint32_t db, uint32_t table, VptH **out, char *err, size_t errlen) {
    VptH *h = (VptH *)box_xcalloc(sizeof *h);
    int rc = VU_OK;
    h->db = db; h->table = table; h->addr = addr;
    if (!(h->m = w5set_open(h->addr, 2, err, errlen))) rc = vpt_w5(err, VU_E_IO);
    if (!rc) {
        h->rows = w5set_rows(h->m);
        h->ident = 1;
        if (h->rows) {
            uint64_t a = 0, b = 0;
            if (w5set_row_ids(h->m, 0, 1, &a, err, errlen) || w5set_row_ids(h->m, h->rows - 1, 1, &b, err, errlen)) rc = vpt_w5(err, VU_E_CORRUPT);
            else if (a != 0 || b != h->rows - 1) {                    /* ids rise with the rows: first and last say whether there is a hole */
                h->ident = 0;
                h->ids = (uint64_t *)box_xmalloc((size_t)h->rows * 8);
                if (w5set_row_ids(h->m, 0, h->rows, h->ids, err, errlen)) rc = vpt_w5(err, VU_E_CORRUPT);
            }
        }
    }
    if (rc) { vpt_h_free(h); return rc; }
    *out = h;
    return VU_OK;
}
/* table (db, table) of file i, opened at its first use. A plain file: PLK_NONE32 for both, with a table list for db */
static int vpt_handle(VptSet *s, uint64_t i, uint32_t db, uint32_t table, VptH **out, char *err, size_t errlen) {
    if (i >= s->nf) return vu_fail(err, errlen, VU_E_ARG, "no file %llu in the set", (unsigned long long)i);
    VptFile *f = &s->f[i];
    uint64_t nf;
    const PlkFile *r = vpt_frows(s, &nf);
    const uint8_t *nm = NULL;
    if (r[i].name_len) plk_text(s->p, r[i].name_off, r[i].name_len, &nm);
    const int nl = nm ? (int)r[i].name_len : 0;
    switch (f->state) {
    case VPT_F_GOOD: case VPT_F_ROTATING: break;
    case VPT_F_MISSING: return vu_fail(err, errlen, VU_E_NOTFOUND, "file %llu of the set (last known as '%.*s') is missing: its cells cannot be read", (unsigned long long)i, nl, nm ? (const char *)nm : "");
    case VPT_F_AHEAD: return vu_fail(err, errlen, VU_E_CONFLICT, "%s went on without the lookup file: open the set for changes, that saves the rest and goes back to the known state", f->path);
    case VPT_F_CONFLICT: return vu_fail(err, errlen, VU_E_CONFLICT, "copies of file %llu ('%.*s') went on in different ways: pick one", (unsigned long long)i, nl, nm ? (const char *)nm : "");
    default: return vu_fail(err, errlen, VU_E_ARG, "file %llu is removed or a copy: it is no part of a table", (unsigned long long)i);
    }
    const int isdb = (r[i].flags & PLK_FILE_DB) != 0;
    if (isdb ? db == PLK_NONE32 || table == PLK_NONE32 : db != PLK_NONE32) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: a tile names %s", f->path, isdb ? "no table of this database file" : "a database inside a file that is none");
    for (uint32_t k = 0; k < f->nh; k++) if (f->h[k]->db == db && f->h[k]->table == table) { *out = f->h[k]; return VU_OK; }
    VptH *h = NULL;
    char *addr = NULL;
    int rc = VU_OK;
    if (table != PLK_NONE32) rc = vpt_db_addr(f->path, db, table, &addr, err, errlen); else addr = vpt_dup(f->path, strlen(f->path));
    if (!rc) rc = vpt_h_open(addr, db, table, &h, err, errlen);
    if (rc) return rc;
    f->h = (VptH **)conv_xrealloc(f->h, ((size_t)f->nh + 1) * sizeof *f->h);
    f->h[f->nh++] = h;
    *out = h;
    return VU_OK;
}
/* the first row of the table whose local id is >= local */
static uint64_t vpt_low(const VptH *f, uint64_t local) {
    if (f->ident) return local < f->rows ? local : f->rows;
    uint64_t lo = 0, hi = f->rows;
    while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (f->ids[m] < local) lo = m + 1; else hi = m; }
    return lo;
}
static uint64_t vpt_pos(const VptH *f, uint64_t local) {              /* PLK_NONE64: no such row (deleted) */
    const uint64_t k = vpt_low(f, local);
    return k < f->rows && (f->ident || f->ids[k] == local) ? k : PLK_NONE64;
}
static uint64_t vpt_local_at(const VptH *f, uint64_t pos) { return f->ident ? pos : f->ids[pos]; }

/* ================================================================ finding the files (section 13) */

typedef struct {
    uint64_t file;
    char *path;                                                       /* absolute */
    int how, rot, hint;
    uint64_t size, end, dev, ino;
    uint32_t end_crc;
    int64_t mtime;
} VptCand;
typedef struct { VptCand *c; uint64_t n, cap; } VptCands;

static void vpt_cand_add(VptCands *cs, uint64_t file, const char *path, int rot, int hint, const PlkFile *r) {
    V9Stat st;
    if (v9_stat(path, &st)) return;
    if (cs->n == cs->cap) { cs->cap = cs->cap ? 2 * cs->cap : 16; cs->c = (VptCand *)conv_xrealloc(cs->c, (size_t)cs->cap * sizeof *cs->c); }
    VptCand *c = &cs->c[cs->n++];
    memset(c, 0, sizeof *c);
    c->file = file; c->path = vpt_dup(path, strlen(path)); c->rot = rot; c->hint = hint;
    c->dev = (uint64_t)st.st_dev; c->ino = (uint64_t)st.st_ino; c->mtime = (int64_t)st.st_mtime;
    c->how = vpt_how(path, r, &c->size, &c->end, &c->end_crc);
    char *old = c->how == VPT_HOW_EXACT ? NULL : vpt_old_of(path);    /* a rewrite that was not finished: only a copy, and no state that the file went on to */
    if (old && !v9_stat(old, &st) && vpt_same_id(old, r->id)) { free(c->path); cs->n--; }
    free(old);
}
/* the files at these paths (absolute): header hash and id of each, many at once; those of the set become candidates */
static int vpt_probe(VptSet *s, char **paths, uint32_t n, int hint, VptCands *cs, char *err, size_t errlen) {
    if (!n) return VU_OK;
    PtnHashJob *job = (PtnHashJob *)box_xcalloc((size_t)n * sizeof *job);
    char **seen = (char **)box_xcalloc((size_t)n * sizeof *seen);     /* a set that is read through its seal: so are its files, each under a name of its own (utils/os/vfile.h) */
    for (uint32_t k = 0; k < n; k++) job[k].path = vfi_member(s->lku, paths[k], &seen[k]) ? seen[k] : paths[k];
    int rc = ptn_header_hash_files(job, n, 0, err, errlen);
    uint64_t nf;
    const PlkFile *fr = vpt_frows(s, &nf);
    const uint8_t *set = plk_head(s->p)->set;
    for (uint32_t k = 0; k < n && !rc; k++) {
        const PtnHashJob *j = &job[k];
        if (j->rc == VU_E_UNSUPPORTED && !memcmp(j->id + 8, set, 16)) {      /* a database file of the set: its hash is made from its root */
            char e3[300];
            int fd = v9_open(j->path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
            if (fd >= 0 && !vpt_head_hash(fd, j->path, NULL, job[k].hash, NULL, e3, sizeof e3)) job[k].rc = VU_OK;
            else vpt_warn(s, "%s: a database file of the set that cannot be read: %s", j->path, fd >= 0 ? e3 : strerror(errno));
            if (fd >= 0) v9_close_fd(fd);
        }
        if (j->rc) continue;                                          /* no partition file, or one that cannot be read: not ours to judge here */
        if (memcmp(j->id + 8, set, 16)) continue;                     /* another set */
        PtnId d;
        char e2[200];
        if (ptn_id_get(j->id, &d, e2, sizeof e2)) { vpt_warn(s, "%s: its partition id is damaged (%s); it is not taken for a file of another set", j->path, e2); continue; }
        uint8_t key[64];
        uint64_t file;
        ptn_key(j->hash, j->id, key);
        if (!plk_find_key(s->p, key, &file)) { vpt_cand_add(cs, file, j->path, VPT_ROT_NONE, hint, &fr[file]); continue; }
        /* the id is ours, the hash is not: an open rotation, or a salt changed without the lookup file */
        int found = 0;
        uint8_t salt[32], nh[32];
        for (uint32_t q = 0; !found; q++) {
            uint64_t rf;
            if (plk_rotation(s->p, q, &rf, salt, nh) != 1) break;
            if (rf >= nf || memcmp(fr[rf].id, j->id, 32)) continue;
            if (!memcmp(nh, j->hash, 32)) { vpt_cand_add(cs, rf, j->path, VPT_ROT_DONE, hint, &fr[rf]); found = 1; break; }
            int fd = v9_open(j->path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
            uint8_t h2[32];
            if (fd >= 0 && !vpt_head_hash(fd, j->path, salt, h2, NULL, e2, sizeof e2) && !memcmp(h2, nh, 32)) { vpt_cand_add(cs, rf, j->path, VPT_ROT_HALF, hint, &fr[rf]); found = 1; }
            if (fd >= 0) v9_close_fd(fd);
        }
        for (uint64_t q = 0; !found && q < nf; q++)
            if ((fr[q].flags & PLK_FILE_REMOVED) && !memcmp(fr[q].id, j->id, 32)) { vpt_warn(s, "%s: partition %llu was removed from the set when all its rows were deleted: the file is not used and may go", j->path, (unsigned long long)d.number); found = 1; }
        if (!found) vpt_warn(s, "%s: partition %llu of the set, but its header hash is not known: its salt was changed since, or it was written anew without the lookup file, "
                                "or it is an older state from before a fold. It is not used; a writer can take it in again", j->path, (unsigned long long)d.number);
    }
    for (uint32_t k = 0; k < n; k++) free(seen[k]);
    free(seen);
    free(job);
    return rc;
}
static int vpt_cand_cmp(const void *x, const void *y) {
    const VptCand *a = (const VptCand *)x, *b = (const VptCand *)y;
    if (a->file != b->file) return a->file < b->file ? -1 : 1;
    return strcmp(a->path, b->path);
}
/* rule 3 of section 2: the last known name, then the latest change, then the first in the alphabet. -> 1: a is the better one */
static int vpt_better(const VptCand *a, const VptCand *b) {
    if (a->hint != b->hint) return a->hint > b->hint;
    if (a->mtime != b->mtime) return a->mtime > b->mtime;
    return strcmp(a->path, b->path) < 0;
}
/* which candidate of one file is current (rules of section 2): -> its place in c[0 .. n), and the state of the file */
static uint64_t vpt_pick(const VptCand *c, uint64_t n, int *state) {
    uint64_t best = PLK_NONE64, exact = PLK_NONE64, ahead = PLK_NONE64;
    int ways = 0;                                                     /* different states that went on from the known one */
    for (uint64_t k = 0; k < n; k++) {
        if (c[k].how == VPT_HOW_EXACT && (exact == PLK_NONE64 || vpt_better(&c[k], &c[exact]))) exact = k;
        if (c[k].how != VPT_HOW_AHEAD) continue;
        int seen = 0;
        for (uint64_t q = 0; q < k; q++) if (c[q].how == VPT_HOW_AHEAD && c[q].end == c[k].end && c[q].end_crc == c[k].end_crc) seen = 1;
        if (!seen) ways++;
        if (ahead == PLK_NONE64 || c[k].end > c[ahead].end || (c[k].end == c[ahead].end && vpt_better(&c[k], &c[ahead]))) ahead = k;      /* the highest generation: the longest */
    }
    if (ways == 1) { best = ahead; *state = VPT_F_AHEAD; }           /* rule 1 */
    else if (ways > 1 && exact != PLK_NONE64) { best = exact; *state = VPT_F_GOOD; }      /* rule 2: the known one stays (a warning says so) */
    else if (ways > 1) { best = ahead; *state = VPT_F_CONFLICT; }      /* rule 2: none has the known state */
    else if (exact != PLK_NONE64) { best = exact; *state = VPT_F_GOOD; }
    else *state = VPT_F_MISSING;
    if (best != PLK_NONE64 && *state == VPT_F_GOOD && c[best].rot) *state = VPT_F_ROTATING;
    return best;
}
typedef struct { uint64_t dev, ino, k; } VptNode;
static int vpt_node_cmp(const void *p, const void *q) {
    const VptNode *a = (const VptNode *)p, *b = (const VptNode *)q;
    if (a->dev != b->dev) return a->dev < b->dev ? -1 : 1;
    if (a->ino != b->ino) return a->ino < b->ino ? -1 : 1;
    return a->k < b->k ? -1 : a->k > b->k;
}
static int vpt_path_cmp(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
static int vpt_find(VptSet *s, char *err, size_t errlen) {
    uint64_t nf;
    const PlkFile *fr = vpt_frows(s, &nf);
    char real[PATH_MAX + 1];
    s->nf = nf;
    s->f = (VptFile *)box_xcalloc((size_t)(nf + 1) * sizeof *s->f);
    const char *rd = v9_realpath(s->dir, real) ? real : s->dir;
    s->rdir = vpt_dup(rd, strlen(rd));
    VptCands cs = {0};
    char **paths = (char **)box_xcalloc((size_t)(nf + 1) * sizeof *paths);
    uint32_t np = 0;
    int rc = VU_OK;
    /* 1 the last known names */
    for (uint64_t i = 0; i < nf; i++) {
        s->f[i].state = fr[i].flags & PLK_FILE_REMOVED ? VPT_F_REMOVED : VPT_F_MISSING;
        const uint8_t *nm;
        if ((fr[i].flags & PLK_FILE_REMOVED) || !fr[i].name_len || plk_text(s->p, fr[i].name_off, fr[i].name_len, &nm)) continue;
        char *rel = vpt_dup((const char *)nm, fr[i].name_len), *full = vu_path(s->rdir, rel);
        free(rel);
        if (v9_realpath(full, real)) paths[np++] = vpt_dup(real, strlen(real));
        free(full);
    }
    if ((rc = vpt_probe(s, paths, np, 1, &cs, err, errlen))) goto out;
    /* 2 the folder, when a file is still missing, and always for a writer (copies) */
    int need = (s->flags & VPT_WRITE) != 0;
    if (!need) {
        uint8_t *got = (uint8_t *)box_xcalloc((size_t)nf + 1);
        for (uint64_t k = 0; k < cs.n; k++) got[cs.c[k].file] = 1;
        for (uint64_t i = 0; i < nf && !need; i++) need = !got[i] && s->f[i].state != VPT_F_REMOVED;
        free(got);
    }
    if (need) {
        VuFile *vf = NULL, *lk = NULL;
        uint32_t nvf = 0, nlk = 0;
        if ((rc = vu_list(s->rdir, NULL, &vf, &nvf, err, errlen))) goto out;
        /* a folder below with its own lookup file of the same set is a backup of the set: left alone */
        char **skip = NULL;
        uint32_t nskip = 0;
        if (s->depth > 1 && !vu_list(s->rdir, "**/*" PLK_EXT, &lk, &nlk, NULL, 0)) {
            for (uint32_t k = 0; k < nlk; k++) {
                const char *sl = strrchr(lk[k].path, '/');
                if (!sl) continue;
                char *full = vu_path(s->rdir, lk[k].path);
                uint8_t h[48];
                int fd = v9_open(full, (O_RDONLY | O_CLOEXEC) | O_BINARY);
                if (fd >= 0 && !vpt_rd(fd, h, sizeof h, 0) && plk_sniff(h, sizeof h) == 1 && !memcmp(h + 32, plk_head(s->p)->set, 16)) {
                    skip = (char **)conv_xrealloc(skip, ((size_t)nskip + 1) * sizeof *skip);
                    skip[nskip++] = vpt_dup(lk[k].path, (size_t)(sl - lk[k].path + 1));
                    vpt_warn(s, "%s: a lookup file of the same set in a folder below: that folder is a backup of the set and is left alone", full);
                }
                if (fd >= 0) v9_close_fd(fd);
                free(full);
            }
            vu_files_free(lk, nlk);
        }
        char **more = (char **)box_xcalloc(((size_t)nvf + 1) * sizeof *more);
        uint32_t nm = 0;
        if (np > 1) qsort(paths, np, sizeof *paths, vpt_path_cmp);
        for (uint32_t k = 0; k < nvf; k++) {
            uint32_t levels = 1;
            for (const char *q = vf[k].path; *q; q++) levels += *q == '/';
            if (levels > s->depth) continue;
            int skipped = 0;
            for (uint32_t q = 0; q < nskip && !skipped; q++) skipped = !strncmp(vf[k].path, skip[q], strlen(skip[q]));
            if (skipped) continue;
            char *full = vu_path(s->rdir, vf[k].path);
            const char *key = real;
            if (v9_realpath(full, real) && !(np && bsearch(&key, paths, np, sizeof *paths, vpt_path_cmp))) more[nm++] = vpt_dup(real, strlen(real));
            free(full);
        }
        rc = vpt_probe(s, more, nm, 0, &cs, err, errlen);
        for (uint32_t k = 0; k < nm; k++) free(more[k]);
        free(more);
        for (uint32_t q = 0; q < nskip; q++) free(skip[q]);
        free(skip);
        vu_files_free(vf, nvf);
        if (rc) goto out;
    }
    /* 3 one file under two names (a hard link) is no copy: the first is used */
    if (cs.n) qsort(cs.c, (size_t)cs.n, sizeof *cs.c, vpt_cand_cmp);
    VptNode *no = (VptNode *)box_xmalloc((size_t)cs.n * sizeof *no);
    for (uint64_t k = 0; k < cs.n; k++) no[k] = (VptNode){cs.c[k].dev, cs.c[k].ino, k};
    if (cs.n > 1) qsort(no, (size_t)cs.n, sizeof *no, vpt_node_cmp);
    for (uint64_t k = 1, q = 0; k < cs.n; k++) {
        if (no[k].dev != no[q].dev || no[k].ino != no[q].ino) { q = k; continue; }
        VptCand *c = &cs.c[no[k].k];
        vpt_warn(s, "%s is the same file as %s (a link): the second name is not used", c->path, cs.c[no[q].k].path);
        free(c->path); c->path = NULL;
    }
    free(no);
    /* 4 per file: which one is current, which are copies */
    for (uint64_t k = 0; k < cs.n;) {
        uint64_t e = k, w = k;
        while (e < cs.n && cs.c[e].file == cs.c[k].file) e++;
        for (uint64_t q = k; q < e; q++) {
            if (!cs.c[q].path) continue;
            if (w != q) { cs.c[w] = cs.c[q]; cs.c[q].path = NULL; }   /* moved: one owner of each path */
            w++;
        }
        const uint64_t i = cs.c[k].file;
        int st = VPT_F_MISSING;
        const uint64_t b = w > k ? vpt_pick(cs.c + k, w - k, &st) : PLK_NONE64;
        if (fr[i].flags & PLK_FILE_COPY) {                            /* a row of an older version: placed, never read */
            if (b != PLK_NONE64 || w > k) { const uint64_t c = b != PLK_NONE64 ? k + b : k; s->f[i].path = cs.c[c].path; cs.c[c].path = NULL; s->f[i].state = VPT_F_COPY; }
        } else if (b != PLK_NONE64) {
            VptCand *c = &cs.c[k + b];
            s->f[i].path = c->path; c->path = NULL;
            s->f[i].state = st; s->f[i].rot = c->rot;
            if (st == VPT_F_AHEAD) vpt_warn(s, "%s went on without the lookup file; only the state the lookup file knows counts", s->f[i].path);
            if (st == VPT_F_CONFLICT) vpt_warn(s, "%s: copies of file %llu went on in different ways and none has the state the lookup file knows: pick one", s->f[i].path, (unsigned long long)i);
            uint32_t copies = 0;
            for (uint64_t q = k; q < w; q++) {
                if (!cs.c[q].path) continue;
                copies++;
                if (cs.c[q].how == VPT_HOW_OLD) vpt_warn(s, "%s: an older state of %s, or damaged: refused", cs.c[q].path, s->f[i].path);
                s->copy = (VptCopy *)conv_xrealloc(s->copy, ((size_t)s->ncopy + 1) * sizeof *s->copy);
                s->copy[s->ncopy].path = cs.c[q].path; s->copy[s->ncopy].current = i; s->ncopy++;
                cs.c[q].path = NULL;
            }
            if (copies) vpt_warn(s, "copies of %s were found: it stays current, the others are versions of it", s->f[i].path);
        } else for (uint64_t q = k; q < w; q++) vpt_warn(s, "%s: an older state of file %llu, or damaged: refused", cs.c[q].path, (unsigned long long)i);
        k = e;
    }
    /* 5 what is still missing */
    uint32_t missing = 0;
    for (uint64_t i = 0; i < nf; i++) {
        if (s->f[i].state != VPT_F_MISSING || (fr[i].flags & PLK_FILE_COPY)) continue;
        const uint8_t *nm = NULL;
        if (fr[i].name_len) plk_text(s->p, fr[i].name_off, fr[i].name_len, &nm);
        PtnId d;
        char e2[100];
        const uint64_t num = ptn_id_get(fr[i].id, &d, e2, sizeof e2) ? PLK_NONE64 : d.number;
        if (!missing++ || !s->strict) vpt_warn(s, "partition %llu (file %llu, last known as '%.*s') is missing", (unsigned long long)num, (unsigned long long)i, nm ? (int)fr[i].name_len : 0, nm ? (const char *)nm : "");
    }
    if (missing && s->strict) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%u files of the set are missing; the first: %s", missing, s->nwarn ? s->warn[s->nwarn - 1] : "");
    vpt_ht_build(s);
out:
    for (uint64_t k = 0; k < cs.n; k++) free(cs.c[k].path);
    free(cs.c);
    for (uint32_t k = 0; k < np; k++) free(paths[k]);
    free(paths);
    return rc;
}

static int vpt_writer(const VptSet *s, char *err, size_t errlen);
static int vpt_may(const VptSet *s, uint32_t need, char *err, size_t errlen);
static void vpt_unlink(const char *path);

/* ================================================================ the log: one record */

/* rows and texts that one change adds, behind the end of each section */
typedef struct { VptBuf sec[PLK_SECTIONS]; } VptAdd;
static void vpt_add_free(VptAdd *a) { for (int k = 0; k < PLK_SECTIONS; k++) free(a->sec[k].p); memset(a, 0, sizeof *a); }
static uint64_t vpt_add_text(const VptSet *s, VptAdd *a, const char *t, uint64_t n) { const uint64_t at = plk_bytes(s->p, PLK_SEC_TEXTS) + a->sec[PLK_SEC_TEXTS].n; vpt_buf_add(&a->sec[PLK_SEC_TEXTS], t, n); return at; }
static void vpt_add_to(const VptSet *s, VptAdd *a, PlkLog *l) {
    for (uint32_t k = PLK_SEC_FILES; k < PLK_SECTIONS; k++) if (a->sec[k].n) plk_log_add(l, k, plk_bytes(s->p, k), a->sec[k].p, a->sec[k].n);
}
/* after a record: the new files get their places, every map is counted again, the hash table is made anew */
static void vpt_after(VptSet *s) {
    uint64_t nf;
    vpt_frows(s, &nf);
    if (nf > s->nf) { s->f = (VptFile *)conv_xrealloc(s->f, (size_t)(nf + 1) * sizeof *s->f); memset(s->f + s->nf, 0, (size_t)(nf - s->nf) * sizeof *s->f); s->nf = nf; }
    for (uint64_t k = 0; k < s->nmap; k++) vpt_map_free(&s->map[k]);
    free(s->map); s->map = NULL; s->nmap = 0;
    vpt_ht_build(s);
}
static int vpt_commit(VptSet *s, PlkLog *l, char *err, size_t errlen) {
    const int rc = plk_commit(s->p, l, err, errlen);
    plk_log_free(l);
    if (!rc) vpt_after(s);
    return rc;
}

/* ================================================================ what only a writer does at opening: rotations, copies */

/* the file of that name is gone, or was the state before: no copy of anybody */
static void vpt_copy_drop(VptSet *s, const char *path) {
    for (uint32_t k = 0; k < s->ncopy;) {
        if (strcmp(s->copy[k].path, path)) { k++; continue; }
        free(s->copy[k].path);
        s->copy[k] = s->copy[--s->ncopy];
    }
}
/* a rewrite that a crash ended: after its record the new file takes the old name, before it the new file goes */
static void vpt_finish_new(VptSet *s) {
    uint64_t nf;
    const PlkFile *fr = vpt_frows(s, &nf);
    for (uint64_t i = 0; i < s->nf && i < nf; i++) {
        VptFile *f = &s->f[i];
        if (f->state != VPT_F_GOOD || !f->path) continue;
        char *old = vpt_old_of(f->path), *nx = old ? NULL : vpt_new_of(f->path);
        const uint8_t *nm;
        if (nx && vpt_same_id(nx, fr[i].id)) { vpt_unlink(nx); if (!vu_exists(nx)) vpt_copy_drop(s, nx); }
        if (old && fr[i].name_len && !plk_text(s->p, fr[i].name_off, fr[i].name_len, &nm)) {
            char *rel = vpt_dup((const char *)nm, fr[i].name_len), *full = vu_path(s->rdir, rel);
            V9Stat st;
            if (strcmp(full, old)) { }                                /* its real name ends like this */
            else if (!v9_stat(old, &st) && !vpt_same_id(old, fr[i].id)) vpt_warn(s, "%s is another file: %s keeps its name", old, f->path);
            else if (v9_rename_replace(f->path, old)) vpt_warn(s, "%s could not take the name %s: %s", f->path, old, strerror(errno));
            else {
                char *d = vu_dir_of(old);
                v9_fsync_dir(d);
                free(d);
                vpt_copy_drop(s, old);
                free(f->path); f->path = old; old = NULL;
            }
            free(rel); free(full);
        }
        free(old); free(nx);
    }
    vpt_ht_build(s);
}
/* 1: the state of the file that ends at r->end can be read, all of it */
static int vpt_known_whole(const char *path, const PlkFile *r) {
    char e[300];
    int ok = 0;
    if (!(r->flags & PLK_FILE_DB)) {
        box_Map m;
        if (map_file(path, &m, e, sizeof e)) return 0;
        ok = r->end >= 72 && r->end <= m.n && vrc_state_at(path, &m, r->end);
        unmap(&m);
        return ok;
    }
    V9Stat st;
    if (v9_stat(path, &st)) return 0;
    VSnap sn;
    memset(&sn, 0, sizeof sn);
    sn.file = path; sn.ino = (uint64_t)st.st_ino; sn.end = r->end;
    const VSnap *was = vt_snap;
    vt_snap = &sn;
    VReg *g = vr_load(path, 0, e, sizeof e);
    ok = g && !vr_check(path, g, NULL, NULL, e, sizeof e);
    if (g) vr_free(g);
    vt_snap = was;
    return ok;
}
/* files that went on without the lookup file (section 13): the change did not reach it, so it does not exist. What it wrote is saved in a rescue file, then cut off */
static int vpt_go_back(VptSet *s, char *err, size_t errlen) {
    uint64_t nf;
    const PlkFile *fr = vpt_frows(s, &nf);
    PlkLog l;
    int rc = VU_OK, any = 0;
    plk_log_init(&l);
    for (uint64_t i = 0; i < s->nf && i < nf && !rc; i++) {
        VptFile *f = &s->f[i];
        if (f->state != VPT_F_AHEAD || !f->path) continue;
        if (!vpt_known_whole(f->path, &fr[i])) { vpt_warn(s, "%s went on without the lookup file, and the state that is known there is not whole any more: nothing was changed", f->path); continue; }
        W5Lock k;
        if (lock_mended(f->path, &k, LOCK_MS, err, errlen)) { rc = vu_classify(0, err); break; }
        char *part = NULL;
        V9Stat st;
        const int db = (fr[i].flags & PLK_FILE_DB) != 0;
        int pct = db ? 0 : w5_fec_pct(f->path), fd = v9_open(f->path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
        if (fd < 0 || v9_fstat(fd, &st)) rc = VU_SYS(f->path);
        else if ((uint64_t)st.st_size < fr[i].end) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it changed while it was being recovered", f->path);
        else rc = vrc_save(f->path, fd, fr[i].end, (uint64_t)st.st_size, fr[i].gen, db ? VRC_FROM_DB : VRC_FROM_FILE, &part, err, errlen);
        if (fd >= 0) v9_close_fd(fd);
        if (!rc) rc = vrc_cut(f->path, (uint64_t)st.st_size, fr[i].end, err, errlen);
        if (!rc && !db && !pct && fr[i].size > fr[i].end) {           /* it had repair bytes, and the change died before the new ones: about as many again */
            pct = (int)((fr[i].size - fr[i].end) * 100 / fr[i].end);
            if (pct < 1) pct = 1;
            if (pct > 50) pct = 50;
        }
        if (!rc && pct) rc = vrc_protect(f->path, pct, 0, err, errlen);
        w5box_unlock(&k);
        if (!rc) {
            PlkFile r = fr[i];
            if (!(rc = vpt_facts(f->path, &r, err, errlen))) {
                if (memcmp(r.end_hash, fr[i].end_hash, 32) || memcmp(r.hash, fr[i].hash, 32)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: cut back, it is not the state that the lookup file knows", f->path);
                else { vpt_warn(s, "%s: a change did not reach the lookup file: %s%s", f->path, part ? "it was saved in " : "it was cut off, there was nothing in it", part ? part : ""); f->state = VPT_F_GOOD; }
            }
            if (!rc && r.size != fr[i].size) { r.state = plk_head(s->p)->state + 1; r.time = vu_now_ms(); plk_log_put(&l, PLK_SEC_FILES, i, &r, sizeof r); any = 1; }
        }
        free(part);
    }
    if (any) { char e[300]; const int c = vpt_commit(s, &l, rc ? e : err, rc ? sizeof e : errlen); if (!rc) rc = c; }
    plk_log_free(&l);
    return rc;
}
static int vpt_writer_tasks(VptSet *s, char *err, size_t errlen) {
    vpt_finish_new(s);
    const int back = vpt_go_back(s, err, errlen);
    if (back) return back;
    uint64_t nf;
    const PlkFile *fr = vpt_frows(s, &nf);
    PlkLog l;
    int rc = VU_OK, any = 0;
    plk_log_init(&l);
    /* open rotations: the salt of the record into the file (step 2), then the row with the new hash (step 3) */
    uint8_t salt[32], nh[32];
    for (uint32_t q = 0; !rc; q++) {
        uint64_t i;
        if (plk_rotation(s->p, q, &i, salt, nh) != 1) break;
        if (i >= nf || !s->f[i].path || (s->f[i].state != VPT_F_GOOD && s->f[i].state != VPT_F_ROTATING)) { vpt_warn(s, "a rotation of file %llu is open, but the file is not here: it stays open", (unsigned long long)i); continue; }
        if (s->f[i].rot != VPT_ROT_DONE && (rc = vpt_put_salt(s->f[i].path, salt, err, errlen))) break;
        PlkFile r = fr[i];
        if ((rc = vpt_facts(s->f[i].path, &r, err, errlen))) break;
        if (memcmp(r.hash, nh, 32)) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: after its new salt its header hash is not the one of the rotation", s->f[i].path); break; }
        r.state = plk_head(s->p)->state + 1; r.time = vu_now_ms();
        plk_log_put(&l, PLK_SEC_FILES, i, &r, sizeof r);
        s->f[i].rot = VPT_ROT_NONE; s->f[i].state = VPT_F_GOOD;
        any = 1;
    }
    if (!rc && any) rc = vpt_commit(s, &l, err, errlen);
    plk_log_free(&l);
    if (rc) return rc;
    /* copies: each gets a new salt, so a key of its own, and a row of its own (flag 32). A crash between the salt and the record leaves a copy that the next opening
     * names in a warning; it is never read as a part of a table either way */
    if (!s->ncopy) return VU_OK;
    VptAdd a;
    memset(&a, 0, sizeof a);
    plk_log_init(&l);
    fr = vpt_frows(s, &nf);
    const uint64_t state = plk_head(s->p)->state + 1;
    uint32_t *made = (uint32_t *)box_xmalloc(((size_t)s->ncopy + 1) * sizeof *made), nmade = 0;      /* the copies that get a row, in the order of their rows */
    for (uint32_t k = 0; k < s->ncopy && !rc; k++) {
        const VptCopy *c = &s->copy[k];
        PlkFile r = fr[c->current];
        V9Stat st;
        if (v9_stat(c->path, &st)) continue;
        if ((rc = vpt_salt_new((uint64_t)st.st_size, 0, 0, salt, err, errlen)) || (rc = vpt_put_salt(c->path, salt, err, errlen)) || (rc = vpt_facts(c->path, &r, err, errlen))) break;
        const size_t dl = strlen(s->rdir);
        const char *rel = !strncmp(c->path, s->rdir, dl) && c->path[dl] == '/' ? c->path + dl + 1 : NULL;
        r.flags = (r.flags | PLK_FILE_COPY) & ~(uint32_t)PLK_FILE_MAPS;
        r.tiles = 0; r.current = c->current; r.state = state; r.time = vu_now_ms();
        r.name_len = rel ? (uint32_t)strlen(rel) : 0;
        r.name_off = rel ? vpt_add_text(s, &a, rel, r.name_len) : 0;
        vpt_buf_add(&a.sec[PLK_SEC_FILES], &r, sizeof r);
        made[nmade++] = k;
    }
    if (!rc && a.sec[PLK_SEC_FILES].n) {
        const uint64_t first = nf;
        vpt_add_to(s, &a, &l);
        rc = vpt_commit(s, &l, err, errlen);
        for (uint32_t k = 0; !rc && k < nmade && first + k < s->nf; k++) { const VptCopy *c = &s->copy[made[k]]; s->f[first + k].path = vpt_dup(c->path, strlen(c->path)); s->f[first + k].state = VPT_F_COPY; }
        if (!rc) vpt_ht_build(s);
    }
    plk_log_free(&l);
    vpt_add_free(&a);
    free(made);
    return rc;
}

/* ================================================================ open, close */

int vpt_open(const char *lookup_path, const VptOpen *o, VptSet **out, char *err, size_t errlen) {
    VU_ERR;
    if (!out) return vu_fail(err, errlen, VU_E_ARG, "no place for the set");
    *out = NULL;
    if (!lookup_path) return vu_fail(err, errlen, VU_E_ARG, "no lookup file");
    if (o && (o->flags & VPT_WRITE) && vfi_is(lookup_path)) return vu_fail(err, errlen, VU_E_PERM, "a set that is read through its seal is only read");
    VptSet *s = (VptSet *)box_xcalloc(sizeof *s);
    s->flags = o ? o->flags : 0;
    s->strict = o && o->depth;
    s->depth = o && o->depth ? o->depth : 1;
    int rc = plk_open(lookup_path, (s->flags & VPT_WRITE ? PLK_WRITE : 0) | (s->flags & VPT_NO_MAP ? PLK_NO_MAP : 0), &s->p, err, errlen);
    if (rc) { free(s); return rc; }
    if ((s->flags & VPT_WRITE) && !seal_pass && plk_seal(s->p, NULL, NULL, NULL)) {      /* before the files are looked for: a writer would put copies and rotations into the log */
        plk_close(s->p); free(s);
        return vu_fail(err, errlen, VU_E_PERM, SEAL_SAYS, lookup_path);
    }
    s->lku = vpt_dup(lookup_path, strlen(lookup_path));
    s->dir = vu_dir_of(lookup_path);
    rc = vpt_find(s, err, errlen);
    if (!rc && (s->flags & VPT_WRITE)) rc = vpt_writer_tasks(s, err, errlen);
    if (rc) { vpt_close(s); return rc; }
    s->ready = 1;
    *out = s;
    return VU_OK;
}
int vpt_create(const char *lookup_path, const VptNew *o, VptSet **out, char *err, size_t errlen) {
    VU_ERR;
    if (!out) return vu_fail(err, errlen, VU_E_ARG, "no place for the set");
    *out = NULL;
    if (!lookup_path || !plk_is_name(lookup_path)) return vu_fail(err, errlen, VU_E_ARG, "a lookup file is named '<any name>%s'", PLK_EXT);
    if (vu_exists(lookup_path)) return vu_fail(err, errlen, VU_E_EXISTS, "%s is there already", lookup_path);
    PlkBase b;
    memset(&b, 0, sizeof b);
    int rc = ptn_set_id_new(b.set, err, errlen);
    if (rc) return rc;
    b.state = 1; b.time = vu_now_ms();
    b.limit_bytes = o ? o->limit_bytes : 0; b.limit_rows = o ? o->limit_rows : 0;
    b.flags = o ? o->flags : 0; b.ecc = o ? o->ecc : PLK_ECC_DEFAULT;
    if ((rc = plk_write(lookup_path, &b, err, errlen))) return rc;
    const VptOpen op = {VPT_WRITE, 0};
    return vpt_open(lookup_path, &op, out, err, errlen);
}
int vpt_clean(VptSet *s, char *err, size_t errlen) {
    VU_ERR;
    int rc = vpt_writer(s, err, errlen), first = VU_OK, any = 0;
    if (!rc) rc = vpt_may(s, VCOL_MAY_WRITE, err, errlen);
    if (rc) return rc;
    uint64_t nf;
    const PlkFile *fr = vpt_frows(s, &nf);
    const uint64_t n = s->nf < nf ? s->nf : nf;
    char **next = (char **)box_xcalloc((size_t)(n + 1) * sizeof *next), e[512];
    PlkLog l;
    plk_log_init(&l);
    for (uint64_t i = 0; i < n; i++) {                                /* 1 the new files beside the old ones, compared and on the disk */
        VptFile *f = &s->f[i];
        if (f->state != VPT_F_GOOD || !f->path || !fr[i].gen) continue;      /* generation 0: one image, nothing was ever changed in it */
        char *nx = NULL;
        int w = cln_waits(f->path, e, sizeof e);
        if (!w) continue;
        if (w > 0) {
            w = VU_OK;
            vpt_drop(f);
            if (!(nx = vpt_new_of(f->path))) w = vu_fail(e, sizeof e, VU_E_ARG, "%s: only a file named *.vcol can be written anew", f->path);
            else if (vpt_same_id(nx, fr[i].id)) vpt_unlink(nx);
            if (!w) w = cln_beside(f->path, nx, e, sizeof e);
            if (!w) {
                PlkFile r = fr[i];
                if ((w = vpt_facts(nx, &r, e, sizeof e))) vpt_unlink(nx);
                else { r.state = plk_head(s->p)->state + 1; r.time = vu_now_ms(); plk_log_put(&l, PLK_SEC_FILES, i, &r, sizeof r); next[i] = nx; nx = NULL; any = 1; }
            }
        }
        free(nx);
        if (w && !first) { first = w; snprintf(err, errlen, "%s", e); }
    }
    if (any) {                                                        /* 2 one record: from here on they count. 3 they take the old names; a crash before that is ended by the next writer */
        rc = vpt_commit(s, &l, e, sizeof e);
        for (uint64_t i = 0; i < n; i++) {
            if (!next[i]) continue;
            VptFile *f = &s->f[i];
            if (rc) vpt_unlink(next[i]);
            else if (v9_rename_replace(next[i], f->path)) { vpt_warn(s, "%s could not take the name %s: %s", next[i], f->path, strerror(errno)); free(f->path); f->path = next[i]; next[i] = NULL; }
            else { char *d = vu_dir_of(f->path); v9_fsync_dir(d); free(d); }
        }
        if (!rc) vpt_ht_build(s);
        else snprintf(err, errlen, "%s", e);
    }
    plk_log_free(&l);
    for (uint64_t i = 0; i < n; i++) free(next[i]);
    free(next);
    if (!rc && !first) s->changes = 0;
    return rc ? rc : first;
}
/* a change is made. now: the caller, or the set, wants its old values gone when the call returns */
static int vpt_changed(VptSet *s, int now, char *err, size_t errlen) {
    s->changes++;
    now |= (plk_head(s->p)->flags & PLK_HEAD_GONE_AT_ONCE) != 0;
    if (now) return vpt_clean(s, err, errlen);
    if (s->changes < VPT_CHANGES_MAX) return VU_OK;
    char e[512];
    if (vpt_clean(s, e, sizeof e)) { VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: old values stay for now: %s", s->lku, e); s->changes = 0; }
    return VU_OK;
}
void vpt_close(VptSet *s) {
    if (!s) return;
    if (s->ready && (s->flags & VPT_WRITE)) {                         /* also what a program left that was killed */
        char e[512];
        if (vpt_clean(s, e, sizeof e)) VCOL_LOG_ERROR(VCOL_SUB_UTILS, "%s: old values were not removed: %s", s->lku, e);
    }
    for (uint64_t i = 0; i < s->nf; i++) { vpt_drop(&s->f[i]); free(s->f[i].path); }
    free(s->f);
    for (uint32_t k = 0; k < s->ncopy; k++) free(s->copy[k].path);
    free(s->copy);
    for (uint32_t k = 0; k < s->nwarn; k++) free(s->warn[k]);
    free(s->warn);
    for (uint64_t k = 0; k < s->nmap; k++) vpt_map_free(&s->map[k]);
    free(s->map); free(s->ht);
    if (s->p) plk_close(s->p);
    free(s->lku); free(s->dir); free(s->rdir);
    free(s);
}
Plk *vpt_lookup(VptSet *s) { return s ? s->p : NULL; }
const char *vpt_warning(const VptSet *s, uint32_t k) { return s && k < s->nwarn ? s->warn[k] : NULL; }

/* ================================================================ files */

uint64_t vpt_files(const VptSet *s) { return s ? s->nf : 0; }
int vpt_file_state(const VptSet *s, uint64_t file) { return s && file < s->nf ? s->f[file].state : VU_E_ARG; }
const char *vpt_file_path(const VptSet *s, uint64_t file) { return s && file < s->nf ? s->f[file].path : NULL; }
int vpt_file_of_path(const VptSet *s, const char *path, uint64_t *file) {
    if (!s || !path || !file || !s->ht) return VU_E_ARG;
    char real[PATH_MAX + 1];
    const char *p = v9_realpath(path, real) ? real : path;
    for (uint64_t k = vpt_fnv(p) & s->hmask; s->ht[k]; k = (k + 1) & s->hmask)
        if (!strcmp(s->f[s->ht[k] - 1].path, p)) { *file = s->ht[k] - 1; return VU_OK; }
    return VU_E_NOTFOUND;
}
int vpt_file_open(VptSet *s, uint64_t file, uint32_t db, uint32_t table, W5Many **out, char *err, size_t errlen) {
    VU_ERR;
    if (!s || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VptH *h;
    const int rc = vpt_handle(s, file, db, table, &h, err, errlen);
    *out = rc ? NULL : h->m;
    return rc;
}
int vpt_copy(const VptSet *s, uint32_t k, const char **path, uint64_t *current) {
    if (!s || k >= s->ncopy) return 0;
    if (path) *path = s->copy[k].path;
    if (current) *current = s->copy[k].current;
    return 1;
}

/* ================================================================ tables, columns */

int64_t vpt_table(VptSet *s, const char *name) {
    if (!s || !name) return -1;
    uint64_t n;
    const PlkTable *t = (const PlkTable *)plk_rows(s->p, PLK_SEC_TABLES, &n);
    for (uint64_t k = 0; k < n; k++) if (!t[k].db_name_len && vpt_text_is(s, t[k].name_off, t[k].name_len, name)) return t[k].id;
    return -1;
}
/* the row in 'columns' of a column of a table by name; -1: none */
static int64_t vpt_col_row(const VptSet *s, const PlkTable *t, const uint8_t *name, uint32_t len) {
    uint64_t n;
    const PlkColumn *c = (const PlkColumn *)plk_rows(s->p, PLK_SEC_COLUMNS, &n);
    for (uint64_t k = t->first_column; k < t->first_column + t->columns && k < n; k++) {
        const uint8_t *nm;
        if (c[k].name_len == len && !plk_text(s->p, c[k].name_off, len, &nm) && !memcmp(nm, name, len)) return (int64_t)k;
    }
    return -1;
}
int64_t vpt_column(VptSet *s, uint32_t table, const char *name) {
    if (!s || !name) return -1;
    const PlkTable *t = vpt_tab(s, table, NULL);
    if (!t) return -1;
    const int64_t r = vpt_col_row(s, t, (const uint8_t *)name, (uint32_t)strlen(name));
    uint64_t n;
    return r < 0 ? -1 : (int64_t)((const PlkColumn *)plk_rows(s->p, PLK_SEC_COLUMNS, &n))[r].id;
}

/* ================================================================ map files (section 10): a database file with the tables 'owner' and 'blocks' */

/* 'owner': slot (u8, u16, u32), one row per x. 'blocks': one row per 65,536 x: before (vector of F u64: how many rows each slot got in the blocks before), gone (vector of
 * u16: the x of deleted rows in this block, rising), live (u32: rows left). A formula group gets a map with 'blocks' alone at its first deletion; its 'before' is 0 */
static uint64_t vpt_nblock(uint64_t n) { return n / VPT_BLOCK + (n % VPT_BLOCK != 0); }
static VptMap *vpt_map_of(VptSet *s, uint32_t group) {
    uint64_t ng;
    vpt_grows(s, &ng);
    if (s->nmap < ng) {
        s->map = (VptMap *)conv_xrealloc(s->map, (size_t)ng * sizeof *s->map);
        memset(s->map + s->nmap, 0, (size_t)(ng - s->nmap) * sizeof *s->map);
        s->nmap = ng;
    }
    return &s->map[group];
}
/* the tables of the map file of a group, opened. own or blk NULL: not wanted. *blk NULL afterwards: the map has no 'blocks' */
static int vpt_map_open(VptSet *s, uint32_t group, VptMap **mp, VptH **own, VptH **blk, char *err, size_t errlen) {
    uint64_t ng;
    const PlkGroup *g = &vpt_grows(s, &ng)[group];
    if (g->map_file == PLK_NONE32) return vu_fail(err, errlen, VU_E_NOTFOUND, "group %u has no map file", group);
    VptFile *f = &s->f[g->map_file];
    VptH *h;
    int rc;
    if (!f->path) return vpt_handle(s, g->map_file, PLK_NONE32, PLK_NONE32, &h, err, errlen);      /* missing: the error names it */
    VptMap *m = vpt_map_of(s, group);
    if (!m->where) {
        VReg *r = vpt_reg(f->path, 0, err, errlen);
        if (!r) return vpt_w5(err, VU_E_CORRUPT);
        if (!r->ndb) { vr_free(r); return vu_fail(err, errlen, VU_E_CORRUPT, "%s: a map file without a database", f->path); }
        m->db = r->db[0].no; m->blk_tab = PLK_NONE32;
        for (uint32_t k = 0; k < r->db[0].nt; k++) if (!strcmp(r->db[0].t[k].name, "blocks")) m->blk_tab = r->db[0].t[k].no;
        vr_free(r);
        m->where = 1;
    }
    if (own) {
        if (g->map_table == PLK_NONE32) return vu_fail(err, errlen, VU_E_CORRUPT, "group %u has a map without 'owner'", group);
        if ((rc = vpt_handle(s, g->map_file, m->db, g->map_table, own, err, errlen))) return rc;
        if ((*own)->rows != g->n || !(*own)->ident) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: 'owner' has %llu rows, the group %llu", f->path, (unsigned long long)(*own)->rows, (unsigned long long)g->n);
    }
    if (blk) {
        *blk = NULL;
        if (m->blk_tab != PLK_NONE32) {
            if ((rc = vpt_handle(s, g->map_file, m->db, m->blk_tab, blk, err, errlen))) return rc;
            if ((*blk)->rows != vpt_nblock(g->n)) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: 'blocks' has %llu rows, the group needs %llu", f->path, (unsigned long long)(*blk)->rows, (unsigned long long)vpt_nblock(g->n));
        }
    }
    *mp = m;
    return VU_OK;
}
/* rows start .. start + count - 1 of a number column by name */
static int vpt_numbers(VptH *h, const char *name, uint64_t start, uint64_t count, int width, W5Val *v, char *err, size_t errlen) {
    const int64_t c = w5set_find_name(h->m, (const uint8_t *)name, (uint32_t)strlen(name));
    if (c < 0) return vu_fail(err, errlen, VU_E_CORRUPT, "%s has no column '%s'", h->addr, name);
    memset(v, 0, sizeof *v);
    if (w5set_values(h->m, (uint32_t)c, start, count, v, err, errlen)) { const int rc = vpt_w5(err, VU_E_CORRUPT); w5v_free(v); return rc; }
    if (v->rows != count || !v->data || v->valid || (width && v->w != width)) { w5v_free(v); return vu_fail(err, errlen, VU_E_CORRUPT, "%s: column '%s' does not hold what a map holds", h->addr, name); }
    return VU_OK;
}
/* one row of a vector column by name: its elements (malloc'ed) and how many */
static int vpt_vector(VptH *h, const char *name, uint64_t row, int width, void **out, uint32_t *n, char *err, size_t errlen) {
    const int64_t c = w5set_find_name(h->m, (const uint8_t *)name, (uint32_t)strlen(name));
    if (c < 0) return vu_fail(err, errlen, VU_E_CORRUPT, "%s has no column '%s'", h->addr, name);
    W5Val v;
    memset(&v, 0, sizeof v);
    if (w5set_values(h->m, (uint32_t)c, row, 1, &v, err, errlen)) { const int rc = vpt_w5(err, VU_E_CORRUPT); w5v_free(&v); return rc; }
    int rc = VU_OK;
    const uint32_t k = v.fixed ? v.shape[0] : v.shapes ? v.shapes[0] : 0;
    if (v.rows != 1 || v.w != width || v.ndim != 1 || (k && !v.data)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: column '%s' does not hold what a map holds", h->addr, name);
    else {
        *out = box_xmalloc((size_t)k * (size_t)width + 8);
        if (k) memcpy(*out, v.data, (size_t)k * (size_t)width);
        *n = k;
    }
    w5v_free(&v);
    return rc;
}
static int vpt_owner(VptMap *m, VptH *own, uint64_t n, uint64_t b, char *err, size_t errlen) {
    if (m->own && m->oblk == b) return VU_OK;
    const uint64_t start = b * VPT_BLOCK, cnt = n - start < VPT_BLOCK ? n - start : VPT_BLOCK;
    W5Val v;
    int rc = vpt_numbers(own, "owner", start, cnt, 0, &v, err, errlen);
    if (rc) return rc;
    if (v.w != 1 && v.w != 2 && v.w != 4) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: 'owner' is no column of slots", own->addr);
    else {
        if (!m->own) m->own = (uint32_t *)box_xmalloc((size_t)VPT_BLOCK * 4);
        for (uint64_t r = 0; r < cnt; r++) {
            if (v.w == 1) m->own[r] = v.data[r];
            else if (v.w == 2) { uint16_t x; memcpy(&x, v.data + 2 * r, 2); m->own[r] = x; }
            else memcpy(&m->own[r], v.data + 4 * r, 4);
        }
        m->own_n = cnt; m->oblk = b;
    }
    w5v_free(&v);
    return rc;
}
static int vpt_before(VptMap *m, VptH *blk, const PlkGroup *g, uint64_t b, char *err, size_t errlen) {      /* how many rows each slot has in the blocks before b, kept in m */
    void *p;
    uint32_t k;
    int rc;
    if (m->before && m->bblk == b) return VU_OK;
    if ((rc = vpt_vector(blk, "before", b, 8, &p, &k, err, errlen))) return rc;
    if (k != g->files) { free(p); return vu_fail(err, errlen, VU_E_CORRUPT, "%s: 'before' has %u slots, the group %u", blk->addr, k, g->files); }
    free(m->before);
    m->before = (uint64_t *)p; m->bblk = b;
    return VU_OK;
}
static int vpt_gone(VptMap *m, VptH *blk, uint64_t b, char *err, size_t errlen) {      /* gone of block b, kept in m */
    if (m->gone && m->gblk == b) return VU_OK;
    void *p;
    uint32_t k;
    const int rc = vpt_vector(blk, "gone", b, 2, &p, &k, err, errlen);
    if (rc) return rc;
    free(m->gone);
    m->gone = (uint16_t *)p; m->ngone = k; m->gblk = b;
    for (uint32_t q = 1; q < k; q++) if (m->gone[q] <= m->gone[q - 1]) { free(m->gone); m->gone = NULL; return vu_fail(err, errlen, VU_E_CORRUPT, "%s: 'gone' of block %llu does not rise", blk->addr, (unsigned long long)b); }
    return VU_OK;
}
/* the k-th live row of a group with deleted rows -> x (row id - first row id of the group) */
static int vpt_map_number(VptSet *s, uint32_t group, uint64_t k, uint64_t *x, char *err, size_t errlen) {
    uint64_t ng;
    const PlkGroup g = vpt_grows(s, &ng)[group];
    VptMap *m;
    VptH *blk;
    int rc = vpt_map_open(s, group, &m, NULL, &blk, err, errlen);
    if (rc) return rc;
    if (!blk) return vu_fail(err, errlen, VU_E_CORRUPT, "group %u has deleted rows, but its map has no 'blocks'", group);
    if (!m->ready) {                                                  /* 4 bytes per block on the disk, 8 in memory */
        const uint64_t nb = vpt_nblock(g.n);
        W5Val v;
        if ((rc = vpt_numbers(blk, "live", 0, nb, 4, &v, err, errlen))) return rc;
        uint64_t *to = (uint64_t *)box_xmalloc((size_t)(nb + 1) * 8);
        to[0] = 0;
        for (uint64_t b = 0; b < nb; b++) { uint32_t y; memcpy(&y, v.data + 4 * b, 4); to[b + 1] = to[b] + y; }
        w5v_free(&v);
        const uint64_t left = to[nb];
        if (left != g.rows) { free(to); return vu_fail(err, errlen, VU_E_CORRUPT, "the map of group %u says %llu rows are left, the lookup file %llu", group, (unsigned long long)left, (unsigned long long)g.rows); }
        free(m->live_to);
        m->live_to = to; m->nblock = nb; m->ready = 1;
    }
    if (k >= m->live_to[m->nblock]) return vu_fail(err, errlen, VU_E_NOTFOUND, "group %u has no row %llu", group, (unsigned long long)k);
    uint64_t lo = 0, hi = m->nblock;                                  /* the block whose live rows reach beyond k */
    while (hi - lo > 1) { const uint64_t q = lo + (hi - lo) / 2; if (m->live_to[q] <= k) lo = q; else hi = q; }
    while (m->live_to[lo + 1] <= k) lo++;
    if ((rc = vpt_gone(m, blk, lo, err, errlen))) return rc;
    uint64_t j = k - m->live_to[lo];
    for (uint32_t q = 0; q < m->ngone && m->gone[q] <= j; q++) j++;   /* over the deleted ones */
    *x = lo * VPT_BLOCK + j;
    return *x < g.n ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "the map of group %u does not fit it", group);
}

/* the live rows k0 .. k0 + n - 1 of a group with deleted rows -> x[], rising */
static int vpt_map_numbers(VptSet *s, uint32_t group, uint64_t k0, uint64_t n, uint64_t *x, char *err, size_t errlen) {
    uint64_t ng, c = 0;
    const PlkGroup g = vpt_grows(s, &ng)[group];
    VptMap *m;
    VptH *blk;
    if (!n) return VU_OK;
    int rc = vpt_map_number(s, group, k0, &x[0], err, errlen);        /* the first one; now 'live' is known and checked */
    if (rc || (rc = vpt_map_open(s, group, &m, NULL, &blk, err, errlen))) return rc;
    if (n > g.rows - k0) return vu_fail(err, errlen, VU_E_NOTFOUND, "group %u has no row %llu", group, (unsigned long long)(k0 + n - 1));
    for (uint64_t b = x[0] / VPT_BLOCK, r = x[0] % VPT_BLOCK; b < m->nblock && c < n; b++, r = 0) {
        if ((rc = vpt_gone(m, blk, b, err, errlen))) return rc;
        const uint64_t lo = b * VPT_BLOCK, size = g.n - lo < VPT_BLOCK ? g.n - lo : VPT_BLOCK;
        uint32_t q = 0;
        while (q < m->ngone && m->gone[q] < r) q++;
        for (; r < size && c < n; r++) { if (q < m->ngone && m->gone[q] == r) q++; else x[c++] = lo + r; }
    }
    return c == n ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "the map of group %u does not fit it", group);
}

/* ================================================================ reading */

/* the columns of a request, by column set */
typedef struct { uint32_t set, col0, nc; uint32_t *which; const uint8_t **name; uint32_t *len; } VptAsk;
static void vpt_asks_free(VptAsk *a, uint32_t n) { for (uint32_t k = 0; k < n; k++) { free(a[k].which); free(a[k].name); free(a[k].len); } free(a); }
static int vpt_asks(VptSet *s, const PlkTable *t, const char *const *cols, uint32_t nc, VptAsk **out, uint32_t *nout, char *err, size_t errlen) {
    uint64_t n;
    const PlkColumn *c = (const PlkColumn *)plk_rows(s->p, PLK_SEC_COLUMNS, &n);
    const uint32_t m = cols && nc ? nc : t->columns;
    VptAsk *a = (VptAsk *)box_xcalloc(((size_t)t->sets + 1) * sizeof *a);
    uint32_t na = 0;
    for (uint32_t k = 0; k < m; k++) {
        int64_t r;
        if (cols && nc) {
            if (!cols[k] || (r = vpt_col_row(s, t, (const uint8_t *)cols[k], (uint32_t)strlen(cols[k]))) < 0) { vpt_asks_free(a, na); return vu_fail(err, errlen, VU_E_SCHEMA, "the table has no column '%s'", cols[k] ? cols[k] : ""); }
        } else r = (int64_t)(t->first_column + k);
        uint32_t q = 0;
        while (q < na && a[q].set != c[r].set) q++;
        if (q == na) {
            if (na == t->sets) { vpt_asks_free(a, na); return vu_fail(err, errlen, VU_E_CORRUPT, "the columns of the table are in more column sets than it says"); }
            a[q].set = c[r].set; a[q].col0 = c[r].id; na++;
            a[q].which = (uint32_t *)box_xmalloc((size_t)m * 4); a[q].name = (const uint8_t **)box_xmalloc((size_t)m * sizeof *a[q].name); a[q].len = (uint32_t *)box_xmalloc((size_t)m * 4);
        }
        const uint8_t *nm;
        if (plk_text(s->p, c[r].name_off, c[r].name_len, &nm)) { vpt_asks_free(a, na); return vu_fail(err, errlen, VU_E_CORRUPT, "a name outside of 'texts'"); }
        a[q].which[a[q].nc] = k; a[q].name[a[q].nc] = nm; a[q].len[a[q].nc] = c[r].name_len; a[q].nc++;
    }
    *out = a; *nout = na;
    return VU_OK;
}
void vpt_read_free(VptRead *r) {
    if (!r) return;
    for (uint64_t k = 0; k < r->n; k++) {
        VptPiece *p = &r->piece[k];
        for (uint32_t j = 0; j < p->nc && p->v; j++) w5v_free(&p->v[j]);
        free(p->v); free(p->which); free(p->ids);
    }
    free(r->piece);
    memset(r, 0, sizeof *r);
}
/* rows of a table of a file at these ranges of positions, for the columns of a, into a new piece */
static int vpt_read_pos(VptH *h, uint64_t file, const VptAsk *a, const W5Range *rg, uint64_t nr, uint64_t rows, int threads, VptRead *out, VptPiece **pc, char *err, size_t errlen) {
    uint32_t *fc = (uint32_t *)box_xmalloc(((size_t)a->nc + 1) * 4);
    for (uint32_t j = 0; j < a->nc; j++) {
        const int64_t x = w5set_find_col(h->m, a->name[j], a->len[j]);
        if (x < 0) { free(fc); return vu_fail(err, errlen, VU_E_SCHEMA, "%s has no column '%.*s'", h->addr, (int)a->len[j], (const char *)a->name[j]); }
        fc[j] = (uint32_t)x;
    }
    if (out->n == out->cap) { out->cap = out->cap ? 2 * out->cap : 16; out->piece = (VptPiece *)conv_xrealloc(out->piece, (size_t)out->cap * sizeof *out->piece); }
    VptPiece *p = &out->piece[out->n];
    memset(p, 0, sizeof *p);
    p->file = file; p->set = a->set; p->n = rows; p->nc = a->nc;
    p->which = (uint32_t *)box_xmalloc(((size_t)a->nc + 1) * 4); memcpy(p->which, a->which, (size_t)a->nc * 4);
    p->v = (W5Val *)box_xcalloc(((size_t)a->nc + 1) * sizeof *p->v);
    if (w5set_read_ranges(h->m, fc, a->nc, rg, nr, threads, p->v, err, errlen)) {
        const int rc = vpt_w5(err, VU_E_IO);
        for (uint32_t j = 0; j < a->nc; j++) w5v_free(&p->v[j]);
        free(p->v); free(p->which); free(fc);
        return rc;
    }
    free(fc);
    out->n++;
    *pc = p;
    return VU_OK;
}
/* ---- many rows of a group at once: a map is walked once per block, a formula goes four at a time (gen.c) */
typedef struct { uint64_t local, x; } VptLoc;
typedef struct { VptLoc *l; uint64_t *at; uint32_t nt; } VptLocs;     /* l[at[k]] .. l[at[k + 1] - 1]: those in slot k of the group, local ids rising */
static void vpt_locs_free(VptLocs *o) { free(o->l); free(o->at); memset(o, 0, sizeof *o); }
/* by local id: digits of 11 bits from the lowest up, only those that differ */
static int vpt_loc_cmp(const void *a, const void *b) { const uint64_t x = ((const VptLoc *)a)->local, y = ((const VptLoc *)b)->local; return x < y ? -1 : x > y; }
static void vpt_loc_sort(VptLoc *l, uint64_t n, VptLoc *tmp) {
    uint64_t any = 0;
    int rises = 1;
    for (uint64_t k = 1; k < n; k++) { any |= l[k].local ^ l[0].local; rises &= l[k].local >= l[k - 1].local; }
    if (rises) return;
    if (n < 1024) { qsort(l, (size_t)n, sizeof *l, vpt_loc_cmp); return; }
    VptLoc *a = l, *b = tmp;
    for (int sh = 0; sh < 64 && any >> sh; sh += 11) {
        uint64_t c[2048] = {0}, at = 0;
        if (!(any >> sh & 2047)) continue;
        for (uint64_t k = 0; k < n; k++) c[a[k].local >> sh & 2047]++;
        for (int q = 0; q < 2048; q++) { const uint64_t m = c[q]; c[q] = at; at += m; }
        for (uint64_t k = 0; k < n; k++) b[c[a[k].local >> sh & 2047]++] = a[k];
        VptLoc *t = a; a = b; b = t;
    }
    if (a != l) memcpy(l, a, (size_t)n * sizeof *l);
}
/* slot[k], local[k] of n rows -> o */
static void vpt_locs_put(VptLocs *o, uint32_t files, const uint32_t *slot, const uint64_t *local, const uint64_t *x, uint64_t x0, uint64_t n) {
    o->nt = files;
    o->at = (uint64_t *)box_xcalloc(((size_t)files + 2) * 8);
    o->l = (VptLoc *)box_xmalloc((size_t)n * sizeof *o->l);
    uint64_t *at = o->at + 1;                                         /* at[k + 1] counts, then stands where slot k goes on, and ends as the beginning of slot k + 1 */
    for (uint64_t k = 0; k < n; k++) at[slot[k] + 1]++;
    for (uint32_t k = 0; k < files; k++) at[k + 1] += at[k];
    for (uint64_t k = 0; k < n; k++) o->l[at[slot[k]]++] = (VptLoc){local[k], x ? x[k] : x0 + k};
}
/* rows x[] of a group (rising, none twice; NULL: x0, x0 + 1, ..), n > 0 of them. x: row id - first row id of the group */
static int vpt_group_at(VptSet *s, uint32_t group, const uint64_t *x, uint64_t x0, uint64_t n, VptLocs *o, char *err, size_t errlen) {
    uint64_t ng, nt;
    const PlkGroup g = vpt_grows(s, &ng)[group];
    const PlkTile *ti = vpt_trows(s, &nt) + g.first_tile;
    int rc = VU_OK;
    memset(o, 0, sizeof *o);
    if ((x ? x[n - 1] : x0 + n - 1) >= g.n) return vu_fail(err, errlen, VU_E_ARG, "group %u has no such row", group);
    if (g.kind == PLK_GROUP_MAP) {
        VptMap *m;
        VptH *own, *blk;
        if ((rc = vpt_map_open(s, group, &m, &own, &blk, err, errlen))) return rc;
        if (!blk) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: a map without 'blocks'", s->f[g.map_file].path);
        uint32_t *slot = (uint32_t *)box_xmalloc((size_t)n * 4);
        uint64_t *local = (uint64_t *)box_xmalloc((size_t)n * 8), *cnt = (uint64_t *)box_xmalloc((size_t)g.files * 8 + 8);
        for (uint64_t k = 0; k < n && !rc;) {
            const uint64_t b = (x ? x[k] : x0 + k) / VPT_BLOCK, lo = b * VPT_BLOCK;
            if ((rc = vpt_owner(m, own, g.n, b, err, errlen)) || (rc = vpt_before(m, blk, &g, b, err, errlen))) break;
            memcpy(cnt, m->before, (size_t)g.files * 8);
            for (uint64_t r = 0; r < m->own_n && k < n; r++) {        /* every row up to the last one wanted counts for its slot */
                const uint32_t f = m->own[r];
                if (f >= g.files || cnt[f] >= ti[f].row_ids) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the map does not fit group %u", s->f[g.map_file].path, group); break; }
                const uint64_t c = cnt[f]++;
                if ((x ? x[k] : x0 + k) == lo + r) { slot[k] = f; local[k] = ti[f].first_local + c; k++; }
            }
        }
        if (!rc) vpt_locs_put(o, g.files, slot, local, x, x0, n);     /* a map keeps the order of the rows in every file */
        free(slot); free(local); free(cnt);
        return rc;
    }
    PtnShuffle f;
    if ((rc = ptn_shuffle_init(&f, g.seed, g.n, err, errlen))) return rc;
    enum { MANY = 4096 };
    uint64_t *in = (uint64_t *)box_xmalloc(2 * MANY * 8), *to = in + MANY;
    if (n >= g.n / 4) {                                               /* most of it: from the places back to the rows, which come out in the order of the files */
        uint64_t *want = NULL, c = 0;
        if (x) { want = (uint64_t *)box_xcalloc((size_t)(g.n / 64 + 1) * 8); for (uint64_t k = 0; k < n; k++) want[x[k] >> 6] |= 1ull << (x[k] & 63); }
        o->nt = g.files; o->at = (uint64_t *)box_xcalloc(((size_t)g.files + 1) * 8); o->l = (VptLoc *)box_xmalloc((size_t)(n + 1) * sizeof *o->l);
        for (uint32_t q = 0; q < g.files && !rc; q++) {
            for (uint64_t j = 0; j < ti[q].row_ids && !rc; j += MANY) {
                const uint64_t w = ti[q].row_ids - j < MANY ? ti[q].row_ids - j : MANY;
                for (uint64_t i = 0; i < w; i++) in[i] = ti[q].first_row + j + i;
                if ((rc = ptn_shuffle_many(&f, in, w, to, 1, err, errlen))) break;
                for (uint64_t i = 0; i < w; i++) {
                    o->l[c] = (VptLoc){ti[q].first_local + j + i, to[i]};
                    c += want ? want[to[i] >> 6] >> (to[i] & 63) & 1 : to[i] - x0 < n;      /* c <= n: the shuffle gives every row once */
                }
            }
            o->at[q + 1] = c;
        }
        free(want);
    } else {
        uint32_t *slot = (uint32_t *)box_xmalloc((size_t)n * 4);
        uint64_t *local = (uint64_t *)box_xmalloc((size_t)n * 8), most = 0;
        for (uint64_t k = 0; k < n && !rc; k += MANY) {
            const uint64_t w = n - k < MANY ? n - k : MANY;
            for (uint64_t i = 0; i < w; i++) in[i] = x ? x[k + i] : x0 + k + i;
            if ((rc = ptn_shuffle_many(&f, in, w, to, 0, err, errlen))) break;
            for (uint64_t i = 0; i < w; i++) {
                uint32_t lo = 0, hi = g.files;                        /* the slot whose places hold it: they touch from 0 */
                while (hi - lo > 1) { const uint32_t q = lo + (hi - lo) / 2; if (ti[q].first_row <= to[i]) lo = q; else hi = q; }
                slot[k + i] = lo; local[k + i] = ti[lo].first_local + (to[i] - ti[lo].first_row);
            }
        }
        if (!rc) {
            vpt_locs_put(o, g.files, slot, local, x, x0, n);
            for (uint32_t q = 0; q < g.files; q++) if (o->at[q + 1] - o->at[q] > most) most = o->at[q + 1] - o->at[q];
            VptLoc *tmp = (VptLoc *)box_xmalloc((size_t)most * sizeof *tmp);
            for (uint32_t q = 0; q < g.files; q++) vpt_loc_sort(o->l + o->at[q], o->at[q + 1] - o->at[q], tmp);
            free(tmp);
        }
        free(slot); free(local);
    }
    free(in);
    if (rc) vpt_locs_free(o);
    return rc;
}
typedef struct { uint64_t group, x, k; } VptFar;                      /* a row of a map group, and its place in the caller's list */
static int vpt_far_cmp(const void *p, const void *q) {
    const VptFar *a = (const VptFar *)p, *b = (const VptFar *)q;
    if (a->group != b->group) return a->group < b->group ? -1 : 1;
    return a->x < b->x ? -1 : a->x > b->x;
}
/* the rows of map groups, whose place stands in the map file: group by group, every block of a map is read once */
static int vpt_locate_maps(VptSet *s, VptFar *r, uint64_t n, PlkAt *out, char *err, size_t errlen) {
    int rc = VU_OK;
    uint64_t ng, nt, *x = (uint64_t *)box_xmalloc((size_t)n * 8);
    const PlkGroup *gr = vpt_grows(s, &ng);
    const PlkTile *ti = vpt_trows(s, &nt);
    qsort(r, (size_t)n, sizeof *r, vpt_far_cmp);
    for (uint64_t k = 0, e; k < n && !rc; k = e) {
        const PlkGroup *g = &gr[r[k].group];
        uint64_t m = 0;
        for (e = k; e < n && r[e].group == r[k].group; e++) if (!m || x[m - 1] != r[e].x) x[m++] = r[e].x;
        VptLocs o;
        if ((rc = vpt_group_at(s, (uint32_t)r[k].group, x, 0, m, &o, err, errlen))) break;
        for (uint32_t q = 0; q < g->files && !rc; q++)
            for (uint64_t j = o.at[q]; j < o.at[q + 1] && !rc; j++) {
                uint64_t lo = k, hi = e;                              /* the first of the caller's rows that is this one */
                while (lo < hi) { const uint64_t w = lo + (hi - lo) / 2; if (r[w].x < o.l[j].x) lo = w + 1; else hi = w; }
                for (; lo < e && r[lo].x == o.l[j].x && !rc; lo++)
                    if (plk_at_map(s->p, &out[r[lo].k], q, 0, o.l[j].local - ti[g->first_tile + q].first_local) < 0) rc = vu_fail(err, errlen, VU_E_CORRUPT, "the map does not fit group %llu", (unsigned long long)r[k].group);
            }
        vpt_locs_free(&o);
    }
    free(x);
    return rc;
}
int vpt_locate(VptSet *s, uint32_t table, uint32_t column, const uint64_t *ids, uint64_t n, PlkAt *out, uint64_t *pos, char *err, size_t errlen) {
    VU_ERR;
    if (!s || (n && (!ids || !out))) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    uint64_t nt, last = PLK_NONE64, lastk = 0, nfar = 0, cap = 0;     /* last: the plain tile of the row before */
    const PlkTile *ti = vpt_trows(s, &nt);
    VptFar *far = NULL;
    int rc = VU_OK;
    for (uint64_t k = 0; k < n && !rc; k++) {
        const uint64_t id = ids[k];
        if (last != PLK_NONE64 && id >= ti[last].first_row && id - ti[last].first_row < ti[last].row_ids) {
            out[k] = out[lastk];
            out[k].local = ti[last].first_local + (id - ti[last].first_row);
            continue;
        }
        const int f0 = plk_at(s->p, table, id, column, &out[k]);
        if (f0 == VU_E_NOTFOUND) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "table %u has no row id %llu", table, (unsigned long long)id);
        else if (f0 < 0) rc = vu_fail(err, errlen, f0, "row id %llu of table %u cannot be found", (unsigned long long)id, table);
        else if (f0 == PLK_AT_MAP) {
            if (nfar == cap) { cap = cap ? 2 * cap : 64; far = (VptFar *)conv_xrealloc(far, (size_t)cap * sizeof *far); }
            far[nfar++] = (VptFar){out[k].group, out[k].x, k};
        }
        last = out[k].group == PLK_NONE32 ? out[k].tile : PLK_NONE64; lastk = k;
    }
    if (!rc && nfar) rc = vpt_locate_maps(s, far, nfar, out, err, errlen);
    free(far);
    for (uint64_t k = 0; k < n && !rc && pos; k++) {
        pos[k] = PLK_NONE64;
        if (!ti[out[k].tile].rows) continue;                          /* every row of the tile is deleted: its file may be gone */
        VptH *h;
        if (!(rc = vpt_handle(s, out[k].file, out[k].db, out[k].table, &h, err, errlen))) pos[k] = vpt_pos(h, out[k].local);
    }
    return rc;
}
static int vpt_tile_order(const void *a, const void *b) {               /* pointers: file, table, rows in it */
    const PlkTile *x = *(const PlkTile *const *)a, *y = *(const PlkTile *const *)b;
    if (x->file != y->file) return x->file < y->file ? -1 : 1;
    if (x->db != y->db) return x->db < y->db ? -1 : 1;
    if (x->table != y->table) return x->table < y->table ? -1 : 1;
    return x->first_local < y->first_local ? -1 : x->first_local > y->first_local;
}
/* the same rows as pieces, table by table in the order of its rows. Deleted ones are left out; a file without a live row is not opened */
static int vpt_group_read(VptSet *s, const VptAsk *a, uint32_t group, const uint64_t *x, uint64_t x0, uint64_t n, int threads, VptRead *out, char *err, size_t errlen) {
    uint64_t ng, nt;
    const PlkGroup g = vpt_grows(s, &ng)[group];
    const PlkTile *ti = vpt_trows(s, &nt) + g.first_tile;
    VptLocs o;
    if (!n) return VU_OK;
    int rc = vpt_group_at(s, group, x, x0, n, &o, err, errlen);
    if (rc) return rc;
    const PlkTile **t = (const PlkTile **)box_xmalloc(((size_t)g.files + 1) * sizeof *t);
    uint32_t m = 0;
    for (uint32_t q = 0; q < g.files; q++) if (ti[q].rows && o.at[q + 1] > o.at[q]) t[m++] = &ti[q];
    if (m > 1) qsort(t, m, sizeof *t, vpt_tile_order);
    for (uint32_t k = 0; k < m && !rc;) {
        uint32_t e = k;
        uint64_t most = 0, nr = 0, c = 0;
        while (e < m && t[e]->file == t[k]->file && t[e]->db == t[k]->db && t[e]->table == t[k]->table) { most += o.at[t[e] - ti + 1] - o.at[t[e] - ti]; e++; }
        VptH *f;
        if ((rc = vpt_handle(s, t[k]->file, t[k]->db, t[k]->table, &f, err, errlen))) break;
        W5Range *rg = (W5Range *)box_xmalloc((size_t)most * sizeof *rg);
        uint64_t *ids = (uint64_t *)box_xmalloc((size_t)most * 8);
        for (; k < e; k++) {
            const VptLoc *l = o.l + o.at[t[k] - ti], *end = o.l + o.at[t[k] - ti + 1];
            uint64_t at = f->ident || l == end ? 0 : vpt_low(f, l->local);
            for (; l < end; l++) {
                uint64_t p = l->local;
                if (f->ident) { if (p >= f->rows) break; }
                else {                                                /* both lists rise: near rows are found by going on, far ones by searching */
                    for (int step = 0; at < f->rows && f->ids[at] < p; step++) { if (step == 16) { at = vpt_low(f, p); break; } at++; }
                    if (at >= f->rows) break;
                    if (f->ids[at] != p) continue;
                    p = at;
                }
                if (nr && rg[nr - 1].start + rg[nr - 1].count == p) rg[nr - 1].count++;
                else { rg[nr].start = p; rg[nr].count = 1; nr++; }
                ids[c++] = g.first_row + l->x;
            }
        }
        VptPiece *pc;
        if (c && !(rc = vpt_read_pos(f, t[e - 1]->file, a, rg, nr, c, threads, out, &pc, err, errlen))) { pc->ids = ids; ids = NULL; }
        free(rg); free(ids);
    }
    free(t); vpt_locs_free(&o);
    return rc;
}
/* rows somewhere in the set: which table of which file, local id, row id, and the place in the caller's list. gone: every row of its tile is deleted, the file is not asked */
typedef struct { uint64_t file, local, id, k, pos; uint32_t db, table, tile, group; int gone; } VptHit;
typedef struct { uint64_t at, n; } VptRun;                            /* hits one after the other in one tile, local ids rising */
static _Thread_local const VptHit *vpt_run_h;
static int vpt_run_cmp(const void *x, const void *y) {                /* tiles of one table have no local id in common: runs in order are hits in order */
    const VptHit *a = &vpt_run_h[((const VptRun *)x)->at], *b = &vpt_run_h[((const VptRun *)y)->at];
    if (a->gone != b->gone) return a->gone - b->gone;
    if (a->file != b->file) return a->file < b->file ? -1 : 1;
    if (a->db != b->db) return a->db < b->db ? -1 : 1;
    if (a->table != b->table) return a->table < b->table ? -1 : 1;
    return a->local < b->local ? -1 : a->local > b->local;
}
static int vpt_same_table(const VptHit *a, const VptHit *b) { return !a->gone && !b->gone && a->file == b->file && a->db == b->db && a->table == b->table; }
static int vpt_rising(const uint64_t *u, uint64_t n) { for (uint64_t k = 1; k < n; k++) if (u[k] <= u[k - 1]) return 0; return 1; }
/* n rows, rising, none twice (u NULL: first, first + 1, ..) -> *out: n hits, table by table in the order of its rows, those of deleted tiles last. k: the place in u */
static int vpt_hits(VptSet *s, uint32_t table, uint32_t col0, const uint64_t *u, uint64_t first, uint64_t n, VptHit **out, char *err, size_t errlen) {
    uint64_t nt, ng, c = 0, nr = 0, cr = 0;
    const PlkTile *ti = vpt_trows(s, &nt);
    const PlkGroup *gr = vpt_grows(s, &ng);
    int rc = VU_OK;
    *out = NULL;
    if (!n) return VU_OK;
    VptHit *h = (VptHit *)box_xmalloc((size_t)n * sizeof *h);
    VptRun *run = NULL;
    uint64_t *x = NULL;
    for (uint64_t k = 0; k < n && !rc;) {
        const uint64_t id = u ? u[k] : first + k;
        PlkAt at;
        const int f0 = plk_at(s->p, table, id, col0, &at);
        if (f0 == VU_E_NOTFOUND) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "table %u has no row id %llu", table, (unsigned long long)id); break; }
        if (f0 < 0) { rc = vu_fail(err, errlen, f0, "row id %llu of table %u cannot be found", (unsigned long long)id, table); break; }
        const int plain = at.group == PLK_NONE32;
        const uint64_t from = plain ? ti[at.tile].first_row : gr[at.group].first_row, size = plain ? ti[at.tile].row_ids : gr[at.group].n;
        uint64_t e = k + 1;
        if (u) while (e < n && u[e] - from < size) e++;
        else e = size - (id - from) < n - k ? k + (size - (id - from)) : n;
        const uint32_t parts = plain ? 1 : gr[at.group].files;
        VptLocs o = {0};
        if (!plain) {
            if (u) { x = (uint64_t *)conv_xrealloc(x, (size_t)(e - k) * 8); for (uint64_t j = k; j < e; j++) x[j - k] = u[j] - from; }
            if ((rc = vpt_group_at(s, at.group, u ? x : NULL, id - from, e - k, &o, err, errlen))) break;
        }
        if (nr + parts > cr) { cr = 2 * cr + parts; run = (VptRun *)conv_xrealloc(run, (size_t)cr * sizeof *run); }
        for (uint32_t q = 0; q < parts; q++) {
            const uint32_t tile = plain ? at.tile : gr[at.group].first_tile + q;
            const PlkTile *y = &ti[tile];
            const uint64_t m = plain ? e - k : o.at[q + 1] - o.at[q];
            if (!m) continue;
            run[nr++] = (VptRun){c, m};
            for (uint64_t j = 0, p = k; j < m; j++, c++) {
                const uint64_t r = plain ? (u ? u[k + j] : first + k + j) : from + o.l[o.at[q] + j].x;
                if (!u) p = r - first;
                else if (plain) p = k + j;
                else {                                                /* which one of u it is */
                    uint64_t lo = k, hi = e;
                    while (hi - lo > 1) { const uint64_t w = lo + (hi - lo) / 2; if (u[w] <= r) lo = w; else hi = w; }
                    p = lo;
                }
                h[c] = (VptHit){y->file, plain ? y->first_local + (r - from) : o.l[o.at[q] + j].local, r, p, PLK_NONE64, y->db, y->table, tile, at.group, !y->rows};
            }
        }
        vpt_locs_free(&o);
        k = e;
    }
    free(x);
    if (rc) { free(run); free(h); return rc; }
    vpt_run_h = h;
    int sorted = 1;
    for (uint64_t k = 1; k < nr && sorted; k++) sorted = vpt_run_cmp(&run[k - 1], &run[k]) <= 0;
    if (!sorted) {
        VptHit *g = (VptHit *)box_xmalloc((size_t)n * sizeof *g);
        qsort(run, (size_t)nr, sizeof *run, vpt_run_cmp);
        c = 0;
        for (uint64_t k = 0; k < nr; k++) { memcpy(g + c, h + run[k].at, (size_t)run[k].n * sizeof *g); c += run[k].n; }
        free(h); h = g;
    }
    vpt_run_h = NULL;
    free(run);
    *out = h;
    return VU_OK;
}
/* the hits read: a piece for each table. Deleted rows are left out */
static int vpt_gather(VptSet *s, const VptAsk *a, const VptHit *h, uint64_t n, int threads, VptRead *out, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint64_t k = 0; k < n && !rc && !h[k].gone;) {
        uint64_t e = k;
        while (e < n && vpt_same_table(&h[e], &h[k])) e++;
        VptH *f;
        if ((rc = vpt_handle(s, h[k].file, h[k].db, h[k].table, &f, err, errlen))) break;
        W5Range *rg = (W5Range *)box_xmalloc((size_t)(e - k) * sizeof *rg);
        uint64_t *ids = (uint64_t *)box_xmalloc((size_t)(e - k) * 8), nr = 0, m = 0;
        for (uint64_t q = k; q < e; q++) {
            const uint64_t p = vpt_pos(f, h[q].local);
            if (p == PLK_NONE64) continue;
            if (nr && rg[nr - 1].start + rg[nr - 1].count == p) rg[nr - 1].count++;
            else { rg[nr].start = p; rg[nr].count = 1; nr++; }
            ids[m++] = h[q].id;
        }
        VptPiece *pc;
        if (m && !(rc = vpt_read_pos(f, h[k].file, a, rg, nr, m, threads, out, &pc, err, errlen))) { pc->ids = ids; ids = NULL; }
        free(rg); free(ids);
        k = e;
    }
    return rc;
}
static int vpt_read_begin(VptSet *s, uint32_t table, const char *const *cols, uint32_t nc, VptRead *out, const PlkTable **t, VptAsk **a, uint32_t *na, char *err, size_t errlen) {
    if (!s || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(out, 0, sizeof *out);
    if (!(*t = vpt_tab(s, table, NULL))) return vu_fail(err, errlen, VU_E_NOTFOUND, "the set has no table %u", table);
    return vpt_asks(s, *t, cols, nc, a, na, err, errlen);
}

int vpt_read_ids(VptSet *s, uint32_t table, const char *const *cols, uint32_t nc, uint64_t first, uint64_t count, int threads, VptRead *out, char *err, size_t errlen) {
    VU_ERR;
    const PlkTable *t;
    VptAsk *a = NULL;
    uint32_t na = 0;
    int rc = vpt_read_begin(s, table, cols, nc, out, &t, &a, &na, err, errlen);
    if (rc) return rc;
    if (first > t->next_row || count > t->next_row - first) { vpt_asks_free(a, na); return vu_fail(err, errlen, VU_E_NOTFOUND, "row ids %llu .. are not all there: the table ends at %llu", (unsigned long long)first, (unsigned long long)t->next_row); }
    uint64_t nt, ng;
    const PlkTile *ti = vpt_trows(s, &nt);
    const PlkGroup *gr = vpt_grows(s, &ng);
    const uint64_t end = first + count;
    for (uint32_t q = 0; q < na && !rc; q++) {
        for (uint64_t r = first; r < end && !rc;) {
            PlkAt at;
            const int f0 = plk_at(s->p, t->id, r, a[q].col0, &at);
            if (f0 == VU_E_NOTFOUND) { r++; continue; }               /* a hole of a column whose cells may be missing */
            if (f0 < 0) { rc = vu_fail(err, errlen, f0, "row id %llu cannot be found", (unsigned long long)r); break; }
            if (at.group == PLK_NONE32) {                             /* a plain tile: one range of positions */
                const PlkTile *x = &ti[at.tile];
                const uint64_t m = (end < x->first_row + x->row_ids ? end : x->first_row + x->row_ids) - r;
                r += m;
                if (!x->rows) continue;                               /* all of them deleted: nothing to open */
                VptH *f;
                if ((rc = vpt_handle(s, at.file, at.db, at.table, &f, err, errlen))) break;
                const uint64_t lo = vpt_low(f, at.local), hi = vpt_low(f, at.local + m);
                if (hi <= lo) continue;
                const W5Range rg = {lo, hi - lo};
                VptPiece *pc;
                if ((rc = vpt_read_pos(f, at.file, &a[q], &rg, 1, hi - lo, threads, out, &pc, err, errlen))) break;
                if (hi - lo == m) pc->first_id = r - m;
                else {
                    pc->ids = (uint64_t *)box_xmalloc((size_t)(hi - lo) * 8);
                    for (uint64_t j = 0; j < hi - lo; j++) pc->ids[j] = x->first_row + (vpt_local_at(f, lo + j) - x->first_local);
                }
            } else {                                                  /* a group: its rows are scattered over its files */
                const PlkGroup *g = &gr[at.group];
                const uint64_t ge = end < g->first_row + g->n ? end : g->first_row + g->n;
                rc = vpt_group_read(s, &a[q], at.group, NULL, r - g->first_row, ge - r, threads, out, err, errlen);
                r = ge;
            }
        }
    }
    vpt_asks_free(a, na);
    if (rc) vpt_read_free(out);
    return rc;
}

int vpt_read_numbers(VptSet *s, uint32_t table, const char *const *cols, uint32_t nc, uint64_t first, uint64_t count, int threads, VptRead *out, char *err, size_t errlen) {
    VU_ERR;
    const PlkTable *t;
    VptAsk *a = NULL;
    uint32_t na = 0;
    int rc = vpt_read_begin(s, table, cols, nc, out, &t, &a, &na, err, errlen);
    if (rc) return rc;
    if (first > t->rows || count > t->rows - first) { vpt_asks_free(a, na); return vu_fail(err, errlen, VU_E_NOTFOUND, "rows %llu .. are not all there: the table has %llu", (unsigned long long)first, (unsigned long long)t->rows); }
    uint64_t nt, ng;
    const PlkTile *ti = vpt_trows(s, &nt);
    const PlkGroup *gr = vpt_grows(s, &ng);
    const uint64_t end = first + count;
    for (uint32_t q = 0; q < na && !rc; q++) {
        for (uint64_t num = first; num < end && !rc;) {
            PlkAt at;
            const int f0 = plk_at_number(s->p, t->id, num, a[q].col0, &at);
            if (f0 < 0) { rc = vu_fail(err, errlen, f0, "row %llu cannot be found", (unsigned long long)num); break; }
            if (at.group == PLK_NONE32) {                             /* the k-th live row of a tile: row of its first local id + k */
                const PlkTile *x = &ti[at.tile];
                const uint64_t m = end - num < x->rows - at.k ? end - num : x->rows - at.k;
                VptH *f;
                if ((rc = vpt_handle(s, at.file, at.db, at.table, &f, err, errlen))) break;
                const uint64_t lo = vpt_low(f, x->first_local) + at.k;
                if (lo + m > f->rows) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s has fewer rows than the lookup file says", f->addr); break; }
                const W5Range rg = {lo, m};
                VptPiece *pc;
                if ((rc = vpt_read_pos(f, at.file, &a[q], &rg, 1, m, threads, out, &pc, err, errlen))) break;
                pc->ids = (uint64_t *)box_xmalloc((size_t)m * 8);
                for (uint64_t j = 0; j < m; j++) pc->ids[j] = x->first_row + (vpt_local_at(f, lo + j) - x->first_local);
                num += m;
                continue;
            }
            /* a group: no row deleted, its numbers follow its row ids; else its 'blocks' say which rows are left */
            const PlkGroup *g = &gr[at.group];
            const uint64_t m = end - num < g->rows - at.k ? end - num : g->rows - at.k;
            uint64_t *x = g->rows == g->n ? NULL : (uint64_t *)box_xmalloc((size_t)m * 8);
            if (x) rc = vpt_map_numbers(s, at.group, at.k, m, x, err, errlen);
            if (!rc) rc = vpt_group_read(s, &a[q], at.group, x, at.k, m, threads, out, err, errlen);
            free(x);
            num += m;
        }
    }
    vpt_asks_free(a, na);
    if (rc) vpt_read_free(out);
    return rc;
}

int vpt_take(VptSet *s, uint32_t table, const char *const *cols, uint32_t nc, const uint64_t *ids, uint64_t n, int threads, VptRead *out, char *err, size_t errlen) {
    VU_ERR;
    if (n && !ids) return vu_fail(err, errlen, VU_E_ARG, "no row ids");
    const PlkTable *t;
    VptAsk *a = NULL;
    uint32_t na = 0;
    int rc = vpt_read_begin(s, table, cols, nc, out, &t, &a, &na, err, errlen);
    if (rc) return rc;
    uint64_t *u = NULL, nu = n;
    if (!vpt_rising(ids, n)) {
        u = (uint64_t *)box_xmalloc((size_t)n * 8); nu = 0;
        memcpy(u, ids, (size_t)n * 8);
        qsort(u, (size_t)n, 8, cmp_u64s);
        for (uint64_t k = 0; k < n; k++) if (!nu || u[k] != u[nu - 1]) u[nu++] = u[k];      /* asked twice: read once */
    }
    for (uint32_t q = 0; q < na && !rc; q++) {
        VptHit *h = NULL;
        rc = vpt_hits(s, t->id, a[q].col0, u ? u : ids, 0, nu, &h, err, errlen);
        if (!rc) rc = vpt_gather(s, &a[q], h, nu, threads, out, err, errlen);
        free(h);
    }
    free(u);
    vpt_asks_free(a, na);
    if (rc) vpt_read_free(out);
    return rc;
}

/* ================================================================ writing: the plan of a new table */

/* the rows of one file (input rows, in the order of the file) and its tiles; file and set are put in later. A tile with a slot belongs to the group of its set */
typedef struct { uint64_t *rows; uint64_t n; PlkTile *t; uint32_t nt; } VptPart;
typedef struct { VptPart *part; uint32_t np, group, files; uint64_t seed; uint32_t *slot; } VptPlan;      /* group: 0 or PLK_GROUP_*; slot: MAP, of every row */
static void vpt_plan_free(VptPlan *pl) {
    for (uint32_t k = 0; k < pl->np; k++) { free(pl->part[k].rows); free(pl->part[k].t); }
    free(pl->part); free(pl->slot);
    memset(pl, 0, sizeof *pl);
}
static uint32_t vpt_parts(VptPlan *pl, uint32_t n, const uint64_t *size) {      /* n new parts, room for size[k] rows each (NULL: none) -> the first */
    const uint32_t at = pl->np;
    pl->part = (VptPart *)conv_xrealloc(pl->part, ((size_t)pl->np + n) * sizeof *pl->part);
    for (uint32_t k = 0; k < n; k++) { memset(&pl->part[at + k], 0, sizeof *pl->part); pl->part[at + k].rows = (uint64_t *)box_xmalloc((size_t)((size ? size[k] : 0) + 1) * 8); }
    pl->np += n;
    return at;
}
static void vpt_part_tile(VptPart *p, uint64_t first_row, uint64_t n, uint64_t first_local, uint32_t slot) {
    p->t = (PlkTile *)conv_xrealloc(p->t, ((size_t)p->nt + 1) * sizeof *p->t);
    PlkTile *x = &p->t[p->nt++];
    memset(x, 0, sizeof *x);
    x->first_row = first_row; x->row_ids = n; x->rows = n; x->first_local = first_local;
    x->db = x->table = PLK_NONE32;
    x->group = PLK_NONE32; x->slot = slot;
}
typedef struct { uint64_t start, count; uint32_t file; } VptRg;
static int vpt_rg_cmp(const void *x, const void *y) { const VptRg *a = (const VptRg *)x, *b = (const VptRg *)y; return a->start < b->start ? -1 : a->start > b->start; }

static int vpt_plan_make(const VptSet *s, const VptCut *c, uint64_t R, uint64_t bpr, VptPlan *pl, char *err, size_t errlen) {
    const PlkHead *h = plk_head(s->p);
    memset(pl, 0, sizeof *pl);
    switch (c->rows) {
    case VPT_ROWS_ALL: case VPT_ROWS_EVEN: case VPT_ROWS_SIZES: {
        uint64_t per = c->rows == VPT_ROWS_ALL ? R : c->rows_per_file;
        if (c->rows == VPT_ROWS_EVEN && !per) {                       /* the limits of the set */
            per = h->limit_rows;
            if (h->limit_bytes && bpr) { const uint64_t pb = h->limit_bytes / bpr ? h->limit_bytes / bpr : 1; if (!per || pb < per) per = pb; }
            if (!per) per = R;
        }
        if (c->rows == VPT_ROWS_SIZES) {
            uint64_t sum = 0;
            if (!c->sizes || !c->nsizes) return vu_fail(err, errlen, VU_E_ARG, "no sizes of the files");
            for (uint32_t k = 0; k < c->nsizes; k++) { if (!c->sizes[k] || sum + c->sizes[k] < sum) return vu_fail(err, errlen, VU_E_ARG, "file %u: %llu rows", k, (unsigned long long)c->sizes[k]); sum += c->sizes[k]; }
            if (sum != R) return vu_fail(err, errlen, VU_E_ARG, "the sizes add up to %llu rows, the table has %llu", (unsigned long long)sum, (unsigned long long)R);
        }
        for (uint64_t at = 0, k = 0; at < R; k++) {
            const uint64_t m = c->rows == VPT_ROWS_SIZES ? c->sizes[k] : (R - at < per ? R - at : per);
            const uint32_t no = vpt_parts(pl, 1, &m);                 /* it moves pl->part: not in the index */
            VptPart *p = &pl->part[no];
            for (uint64_t r = 0; r < m; r++) p->rows[r] = at + r;
            p->n = m;
            vpt_part_tile(p, at, m, 0, PLK_NONE32);
            at += m;
        }
        return VU_OK;
    }
    case VPT_ROWS_RANGES: {
        const uint32_t F = c->files;
        const uint64_t nr = c->nranges;
        if (!F || !nr || !c->ranges || !c->range_file) return vu_fail(err, errlen, VU_E_ARG, "no ranges, or no files for them");
        VptRg *g = (VptRg *)box_xmalloc((size_t)nr * sizeof *g);
        uint64_t *size = (uint64_t *)box_xcalloc((size_t)F * 8), *cnt = (uint64_t *)box_xcalloc((size_t)F * 8), at = 0;
        int rc = VU_OK;
        for (uint64_t k = 0; k < nr && !rc; k++) {
            g[k].start = c->ranges[k].start; g[k].count = c->ranges[k].count; g[k].file = c->range_file[k];
            if (!g[k].count || g[k].file >= F) rc = vu_fail(err, errlen, VU_E_ARG, "range %llu: no rows, or file %u of %u", (unsigned long long)k, g[k].file, F);
            else { size[g[k].file] += g[k].count; cnt[g[k].file]++; }
        }
        if (!rc) qsort(g, (size_t)nr, sizeof *g, vpt_rg_cmp);
        for (uint64_t k = 0; k < nr && !rc; k++) { if (g[k].start != at) rc = vu_fail(err, errlen, VU_E_ARG, "row %llu is in no range or in two", (unsigned long long)(g[k].start < at ? g[k].start : at)); at += g[k].count; }
        if (!rc && at != R) rc = vu_fail(err, errlen, VU_E_ARG, "the ranges end at row %llu, the table has %llu", (unsigned long long)at, (unsigned long long)R);
        for (uint32_t f = 0; f < F && !rc; f++) if (!cnt[f] || cnt[f] > VPT_RANGES_MAX) rc = vu_fail(err, errlen, VU_E_ARG, "file %u gets %llu ranges: 1 .. %u", f, (unsigned long long)cnt[f], VPT_RANGES_MAX);
        if (!rc) {
            const uint32_t p0 = vpt_parts(pl, F, size);
            for (uint64_t k = 0; k < nr; k++) {                       /* a file holds its ranges in the order of the rows: local ids rise with row ids */
                VptPart *p = &pl->part[p0 + g[k].file];
                vpt_part_tile(p, g[k].start, g[k].count, p->n, PLK_NONE32);
                for (uint64_t r = 0; r < g[k].count; r++) p->rows[p->n++] = g[k].start + r;
            }
        }
        free(g); free(size); free(cnt);
        return rc;
    }
    case VPT_ROWS_SHUFFLED: {
        const uint32_t F = c->files;
        if (!F || F > R) return vu_fail(err, errlen, VU_E_ARG, "%u files for %llu rows", F, (unsigned long long)R);
        uint64_t *size = (uint64_t *)box_xmalloc((size_t)F * 8), sum = 0;
        for (uint32_t k = 0; k < F; k++) {
            size[k] = c->sizes ? (k < c->nsizes ? c->sizes[k] : 0) : R / F + (k < R % F);
            if (!size[k]) { free(size); return vu_fail(err, errlen, VU_E_ARG, "file %u of the shuffle gets no rows", k); }
            sum += size[k];
        }
        if (sum != R || (c->sizes && c->nsizes != F)) { free(size); return vu_fail(err, errlen, VU_E_ARG, "the sizes of the shuffle are not %u that add up to %llu", F, (unsigned long long)R); }
        uint64_t seed = c->seed;
        int rc = VU_OK;
        if (!seed && (rc = pgen_random((uint8_t *)&seed, sizeof seed, err, errlen))) { free(size); return rc; }
        if (!seed) seed = 1;
        PtnShuffle f;
        if ((rc = ptn_shuffle_init(&f, seed, R, err, errlen))) { free(size); return rc; }
        const uint32_t p0 = vpt_parts(pl, F, size);
        for (uint64_t k = 0, place = 0; k < F && !rc; k++) {          /* slot k: places place .. place + size - 1; its rows are the rows of those places */
            VptPart *p = &pl->part[p0 + k];
            uint64_t *y = (uint64_t *)box_xmalloc((size_t)size[k] * 8);
            for (uint64_t j = 0; j < size[k]; j++) y[j] = place + j;
            rc = ptn_shuffle_many(&f, y, size[k], p->rows, 1, err, errlen);
            free(y);
            p->n = size[k];
            vpt_part_tile(p, place, size[k], 0, (uint32_t)k);
            place += size[k];
        }
        free(size);
        pl->group = PLK_GROUP_FORMULA; pl->seed = seed; pl->files = F;
        return rc;
    }
    case VPT_ROWS_MAP: {
        const uint32_t F = c->files;
        if (!F || !c->owner) return vu_fail(err, errlen, VU_E_ARG, "a map needs its files and owner[]");
        uint64_t *cnt = (uint64_t *)box_xcalloc((size_t)F * 8), *size = (uint64_t *)box_xmalloc((size_t)F * 8);
        uint32_t *to = (uint32_t *)box_xmalloc((size_t)F * 4), F2 = 0;
        for (uint64_t r = 0; r < R; r++) { if (c->owner[r] >= F) { free(cnt); free(size); free(to); return vu_fail(err, errlen, VU_E_ARG, "row %llu goes to file %u of %u", (unsigned long long)r, c->owner[r], F); } cnt[c->owner[r]]++; }
        for (uint32_t k = 0; k < F; k++) if (cnt[k]) { to[k] = F2; size[F2++] = cnt[k]; } else to[k] = PLK_NONE32;      /* a file that gets no rows is not made */
        const uint32_t p0 = vpt_parts(pl, F2, size);
        pl->slot = (uint32_t *)box_xmalloc((size_t)R * 4);
        for (uint64_t r = 0; r < R; r++) { const uint32_t k = to[c->owner[r]]; pl->slot[r] = k; VptPart *p = &pl->part[p0 + k]; p->rows[p->n++] = r; }
        for (uint64_t k = 0, place = 0; k < F2; k++) { vpt_part_tile(&pl->part[p0 + k], place, size[k], 0, (uint32_t)k); place += size[k]; }
        free(cnt); free(size); free(to);
        pl->group = PLK_GROUP_MAP; pl->files = F2;
        return VU_OK;
    }
    default: return vu_fail(err, errlen, VU_E_ARG, "no such way to cut rows: %d", c->rows);
    }
}

/* ================================================================ writing: files */

static inline void vpt_p32(uint8_t *p, uint32_t v) { for (int k = 0; k < 4; k++) p[k] = (uint8_t)(v >> 8 * k); }
static void vpt_tile_le(uint8_t *o, const PlkTile *t) {
    vpt_p32(o, t->file); vpt_p32(o + 4, t->set); pgen_put64(o + 8, t->first_row); pgen_put64(o + 16, t->row_ids); pgen_put64(o + 24, t->rows); pgen_put64(o + 32, t->first_local);
    vpt_p32(o + 40, t->db); vpt_p32(o + 44, t->table); pgen_put64(o + 48, t->image_off); pgen_put64(o + 56, t->image_len); vpt_p32(o + 64, t->group); vpt_p32(o + 68, t->slot);
}
static void vpt_group_le(uint8_t *o, const PlkGroup *g) {
    vpt_p32(o, g->set); vpt_p32(o + 4, g->kind); pgen_put64(o + 8, g->first_row); pgen_put64(o + 16, g->n); pgen_put64(o + 24, g->rows); pgen_put64(o + 32, g->seed);
    vpt_p32(o + 40, g->files); vpt_p32(o + 44, g->first_tile); vpt_p32(o + 48, g->map_file); vpt_p32(o + 52, g->map_table); pgen_put64(o + 56, g->zero);
}
/* the extension record "vcol.part" (section 17): version 1 | table id | columns | tiles | column ids, to 8 | per tile its 72 bytes and, with a group, the 64 of the group */
static uint8_t *vpt_part_rec(uint32_t table, const uint32_t *col, uint32_t nc, const PlkTile *t, uint32_t nt, const PlkGroup *g, uint64_t *len) {
    const uint64_t head = 16 + ((uint64_t)nc * 4 + 7) / 8 * 8, per = 72 + (g ? 64 : 0);
    *len = head + (uint64_t)nt * per;
    uint8_t *b = (uint8_t *)box_xcalloc((size_t)*len + 8);
    vpt_p32(b, 1); vpt_p32(b + 4, table); vpt_p32(b + 8, nc); vpt_p32(b + 12, nt);
    for (uint32_t k = 0; k < nc; k++) vpt_p32(b + 16 + 4 * k, col[k]);
    for (uint32_t k = 0; k < nt; k++) { vpt_tile_le(b + head + k * per, &t[k]); if (g) vpt_group_le(b + head + k * per + 72, g); }
    return b;
}
/* what a partition file says about itself, two extension records in its image: "vcol.part", and "vcol.part.table": version u32 = 1 | how the table is cut | length of its name |
 * length of its rule | the name, the rule. With them the lookup file can be made again whole (vpt_rebuild). A join and a fold of the file carry both along, the latest wins */
#define VPT_EXT_PART "vcol.part"
#define VPT_EXT_TABLE "vcol.part.table"
typedef struct { uint8_t *part, *table; uint64_t part_len, table_len; } VptSay;
static void vpt_say_free(VptSay *y) { free(y->part); free(y->table); memset(y, 0, sizeof *y); }
static void vpt_say_table(VptSay *y, const void *name, uint32_t name_len, const void *rule, uint32_t rule_len, uint32_t cut) {
    y->table_len = 16 + (uint64_t)name_len + rule_len;
    y->table = (uint8_t *)box_xmalloc((size_t)y->table_len);
    vpt_p32(y->table, 1); vpt_p32(y->table + 4, cut); vpt_p32(y->table + 8, name_len); vpt_p32(y->table + 12, rule_len);
    if (name_len) memcpy(y->table + 16, name, name_len);
    if (rule_len) memcpy(y->table + 16 + name_len, rule, rule_len);
}
/* the same for a table that is in the set */
static int vpt_say_of(const VptSet *s, const PlkTable *t, VptSay *y, char *err, size_t errlen) {
    const uint8_t *p;
    if (plk_text(s->p, t->name_off, (uint64_t)t->name_len + t->db_name_len + t->rule_len, &p)) return vu_fail(err, errlen, VU_E_CORRUPT, "the name of table %u is outside of 'texts'", t->id);
    vpt_say_table(y, p, t->name_len, p + t->name_len + t->db_name_len, t->rule_len, t->cut);
    return VU_OK;
}
/* the caller's settings with these records; part: 0 when the stamp brings "vcol.part". Records of the caller that belong to a column are left out: its columns are cut into
 * other files. *own: free() after the write */
static W5Write vpt_w_say(const W5Write *w, const VptSay *y, int part, W5Ext **own) {
    W5Write o = *w;
    W5Ext *x = (W5Ext *)box_xcalloc(((size_t)w->next + 2) * sizeof *x);
    uint32_t n = 0;
    for (uint32_t k = 0; w->ext && k < w->next; k++) if (w->ext[k].column < 0) x[n++] = w->ext[k];
    if (part) x[n++] = (W5Ext){(const uint8_t *)VPT_EXT_PART, sizeof VPT_EXT_PART - 1, -1, 0, 0, y->part, y->part_len};
    if (y->table) x[n++] = (W5Ext){(const uint8_t *)VPT_EXT_TABLE, sizeof VPT_EXT_TABLE - 1, -1, 0, 0, y->table, y->table_len};
    o.ext = n ? x : NULL; o.next = n;
    o.purge = W5_PURGE_LATER; o.max_changes = UINT32_MAX;             /* as in vpt_w_plain */
    *own = x;
    return o;
}
/* settings for update and delete: no extension records, for a fold on the way would keep them instead of those of the file */
static W5Write vpt_w_plain(const W5Write *w) {
    W5Write o;
    if (w) o = *w; else w5_write_defaults(&o);
    o.ext = NULL; o.next = 0;
    o.purge = W5_PURGE_LATER; o.max_changes = UINT32_MAX;             /* the file is not written anew by itself: vpt_clean does it, with a record of the lookup file */
    return o;
}
/* a new table with its first rows in a database file that is there; the record stands in their image */
static int vpt_db_table(const char *path, const char *dbn, const char *tn, const W5In *in, uint32_t n, const W5Write *w, const VptSay *y, char *err, size_t errlen) {
    Vdb *d = NULL;
    VdbOpt o;
    memset(&o, 0, sizeof o);
    int rc = vdb_open(path, &o, &d, err, errlen);
    if (rc) return rc;
    VdbTable t;
    memset(&t, 0, sizeof t);
    t.name = tn;                                                      /* its columns come with its first rows */
    if (!(rc = vdb_use(d, dbn, err, errlen))) rc = vdb_create(d, &t, err, errlen);
    char e2[200];
    const int rc2 = vdb_close(d, rc ? e2 : err, rc ? sizeof e2 : errlen);
    if (!rc) rc = rc2;
    if (rc) return rc;
    char *addr = vdb_address(path, dbn, tn);
    uint64_t gen = 0;
    W5Ext *own;
    const W5Write ww = vpt_w_say(w, y, 1, &own);
    if (w5_append(addr, in, n, &ww, &gen, err, errlen)) rc = vpt_w5(err, VU_E_IO);
    free(own); free(addr);
    return rc;
}
/* a free name beside the lookup file: "<table>-<what>-p<number>.vcol", with "-1", "-2" .. when a file has it (one the lookup file does not know is never touched) */
static char *vpt_new_path(const VptSet *s, const char *sname, const char *what, uint64_t number, char **rel) {
    char b[256];
    for (uint32_t t = 0; t < 1000; t++) {
        if (t) snprintf(b, sizeof b, "%s-%s-p%llu-%u.vcol", sname, what, (unsigned long long)number, t);
        else snprintf(b, sizeof b, "%s-%s-p%llu.vcol", sname, what, (unsigned long long)number);
        char *full = vu_path(s->rdir, b);
        if (!vu_exists(full)) { *rel = vpt_dup(b, strlen(b)); return full; }
        free(full);
    }
    return NULL;
}
static void vpt_unlink(const char *path) { if (v9_unlink(path) && errno != ENOENT) VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: could not be removed: %s", path, strerror(errno)); }
/* a new partition file: an image, or (tn not NULL) a database file with one table tn in database dbn. When it fails nothing of it is left */
static int vpt_write_file(const VptSet *s, const char *path, const char *dbn, const char *tn, const W5In *in, uint32_t n, const W5Write *w, uint64_t number, int maps, uint64_t bytes, uint64_t rows,
                          const VptSay *y, char *err, size_t errlen) {
    W5Stamp st;
    memset(&st, 0, sizeof st);
    int rc = vpt_salt_new(bytes, tn ? 0 : rows, tn ? 0 : n, st.salt, err, errlen);
    if (!rc) rc = vpt_id_new(s, number, tn ? PTN_KIND_DB : PTN_KIND_IMAGE, maps, st.id, err, errlen);
    if (rc) return rc;
    if (!tn) {
        st.part = y->part; st.part_len = y->part_len;
        W5Ext *own;
        const W5Write ww = vpt_w_say(w, y, 0, &own);
        V9Share share = {v9_part_here(), rows * PART_TELL, 0};
        if (share.p) v9_share = &share;
        rc = w5_write_stamped(path, in, n, &ww, &st, err, errlen) ? vpt_w5(err, VU_E_IO) : VU_OK;
        if (share.p) { v9_share = NULL; v9_share_end(&share); }
        free(own);
        return rc;
    }
    if ((rc = vdb_init_stamped(path, dbn, &st, err, errlen))) return rc;
    if ((rc = vpt_db_table(path, dbn, tn, in, n, w, y, err, errlen))) vpt_unlink(path);
    return rc;
}
/* the row of a new file, from the file */
static int vpt_new_row(const VptSet *s, VptAdd *a, const char *path, const char *rel, uint32_t flags, uint32_t tiles, PlkFile *r, char *err, size_t errlen) {
    memset(r, 0, sizeof *r);
    const int rc = vpt_facts(path, r, err, errlen);
    if (rc) return rc;
    r->flags = flags; r->state = plk_head(s->p)->state + 1; r->time = vu_now_ms();
    r->name_len = (uint32_t)strlen(rel); r->name_off = vpt_add_text(s, a, rel, r->name_len);
    r->tiles = tiles; r->current = PLK_NONE64;
    return VU_OK;
}
static void vpt_unlink_all(char **paths, uint64_t n) { for (uint64_t k = 0; k < n; k++) if (paths[k]) { vpt_unlink(paths[k]); free(paths[k]); } }
/* the new files of a record take their places in the set */
static void vpt_place_new(VptSet *s, uint64_t first, char **paths, uint64_t n) {
    char real[PATH_MAX + 1];
    for (uint64_t k = 0; k < n && first + k < s->nf; k++) {
        if (!paths[k]) continue;
        const char *p = v9_realpath(paths[k], real) ? real : paths[k];
        free(s->f[first + k].path);
        s->f[first + k].path = vpt_dup(p, strlen(p)); s->f[first + k].state = VPT_F_GOOD;
    }
    vpt_ht_build(s);
}
typedef struct { const uint8_t *p; uint32_t n, k; } VptName;
static int vpt_name_cmp(const void *x, const void *y) {
    const VptName *a = (const VptName *)x, *b = (const VptName *)y;
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    return memcmp(a->p, b->p, a->n);
}
static int vpt_names_ok(const W5In *in, uint32_t n, char *err, size_t errlen) {      /* every column a name, none twice */
    VptName *x = (VptName *)box_xmalloc(((size_t)n + 1) * sizeof *x);
    int rc = VU_OK;
    for (uint32_t k = 0; k < n && !rc; k++) { if (!in[k].name || !in[k].name_len) rc = vu_fail(err, errlen, VU_E_ARG, "column %u has no name", k); x[k].p = in[k].name; x[k].n = in[k].name_len; x[k].k = k; }
    if (!rc) qsort(x, n, sizeof *x, vpt_name_cmp);
    for (uint32_t k = 1; k < n && !rc; k++) if (!vpt_name_cmp(&x[k - 1], &x[k])) rc = vu_fail(err, errlen, VU_E_ARG, "two columns are named '%.*s'", (int)x[k].n, (const char *)x[k].p);
    free(x);
    return rc;
}
/* a set does what all its files allow, and nothing is begun before all were asked */
static int vpt_may(const VptSet *s, uint32_t need, char *err, size_t errlen) {
    for (uint64_t k = 0; k < s->nf; k++) if (s->f[k].path && s->f[k].state == VPT_F_GOOD && may_go(s->f[k].path, need, err, errlen)) return VU_E_PERM;
    return VU_OK;
}
static int vpt_writer(const VptSet *s, char *err, size_t errlen) { return s && (s->flags & VPT_WRITE) ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "the set is not open for changes"); }
/* the name of a table inside a database file: that of the set where a database takes it, else the one of its files */
static const char *vpt_db_tname(const char *name, const char *sname) { char e[100]; return strchr(name, '#') || vr_name_ok(name, e, sizeof e) ? sname : name; }

/* ================================================================ map files: writing, deleted rows */

#define VPT_DB_DATA "main"                                            /* the database in a data file, and in a map file */
#define VPT_DB_MAP "map"
static void vpt_in_num(W5In *c, const char *name, uint64_t rows, int width, const void *v) {
    memset(c, 0, sizeof *c);
    c->kind = W5I_NUMBERS; c->name = (const uint8_t *)name; c->name_len = (uint32_t)strlen(name); c->rows = rows; c->nk = 'u'; c->nw = width; c->values = v;
}
/* a column of vectors of unsigned numbers: one length for all (fixed), or a length per row */
static void vpt_in_vec(W5In *c, const char *name, uint64_t rows, int width, const void *data, const uint32_t *fixed, const uint32_t *each) {
    memset(c, 0, sizeof *c);
    c->kind = W5I_ARRAY; c->name = (const uint8_t *)name; c->name_len = (uint32_t)strlen(name); c->rows = rows;
    c->arr.code = 0xE4; c->arr.ek = 'u'; c->arr.ew = width; c->arr.data = data; c->arr.ndim = 1; c->arr.shape = fixed; c->arr.shapes = each;
}
/* a new map file for n rows in F slots: 'owner' from slot[] (NULL: a formula group, no 'owner'), 'blocks' with the nx deleted rows x[] (rising) in it */
static int vpt_map_write(const VptSet *s, const char *path, uint64_t number, uint32_t table, const uint32_t *slot, uint64_t n, uint32_t F, const uint64_t *x, uint64_t nx, char *err, size_t errlen) {
    const uint64_t nb = vpt_nblock(n);
    uint64_t *before = (uint64_t *)box_xcalloc((size_t)nb * F * 8 + 8), *cnt = (uint64_t *)box_xcalloc((size_t)F * 8 + 8);
    uint16_t *gone = (uint16_t *)box_xmalloc((size_t)nx * 2 + 8);
    uint32_t *len = (uint32_t *)box_xcalloc((size_t)nb * 4 + 8), *live = (uint32_t *)box_xmalloc((size_t)nb * 4 + 8);
    for (uint64_t b = 0, q = 0; b < nb; b++) {
        const uint64_t lo = b * VPT_BLOCK, hi = n - lo < VPT_BLOCK ? n : lo + VPT_BLOCK;
        if (slot) { memcpy(before + b * F, cnt, (size_t)F * 8); for (uint64_t r = lo; r < hi; r++) cnt[slot[r]]++; }
        for (; q < nx && x[q] < hi; q++) { gone[q] = (uint16_t)(x[q] - lo); len[b]++; }
        live[b] = (uint32_t)(hi - lo) - len[b];
    }
    W5Write w;
    w5_write_defaults(&w);                                            /* not the caller's settings: they are for the caller's columns */
    VptSay y;
    memset(&y, 0, sizeof y);
    y.part = vpt_part_rec(table, NULL, 0, NULL, 0, NULL, &y.part_len);
    W5In blk[3], own;
    vpt_in_vec(&blk[0], "before", nb, 8, before, &F, NULL);
    vpt_in_vec(&blk[1], "gone", nb, 2, gone, NULL, len);
    vpt_in_num(&blk[2], "live", nb, 4, live);
    const uint64_t bytes = nb * F * 8 + nx * 2 + nb * 4;
    int rc;
    if (slot) {
        const int wd = F <= 256 ? 1 : F <= 65536 ? 2 : 4;
        uint8_t *v = (uint8_t *)box_xmalloc((size_t)n * (size_t)wd + 8);
        for (uint64_t r = 0; r < n; r++) { if (wd == 1) v[r] = (uint8_t)slot[r]; else if (wd == 2) { const uint16_t y = (uint16_t)slot[r]; memcpy(v + 2 * r, &y, 2); } else memcpy(v + 4 * r, &slot[r], 4); }
        vpt_in_num(&own, "owner", n, wd, v);
        rc = vpt_write_file(s, path, VPT_DB_MAP, "owner", &own, 1, &w, number, 1, bytes + n * (uint64_t)wd, n, &y, err, errlen);
        free(v);
        if (!rc && (rc = vpt_db_table(path, VPT_DB_MAP, "blocks", blk, 3, &w, &y, err, errlen))) vpt_unlink(path);
    } else rc = vpt_write_file(s, path, VPT_DB_MAP, "blocks", blk, 3, &w, number, 1, bytes, nb, &y, err, errlen);
    vpt_say_free(&y); free(before); free(cnt); free(gone); free(len); free(live);
    return rc;
}
/* deleted rows of a group with a map: what its 'blocks' are to be. Read before anything is written, written after the data files */
typedef struct { uint64_t start, count; uint16_t *gone; uint32_t *len, *live; } VptBlkRun;
typedef struct { uint32_t file; char *addr; VptBlkRun *r; uint32_t nr; } VptBlk;
static void vpt_blk_free(VptBlk *k) { for (uint32_t q = 0; q < k->nr; q++) { free(k->r[q].gone); free(k->r[q].len); free(k->r[q].live); } free(k->r); free(k->addr); memset(k, 0, sizeof *k); }
static int vpt_blk_read(VptSet *s, uint32_t group, const uint64_t *x, uint64_t nx, VptBlk *k, char *err, size_t errlen) {
    uint64_t ng;
    const PlkGroup g = vpt_grows(s, &ng)[group];
    VptMap *m;
    VptH *blk;
    memset(k, 0, sizeof *k);
    int rc = vpt_map_open(s, group, &m, NULL, &blk, err, errlen);
    if (rc) return rc;
    if (!blk) return vu_fail(err, errlen, VU_E_CORRUPT, "the map of group %u has no 'blocks'", group);
    k->file = g.map_file; k->addr = vpt_dup(blk->addr, strlen(blk->addr));
    for (uint64_t q = 0; q < nx && !rc;) {                            /* blocks near each other are one write: up to 16 between them are written as they are */
        uint64_t e = q + 1;
        while (e < nx && x[e] / VPT_BLOCK - x[e - 1] / VPT_BLOCK <= 16) e++;
        const uint64_t b0 = x[q] / VPT_BLOCK, nb = x[e - 1] / VPT_BLOCK - b0 + 1;
        k->r = (VptBlkRun *)conv_xrealloc(k->r, ((size_t)k->nr + 1) * sizeof *k->r);
        VptBlkRun *r = &k->r[k->nr++];
        r->start = b0; r->count = nb; r->gone = NULL;
        r->len = (uint32_t *)box_xcalloc((size_t)nb * 4); r->live = (uint32_t *)box_xcalloc((size_t)nb * 4);
        uint64_t have = 0;
        for (uint64_t b = b0; b < b0 + nb && !rc; b++) {
            if ((rc = vpt_gone(m, blk, b, err, errlen))) break;
            const uint64_t lo = b * VPT_BLOCK, size = g.n - lo < VPT_BLOCK ? g.n - lo : VPT_BLOCK;
            uint64_t z = q;
            while (z < e && x[z] < lo + size) z++;
            r->gone = (uint16_t *)conv_xrealloc(r->gone, (size_t)(have + m->ngone + (z - q)) * 2 + 8);
            uint16_t *o = r->gone + have;
            uint64_t c = 0;
            for (uint32_t i = 0; i < m->ngone || q < z;) {            /* two rising lists into one */
                const uint32_t a = i < m->ngone ? m->gone[i] : UINT32_MAX, y = q < z ? (uint32_t)(x[q] - lo) : UINT32_MAX;
                o[c++] = (uint16_t)(a <= y ? a : y);
                i += a <= y; q += y <= a;
            }
            if (c > size) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: block %llu has more deleted rows than rows", blk->addr, (unsigned long long)b); break; }
            r->len[b - b0] = (uint32_t)c; r->live[b - b0] = (uint32_t)(size - c);
            have += c;
        }
        q = e;
    }
    if (rc) vpt_blk_free(k);
    return rc;
}
static int vpt_blk_write(VptSet *s, const VptBlk *k, char *err, size_t errlen) {
    W5Write w;
    w5_write_defaults(&w);
    vpt_drop(&s->f[k->file]);
    for (uint32_t q = 0; q < k->nr; q++) {
        const VptBlkRun *r = &k->r[q];
        W5In c[2];
        vpt_in_vec(&c[0], "gone", r->count, 2, r->gone, NULL, r->len);
        vpt_in_num(&c[1], "live", r->count, 4, r->live);
        perm_pass++;                                                  /* where rows lie is no value of the user: vpt_may was asked for the change itself */
        const int bad = w5_update(k->addr, r->start, c, 2, &w, err, errlen);
        perm_pass--;
        if (bad) return vpt_w5(err, VU_E_IO);
    }
    return VU_OK;
}

/* the tiles of table (db, table) of a file, as they stand after a change: tile `put` (row put_at) replaced, `add` added (either may be NULL) */
static PlkTile *vpt_file_tiles(const VptSet *s, uint64_t file, uint32_t db, uint32_t table, const PlkTile *put, uint64_t put_at, const PlkTile *add, uint32_t *n) {
    uint64_t nt;
    const PlkTile *ti = vpt_trows(s, &nt);
    PlkTile *o = (PlkTile *)box_xmalloc((size_t)(nt + 2) * sizeof *o);
    uint32_t m = 0;
    for (uint64_t k = 0; k < nt; k++) if (ti[k].file == file && ti[k].db == db && ti[k].table == table) o[m++] = put && k == put_at ? *put : ti[k];
    if (add) o[m++] = *add;
    *n = m;
    return o;
}

/* ================================================================ row ids whose rows are all deleted */

#define VPT_DB_GONE "gone"
/* A file (or a table in a database file) that lost all its rows holds nothing any more, but its row ids stay taken, and somebody has to say that they were deleted and are
 * not missing. That is a small sealed database file "<table>-gone-p<number>.vcol": in its database "gone" one table for each of them, with the "vcol.part" of the tiles that
 * were there, 0 rows left, and as rows the columns of their set (id, dtype, name). The tiles of the lookup file move to it; the file itself has none and is removed */
typedef struct { uint32_t file, db, table; } VptDead;
static uint32_t *vpt_set_ids(const VptSet *s, uint32_t set, uint32_t *n) {      /* the column ids of a set; free() */
    uint64_t ns, nn;
    const PlkSet *c = &((const PlkSet *)plk_rows(s->p, PLK_SEC_SETS, &ns))[set];
    const uint32_t *num = (const uint32_t *)plk_rows(s->p, PLK_SEC_NUMBERS, &nn);
    uint32_t *o = (uint32_t *)box_xmalloc((size_t)c->columns * 4 + 4);
    for (uint32_t k = 0; k < c->columns; k++) o[k] = c->flags & PLK_SET_RUN ? c->first + k : num[c->first + k];
    *n = c->columns;
    return o;
}
static int vpt_gone_write(VptSet *s, const char *path, uint64_t number, const PlkTable *t, const VptDead *d, uint32_t nd, char *err, size_t errlen) {
    uint64_t ng, nc;
    const PlkGroup *gr = vpt_grows(s, &ng);
    const PlkColumn *cols = (const PlkColumn *)plk_rows(s->p, PLK_SEC_COLUMNS, &nc);
    W5Write w;
    w5_write_defaults(&w);
    int rc = VU_OK;
    for (uint32_t k = 0; k < nd && !rc; k++) {
        uint32_t nt = 0, n = 0;
        PlkTile *tl = vpt_file_tiles(s, d[k].file, d[k].db, d[k].table, NULL, 0, NULL, &nt);
        if (!nt) { free(tl); return vu_fail(err, errlen, VU_E_CORRUPT, "file %u has no tiles", d[k].file); }
        const PlkGroup *g = NULL;
        for (uint32_t q = 0; q < nt; q++) { tl[q].rows = 0; tl[q].image_off = tl[q].image_len = 0; if (tl[q].group != PLK_NONE32) g = &gr[tl[q].group]; }
        uint32_t *id = vpt_set_ids(s, tl[0].set, &n), *ty = (uint32_t *)box_xcalloc((size_t)n * 4 + 4);
        uint64_t *ends = (uint64_t *)box_xcalloc((size_t)n * 8 + 8);
        VptBuf nm = {0};
        VptSay y;
        memset(&y, 0, sizeof y);
        for (uint32_t q = 0; q < n && !rc; q++) {
            const int64_t x = plk_column(s->p, t->id, id[q]);
            const uint8_t *p;
            if (x < 0 || plk_text(s->p, cols[x].name_off, cols[x].name_len, &p)) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "table %u has no column %u", t->id, id[q]); break; }
            ty[q] = cols[x].dtype; vpt_buf_add(&nm, p, cols[x].name_len); ends[q] = nm.n;
        }
        if (!rc) rc = vpt_say_of(s, t, &y, err, errlen);
        if (!rc) {
            y.part = vpt_part_rec(t->id, id, n, tl, nt, g, &y.part_len);
            W5In c[3];
            char tn[24];
            snprintf(tn, sizeof tn, "gone%u", k);
            vpt_in_num(&c[0], "id", n, 4, id); vpt_in_num(&c[1], "dtype", n, 4, ty);
            memset(&c[2], 0, sizeof c[2]);
            c[2].kind = W5I_TEXT; c[2].name = (const uint8_t *)"name"; c[2].name_len = 4; c[2].rows = n; c[2].bytes = nm.p; c[2].ends = ends;
            if (!k) rc = vpt_write_file(s, path, VPT_DB_GONE, tn, c, 3, &w, number, 0, nm.n + 8ull * n, n, &y, err, errlen);
            else if ((rc = vpt_db_table(path, VPT_DB_GONE, tn, c, 3, &w, &y, err, errlen))) vpt_unlink(path);
        }
        vpt_say_free(&y); free(nm.p); free(ends); free(ty); free(id); free(tl);
    }
    return rc;
}

/* ================================================================ a new table */

int vpt_write_table(VptSet *s, const char *name, const W5In *in, uint32_t n, const VptCut *cut, const W5Write *w, uint32_t *table, char *err, size_t errlen) {
    VU_ERR;
    int rc = vpt_writer(s, err, errlen);
    if (!rc) rc = vpt_may(s, VCOL_MAY_CREATE | VCOL_MAY_PARTITION, err, errlen);
    if (rc) return rc;
    if (!name || !*name || !in || !n) return vu_fail(err, errlen, VU_E_ARG, "a table needs a name and columns");
    const uint64_t R = in[0].rows;
    if (!R) return vu_fail(err, errlen, VU_E_ARG, "a table without rows");
    for (uint32_t k = 0; k < n; k++) if (in[k].rows != R) return vu_fail(err, errlen, VU_E_ARG, "column %u has %llu rows, the first %llu", k, (unsigned long long)in[k].rows, (unsigned long long)R);
    if ((rc = vpt_names_ok(in, n, err, errlen))) return rc;
    if (vpt_table(s, name) >= 0) return vu_fail(err, errlen, VU_E_EXISTS, "the set has a table '%s' already", name);
    VptCut def;
    memset(&def, 0, sizeof def);
    def.cut = -1;
    const VptCut *c = cut ? cut : &def;
    W5Write dw;
    if (!w) { w5_write_defaults(&dw); w = &dw; }
    if (w->forget_order) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "forget_order: a partition file has to know the order its rows were given in");
    if (c->db && w->fec_pct) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a database file cannot have error correction yet");
    const uint32_t ns = c->set_of ? c->nsets : 1;
    if (!ns || ns > n) return vu_fail(err, errlen, VU_E_ARG, "%u column sets for %u columns", ns, n);
    uint64_t *bs = (uint64_t *)box_xcalloc((size_t)ns * 8), bmax = 0;
    uint32_t *used = (uint32_t *)box_xcalloc((size_t)ns * 4);
    for (uint32_t k = 0; k < n && !rc; k++) { const uint32_t x = c->set_of ? c->set_of[k] : 0; if (x >= ns) rc = vu_fail(err, errlen, VU_E_ARG, "column %u: column set %u of %u", k, x, ns); else { used[x]++; bs[x] += vpt_in_bytes(&in[k]); } }
    for (uint32_t k = 0; k < ns && !rc; k++) { if (!used[k]) rc = vu_fail(err, errlen, VU_E_ARG, "column set %u has no columns", k); if (bs[k] > bmax) bmax = bs[k]; }
    free(bs); free(used);
    if (rc) return rc;
    VptPlan pl;
    if ((rc = vpt_plan_make(s, c, R, bmax / R ? bmax / R : 1, &pl, err, errlen))) { vpt_plan_free(&pl); return rc; }

    uint64_t ntab, ncol, nset, nnum, ntile, ngrp, nfile;
    const PlkTable *tabs = (const PlkTable *)plk_rows(s->p, PLK_SEC_TABLES, &ntab);
    plk_rows(s->p, PLK_SEC_COLUMNS, &ncol); plk_rows(s->p, PLK_SEC_SETS, &nset); plk_rows(s->p, PLK_SEC_NUMBERS, &nnum);
    plk_rows(s->p, PLK_SEC_TILES, &ntile); plk_rows(s->p, PLK_SEC_GROUPS, &ngrp); plk_rows(s->p, PLK_SEC_FILES, &nfile);
    uint32_t tid = 0;
    for (uint64_t k = 0; k < ntab; k++) if (tabs[k].id >= tid) tid = tabs[k].id + 1;
    const PlkHead *h = plk_head(s->p);
    const uint64_t number0 = h->next_part, nnew = (uint64_t)ns * pl.np + (pl.group == PLK_GROUP_MAP);
    char sname[80];
    vpt_safe(name, sname, sizeof sname);
    const char *dbt = c->db ? vpt_db_tname(name, sname) : NULL;       /* the table inside each database file */
    char **written = (char **)box_xcalloc(((size_t)nnew + 1) * sizeof *written);
    PlkFile *fr = (PlkFile *)box_xcalloc(((size_t)nnew + 1) * sizeof *fr);
    uint32_t *cidx = (uint32_t *)box_xmalloc(((size_t)n + 1) * 4), *dt = (uint32_t *)box_xcalloc(((size_t)n + 1) * 4);
    VptAdd a;
    memset(&a, 0, sizeof a);
    PlkLog l;
    plk_log_init(&l);
    /* the name of the table, then its rule, back to back (section 7) */
    const uint32_t name_len = (uint32_t)strlen(name), rule_len = c->rule ? (uint32_t)strlen(c->rule) : 0;
    const uint32_t how = c->cut >= 0 ? (uint32_t)c->cut : c->rows == VPT_ROWS_RANGES || c->rows == VPT_ROWS_MAP ? PLK_CUT_CALLER : c->rows == VPT_ROWS_SHUFFLED ? PLK_CUT_SHUFFLED : PLK_CUT_ORDER;
    const uint64_t name_off = vpt_add_text(s, &a, name, name_len);
    if (rule_len) vpt_add_text(s, &a, c->rule, rule_len);
    uint64_t tile_at = ntile, nums = 0;
    V9Part tell; v9_part_begin(&tell, "packing", c->db ? 0 : R * ns * PART_TELL);
    PlkGroup *gs = (PlkGroup *)box_xcalloc(((size_t)ns + 1) * sizeof *gs);
    for (uint32_t ss = 0; ss < ns && !rc; ss++) {
        uint32_t ncs = 0;
        for (uint32_t k = 0; k < n; k++) if ((c->set_of ? c->set_of[k] : 0) == ss) cidx[ncs++] = k;      /* column id = its place in the input */
        PlkGroup g;
        memset(&g, 0, sizeof g);
        const uint64_t first_tile = tile_at;
        if (pl.group) {
            g.set = (uint32_t)(nset + ss); g.kind = pl.group; g.first_row = 0; g.n = R; g.rows = R; g.seed = pl.group == PLK_GROUP_FORMULA ? pl.seed : 0;
            g.files = pl.np; g.first_tile = (uint32_t)tile_at;
            g.map_file = pl.group == PLK_GROUP_MAP ? (uint32_t)(nfile + (uint64_t)ns * pl.np) : PLK_NONE32; g.map_table = PLK_NONE32;
        }
        gs[ss] = g;
        W5In *pk = (W5In *)box_xcalloc(((size_t)ncs + 1) * sizeof *pk);
        for (uint32_t k = 0; k < pl.np && !rc; k++) {
            const VptPart *p = &pl.part[k];
            const uint64_t fi = (uint64_t)ss * pl.np + k, number = number0 + fi;
            PlkTile *t = (PlkTile *)box_xmalloc(((size_t)p->nt + 1) * sizeof *t);
            for (uint32_t q = 0; q < p->nt; q++) {
                t[q] = p->t[q]; t[q].file = (uint32_t)(nfile + fi); t[q].set = (uint32_t)(nset + ss);
                if (t[q].slot != PLK_NONE32) t[q].group = (uint32_t)(ngrp + (pl.group ? ss : 0));
            }
            W5Keep keep;
            memset(&keep, 0, sizeof keep);
            uint64_t bytes = 0;
            const int whole = pl.np == 1 && p->n == R && !pl.group;   /* all rows in their order: nothing to pick */
            for (uint32_t j = 0; j < ncs && !rc; j++) {
                if (whole) pk[j] = in[cidx[j]];
                else if (in_pick(&in[cidx[j]], p->rows, p->n, &pk[j], &keep, err, errlen)) rc = vpt_w5(err, VU_E_DATA);
                if (!rc) bytes += vpt_in_bytes(&pk[j]);
            }
            VptSay y;
            memset(&y, 0, sizeof y);
            y.part = vpt_part_rec(tid, cidx, ncs, t, p->nt, pl.group ? &g : NULL, &y.part_len);
            vpt_say_table(&y, name, name_len, c->rule, rule_len, how);
            char what[16], *rel = NULL, *path = NULL;
            snprintf(what, sizeof what, "s%u", ss);
            if (!rc && !(path = vpt_new_path(s, sname, what, number, &rel))) rc = vu_fail(err, errlen, VU_E_EXISTS, "no free name for a file of table '%s'", name);
            if (!rc && !(rc = vpt_write_file(s, path, VPT_DB_DATA, dbt, pk, ncs, w, number, 0, bytes, p->n, &y, err, errlen))) { written[fi] = path; path = NULL; rc = vpt_new_row(s, &a, written[fi], rel, c->db ? PLK_FILE_DB : 0, p->nt, &fr[fi], err, errlen); }
            if (!rc && c->db) {                                       /* the tiles name the table inside the file by its numbers, known only now */
                uint32_t dn = 0, tn = 0;
                rc = vpt_db_numbers(written[fi], dbt, &dn, &tn, err, errlen);
                for (uint32_t q = 0; q < p->nt; q++) { t[q].db = dn; t[q].table = tn; }
            }
            if (!rc) { vpt_buf_add(&a.sec[PLK_SEC_TILES], t, (uint64_t)p->nt * sizeof *t); tile_at += p->nt; }
            free(path); free(rel); vpt_say_free(&y); free(t);
            w5b_keep_free(&keep);
        }
        free(pk);
        if (rc) break;
        PlkSet st;
        memset(&st, 0, sizeof st);
        st.table = (uint32_t)ntab; st.columns = ncs; st.first_tile = (uint32_t)first_tile; st.tiles = (uint32_t)(tile_at - first_tile);
        int run = 1;
        for (uint32_t j = 1; j < ncs; j++) if (cidx[j] != cidx[0] + j) run = 0;
        if (run) { st.first = cidx[0]; st.flags = PLK_SET_RUN; }
        else { st.first = (uint32_t)(nnum + nums); vpt_buf_add(&a.sec[PLK_SEC_NUMBERS], cidx, (uint64_t)ncs * 4); nums += ncs; }
        vpt_buf_add(&a.sec[PLK_SEC_SETS], &st, sizeof st);
        /* the types, as the first file of the set has them */
        const char *f0 = written[(uint64_t)ss * pl.np];
        char *ad = dbt ? vdb_address(f0, VPT_DB_DATA, dbt) : vpt_dup(f0, strlen(f0));
        W5Many *m = w5set_open(ad, 2, err, errlen);
        free(ad);
        if (!m) { rc = vpt_w5(err, VU_E_IO); break; }
        for (uint32_t j = 0; j < ncs; j++) { const int64_t x = w5set_find_name(m, in[cidx[j]].name, in[cidx[j]].name_len); dt[cidx[j]] = x < 0 ? 0 : w5set_dtype(m, (uint32_t)x); }
        w5set_close(m);
    }
    v9_part_end(&tell);
    /* the map file of a map group (one for all column sets, their rows are cut the same way), then the groups, which name its table 'owner' */
    uint32_t map_table = PLK_NONE32;
    if (!rc && pl.group == PLK_GROUP_MAP) {
        const uint64_t fi = (uint64_t)ns * pl.np, number = number0 + fi;
        uint32_t dn = 0;
        char *rel = NULL, *path = vpt_new_path(s, sname, "map", number, &rel);
        if (!path) rc = vu_fail(err, errlen, VU_E_EXISTS, "no free name for the map of table '%s'", name);
        else if (!(rc = vpt_map_write(s, path, number, tid, pl.slot, R, pl.files, NULL, 0, err, errlen))) {
            written[fi] = path; path = NULL;
            if (!(rc = vpt_new_row(s, &a, written[fi], rel, PLK_FILE_MAPS | PLK_FILE_DB, 0, &fr[fi], err, errlen))) rc = vpt_db_numbers(written[fi], "owner", &dn, &map_table, err, errlen);
        }
        free(path); free(rel);
    }
    for (uint32_t ss = 0; ss < ns && !rc && pl.group; ss++) { gs[ss].map_table = map_table; vpt_buf_add(&a.sec[PLK_SEC_GROUPS], &gs[ss], sizeof *gs); }
    if (!rc) {
        for (uint32_t k = 0; k < n; k++) {
            PlkColumn col;
            memset(&col, 0, sizeof col);
            col.id = k; col.dtype = dt[k]; col.set = (uint32_t)(nset + (c->set_of ? c->set_of[k] : 0)); col.table = (uint32_t)ntab;
            col.name_len = in[k].name_len; col.name_off = vpt_add_text(s, &a, (const char *)in[k].name, in[k].name_len);
            vpt_buf_add(&a.sec[PLK_SEC_COLUMNS], &col, sizeof col);
        }
        PlkTable tb;
        memset(&tb, 0, sizeof tb);
        tb.id = tid; tb.columns = n; tb.first_column = ncol; tb.rows = R; tb.next_row = R; tb.first_set = (uint32_t)nset; tb.sets = ns;
        tb.name_off = name_off; tb.name_len = name_len; tb.db_name_len = 0; tb.rule_len = rule_len;
        tb.cut = how;
        vpt_buf_add(&a.sec[PLK_SEC_TABLES], &tb, sizeof tb);
        vpt_buf_add(&a.sec[PLK_SEC_FILES], fr, nnew * sizeof *fr);
        plk_log_head(&l, number0 + nnew, h->limit_bytes, h->limit_rows);
        vpt_add_to(s, &a, &l);
        rc = vpt_commit(s, &l, err, errlen);                          /* from here on the table is there, in all its files at once */
    }
    if (!rc) { vpt_place_new(s, nfile, written, nnew); for (uint64_t k = 0; k < nnew; k++) free(written[k]); if (table) *table = tid; }
    else vpt_unlink_all(written, nnew);                               /* files nobody knows of yet: ours */
    free(written); free(gs); free(fr); free(cidx); free(dt);
    plk_log_free(&l);
    vpt_add_free(&a);
    vpt_plan_free(&pl);
    return rc;
}

/* several new tables in one new file. Each has one column set and one tile, which names the table of the file by its id there */
int vpt_write_tables(VptSet *s, const char *file, const W5TableIn *in, uint32_t n, const W5Write *w, uint32_t *first, char *err, size_t errlen) {
    VU_ERR;
    int rc = vpt_writer(s, err, errlen);
    if (!rc) rc = vpt_may(s, VCOL_MAY_CREATE | VCOL_MAY_PARTITION, err, errlen);
    if (rc) return rc;
    if (!in || !n) return vu_fail(err, errlen, VU_E_ARG, "no table to write");
    W5Write dw;
    if (!w) { w5_write_defaults(&dw); w = &dw; }
    if (w->forget_order) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "forget_order: a partition file has to know the order its rows were given in");
    uint64_t bytes = 0, cols = 0;
    VptName *nm = (VptName *)box_xcalloc(((size_t)n + 1) * sizeof *nm);
    for (uint32_t k = 0; k < n && !rc; k++) {
        const W5TableIn *t = &in[k];
        if (!t->name || !*t->name || !t->in || !t->n) { rc = vu_fail(err, errlen, VU_E_ARG, "a table needs a name and columns"); break; }
        if (!t->in[0].rows) { rc = vu_fail(err, errlen, VU_E_ARG, "table '%s' has no rows: a set takes tables with rows", t->name); break; }
        for (uint32_t c = 0; c < t->n && !rc; c++) { if (t->in[c].rows != t->in[0].rows) rc = vu_fail(err, errlen, VU_E_ARG, "table '%s': column %u has %llu rows, the first %llu", t->name, c, (unsigned long long)t->in[c].rows, (unsigned long long)t->in[0].rows); bytes += vpt_in_bytes(&t->in[c]); }
        if (!rc) rc = vpt_names_ok(t->in, t->n, err, errlen);
        if (!rc && vpt_table(s, t->name) >= 0) rc = vu_fail(err, errlen, VU_E_EXISTS, "the set has a table '%s' already", t->name);
        nm[k] = (VptName){(const uint8_t *)t->name, (uint32_t)strlen(t->name), k}; cols += t->n;
    }
    if (!rc) { qsort(nm, n, sizeof *nm, vpt_name_cmp); for (uint32_t k = 1; k < n && !rc; k++) if (nm[k].n == nm[k - 1].n && !memcmp(nm[k].p, nm[k - 1].p, nm[k].n)) rc = vu_fail(err, errlen, VU_E_ARG, "two tables are called '%s'", in[nm[k].k].name); }
    free(nm);
    if (rc) return rc;
    uint64_t ntab, ncol, nset, ntile, nfile;
    const PlkTable *tabs = (const PlkTable *)plk_rows(s->p, PLK_SEC_TABLES, &ntab);
    plk_rows(s->p, PLK_SEC_COLUMNS, &ncol); plk_rows(s->p, PLK_SEC_SETS, &nset); plk_rows(s->p, PLK_SEC_TILES, &ntile); plk_rows(s->p, PLK_SEC_FILES, &nfile);
    if (ntab + n >= PLK_NONE32 || ncol + cols >= PLK_NONE32 || nset + n >= PLK_NONE32 || ntile + n >= PLK_NONE32) return vu_fail(err, errlen, VU_E_LIMIT, "the set is full");
    uint32_t tid = 0;
    for (uint64_t k = 0; k < ntab; k++) if (tabs[k].id >= tid) tid = tabs[k].id + 1;
    const PlkHead *h = plk_head(s->p);
    const uint64_t number = h->next_part;
    VptSay *y = (VptSay *)box_xcalloc(((size_t)n + 1) * sizeof *y);
    W5TableIn *own = (W5TableIn *)box_xcalloc(((size_t)n + 1) * sizeof *own);
    W5Write *ow = (W5Write *)box_xcalloc(((size_t)n + 1) * sizeof *ow);      /* the settings of each table: with its own records */
    W5Ext **x = (W5Ext **)box_xcalloc(((size_t)n + 1) * sizeof *x);
    PlkTile *ti = (PlkTile *)box_xcalloc(((size_t)n + 1) * sizeof *ti);
    uint64_t at = ncol;
    VptAdd a;
    memset(&a, 0, sizeof a);
    for (uint32_t k = 0; k < n; k++) {
        const uint64_t R = in[k].in[0].rows;
        uint32_t *id = (uint32_t *)box_xmalloc(((size_t)in[k].n + 1) * 4);
        for (uint32_t c = 0; c < in[k].n; c++) id[c] = c;
        PlkTile *t = &ti[k];
        t->file = (uint32_t)nfile; t->set = (uint32_t)(nset + k); t->row_ids = t->rows = R;
        t->db = PLK_NONE32; t->table = k; t->group = t->slot = PLK_NONE32;      /* w5_write_tables numbers them like this */
        y[k].part = vpt_part_rec(tid + k, id, in[k].n, t, 1, NULL, &y[k].part_len);
        vpt_say_table(&y[k], in[k].name, (uint32_t)strlen(in[k].name), NULL, 0, PLK_CUT_ORDER);
        ow[k] = vpt_w_say(w, &y[k], 1, &x[k]);
        own[k] = in[k]; own[k].w = &ow[k];
        free(id);
    }
    W5Stamp st;
    memset(&st, 0, sizeof st);
    PlkFile fr;
    char sname[80], *rel = NULL, *path = NULL;
    vpt_safe(file && *file ? file : in[0].name, sname, sizeof sname);
    if (!(rc = vpt_salt_new(bytes, 0, 0, st.salt, err, errlen)) && !(rc = vpt_id_new(s, number, PTN_KIND_IMAGE, 0, st.id, err, errlen)) && !(path = vpt_new_path(s, sname, "tables", number, &rel))) rc = vu_fail(err, errlen, VU_E_EXISTS, "no free name for the file of the tables");
    int made = 0;
    if (!rc) { if (w5_write_tables_stamped(path, own, n, w, &st, err, errlen)) rc = vpt_w5(err, VU_E_IO); else { made = 1; rc = vpt_new_row(s, &a, path, rel, 0, n, &fr, err, errlen); } }
    for (uint32_t k = 0; k < n && !rc; k++) {
        char *ad = NULL;
        W5Many *m = NULL;
        if ((rc = vpt_db_addr(path, PLK_NONE32, k, &ad, err, errlen))) break;
        if (!(m = w5set_open(ad, 2, err, errlen))) rc = vpt_w5(err, VU_E_IO);
        free(ad);
        PlkTable tb;
        PlkSet cs;
        memset(&tb, 0, sizeof tb); memset(&cs, 0, sizeof cs);
        tb.name_len = (uint32_t)strlen(in[k].name); tb.name_off = vpt_add_text(s, &a, in[k].name, tb.name_len);
        tb.id = tid + k; tb.columns = in[k].n; tb.first_column = at; tb.rows = tb.next_row = in[k].in[0].rows; tb.first_set = (uint32_t)(nset + k); tb.sets = 1; tb.cut = PLK_CUT_ORDER;
        cs.table = (uint32_t)(ntab + k); cs.columns = in[k].n; cs.flags = PLK_SET_RUN; cs.first_tile = (uint32_t)(ntile + k); cs.tiles = 1;
        for (uint32_t c = 0; c < in[k].n && !rc; c++) {
            const W5In *q = &in[k].in[c];
            const int64_t z = w5set_find_name(m, q->name, q->name_len);
            PlkColumn col;
            memset(&col, 0, sizeof col);
            if (z < 0) { rc = vu_fail(err, errlen, VU_E_OTHER, "%s lost a column of table '%s'", path, in[k].name); break; }
            col.id = c; col.dtype = w5set_dtype(m, (uint32_t)z); col.set = (uint32_t)(nset + k); col.table = (uint32_t)(ntab + k);
            col.name_len = q->name_len; col.name_off = vpt_add_text(s, &a, (const char *)q->name, q->name_len);
            vpt_buf_add(&a.sec[PLK_SEC_COLUMNS], &col, sizeof col);
        }
        if (m) w5set_close(m);
        at += in[k].n;
        vpt_buf_add(&a.sec[PLK_SEC_TABLES], &tb, sizeof tb); vpt_buf_add(&a.sec[PLK_SEC_SETS], &cs, sizeof cs); vpt_buf_add(&a.sec[PLK_SEC_TILES], &ti[k], sizeof *ti);
    }
    PlkLog l;
    plk_log_init(&l);
    if (!rc) {
        vpt_buf_add(&a.sec[PLK_SEC_FILES], &fr, sizeof fr);
        plk_log_head(&l, number + 1, h->limit_bytes, h->limit_rows);
        vpt_add_to(s, &a, &l);
        rc = vpt_commit(s, &l, err, errlen);                          /* from here on all of them are there */
    }
    if (!rc) { vpt_place_new(s, nfile, &path, 1); if (first) *first = tid; }
    else if (made) vpt_unlink(path);                                  /* nobody knows of it yet: ours */
    for (uint32_t k = 0; k < n; k++) { vpt_say_free(&y[k]); free(x[k]); }
    free(y); free(x); free(own); free(ow); free(ti); free(path); free(rel);
    plk_log_free(&l);
    vpt_add_free(&a);
    return rc;
}

/* ================================================================ changes */

/* the input column of every column of a table, by name; all of them (need_all) or those given */
static int vpt_in_cols(const VptSet *s, const PlkTable *t, const W5In *in, uint32_t n, int need_all, int64_t *of_col, char *err, size_t errlen) {
    uint64_t nc;
    const PlkColumn *c = (const PlkColumn *)plk_rows(s->p, PLK_SEC_COLUMNS, &nc);
    for (uint32_t k = 0; k < t->columns; k++) of_col[k] = -1;
    for (uint32_t k = 0; k < n; k++) {
        if (!in[k].name) return vu_fail(err, errlen, VU_E_ARG, "column %u has no name", k);
        const int64_t r = vpt_col_row(s, t, in[k].name, in[k].name_len);
        if (r < 0) return vu_fail(err, errlen, VU_E_SCHEMA, "the table has no column '%.*s'", (int)in[k].name_len, (const char *)in[k].name);
        if (of_col[r - (int64_t)t->first_column] >= 0) return vu_fail(err, errlen, VU_E_ARG, "column '%.*s' is given twice", (int)in[k].name_len, (const char *)in[k].name);
        of_col[r - (int64_t)t->first_column] = k;
    }
    if (need_all) for (uint32_t k = 0; k < t->columns; k++) if (of_col[k] < 0) {
        const uint8_t *nm = NULL;
        plk_text(s->p, c[t->first_column + k].name_off, c[t->first_column + k].name_len, &nm);
        return vu_fail(err, errlen, VU_E_SCHEMA, "column '%.*s' of the table is not given", nm ? (int)c[t->first_column + k].name_len : 0, nm ? (const char *)nm : "");
    }
    return VU_OK;
}
/* the input columns of column set `set`, in the order of the table -> how many */
static uint32_t vpt_set_cols(const VptSet *s, const PlkTable *t, uint32_t set, const W5In *in, const int64_t *of_col, W5In *out, uint32_t *col_id) {
    uint64_t nc;
    const PlkColumn *c = (const PlkColumn *)plk_rows(s->p, PLK_SEC_COLUMNS, &nc);
    uint32_t m = 0;
    for (uint32_t k = 0; k < t->columns; k++) {
        const PlkColumn *x = &c[t->first_column + k];
        if (x->set != set || of_col[k] < 0) continue;
        out[m] = in[of_col[k]];
        if (col_id) col_id[m] = x->id;
        m++;
    }
    return m;
}
/* 1: the files of a column set are database files (the last one with rows says so) */
static int vpt_set_is_db(const VptSet *s, uint32_t set) {
    uint64_t nt, nf;
    const PlkTile *ti = vpt_trows(s, &nt);
    const PlkFile *f = vpt_frows(s, &nf);
    uint64_t last = PLK_NONE64;
    for (uint64_t k = 0; k < nt; k++) if (ti[k].set == set && ti[k].rows && ti[k].file < nf && (last == PLK_NONE64 || ti[k].first_row > ti[last].first_row)) last = k;
    return last != PLK_NONE64 && (f[ti[last].file].flags & PLK_FILE_DB);
}
/* a zone that may say "no" wrongly after an update says "maybe" from now on */
static void vpt_zone_wide(PlkZone *z, uint64_t rows) {
    switch (z->kind) {
    case PLK_ZONE_I64: z->least = (uint64_t)INT64_MIN; z->most = (uint64_t)INT64_MAX; break;
    case PLK_ZONE_F64: { const double lo = -INFINITY, hi = INFINITY; memcpy(&z->least, &lo, 8); memcpy(&z->most, &hi, 8); break; }
    default: z->least = 0; z->most = UINT64_MAX; break;
    }
    z->nulls = rows;
}
int vpt_append(VptSet *s, uint32_t table, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    VU_ERR;
    int rc = vpt_writer(s, err, errlen);
    if (!rc) rc = vpt_may(s, VCOL_MAY_APPEND, err, errlen);
    if (rc) return rc;
    W5Write dw;
    if (!w) { w5_write_defaults(&dw); w = &dw; }
    if (w->forget_order) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "forget_order: a partition file has to know the order its rows were given in");
    uint64_t trow;
    const PlkTable *t = vpt_tab(s, table, &trow);
    if (!t) return vu_fail(err, errlen, VU_E_NOTFOUND, "the set has no table %u", table);
    if (!in || !n || !in[0].rows) return vu_fail(err, errlen, VU_E_ARG, "no rows");
    const uint64_t R = in[0].rows;
    for (uint32_t k = 0; k < n; k++) if (in[k].rows != R) return vu_fail(err, errlen, VU_E_ARG, "column %u has %llu rows, the first %llu", k, (unsigned long long)in[k].rows, (unsigned long long)R);
    int64_t *of_col = (int64_t *)box_xmalloc(((size_t)t->columns + 1) * 8);
    if ((rc = vpt_in_cols(s, t, in, n, 1, of_col, err, errlen))) { free(of_col); return rc; }
    uint64_t nfile;
    const PlkFile *frs = vpt_frows(s, &nfile);
    const PlkHead *h = plk_head(s->p);
    const uint64_t state = h->state + 1;
    uint64_t number = h->next_part, nnew = 0;
    char sname[80], *full;                                            /* full: the name of the table */
    {
        const uint8_t *nm;
        uint32_t l = t->name_len;
        if (plk_text(s->p, t->name_off, l, &nm)) { nm = (const uint8_t *)"t"; l = 1; }
        full = vpt_dup((const char *)nm, l);
        vpt_safe(full, sname, sizeof sname);
    }
    char **written = (char **)box_xcalloc(((size_t)t->sets + 1) * sizeof *written);
    PlkFile *nf = (PlkFile *)box_xcalloc(((size_t)t->sets + 1) * sizeof *nf);
    uint64_t *touched = (uint64_t *)box_xmalloc(((size_t)t->sets + 1) * 8), *add_tiles = (uint64_t *)box_xcalloc(((size_t)t->sets + 1) * 8);
    uint32_t nt_ = 0, went = 0;                                       /* went: files that have new rows already */
    W5In *sub = (W5In *)box_xcalloc(((size_t)n + 1) * sizeof *sub);
    uint32_t *cid = (uint32_t *)box_xmalloc(((size_t)n + 1) * 4);
    VptAdd a;
    memset(&a, 0, sizeof a);
    PlkLog l;
    plk_log_init(&l);
    for (uint32_t ss = t->first_set; ss < t->first_set + t->sets && !rc; ss++) {
        const uint32_t m = vpt_set_cols(s, t, ss, in, of_col, sub, cid);
        uint64_t bytes = 0;
        for (uint32_t j = 0; j < m; j++) bytes += vpt_in_bytes(&sub[j]);
        PlkTile tile;
        int ext;
        uint64_t at;
        VptSay y;
        memset(&y, 0, sizeof y);
        if ((rc = vpt_say_of(s, t, &y, err, errlen))) break;
        /* nothing goes behind the rows of a safe file: with W5Write.safe every append begins a new one */
        if (!w->safe && plk_append_where(s->p, ss, R, bytes, &tile, &ext, &at) == 1) {      /* behind the last tile of its file */
            const uint64_t fi = tile.file;
            if (fi >= s->nf || s->f[fi].state != VPT_F_GOOD) { rc = vu_fail(err, errlen, VU_E_CONFLICT, "file %llu, where the rows go, is not here as the lookup file knows it", (unsigned long long)fi); vpt_say_free(&y); break; }
            uint32_t ntl;
            PlkTile *tl = vpt_file_tiles(s, fi, tile.db, tile.table, ext ? &tile : NULL, at, ext ? NULL : &tile, &ntl);
            uint64_t gen = 0;
            const int inside = tile.table != PLK_NONE32;              /* a table in a database file or of a table list */
            y.part = vpt_part_rec(table, cid, m, tl, ntl, NULL, &y.part_len);
            W5Ext *own;
            const W5Write ww = vpt_w_say(w, &y, inside, &own);
            vpt_drop(&s->f[fi]);
            if (inside) {                                             /* its rows and its record in one step */
                char *ad = NULL;
                if (!(rc = vpt_db_addr(s->f[fi].path, tile.db, tile.table, &ad, err, errlen)) && w5_append(ad, sub, m, &ww, &gen, err, errlen)) rc = vpt_w5(err, VU_E_IO);
                free(ad);
            } else if (w5_append_stamped(s->f[fi].path, sub, m, &ww, y.part, y.part_len, &gen, err, errlen)) rc = vpt_w5(err, VU_E_IO);
            free(own); free(tl); vpt_say_free(&y);
            went += !rc;
            if (rc) break;
            if (ext) {
                uint64_t nz;                                          /* the new values may lie outside the zones of the tile that grew */
                const PlkZone *zs = (const PlkZone *)plk_rows(s->p, PLK_SEC_ZONES, &nz);
                for (uint64_t zk = 0; zk < nz; zk++) if (zs[zk].tile == at) { PlkZone zn = zs[zk]; vpt_zone_wide(&zn, tile.row_ids); plk_log_put(&l, PLK_SEC_ZONES, zk, &zn, sizeof zn); }
                plk_log_put(&l, PLK_SEC_TILES, at, &tile, sizeof tile);
            }
            else vpt_buf_add(&a.sec[PLK_SEC_TILES], &tile, sizeof tile);
            uint32_t q = 0;
            while (q < nt_ && touched[q] != fi) q++;
            if (q == nt_) touched[nt_++] = fi;
            add_tiles[q] += !ext;
        } else {                                                      /* a new file */
            const uint64_t fi = nfile + nnew;
            const char *dbt = vpt_set_is_db(s, ss) ? vpt_db_tname(full, sname) : NULL;      /* of the kind of the others */
            plk_new_tile(s->p, ss, fi, 0, R, &tile);
            y.part = vpt_part_rec(table, cid, m, &tile, 1, NULL, &y.part_len);
            char what[16], *rel = NULL, *path;
            snprintf(what, sizeof what, "s%u", ss - t->first_set);
            if (!(path = vpt_new_path(s, sname, what, number, &rel))) rc = vu_fail(err, errlen, VU_E_EXISTS, "no free name for a new file of the table");
            else if (!(rc = vpt_write_file(s, path, VPT_DB_DATA, dbt, sub, m, w, number, 0, bytes, R, &y, err, errlen))) {
                written[nnew] = path; path = NULL;
                rc = vpt_new_row(s, &a, written[nnew], rel, dbt ? PLK_FILE_DB : 0, 1, &nf[nnew], err, errlen);
                if (!rc && dbt) { uint32_t dn = 0, tn = 0; rc = vpt_db_numbers(written[nnew], dbt, &dn, &tn, err, errlen); tile.db = dn; tile.table = tn; }
                nnew++; number++;                                     /* also when it failed: the file is there and goes with the others */
                if (!rc) vpt_buf_add(&a.sec[PLK_SEC_TILES], &tile, sizeof tile);
            }
            free(path); free(rel); vpt_say_free(&y);
        }
    }
    /* the files that took rows: their state now. The new ones: their rows. The table: its rows */
    for (uint32_t q = 0; q < nt_ && !rc; q++) {
        PlkFile r = frs[touched[q]];
        if ((rc = vpt_facts(s->f[touched[q]].path, &r, err, errlen))) break;
        r.tiles += (uint32_t)add_tiles[q]; r.state = state; r.time = vu_now_ms();
        plk_log_put(&l, PLK_SEC_FILES, touched[q], &r, sizeof r);
    }
    if (!rc) {
        PlkTable tb = *t;
        tb.rows += R; tb.next_row += R;
        plk_log_put(&l, PLK_SEC_TABLES, trow, &tb, sizeof tb);
        if (nnew) { vpt_buf_add(&a.sec[PLK_SEC_FILES], nf, nnew * sizeof *nf); plk_log_head(&l, number, h->limit_bytes, h->limit_rows); }
        vpt_add_to(s, &a, &l);
        rc = vpt_commit(s, &l, err, errlen);
    }
    if (!rc) { vpt_place_new(s, nfile, written, nnew); for (uint64_t k = 0; k < nnew; k++) free(written[k]); }
    else {
        vpt_unlink_all(written, nnew);
        if (went) VCOL_LOG_ERROR(VCOL_SUB_UTILS, "%s: rows were appended to %u files, the lookup file does not know them: the next writer saves them in a rescue file (%s)", s->lku, went, err ? err : "");
    }
    free(written); free(nf); free(touched); free(add_tiles); free(sub); free(cid); free(of_col); free(full);
    plk_log_free(&l);
    vpt_add_free(&a);
    return rc;
}

/* the positions of hits in order. Deleted: PLK_NONE64 */
static int vpt_hits_pos(VptSet *s, VptHit *h, uint64_t n, char *err, size_t errlen) {
    VptH *f = NULL;
    for (uint64_t k = 0; k < n && !h[k].gone; k++) {                  /* the gone ones stand at the end: every row of their tile is deleted */
        if (!k || !vpt_same_table(&h[k], &h[k - 1])) {
            const int rc = vpt_handle(s, h[k].file, h[k].db, h[k].table, &f, err, errlen);
            if (rc) return rc;
        }
        h[k].pos = vpt_pos(f, h[k].local);
    }
    return VU_OK;
}

int vpt_update(VptSet *s, uint32_t table, uint64_t first, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    VU_ERR;
    int rc = vpt_writer(s, err, errlen);
    if (!rc) rc = vpt_may(s, VCOL_MAY_UPDATE, err, errlen);
    if (rc) return rc;
    const int now = w && w->purge == W5_PURGE_NOW;
    const W5Write dw = vpt_w_plain(w);
    w = &dw;
    if (w->safe) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a safe file is not changed in place (without W5Write.safe it is, and is an ordinary file afterwards)");
    uint64_t trow;
    const PlkTable *t = vpt_tab(s, table, &trow);
    if (!t) return vu_fail(err, errlen, VU_E_NOTFOUND, "the set has no table %u", table);
    const uint32_t nsets = t->sets;                                   /* t is a row of the lookup file: gone after the record */
    if (!in || !n || !in[0].rows) return vu_fail(err, errlen, VU_E_ARG, "no cells");
    const uint64_t R = in[0].rows;
    for (uint32_t k = 0; k < n; k++) if (in[k].rows != R) return vu_fail(err, errlen, VU_E_ARG, "column %u has %llu rows, the first %llu", k, (unsigned long long)in[k].rows, (unsigned long long)R);
    if (first > t->next_row || R > t->next_row - first) return vu_fail(err, errlen, VU_E_NOTFOUND, "row ids %llu .. are not all there", (unsigned long long)first);
    int64_t *of_col = (int64_t *)box_xmalloc(((size_t)t->columns + 1) * 8);
    if ((rc = vpt_in_cols(s, t, in, n, 0, of_col, err, errlen))) { free(of_col); return rc; }
    W5In *sub = (W5In *)box_xcalloc(((size_t)n + 1) * sizeof *sub), *pk = (W5In *)box_xcalloc(((size_t)n + 1) * sizeof *pk);
    uint32_t *cid = (uint32_t *)box_xmalloc(((size_t)n + 1) * 4);
    VptHit **hs = (VptHit **)box_xcalloc(((size_t)t->sets + 1) * sizeof *hs);
    uint64_t *nh = (uint64_t *)box_xcalloc(((size_t)t->sets + 1) * 8);
    /* 1 where every cell is, before anything is written: a deleted row is an error and changes nothing */
    for (uint32_t q = 0; q < t->sets && !rc; q++) {
        const uint32_t ss = t->first_set + q, m = vpt_set_cols(s, t, ss, in, of_col, sub, cid);
        if (!m) continue;
        if (!(rc = vpt_hits(s, table, cid[0], NULL, first, R, &hs[q], err, errlen))) nh[q] = R;
        if (!rc) rc = vpt_hits_pos(s, hs[q], nh[q], err, errlen);
        for (uint64_t k = 0; k < nh[q] && !rc; k++) if (hs[q][k].pos == PLK_NONE64) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "row id %llu is deleted", (unsigned long long)hs[q][k].id);
    }
    /* 2 the files, one change for each table */
    uint64_t ntouch = 0;
    uint8_t *touched = (uint8_t *)box_xcalloc((size_t)(s->nf / 8 + 1));      /* a bit for each file */
    PlkLog l;
    plk_log_init(&l);
    for (uint32_t q = 0; q < t->sets && !rc; q++) {
        const uint32_t ss = t->first_set + q, m = vpt_set_cols(s, t, ss, in, of_col, sub, cid);
        const VptHit *h = hs[q];
        for (uint64_t k = 0; k < nh[q] && !rc;) {
            uint64_t e = k + 1;
            while (e < nh[q] && vpt_same_table(&h[e], &h[k])) e++;
            VptFile *f = &s->f[h[k].file];
            char *ad = NULL;
            if (h[k].table != PLK_NONE32) { if ((rc = vpt_db_addr(f->path, h[k].db, h[k].table, &ad, err, errlen))) break; }
            else ad = vpt_dup(f->path, strlen(f->path));
            vpt_drop(f);
            uint64_t *o = (uint64_t *)box_xmalloc((size_t)(e - k) * 16), *pos = o + (e - k);
            for (uint64_t j = k; j < e; j++) { o[j - k] = h[j].k; pos[j - k] = h[j].pos; }
            W5Keep keep;
            memset(&keep, 0, sizeof keep);
            for (uint32_t j = 0; j < m && !rc; j++) if (in_pick(&sub[j], o, e - k, &pk[j], &keep, err, errlen)) rc = vpt_w5(err, VU_E_DATA);
            if (!rc && w5_update_rows(ad, pos, e - k, pk, m, w, err, errlen)) rc = vpt_w5(err, VU_E_IO);
            w5b_keep_free(&keep);
            free(o); free(ad);
            if (!(touched[h[k].file >> 3] >> (h[k].file & 7) & 1)) { touched[h[k].file >> 3] |= (uint8_t)(1 << (h[k].file & 7)); ntouch++; }
            k = e;
        }
        /* zones of the tiles and columns that changed */
        if (!rc) {
            uint64_t nz, nt;
            const PlkZone *zs = (const PlkZone *)plk_rows(s->p, PLK_SEC_ZONES, &nz);
            const PlkTile *ti = vpt_trows(s, &nt);
            uint8_t *in_tile = (uint8_t *)box_xcalloc((size_t)nt + 1);
            if (nz) for (uint64_t k = 0; k < nh[q]; k++) in_tile[h[k].tile] = 1;
            for (uint64_t zk = 0; zk < nz; zk++) {
                int hit = 0;
                if (zs[zk].tile >= nt || !in_tile[zs[zk].tile]) continue;
                for (uint32_t j = 0; j < m && !hit; j++) hit = zs[zk].column == cid[j];
                if (!hit) continue;
                PlkZone z = zs[zk];
                vpt_zone_wide(&z, ti[zs[zk].tile].row_ids);
                plk_log_put(&l, PLK_SEC_ZONES, zk, &z, sizeof z);
            }
            free(in_tile);
        }
    }
    /* 3 their state, then one record */
    uint64_t nfile;
    const PlkFile *frs = vpt_frows(s, &nfile);
    const uint64_t state = plk_head(s->p)->state + 1;
    for (uint64_t z = 0; z < s->nf && ntouch && !rc; z++) {
        if (!(touched[z >> 3] >> (z & 7) & 1)) continue;
        PlkFile r = frs[z];
        if ((rc = vpt_facts(s->f[z].path, &r, err, errlen))) break;
        r.state = state; r.time = vu_now_ms();
        plk_log_put(&l, PLK_SEC_FILES, z, &r, sizeof r);
    }
    if (!rc && ntouch) rc = vpt_commit(s, &l, err, errlen);
    else if (rc && ntouch) VCOL_LOG_ERROR(VCOL_SUB_UTILS, "%s: cells of %llu files were changed, the lookup file does not know it: the next writer saves it in a rescue file (%s)", s->lku, (unsigned long long)ntouch, err ? err : "");
    plk_log_free(&l);
    for (uint32_t q = 0; q < nsets; q++) free(hs[q]);
    free(hs); free(nh); free(sub); free(pk); free(cid); free(of_col); free(touched);
    return rc ? rc : vpt_changed(s, now, err, errlen);
}

/* the deleted rows of one group in one map: groups of several column sets that are cut the same way share a map file */
typedef struct { uint32_t group; uint64_t *x, nx; int fresh; VptBlk blk; uint32_t map_file; } VptGone;
static int vpt_same_map(const PlkGroup *g, uint32_t a, uint32_t b, const PlkSet *cs) {
    return cs[g[a].set].table == cs[g[b].set].table && g[a].first_row == g[b].first_row && g[a].n == g[b].n && g[a].map_file == g[b].map_file;
}
int vpt_delete(VptSet *s, uint32_t table, const uint64_t *ids, uint64_t n, const W5Write *w, char *err, size_t errlen) {
    VU_ERR;
    int rc = vpt_writer(s, err, errlen);
    if (!rc) rc = vpt_may(s, VCOL_MAY_DELETE, err, errlen);
    if (rc) return rc;
    const int now = w && w->purge == W5_PURGE_NOW;
    const W5Write dw = vpt_w_plain(w);
    w = &dw;
    if (w->safe) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a safe file is not changed in place (without W5Write.safe it is, and is an ordinary file afterwards)");
    uint64_t trow;
    const PlkTable *t = vpt_tab(s, table, &trow);
    if (!t) return vu_fail(err, errlen, VU_E_NOTFOUND, "the set has no table %u", table);
    const uint32_t nsets = t->sets;                                   /* t is a row of the lookup file: gone after the record */
    if (n && !ids) return vu_fail(err, errlen, VU_E_ARG, "no row ids");
    if (!n) return VU_OK;
    uint64_t *u = (uint64_t *)box_xmalloc((size_t)n * 8), nu = 0;
    memcpy(u, ids, (size_t)n * 8);
    qsort(u, (size_t)n, 8, cmp_u64s);
    for (uint64_t k = 0; k < n; k++) if (!nu || u[k] != u[nu - 1]) u[nu++] = u[k];
    if (u[nu - 1] >= t->next_row) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the table has no row id %llu", (unsigned long long)u[nu - 1]); free(u); return rc; }
    uint64_t nc, nt, ng, nfile, nset;
    const PlkColumn *cols = (const PlkColumn *)plk_rows(s->p, PLK_SEC_COLUMNS, &nc);
    const PlkTile *ti = vpt_trows(s, &nt);
    const PlkGroup *gr = vpt_grows(s, &ng);
    const PlkFile *frs = vpt_frows(s, &nfile);
    const PlkSet *cs = (const PlkSet *)plk_rows(s->p, PLK_SEC_SETS, &nset);
    const PlkHead *h = plk_head(s->p);
    const uint64_t state = h->state + 1;
    VptHit **hs = (VptHit **)box_xcalloc(((size_t)t->sets + 1) * sizeof *hs);
    uint64_t *nh = (uint64_t *)box_xcalloc(((size_t)t->sets + 1) * 8), gone = PLK_NONE64;
    uint64_t *dt = (uint64_t *)box_xcalloc((size_t)(nt + 1) * 8), *dg = (uint64_t *)box_xcalloc((size_t)(ng + 1) * 8);
    uint8_t *touched = (uint8_t *)box_xcalloc((size_t)nfile + 1), *empty = (uint8_t *)box_xcalloc((size_t)nfile + 1);      /* per file: changed; every row of it goes */
    uint8_t *there = (uint8_t *)box_xcalloc((size_t)t->sets * nu + 1);      /* per column set and row of u: it is not deleted yet */
    VptGone *gn = (VptGone *)box_xcalloc((size_t)(ng + 1) * sizeof *gn);
    uint32_t ngn = 0, went = 0;
    char **written = (char **)box_xcalloc((size_t)(ng + 2) * sizeof *written);
    PlkFile *nf = (PlkFile *)box_xcalloc((size_t)(ng + 2) * sizeof *nf);
    VptDead *dead = NULL;                                             /* files, and tables in database files, that lose all their rows */
    uint32_t ndead = 0;
    uint64_t nnew = 0;
    VptAdd a;
    memset(&a, 0, sizeof a);
    PlkLog l;
    plk_log_init(&l);
    /* 1 the rows that are still there, in every column set; all sets must agree */
    for (uint32_t q = 0; q < t->sets && !rc; q++) {
        const uint32_t ss = t->first_set + q;
        uint32_t col0 = PLK_NONE32;
        for (uint32_t k = 0; k < t->columns && col0 == PLK_NONE32; k++) if (cols[t->first_column + k].set == ss) col0 = cols[t->first_column + k].id;
        if (col0 == PLK_NONE32) continue;
        uint64_t live = 0;
        if (!(rc = vpt_hits(s, table, col0, u, 0, nu, &hs[q], err, errlen))) nh[q] = nu;
        if (!rc) rc = vpt_hits_pos(s, hs[q], nh[q], err, errlen);
        if (rc) break;
        for (uint64_t k = 0; k < nh[q]; k++) {
            const VptHit *x = &hs[q][k];
            if (x->pos == PLK_NONE64) continue;
            live++; dt[x->tile]++; there[(size_t)q * nu + x->k] = 1;
            if (x->group != PLK_NONE32) dg[x->group]++;
        }
        if (gone != PLK_NONE64 && live != gone) rc = vu_fail(err, errlen, VU_E_CORRUPT, "the column sets of the table do not agree which of these rows are there");
        gone = live;
    }
    if (rc || gone == PLK_NONE64 || !gone) goto out;                  /* nothing of it is there any more: no change */
    for (uint64_t k = 0; k < nt && !rc; k++) if (dt[k] > ti[k].rows) rc = vu_fail(err, errlen, VU_E_CORRUPT, "tile %llu has fewer rows than are to be deleted from it", (unsigned long long)k);
    if (!rc && (w->versioned || w->keep_days)) {                      /* a file that loses all its rows is removed: nothing of it could be kept. Said before anything is written */
        uint8_t *live = (uint8_t *)box_xcalloc((size_t)nfile + 1);
        for (uint64_t k = 0; k < nt; k++) if (ti[k].file < nfile && dt[k] < ti[k].rows) live[ti[k].file] = 1;
        for (uint64_t k = 0; k < nt && !rc; k++) if (dt[k] && ti[k].file < nfile && !live[ti[k].file]) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "every row of a file of the set would go: they cannot be kept, neither as a version nor for some days");
        free(live);
    }
    /* 2 the maps of the groups with deleted rows, read before anything is written */
    for (uint64_t k = 0; k < ng && !rc; k++) {
        if (!dg[k]) continue;
        uint32_t j = 0;
        while (j < ngn && !vpt_same_map(gr, gn[j].group, (uint32_t)k, cs)) j++;
        if (j < ngn) continue;                                        /* a map it shares with another column set */
        VptGone *g = &gn[ngn++];
        g->group = (uint32_t)k; g->x = (uint64_t *)box_xmalloc((size_t)dg[k] * 8);
        const uint8_t *here = there + (size_t)(gr[k].set - t->first_set) * nu;
        uint64_t i = 0, hi = nu;
        while (i < hi) { const uint64_t m = i + (hi - i) / 2; if (u[m] < gr[k].first_row) i = m + 1; else hi = m; }      /* u rises */
        for (; i < nu && u[i] - gr[k].first_row < gr[k].n; i++) if (here[i]) g->x[g->nx++] = u[i] - gr[k].first_row;
        g->map_file = gr[k].map_file;
        g->fresh = gr[k].map_file == PLK_NONE32;
        if (g->fresh && gr[k].rows != gr[k].n) rc = vu_fail(err, errlen, VU_E_CORRUPT, "group %llu has deleted rows, but no map that says which", (unsigned long long)k);
        if (!g->fresh) rc = vpt_blk_read(s, (uint32_t)k, g->x, g->nx, &g->blk, err, errlen);
    }
    /* 3 the data files. A plain file that loses its last row is not touched: it is taken out of the set and removed after the record */
    for (uint32_t q = 0; q < t->sets && !rc; q++)
        for (uint64_t k = 0; k < nh[q] && !hs[q][k].gone && !rc;) {
            uint64_t e = k, m = 0;
            while (e < nh[q] && vpt_same_table(&hs[q][e], &hs[q][k])) e++;
            const uint64_t fi = hs[q][k].file;
            VptFile *f = &s->f[fi];
            uint64_t *pos = (uint64_t *)box_xmalloc((size_t)(e - k) * 8);
            for (uint64_t j = k; j < e; j++) if (hs[q][j].pos != PLK_NONE64) pos[m++] = hs[q][j].pos;
            VptH *x = NULL;
            if (m) rc = vpt_handle(s, fi, hs[q][k].db, hs[q][k].table, &x, err, errlen);
            if (m && !rc && m == x->rows) {
                uint32_t z = 0;
                while (z < ndead && !(dead[z].file == fi && dead[z].db == hs[q][k].db && dead[z].table == hs[q][k].table)) z++;
                if (z == ndead) { dead = (VptDead *)conv_xrealloc(dead, ((size_t)ndead + 1) * sizeof *dead); dead[ndead++] = (VptDead){(uint32_t)fi, hs[q][k].db, hs[q][k].table}; }
            }
            if (m && !rc && hs[q][k].table == PLK_NONE32 && m == x->rows) empty[fi] = 1;
            else if (m && !rc) {
                char *ad = vpt_dup(x->addr, strlen(x->addr));
                vpt_drop(f);                                          /* a table inside a file may lose all its rows: it stays there, empty */
                if (w5_delete_rows(ad, pos, m, w, err, errlen)) rc = vpt_w5(err, VU_E_IO); else { touched[fi] = 1; went++; }
                free(ad);
            }
            free(pos);
            k = e;
        }
    /* 4 the map files: 'gone' and 'live' of the blocks, or the first map of a formula group */
    char sname[80] = "t";
    if (!rc && (ngn || ndead)) {
        const uint8_t *nm;
        char *full = plk_text(s->p, t->name_off, t->name_len, &nm) ? vpt_dup("t", 1) : vpt_dup((const char *)nm, t->name_len);
        vpt_safe(full, sname, sizeof sname);
        free(full);
    }
    for (uint32_t j = 0; j < ngn && !rc; j++) {
        VptGone *g = &gn[j];
        if (!g->fresh) {
            touched[g->map_file] = 1;
            rc = vpt_blk_write(s, &g->blk, err, errlen);
            went++;
            continue;
        }
        const PlkGroup *x = &gr[g->group];
        char *rel = NULL, *path = vpt_new_path(s, sname, "map", h->next_part + nnew, &rel);
        if (!path) rc = vu_fail(err, errlen, VU_E_EXISTS, "no free name for the map of the table");
        else if (!(rc = vpt_map_write(s, path, h->next_part + nnew, table, NULL, x->n, x->files, g->x, g->nx, err, errlen))) {
            written[nnew] = path; path = NULL;
            g->map_file = (uint32_t)(nfile + nnew);
            rc = vpt_new_row(s, &a, written[nnew], rel, PLK_FILE_MAPS | PLK_FILE_DB, 0, &nf[nnew], err, errlen);
            nnew++;
        }
        free(path); free(rel);
    }
    /* the last file: when it is there, everything of this deletion is done (vpt_rebuild counts on that) */
    const uint32_t gone_file = ndead ? (uint32_t)(nfile + nnew) : PLK_NONE32;
    uint32_t *moved = (uint32_t *)box_xcalloc((size_t)(nfile + 1) * 4);      /* per file: tiles that leave it */
    if (!rc && ndead) {
        char *rel = NULL, *path = vpt_new_path(s, sname, "gone", h->next_part + nnew, &rel);
        if (!path) rc = vu_fail(err, errlen, VU_E_EXISTS, "no free name for the file with the deleted row ids of the table");
        else if (!(rc = vpt_gone_write(s, path, h->next_part + nnew, t, dead, ndead, err, errlen))) {
            written[nnew] = path; path = NULL;
            rc = vpt_new_row(s, &a, written[nnew], rel, PLK_FILE_DB | PLK_FILE_SEALED, 0, &nf[nnew], err, errlen);
            nnew++;
        }
        free(path); free(rel);
        for (uint32_t z = 0; z < ndead && !rc; z++) {                 /* the tiles move to their table there */
            char tn[24];
            uint32_t dn = 0, no = 0;
            snprintf(tn, sizeof tn, "gone%u", z);
            if ((rc = vpt_db_numbers(written[nnew - 1], tn, &dn, &no, err, errlen))) break;
            for (uint64_t k = 0; k < nt; k++) {
                if (ti[k].file != dead[z].file || ti[k].db != dead[z].db || ti[k].table != dead[z].table) continue;
                PlkTile x = ti[k];
                if (x.rows != dt[k]) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "tile %llu has rows that its file does not have", (unsigned long long)k); break; }
                x.file = gone_file; x.db = dn; x.table = no; x.rows = 0; x.image_off = x.image_len = 0;
                plk_log_put(&l, PLK_SEC_TILES, k, &x, sizeof x);
                moved[dead[z].file]++; nf[nnew - 1].tiles++;
                dt[k] = 0;
                uint64_t np;                                          /* the blocks its places name are not there any more */
                const PlkPlace *pl = (const PlkPlace *)plk_rows(s->p, PLK_SEC_PLACES, &np);
                for (uint64_t i = 0; i < np; i++) if (pl[i].tile == k) { PlkPlace y = pl[i]; y.off = y.len = 0; plk_log_put(&l, PLK_SEC_PLACES, i, &y, sizeof y); }
            }
        }
    }
    /* 5 tiles, groups, the table, the files; one record */
    if (!rc) {
        for (uint64_t k = 0; k < nt; k++) if (dt[k]) { PlkTile x = ti[k]; x.rows -= dt[k]; plk_log_put(&l, PLK_SEC_TILES, k, &x, sizeof x); }
        for (uint64_t k = 0; k < ng; k++) {
            if (!dg[k]) continue;
            PlkGroup x = gr[k];
            x.rows -= dg[k];
            for (uint32_t j = 0; j < ngn; j++) if (vpt_same_map(gr, gn[j].group, (uint32_t)k, cs)) x.map_file = gn[j].map_file;
            plk_log_put(&l, PLK_SEC_GROUPS, k, &x, sizeof x);
        }
        PlkTable tb = *t;
        tb.rows -= gone;
        plk_log_put(&l, PLK_SEC_TABLES, trow, &tb, sizeof tb);
        for (uint64_t k = 0; k < nfile && !rc; k++) {
            PlkFile r = frs[k];
            if (r.flags & PLK_FILE_REMOVED) continue;
            const int copy = (r.flags & PLK_FILE_COPY) && r.current < nfile && empty[r.current];      /* an older version of a file that goes: no part of the set any more */
            r.tiles -= moved[k];
            if (empty[k] || copy) r.flags |= PLK_FILE_REMOVED;
            else if (!touched[k]) continue;
            else if ((rc = vpt_facts(s->f[k].path, &r, err, errlen))) break;
            r.state = state; r.time = vu_now_ms();
            plk_log_put(&l, PLK_SEC_FILES, k, &r, sizeof r);
        }
        if (!rc && nnew) { vpt_buf_add(&a.sec[PLK_SEC_FILES], nf, nnew * sizeof *nf); plk_log_head(&l, h->next_part + nnew, h->limit_bytes, h->limit_rows); }
        if (!rc) { vpt_add_to(s, &a, &l); rc = vpt_commit(s, &l, err, errlen); }
        if (!rc) {
            /* 6 the files without rows: nothing names them any more. A crash before this leaves them; opening the set says so */
            const PlkFile *now = vpt_frows(s, &nfile);
            for (uint64_t k = 0; k < s->nf && k < nfile; k++) {
                VptFile *f = &s->f[k];
                if (!(now[k].flags & PLK_FILE_REMOVED) || f->state == VPT_F_REMOVED) continue;
                vpt_drop(f);
                if (f->path && !(now[k].flags & PLK_FILE_COPY)) vpt_unlink(f->path);
                else if (f->path) vpt_warn(s, "%s: an older version of a file whose rows are all deleted: it is no part of the set any more, the file stays", f->path);
                free(f->path); f->path = NULL;
                f->state = VPT_F_REMOVED;
            }
            vpt_place_new(s, nfile - nnew, written, nnew);
            for (uint64_t k = 0; k < nnew; k++) free(written[k]);
            nnew = 0; went = 0;
        }
    }
    free(moved);
out:
    free(dead);
    if (rc) {
        vpt_unlink_all(written, nnew);
        if (went) VCOL_LOG_ERROR(VCOL_SUB_UTILS, "%s: rows of %u files were deleted, the lookup file does not know it: the next writer saves it in a rescue file (%s)", s->lku, went, err ? err : "");
    }
    plk_log_free(&l);
    vpt_add_free(&a);
    for (uint32_t q = 0; q < nsets; q++) free(hs[q]);
    for (uint32_t j = 0; j < ngn; j++) { free(gn[j].x); vpt_blk_free(&gn[j].blk); }
    free(hs); free(nh); free(u); free(there); free(dt); free(dg); free(touched); free(empty); free(gn); free(written); free(nf);
    return rc ? rc : vpt_changed(s, now, err, errlen);
}

int vpt_rotate(VptSet *s, uint64_t file, char *err, size_t errlen) {
    VU_ERR;
    int rc = vpt_writer(s, err, errlen);
    if (!rc) rc = vpt_may(s, VCOL_MAY_WRITE | VCOL_MAY_PARTITION, err, errlen);
    if (rc) return rc;
    if (file >= s->nf) return vu_fail(err, errlen, VU_E_ARG, "no file %llu in the set", (unsigned long long)file);
    VptFile *f = &s->f[file];
    if (f->state == VPT_F_ROTATING) return vu_fail(err, errlen, VU_E_BUSY, "%s: a rotation of it is open already", f->path);
    if (f->state != VPT_F_GOOD || !f->path) return vu_fail(err, errlen, VU_E_CONFLICT, "file %llu is not here as the lookup file knows it: no new salt", (unsigned long long)file);
    uint64_t nf, rows = 0, cols = 0;
    const PlkFile *fr = vpt_frows(s, &nf);
    if (!(fr[file].flags & PLK_FILE_DB)) {                            /* a database file: 0 and 0 go into its salt */
        VptH *x;
        W5FileTables t;
        if (w5file_tables(f->path, &t, err, errlen)) return vpt_w5(err, VU_E_CORRUPT);
        const int named = t.named;                                    /* several tables: 0 and 0 as well */
        w5file_tables_free(&t);
        if (!named) {
            if ((rc = vpt_handle(s, file, PLK_NONE32, PLK_NONE32, &x, err, errlen))) return rc;
            rows = x->rows; cols = w5set_ncols(x->m);
        }
    }
    uint8_t salt[32], nh[32];
    if ((rc = vpt_salt_new(fr[file].size, rows, cols, salt, err, errlen))) return rc;
    int fd = v9_open(f->path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(f->path);
    rc = vpt_head_hash(fd, f->path, salt, nh, NULL, err, errlen);
    v9_close_fd(fd);
    if (rc) return rc;
    PlkLog l;
    /* 1 the record: from here on the old and the new hash are good */
    plk_log_init(&l);
    plk_log_rotation(&l, file, salt, nh);
    if ((rc = vpt_commit(s, &l, err, errlen))) return rc;
    f = &s->f[file];
    f->state = VPT_F_ROTATING;
    /* 2 the salt into the file */
    vpt_drop(f);
    if ((rc = vpt_put_salt(f->path, salt, err, errlen))) return rc;   /* the rotation stays open: the next writer ends it */
    f->rot = VPT_ROT_DONE;
    /* 3 the row with the new hash: from here on only the new one */
    fr = vpt_frows(s, &nf);
    PlkFile r = fr[file];
    if ((rc = vpt_facts(f->path, &r, err, errlen))) return rc;
    if (memcmp(r.hash, nh, 32)) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: after its new salt its header hash is not the one of the rotation", f->path);
    r.state = plk_head(s->p)->state + 1; r.time = vu_now_ms();
    plk_log_init(&l);
    plk_log_put(&l, PLK_SEC_FILES, file, &r, sizeof r);
    if ((rc = vpt_commit(s, &l, err, errlen))) return rc;
    f->state = VPT_F_GOOD; f->rot = VPT_ROT_NONE;
    return VU_OK;
}

/* ================================================================ the lookup file is lost (section 17): made again from the files */

/* one record "vcol.part" and where it stood */
typedef struct {
    uint32_t file, db, tabno;                                         /* index in the new 'files'; numbers inside a database file, else PLK_NONE32 */
    char *name;                                                       /* of the table in a database file; NULL: an image */
    char *addr;                                                       /* what w5set_open takes */
    int gone;                                                         /* 1: of a file "gone": all rows of these tiles were deleted */
    uint32_t cut, tname_len, rule_len; uint8_t *say;                  /* "vcol.part.table": the name of the table, then its rule */
    uint64_t inside;                                                  /* rows of that table now (database files) */
    uint32_t table, nc, nt; int grouped;
    uint32_t *col; PlkTile *t; PlkGroup *g;                           /* nt each; g only when grouped */
    uint32_t set;                                                     /* row in the new 'sets' */
} VptRec;
typedef struct { char *path, *rel; PlkFile r; uint64_t number, dev, ino; int64_t mtime; int maps; } VptFound;
typedef struct { VptRec *r; uint64_t n; } VptRecs;

static void vpt_rec_free(VptRec *r) { free(r->name); free(r->addr); free(r->say); free(r->col); free(r->t); free(r->g); }
/* the bytes of a record -> r (0), or -1: they are no record */
static int vpt_rec_read(const uint8_t *b, uint64_t n, VptRec *r) {
    if (n < 16 || box_g32(b) != 1) return -1;
    r->table = box_g32(b + 4); r->nc = box_g32(b + 8); r->nt = box_g32(b + 12);
    const uint64_t head = 16 + ((uint64_t)r->nc * 4 + 7) / 8 * 8;
    if (head > n) return -1;
    const uint64_t left = n - head;
    if (left != (uint64_t)r->nt * 72 && left != (uint64_t)r->nt * 136) return -1;
    r->grouped = r->nt && left == (uint64_t)r->nt * 136;
    const uint64_t per = r->grouped ? 136 : 72;
    r->col = (uint32_t *)box_xmalloc((size_t)r->nc * 4 + 4);
    r->t = (PlkTile *)box_xcalloc(((size_t)r->nt + 1) * sizeof *r->t); r->g = (PlkGroup *)box_xcalloc(((size_t)r->nt + 1) * sizeof *r->g);
    for (uint32_t k = 0; k < r->nc; k++) r->col[k] = box_g32(b + 16 + 4ull * k);
    for (uint32_t k = 0; k < r->nt; k++) {
        const uint8_t *p = b + head + k * per;
        PlkTile *t = &r->t[k];
        t->first_row = pgen_get64(p + 8); t->row_ids = pgen_get64(p + 16); t->rows = pgen_get64(p + 24); t->first_local = pgen_get64(p + 32);
        t->db = t->table = PLK_NONE32; t->group = PLK_NONE32; t->slot = box_g32(p + 68);      /* file, set, image: numbers of the lost file, made anew */
        if (!r->grouped) continue;
        PlkGroup *g = &r->g[k];
        p += 72;
        g->kind = box_g32(p + 4); g->first_row = pgen_get64(p + 8); g->n = pgen_get64(p + 16); g->seed = pgen_get64(p + 32); g->files = box_g32(p + 40);
        g->map_file = g->map_table = PLK_NONE32;
    }
    return 0;
}
static void vpt_rec_add(VptRecs *rs, const VptRec *r) { rs->r = (VptRec *)conv_xrealloc(rs->r, (size_t)(rs->n + 1) * sizeof *rs->r); rs->r[rs->n++] = *r; }
/* the records of one table: each from its last image that has one. addr is taken over. *got: it has "vcol.part" */
static int vpt_rec_of(char *addr, VptRec *r, int *got, char *err, size_t errlen) {
    memset(r, 0, sizeof *r);
    r->addr = addr;
    *got = 0;
    W5Many *m = w5set_open(addr, 2, err, errlen);
    if (!m) return vpt_w5(err, VU_E_CORRUPT);
    int rc = VU_OK;
    for (uint32_t k = w5set_nfiles(m); k-- > 0 && !rc && !(*got && r->say);) {
        W5R *x = w5set_file(m, k, NULL);
        for (uint32_t q = 0; x && q < w5r_next(x) && !rc; q++) {
            const uint8_t *nm, *b;
            uint32_t nl;
            int64_t col;
            int crit, follows;
            uint64_t len;
            w5r_ext(x, q, &nm, &nl, &col, &crit, &follows, &b, &len);
            if (!*got && nl == sizeof VPT_EXT_PART - 1 && !memcmp(nm, VPT_EXT_PART, nl)) {
                if (vpt_rec_read(b, len, r)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: a damaged record '%s'", addr, VPT_EXT_PART); else *got = 1;
            } else if (!r->say && nl == sizeof VPT_EXT_TABLE - 1 && !memcmp(nm, VPT_EXT_TABLE, nl)) {
                if (len < 16 || box_g32(b) != 1 || len - 16 != (uint64_t)box_g32(b + 8) + box_g32(b + 12)) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: a damaged record '%s'", addr, VPT_EXT_TABLE); break; }
                r->cut = box_g32(b + 4); r->tname_len = box_g32(b + 8); r->rule_len = box_g32(b + 12);
                r->say = (uint8_t *)box_xmalloc((size_t)(len - 16) + 1);
                memcpy(r->say, b + 16, (size_t)(len - 16));
            }
        }
    }
    w5set_close(m);
    return rc;
}
/* the records of a file: a database file has one per table. *sealed: it is a file "gone" */
static int vpt_recs_of(const VptFound *f, uint32_t file, VptRecs *rs, int *sealed, char *err, size_t errlen) {
    VptRec r;
    int got = 0, rc = VU_OK;
    *sealed = 0;
    if (!(f->r.flags & PLK_FILE_DB)) {
        W5FileTables t;
        if (w5file_tables(f->path, &t, err, errlen)) return vpt_w5(err, VU_E_CORRUPT);
        if (t.named) {                                                /* one record for each table that has rows. One without a record is no part of the set */
            for (uint32_t k = 0; k < t.n && !rc; k++) {
                if (!t.t[k].rows) continue;
                if ((rc = vpt_rec_of(vdb_address(f->path, "main", t.t[k].name), &r, &got, err, errlen)) || !got) { vpt_rec_free(&r); continue; }
                r.file = file; r.db = PLK_NONE32; r.tabno = t.t[k].id; r.inside = t.t[k].rows; r.name = vpt_dup(t.t[k].name, strlen(t.t[k].name));
                vpt_rec_add(rs, &r);
            }
            w5file_tables_free(&t);
            return rc;
        }
        w5file_tables_free(&t);
        if ((rc = vpt_rec_of(vpt_dup(f->path, strlen(f->path)), &r, &got, err, errlen)) || !got) {
            vpt_rec_free(&r);
            return rc ? rc : vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no record '%s': it does not say which rows it holds", f->path, VPT_EXT_PART);
        }
        r.file = file; r.db = r.tabno = PLK_NONE32;
        vpt_rec_add(rs, &r);
        return VU_OK;
    }
    VReg *g = vpt_reg(f->path, 0, err, errlen);
    if (!g) return vpt_w5(err, VU_E_CORRUPT);
    for (uint32_t d = 0; d < g->ndb && !rc; d++)
        for (uint32_t k = 0; k < g->db[d].nt && !rc; k++) {
            const VrTab *t = &g->db[d].t[k];
            if (!t->rows) continue;                                   /* empty: a file "gone" has its row ids */
            if ((rc = vpt_rec_of(vdb_address(f->path, g->db[d].name, t->name), &r, &got, err, errlen)) || !got) { vpt_rec_free(&r); continue; }      /* without a record: no part of the set */
            r.file = file; r.db = g->db[d].no; r.tabno = t->no; r.inside = t->rows; r.name = vpt_dup(t->name, strlen(t->name));
            r.gone = !f->maps && !strcmp(g->db[d].name, VPT_DB_GONE);
            *sealed |= r.gone;
            vpt_rec_add(rs, &r);
        }
    vr_free(g);
    return rc;
}
static int vpt_found_cmp(const void *x, const void *y) {              /* by number; of one number the current one first: generation, then time, then name */
    const VptFound *a = (const VptFound *)x, *b = (const VptFound *)y;
    if (a->number != b->number) return a->number < b->number ? -1 : 1;
    if (a->r.gen != b->r.gen) return a->r.gen > b->r.gen ? -1 : 1;
    if (a->mtime != b->mtime) return a->mtime > b->mtime ? -1 : 1;
    return strcmp(a->path, b->path);
}
static int vpt_rec_cmp(const void *x, const void *y) {                /* by table, then column ids: one column set stands together */
    const VptRec *a = (const VptRec *)x, *b = (const VptRec *)y;
    if (a->table != b->table) return a->table < b->table ? -1 : 1;
    const uint32_t m = a->nc < b->nc ? a->nc : b->nc;
    for (uint32_t k = 0; k < m; k++) if (a->col[k] != b->col[k]) return a->col[k] < b->col[k] ? -1 : 1;
    if (a->nc != b->nc) return a->nc < b->nc ? -1 : 1;
    return a->file < b->file ? -1 : a->file > b->file;
}
/* the files of the set under the folder: hashes, facts, of each partition the current file */
static int vpt_gather_files(const char *rdir, const VptRebuild *o, uint8_t set[16], VptFound **out, uint64_t *nout, char *err, size_t errlen) {
    VuFile *vf = NULL;
    uint32_t nvf = 0, nj = 0;
    int rc = vu_list(rdir, NULL, &vf, &nvf, err, errlen);
    if (rc) return rc;
    const uint32_t depth = o && o->depth ? o->depth : 1;
    PtnHashJob *job = (PtnHashJob *)box_xcalloc(((size_t)nvf + 1) * sizeof *job);
    char **full = (char **)box_xcalloc(((size_t)nvf + 1) * sizeof *full), **rel = (char **)box_xcalloc(((size_t)nvf + 1) * sizeof *rel);
    for (uint32_t k = 0; k < nvf; k++) {
        uint32_t levels = 1;
        for (const char *q = vf[k].path; *q; q++) levels += *q == '/';
        if (levels > depth) continue;
        full[nj] = vu_path(rdir, vf[k].path); rel[nj] = vf[k].path; job[nj].path = full[nj];
        nj++;
    }
    rc = nj ? ptn_header_hash_files(job, nj, 0, err, errlen) : VU_OK;
    VptFound *f = (VptFound *)box_xcalloc(((size_t)nj + 1) * sizeof *f);
    uint64_t n = 0;
    int have = o && o->set;
    if (have) memcpy(set, o->set, 16);
    char e2[300];
    for (uint32_t k = 0; k < nj && !rc; k++) {
        PtnId id;
        if ((job[k].rc && job[k].rc != VU_E_UNSUPPORTED) || ptn_id_get(job[k].id, &id, e2, sizeof e2)) continue;      /* no partition file, or one whose id is damaged */
        if (!have) { memcpy(set, id.set, 16); have = 1; }
        else if (memcmp(set, id.set, 16)) { if (!o || !o->set) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s and other files here belong to different sets: say which one", job[k].path); continue; }
        VptFound *x = &f[n];
        V9Stat st;
        memset(x, 0, sizeof *x);
        if (v9_stat(job[k].path, &st)) continue;
        x->dev = (uint64_t)st.st_dev; x->ino = (uint64_t)st.st_ino; x->mtime = (int64_t)st.st_mtime;
        int link = 0;
        for (uint64_t q = 0; q < n && !link; q++) link = f[q].dev == x->dev && f[q].ino == x->ino;
        if (link) continue;
        if (vpt_facts(job[k].path, &x->r, e2, sizeof e2)) { VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: a file of the set that cannot be read, its rows will be missing: %s", job[k].path, e2); continue; }
        x->number = id.number; x->maps = (id.flags & PTN_ID_MAPS) != 0;
        x->r.flags = (id.kind == PTN_KIND_DB ? PLK_FILE_DB : 0) | (x->maps ? PLK_FILE_MAPS : 0);
        x->path = vpt_dup(full[k], strlen(full[k])); x->rel = vpt_dup(rel[k], strlen(rel[k]));
        n++;
    }
    for (uint32_t k = 0; k < nj; k++) free(full[k]);
    free(full); free(rel); free(job);
    vu_files_free(vf, nvf);
    if (!rc && !n) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: no partition files%s", rdir, o && o->set ? " of this set" : "");
    /* copies: the newest is the partition. The others get no rows here: a writer that opens the set finds them */
    if (n) qsort(f, (size_t)n, sizeof *f, vpt_found_cmp);
    uint64_t m = 0;
    for (uint64_t k = 0; k < n; k++) {
        if (m && f[m - 1].number == f[k].number) { VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: a copy of %s, which is newer: not used", f[k].path, f[m - 1].path); free(f[k].path); free(f[k].rel); continue; }
        f[m++] = f[k];
    }
    *out = f; *nout = m;
    return rc;
}

/* everything of the new lookup file while it is put together */
typedef struct { VptBuf file, table, col, set, num, tile, group, text; } VptMake;
#define VPT_N(b, T) ((b).n / sizeof(T))
static uint64_t vpt_make_text(VptMake *m, const void *p, uint64_t n) { const uint64_t at = m->text.n; vpt_buf_add(&m->text, p, n); return at; }
static int vpt_tile_cmp(const void *x, const void *y) { const PlkTile *a = (const PlkTile *)x, *b = (const PlkTile *)y; return a->first_row < b->first_row ? -1 : a->first_row > b->first_row; }
static int vpt_same_group(const PlkGroup *a, const PlkGroup *b) { return a->kind == b->kind && a->first_row == b->first_row && a->n == b->n && a->seed == b->seed && a->files == b->files; }

/* the tiles and groups of one column set from its records r[0 .. n). -> where its row ids end */
static int vpt_make_set(VptMake *m, VptRec *r, uint64_t n, uint32_t set, uint64_t *end, char *err, size_t errlen) {
    PlkTile *pl = NULL, *gt = NULL;                                   /* plain tiles; tiles of groups, their group in .group (place in g) */
    PlkGroup *g = NULL;
    uint64_t npl = 0, ngt = 0;
    uint32_t ng = 0;
    int rc = VU_OK;
    for (uint64_t k = 0; k < n; k++) for (uint32_t q = 0; q < r[k].nt; q++) {
        const PlkTile *t = &r[k].t[q];
        if (r[k].grouped && t->slot != PLK_NONE32) {
            uint32_t j = 0;
            while (j < ng && !vpt_same_group(&g[j], &r[k].g[q])) j++;
            if (j == ng) { g = (PlkGroup *)conv_xrealloc(g, ((size_t)ng + 1) * sizeof *g); g[ng] = r[k].g[q]; g[ng].set = set; g[ng].rows = 0; ng++; }
            gt = (PlkTile *)conv_xrealloc(gt, (size_t)(ngt + 1) * sizeof *gt);
            gt[ngt] = *t; gt[ngt].group = j; ngt++;
        } else { pl = (PlkTile *)conv_xrealloc(pl, (size_t)(npl + 1) * sizeof *pl); pl[npl] = *t; pl[npl].slot = PLK_NONE32; npl++; }
    }
    const uint32_t g0 = (uint32_t)VPT_N(m->group, PlkGroup);
    /* groups: a tile for every slot, in the order of the slots */
    for (uint32_t j = 0; j < ng && !rc; j++) {
        g[j].first_tile = (uint32_t)VPT_N(m->tile, PlkTile);
        uint64_t place = 0;
        for (uint32_t sl = 0; sl < g[j].files && !rc; sl++) {
            const PlkTile *t = NULL;
            for (uint64_t q = 0; q < ngt; q++) {
                if (gt[q].group != j || gt[q].slot != sl) continue;
                if (t) rc = vu_fail(err, errlen, VU_E_CONFLICT, "two files say that they are slot %u of one group", sl);
                t = &gt[q];
            }
            if (rc) break;
            if (!t) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the file of slot %u of %u is missing", sl, g[j].files); break; }
            PlkTile x = *t;
            x.set = set; x.group = g0 + j; x.slot = sl;
            if (x.first_row != place) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "slot %u of a group begins at place %llu, not %llu", sl, (unsigned long long)x.first_row, (unsigned long long)place); break; }
            place += x.row_ids; g[j].rows += x.rows;
            vpt_buf_add(&m->tile, &x, sizeof x);
        }
    }
    /* what lies between the plain tiles and the groups, by row id */
    PlkTile *u = (PlkTile *)box_xmalloc((size_t)(npl + ng + 1) * sizeof *u);
    uint64_t nu = 0, at = 0;
    for (uint64_t k = 0; k < npl; k++) u[nu++] = pl[k];
    for (uint32_t j = 0; j < ng; j++) { memset(&u[nu], 0, sizeof *u); u[nu].first_row = g[j].first_row; u[nu].row_ids = g[j].n; u[nu].group = j; nu++; }
    if (nu) qsort(u, (size_t)nu, sizeof *u, vpt_tile_cmp);
    for (uint64_t k = 0; k < nu && !rc; k++) {
        if (u[k].first_row < at) { rc = vu_fail(err, errlen, VU_E_CONFLICT, "row id %llu is in two files", (unsigned long long)u[k].first_row); break; }
        if (u[k].first_row > at) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the row ids %llu .. %llu are in no file, and no file says that they were deleted: a file is missing", (unsigned long long)at, (unsigned long long)u[k].first_row - 1); break; }
        if (u[k].group == PLK_NONE32) { u[k].set = set; vpt_buf_add(&m->tile, &u[k], sizeof *u); }
        at = u[k].first_row + u[k].row_ids;
    }
    if (!rc && ng) vpt_buf_add(&m->group, g, (uint64_t)ng * sizeof *g);
    *end = at;
    free(u); free(pl); free(gt); free(g);
    return rc;
}
/* the map file of every group of a table: marked as one, with the id of the table, as many rows as the group */
static int vpt_make_maps(VptMake *m, const VptRecs *maps, uint32_t table, uint64_t g0, char *err, size_t errlen) {
    PlkGroup *g = (PlkGroup *)(void *)m->group.p;
    const uint64_t ng = VPT_N(m->group, PlkGroup);
    for (uint64_t k = g0; k < ng; k++) {
        for (uint64_t q = 0; q < maps->n && g[k].map_file == PLK_NONE32; q++) {
            const VptRec *b = &maps->r[q];
            if (b->table != table || strcmp(b->name, "blocks") || b->inside != vpt_nblock(g[k].n)) continue;
            const VptRec *own = NULL;
            for (uint64_t z = 0; z < maps->n; z++) if (maps->r[z].file == b->file && !strcmp(maps->r[z].name, "owner")) own = &maps->r[z];
            if (g[k].kind == PLK_GROUP_MAP ? !own || own->inside != g[k].n : own != NULL) continue;
            g[k].map_file = b->file; g[k].map_table = own ? own->tabno : PLK_NONE32;
        }
        if (g[k].map_file != PLK_NONE32) continue;
        if (g[k].kind == PLK_GROUP_MAP) return vu_fail(err, errlen, VU_E_NOTFOUND, "the map file of table %u is missing: without it nobody knows which row is where", table);
        if (g[k].rows != g[k].n) VCOL_LOG_WARN(VCOL_SUB_UTILS, "table %u: the map with the deleted rows of a shuffled group is missing: reading by row number will not work there", table);
    }
    return VU_OK;
}
static int vpt_col_cmp(const void *x, const void *y) { const PlkColumn *a = (const PlkColumn *)x, *b = (const PlkColumn *)y; return a->id < b->id ? -1 : a->id > b->id; }
/* one column of the table that is made: its name goes into 'texts' */
static void vpt_make_col(VptMake *m, uint32_t id, uint32_t dtype, uint32_t set, uint32_t trow, const uint8_t *name, uint32_t len) {
    PlkColumn c;
    memset(&c, 0, sizeof c);
    c.id = id; c.dtype = dtype; c.set = set; c.table = trow; c.name_len = len; c.name_off = vpt_make_text(m, name, len);
    vpt_buf_add(&m->col, &c, sizeof c);
}
/* the columns of a set whose files are all gone, from the rows of a file "gone" */
static int vpt_make_gone_cols(VptMake *m, const VptRec *x, uint32_t set, uint32_t trow, char *err, size_t errlen) {
    VptH *h = NULL;
    int rc = vpt_h_open(vpt_dup(x->addr, strlen(x->addr)), x->db, x->tabno, &h, err, errlen);
    if (rc) return rc;
    W5Val ty, nm;
    memset(&ty, 0, sizeof ty); memset(&nm, 0, sizeof nm);
    const int64_t c = w5set_find_name(h->m, (const uint8_t *)"name", 4);
    if (h->rows != x->nc || c < 0) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s does not hold the columns of its record", h->addr);
    if (!rc) rc = vpt_numbers(h, "dtype", 0, x->nc, 4, &ty, err, errlen);
    if (!rc && w5set_values(h->m, (uint32_t)c, 0, x->nc, &nm, err, errlen)) rc = vpt_w5(err, VU_E_CORRUPT);
    if (!rc && (nm.rows != x->nc || !nm.ends || nm.valid)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: its column 'name' holds no names", h->addr);
    for (uint32_t k = 0; k < x->nc && !rc; k++) {
        const uint64_t a = k ? nm.ends[k - 1] : 0;
        vpt_make_col(m, x->col[k], box_g32(ty.data + 4ull * k), set, trow, nm.bytes + a, (uint32_t)(nm.ends[k] - a));
    }
    w5v_free(&ty); w5v_free(&nm); vpt_h_free(h);
    return rc;
}
/* a file that lost all its rows, but was not removed any more (a crash): the file "gone" was written last, so the deletion counts */
static int vpt_is_gone(const VptRec *x, const VptRec *r, uint64_t n) {
    for (uint64_t k = 0; k < n; k++) {
        if (!r[k].gone || r[k].nt != x->nt || !x->nt) continue;
        uint32_t q = 0;
        while (q < x->nt && r[k].t[q].first_row == x->t[q].first_row && r[k].t[q].row_ids == x->t[q].row_ids && r[k].t[q].slot == x->t[q].slot && r[k].t[q].first_local == x->t[q].first_local) q++;
        if (q == x->nt) return 1;
    }
    return 0;
}
/* one table from its records r[0 .. n) (sorted: a column set stands together) */
static int vpt_make_table(VptMake *m, const VptFound *f, VptRec *r, uint64_t n, const VptRecs *maps, char *err, size_t errlen) {
    const uint32_t trow = (uint32_t)VPT_N(m->table, PlkTable), id = r[0].table;
    const uint64_t col0 = VPT_N(m->col, PlkColumn), set0 = VPT_N(m->set, PlkSet), g0 = VPT_N(m->group, PlkGroup);
    PlkTable t;
    memset(&t, 0, sizeof t);
    t.id = id; t.first_column = col0; t.first_set = (uint32_t)set0;
    int rc = VU_OK;
    const VptRec *said = NULL;                                        /* the newest file that says how the table is called: all say the same */
    for (uint64_t k = 0; k < n; k++) if (r[k].say && r[k].tname_len && (!said || r[k].file > said->file)) said = &r[k];
    if (!said) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: no file of table %u has the record '%s' with its name", f[r[0].file].path, id, VPT_EXT_TABLE);
    for (uint64_t k = 0; k < n && !rc;) {
        uint64_t e = k;
        while (e < n && r[e].nc == r[k].nc && !memcmp(r[e].col, r[k].col, (size_t)r[k].nc * 4)) e++;
        const uint32_t set = (uint32_t)VPT_N(m->set, PlkSet);
        if (!r[k].nc) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: a record without columns", f[r[k].file].path); break; }
        /* the rows that are left in each tile are counted in the files: a record is as old as the last append */
        int named = 0;
        for (uint64_t q = k; q < e && !rc; q++) {
            VptRec *x = &r[q];
            const VptFound *y = &f[x->file];
            if (!x->gone && vpt_is_gone(x, r + k, e - k)) {
                if (x->tabno == PLK_NONE32) ((PlkFile *)(void *)m->file.p)[x->file].flags |= PLK_FILE_REMOVED;      /* a file with other tables stays */
                VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: all its rows were deleted: it is no part of the set any more and may go", y->path);
                x->nt = 0;
                continue;
            }
            for (uint32_t i = 0; i < x->nt; i++) { x->t[i].file = x->file; x->t[i].db = x->db; x->t[i].table = x->tabno; x->t[i].rows = 0; }
            ((PlkFile *)(void *)m->file.p)[x->file].tiles += x->nt;
            if (x->gone) continue;
            VptH *h = NULL;
            if ((rc = vpt_h_open(vpt_dup(x->addr, strlen(x->addr)), x->db, x->tabno, &h, err, errlen))) break;
            uint64_t sum = 0;
            for (uint32_t i = 0; i < x->nt; i++) { x->t[i].rows = vpt_low(h, x->t[i].first_local + x->t[i].row_ids) - vpt_low(h, x->t[i].first_local); sum += x->t[i].rows; }
            if (sum != h->rows) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s has %llu rows, its record knows %llu of them", h->addr, (unsigned long long)h->rows, (unsigned long long)sum);
            else if (w5set_ncols(h->m) != x->nc) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s has %u columns, its record %u", h->addr, w5set_ncols(h->m), x->nc);
            for (uint32_t c = 0; c < x->nc && !rc && !named; c++) {   /* names and types: from the first file with rows. The columns of a file stand in the order of the record */
                uint32_t nl = 0;
                const uint8_t *nm = w5set_col_name(h->m, c, &nl);
                vpt_make_col(m, x->col[c], w5set_dtype(h->m, c), set, trow, nm, nl);
            }
            named = 1;
            vpt_h_free(h);
        }
        for (uint64_t q = k; q < e && !rc && !named; q++) if (r[q].gone) { rc = vpt_make_gone_cols(m, &r[q], set, trow, err, errlen); named = 1; }
        if (!rc && !named) rc = vu_fail(err, errlen, VU_E_CORRUPT, "table %u: no file has the names of its columns", id);
        if (rc) break;
        PlkSet st;
        memset(&st, 0, sizeof st);
        st.table = trow; st.columns = r[k].nc;
        int run = 1;
        for (uint32_t c = 1; c < r[k].nc; c++) if (r[k].col[c] != r[k].col[0] + c) run = 0;
        if (run) { st.first = r[k].col[0]; st.flags = PLK_SET_RUN; }
        else { st.first = (uint32_t)(m->num.n / 4); vpt_buf_add(&m->num, r[k].col, (uint64_t)r[k].nc * 4); }
        vpt_buf_add(&m->set, &st, sizeof st);
        uint64_t end = 0, live = 0;
        const uint64_t tile0 = VPT_N(m->tile, PlkTile);
        if ((rc = vpt_make_set(m, r + k, e - k, set, &end, err, errlen))) break;
        const PlkTile *ti = (const PlkTile *)(const void *)m->tile.p;
        for (uint64_t q = tile0; q < VPT_N(m->tile, PlkTile); q++) live += ti[q].rows;
        if (t.sets && (end != t.next_row || live != t.rows)) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "the column sets of table %u do not hold the same rows: %llu of %llu, %llu of %llu", id, (unsigned long long)t.rows, (unsigned long long)t.next_row, (unsigned long long)live, (unsigned long long)end); break; }
        t.next_row = end; t.rows = live;
        t.columns += r[k].nc; t.sets++;
        k = e;
    }
    if (rc) return rc;
    qsort((PlkColumn *)(void *)m->col.p + col0, t.columns, sizeof(PlkColumn), vpt_col_cmp);      /* in the order of the table, not of its column sets */
    if ((rc = vpt_make_maps(m, maps, id, g0, err, errlen))) return rc;
    t.cut = said->cut;
    t.name_len = said->tname_len; t.rule_len = said->rule_len; t.name_off = vpt_make_text(m, said->say, (uint64_t)said->tname_len + said->rule_len);      /* back to back, as section 7 has them */
    vpt_buf_add(&m->table, &t, sizeof t);
    return VU_OK;
}

int vpt_rebuild(const char *lookup_path, const VptRebuild *o, char *err, size_t errlen) {
    VU_ERR;
    if (!lookup_path || !plk_is_name(lookup_path)) return vu_fail(err, errlen, VU_E_ARG, "a lookup file is named '<any name>%s'", PLK_EXT);
    if (vu_exists(lookup_path)) return vu_fail(err, errlen, VU_E_EXISTS, "%s is there, and it is never overwritten: put it aside first, `vcol config rename` gives it another name", lookup_path);
    char real[PATH_MAX + 1], *dir = vu_dir_of(lookup_path);
    const char *rdir = v9_realpath(dir, real) ? real : dir;
    VptFound *f = NULL;
    uint64_t nf = 0;
    VptRecs rs, maps;
    VptMake m;
    PlkBase b;
    void *own[5] = {NULL, NULL, NULL, NULL, NULL};
    memset(&rs, 0, sizeof rs); memset(&maps, 0, sizeof maps); memset(&m, 0, sizeof m); memset(&b, 0, sizeof b);
    int rc = vpt_gather_files(rdir, o, b.set, &f, &nf, err, errlen);
    for (uint64_t k = 0; k < nf && !rc; k++) {
        PlkFile r = f[k].r;
        r.state = 1; r.time = vu_now_ms(); r.tiles = 0; r.current = PLK_NONE64;
        r.name_len = (uint32_t)strlen(f[k].rel); r.name_off = vpt_make_text(&m, f[k].rel, r.name_len);
        vpt_buf_add(&m.file, &r, sizeof r);
        int sealed = 0;
        rc = vpt_recs_of(&f[k], (uint32_t)k, f[k].maps ? &maps : &rs, &sealed, err, errlen);
        if (sealed) ((PlkFile *)(void *)m.file.p)[k].flags |= PLK_FILE_SEALED;
    }
    if (!rc && rs.n) qsort(rs.r, (size_t)rs.n, sizeof *rs.r, vpt_rec_cmp);
    for (uint64_t k = 0; k < rs.n && !rc;) {
        uint64_t e = k;
        while (e < rs.n && rs.r[e].table == rs.r[k].table) e++;
        rc = vpt_make_table(&m, f, rs.r + k, e - k, &maps, err, errlen);
        k = e;
    }
    if (!rc) {
        b.state = 1; b.time = vu_now_ms();
        b.next_part = f[nf - 1].number + 1025;                        /* sorted by number. Files that are not here may have had the next ones: a number is never used twice */
        b.limit_bytes = o ? o->limit_bytes : 0; b.limit_rows = o ? o->limit_rows : 0;
        b.flags = o ? o->flags : 0; b.ecc = o ? o->ecc : PLK_ECC_DEFAULT;
        b.files = (const PlkFile *)(const void *)m.file.p; b.nfiles = VPT_N(m.file, PlkFile);
        b.tables = (const PlkTable *)(const void *)m.table.p; b.ntables = VPT_N(m.table, PlkTable);
        b.columns = (const PlkColumn *)(const void *)m.col.p; b.ncolumns = VPT_N(m.col, PlkColumn);
        b.sets = (const PlkSet *)(const void *)m.set.p; b.nsets = VPT_N(m.set, PlkSet);
        b.numbers = (const uint32_t *)(const void *)m.num.p; b.nnumbers = m.num.n / 4;
        b.tiles = (const PlkTile *)(const void *)m.tile.p; b.ntiles = VPT_N(m.tile, PlkTile);
        b.groups = (const PlkGroup *)(const void *)m.group.p; b.ngroups = VPT_N(m.group, PlkGroup);
        b.texts = m.text.p; b.ntexts = m.text.n;
        plk_base_order(&b, own);
        rc = plk_write(lookup_path, &b, err, errlen);                 /* checks all of it as a reader would: no cell twice, none missing */
    }
    for (int k = 0; k < 5; k++) free(own[k]);
    for (uint64_t k = 0; k < rs.n; k++) vpt_rec_free(&rs.r[k]);
    for (uint64_t k = 0; k < maps.n; k++) vpt_rec_free(&maps.r[k]);
    for (uint64_t k = 0; k < nf; k++) { free(f[k].path); free(f[k].rel); }
    free(rs.r); free(maps.r); free(f); free(dir);
    free(m.file.p); free(m.table.p); free(m.col.p); free(m.set.p); free(m.num.p); free(m.tile.p); free(m.group.p); free(m.text.p);
    return rc;
}

#undef VPT_N
#undef VPT_DB_DATA
#undef VPT_DB_MAP
#undef VPT_DB_GONE
#undef VPT_EXT_PART
#undef VPT_EXT_TABLE
#undef VPT_HEAD_MOST
#undef VPT_BLOCK
#undef VPT_RANGES_MAX
#endif
