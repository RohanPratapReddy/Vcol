/* parser.c: the lookup file "<any name>.ptn.lku" itself, see lookups.h (layout sections 3, 4, 14, 16, 22). To be included by vcol.c after gen.c and before lookups.c;
 * compiled by itself it is empty.
 *
 * WHAT IT TRUSTS: nothing. Every size, offset, index and name of the file is checked before it is used (plk_check), the log too, before and after it is laid over the base.
 * MEMORY: the base is mapped from byte 0 to its length and used in place. A section that the log changes is copied (copy on write, PlkSec.own), the others stay mapped.
 *   Read into memory instead: PLK_NO_MAP, v9_get_no_mmap, v9_get_untrusted, Windows, a big endian machine (whose numbers are turned round while reading).
 * NOT HERE: mending from the ECC (recovery/), finding the partition files and their keys (partitions/), the searches (lookups.c). */
#ifndef VCOL_UTILS_INSIDE
typedef int plk_parser_part_of_vcol_c;
#else
#include "lookups.h"

#define PLK_DIR_LEN 32u
#define PLK_REC_HEAD 32u                                              /* "PLOG" | CRC | state | time | length of the payload */
#define PLK_ITEM_HEAD 24u                                             /* section u32 | what u32 | row or length so far u64 | length u64 */
#define PLK_LOG_MOST (4ull << 30)                                     /* a log is written anew long before this */
#define PLK_REWRITE_AT (1ull << 20)
#define PLK_UP8(x) (((x) + 7u) & ~(uint64_t)7u)
#define PLK_CEIL(a, b) (((a) + (b) - 1) / (b))
#define PLK_BAD(...) vu_fail(err, errlen, VU_E_CORRUPT, __VA_ARGS__)
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define PLK_BIG_ENDIAN 1
#endif
#define PLK_SEAL_MOST (1ull << 31)
enum { PLK_WHAT_PUT = 1, PLK_WHAT_ADD = 2, PLK_WHAT_ROTATE = 3, PLK_WHAT_SEAL = 4 };      /* 4: section 0, alone in its record: a seal (utils/seal) over all that stands before it */

static const char *const plk_names[PLK_SECTIONS] = {"header", "slots", "files", "tables", "columns", "column sets", "numbers", "tiles", "groups", "zones", "places", "texts"};
static const uint32_t plk_width_of[PLK_SECTIONS] = {24, 0, sizeof(PlkFile), sizeof(PlkTable), sizeof(PlkColumn), sizeof(PlkSet), 4, sizeof(PlkTile), sizeof(PlkGroup),
                                                    sizeof(PlkZone), sizeof(PlkPlace), 1};

static inline uint32_t plk_g32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void plk_p32(uint8_t *p, uint32_t v) { for (int k = 0; k < 4; k++) p[k] = (uint8_t)(v >> 8 * k); }
static inline void plk_p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline int plk_in(uint64_t off, uint64_t len, uint64_t total) { return off <= total && len <= total - off; }      /* off .. off + len lies in 0 .. total */
static inline uint32_t plk_row_width(uint32_t sec, uint32_t w) { return sec == PLK_SEC_SLOTS ? 1u << w : plk_width_of[sec]; }

/* ---- the fields of every row, for a big endian machine: > 0 a number of that many bytes, < 0 that many bytes as they are, 0 the end */
static const int8_t plk_f_dir[] = {4, 4, 8, 8, 8, 0};
static const int8_t plk_f_files[] = {-64, -64, 8, 8, 8, -32, 4, 4, 8, 8, 8, 4, 4, 8, 0};
static const int8_t plk_f_tables[] = {4, 4, 8, 8, 8, 4, 4, 8, 4, 4, 4, 4, 0};
static const int8_t plk_f_columns[] = {4, 4, 4, 4, 8, 4, 4, 0};
static const int8_t plk_f_sets[] = {4, 4, 4, 4, 4, 4, 0};
static const int8_t plk_f_tiles[] = {4, 4, 8, 8, 8, 8, 4, 4, 8, 8, 4, 4, 0};
static const int8_t plk_f_groups[] = {4, 4, 8, 8, 8, 8, 4, 4, 4, 4, 8, 0};
static const int8_t plk_f_zones[] = {4, 4, 8, 8, 8, 4, 4, 0};
static const int8_t plk_f_places[] = {4, 4, 4, 4, 8, 8, 8, 0};
static const int8_t plk_f_n1[] = {1, 0}, plk_f_n2[] = {2, 0}, plk_f_n4[] = {4, 0}, plk_f_n8[] = {8, 0}, plk_f_raw[] = {0};
static const int8_t *plk_fields(uint32_t sec, uint32_t w) {
    static const int8_t *const slots[4] = {plk_f_n1, plk_f_n2, plk_f_n4, plk_f_n8};
    switch (sec) {
    case PLK_SEC_SLOTS: return slots[w & 3];
    case PLK_SEC_FILES: return plk_f_files;
    case PLK_SEC_TABLES: return plk_f_tables;
    case PLK_SEC_COLUMNS: return plk_f_columns;
    case PLK_SEC_SETS: return plk_f_sets;
    case PLK_SEC_NUMBERS: return plk_f_n4;
    case PLK_SEC_TILES: return plk_f_tiles;
    case PLK_SEC_GROUPS: return plk_f_groups;
    case PLK_SEC_ZONES: return plk_f_zones;
    case PLK_SEC_PLACES: return plk_f_places;
    default: return plk_f_raw;
    }
}
/* little endian <-> this machine, in place. A row is `width` bytes; nothing to do on a little endian machine */
static void plk_swap(const int8_t *f, uint8_t *p, uint64_t rows, uint32_t width) {
#ifdef PLK_BIG_ENDIAN
    for (uint64_t r = 0; r < rows; r++) {
        uint8_t *q = p + r * width;
        for (const int8_t *k = f; *k; k++) {
            const int n = *k > 0 ? *k : -*k;
            if (*k > 0) for (int i = 0; i < n / 2; i++) { const uint8_t t = q[i]; q[i] = q[n - 1 - i]; q[n - 1 - i] = t; }
            q += n;
        }
    }
#else
    (void)f; (void)p; (void)rows; (void)width;
#endif
}

/* ================================================================ state */

typedef struct { uint8_t *p; uint64_t rows, bytes, cap; int own; } PlkSec;      /* p: into the base, or own memory (own) */
typedef struct { uint64_t file; uint8_t salt[32], hash[32]; } PlkRot;
typedef struct {
    PlkHead head;                                                     /* native numbers; state, time and bytes 72 .. 95 as the last record left them */
    PlkSec sec[PLK_SECTIONS];                                         /* 1 .. 11 */
    PlkRot *rot; uint32_t nrot;
    uint64_t records;
    uint32_t crc;                                                     /* of the last record; the first record begins with the first 4 bytes of head.sha */
    uint64_t end;                                                     /* the file is whole up to here: base, its ECC, the whole records and theirs */
    uint8_t chain[32], before[32];                                    /* hash of all whole records; the same without the last one. Of each: SHA-256(what it was | record), 32 zero bytes at first */
    uint8_t *seal; uint64_t seal_n, seal_at;                          /* NULL: the last record is no seal, so the set is not sealed. seal_at: where that record begins */
} PlkState;
struct Plk {
    char *path;
    int fd, writer, flags;
    W5Lock lock;
    int locked;
    const uint8_t *map; uint64_t map_len;                             /* the base, mapped */
    uint8_t *copy;                                                    /* or read */
    uint64_t log_at;                                                  /* where the log begins: base and its ECC */
    PlkState st;
    void *ix; void (*ix_free)(void *);                                /* what lookups.c makes for its searches, made again after every change */
};

static void plk_state_free(PlkState *s) {
    for (int k = 0; k < PLK_SECTIONS; k++) if (s->sec[k].own) free(s->sec[k].p);
    free(s->rot); free(s->seal);
    memset(s, 0, sizeof *s);
}
static void plk_seal_drop(PlkState *s) { free(s->seal); s->seal = NULL; s->seal_n = s->seal_at = 0; }
static void plk_state_clone(const PlkState *a, PlkState *b) {         /* shallow: no section is b's own until it changes. Without the seal: b is made for a change, and that ends it */
    *b = *a;
    b->seal = NULL; b->seal_n = b->seal_at = 0;
    for (int k = 0; k < PLK_SECTIONS; k++) b->sec[k].own = 0;
    b->rot = a->nrot ? (PlkRot *)box_xmalloc(a->nrot * sizeof *a->rot) : NULL;
    if (a->nrot) memcpy(b->rot, a->rot, a->nrot * sizeof *a->rot);
}
static void plk_state_adopt(PlkState *old, PlkState *nw) {            /* nw becomes the state; the memory of old that nw still uses goes over to it */
    for (int k = 0; k < PLK_SECTIONS; k++)
        if (!nw->sec[k].own && old->sec[k].own) { nw->sec[k].own = 1; old->sec[k].own = 0; }
    plk_state_free(old);
    *old = *nw;
}
static void plk_own(PlkSec *s, uint64_t more) {                       /* own memory with room for `more` bytes behind */
    if (s->own && s->bytes + more <= s->cap) return;
    uint64_t cap = s->own ? s->cap : 0;
    if (cap < 64) cap = 64;
    while (cap < s->bytes + more) cap *= 2;
    uint8_t *q = (uint8_t *)box_xmalloc((size_t)cap);
    if (s->bytes) memcpy(q, s->p, (size_t)s->bytes);
    if (s->own) free(s->p);
    s->p = q; s->cap = cap; s->own = 1;
}
static void plk_ix_drop(Plk *p) { if (p->ix && p->ix_free) p->ix_free(p->ix); p->ix = NULL; p->ix_free = NULL; }

#define PLK_ROWS(s, which, T) ((const T *)(const void *)(s)->sec[which].p)

/* ---- slots (section 5): made from the files, never read from a log */
static inline uint64_t plk_slot_rd(const uint8_t *p, uint32_t w, uint64_t k) {
    switch (w) {
    case 0: return p[k];
    case 1: { uint16_t v; memcpy(&v, p + 2 * k, 2); return v; }
    case 2: { uint32_t v; memcpy(&v, p + 4 * k, 4); return v; }
    default: { uint64_t v; memcpy(&v, p + 8 * k, 8); return v; }
    }
}
static inline void plk_slot_wr(uint8_t *p, uint32_t w, uint64_t k, uint64_t v) {
    switch (w) {
    case 0: p[k] = (uint8_t)v; break;
    case 1: { const uint16_t x = (uint16_t)v; memcpy(p + 2 * k, &x, 2); break; }
    case 2: { const uint32_t x = (uint32_t)v; memcpy(p + 4 * k, &x, 4); break; }
    default: memcpy(p + 8 * k, &v, 8); break;
    }
}
static inline uint64_t plk_number_of(const PlkFile *f) { return pgen_get64(f->id); }      /* the id is bytes of the file: little endian */
/* new slots for the files of s: width and h of the header too */
static void plk_slots_make(PlkState *s) {
    const PlkFile *f = PLK_ROWS(s, PLK_SEC_FILES, PlkFile);
    const uint64_t nf = s->sec[PLK_SEC_FILES].rows;
    uint64_t live = 0;
    for (uint64_t i = 0; i < nf; i++) live += !(f[i].flags & PLK_FILE_REMOVED);
    const uint32_t h = ptn_slot_bits(live), w = ptn_index_width(nf);
    const uint64_t n = 1ull << h, mask = n - 1;
    PlkSec *t = &s->sec[PLK_SEC_SLOTS];
    if (t->own) free(t->p);
    t->bytes = n << w; t->rows = n; t->cap = t->bytes; t->own = 1;
    t->p = (uint8_t *)box_xcalloc((size_t)t->bytes);
    for (uint64_t i = 0; i < nf; i++) {
        if (f[i].flags & PLK_FILE_REMOVED) continue;
        uint64_t k = ptn_slot_first(plk_number_of(&f[i]), h);
        while (plk_slot_rd(t->p, w, k)) k = (k + 1) & mask;               /* at most half are used: there is always an empty one */
        plk_slot_wr(t->p, w, k, i + 1);
    }
    s->head.width = (uint8_t)w; s->head.h = (uint8_t)h;
}

/* ================================================================ names */

int plk_is_name(const char *path) {
    const size_t n = path ? strlen(path) : 0, m = sizeof PLK_EXT - 1;
    if (n <= m) return 0;
    const char *b = path + n - m;
    if (b[-1] == '/') return 0;                                       /* ".ptn.lku" alone is no name */
#ifdef _WIN32
    if (b[-1] == '\\') return 0;
    return !v9_strcasecmp(b, PLK_EXT);
#else
    return !strcmp(b, PLK_EXT);
#endif
}
/* the last known name of a partition file: relative, with '/', no "..", no zero byte, no '\\' (section 16) */
static int plk_name_ok(const uint8_t *s, uint64_t n) {
    if (!n) return 1;
    if (s[0] == '/' || (n >= 2 && s[1] == ':')) return 0;
    uint64_t a = 0;
    for (uint64_t i = 0; i <= n; i++) {
        if (i < n && (!s[i] || s[i] == '\\')) return 0;
        if (i == n || s[i] == '/') {
            if (i - a == 2 && s[a] == '.' && s[a + 1] == '.') return 0;
            a = i + 1;
        }
    }
    return 1;
}
static int plk_text_ok(const uint8_t *s, uint64_t n) { for (uint64_t i = 0; i < n; i++) if (!s[i]) return 0; return 1; }      /* names of tables and columns: no zero byte */

/* ================================================================ detecting */

/* p: n bytes, 56 are enough. 1: a lookup file of this sort, 0: something else, -1: one of a later version */
static int lku_sniff(const uint8_t *p, uint64_t n, int sort) {
    if (!p || n < 56) return 0;
    if (vcol_hdr_magic_ok(p)) return p[VCOL_OFF_SORT] != sort ? 0 : !vcol_hdr_version_ok(p + VCOL_HDR_MAGIC_LEN) ? -1 : !p[VCOL_OFF_FLAGS] && p[VCOL_OFF_STATE] == (VCOL_S_NEW | VCOL_S_GROWS | VCOL_S_IDENT) && p[VCOL_OFF_MAY] == VCOL_MAY_ALL && !p[54] && !p[55];
    static const char ptn[16] = PLK_MAGIC, ver[16] = "vcol.ver.lku";      /* the older form. The 4 bytes behind the name are zero */
    if (memcmp(p, sort == VCOL_SORT_PARTS ? ptn : ver, 16)) return 0;
    const uint8_t *v = p + 16;                                        /* vDDDD.DDDD.DDDDD */
    if (v[0] != 'v' || v[5] != '.' || v[10] != '.') return 0;
    for (int k = 1; k < 16; k++) if (k != 5 && k != 10 && (v[k] < '0' || v[k] > '9')) return 0;
    const int major = (v[1] - '0') * 1000 + (v[2] - '0') * 100 + (v[3] - '0') * 10 + (v[4] - '0');
    return major == 1 ? 1 : major > 1 ? -1 : 0;
}
int plk_sniff(const uint8_t *p, uint64_t n) { return lku_sniff(p, n, VCOL_SORT_PARTS); }

/* ================================================================ the header of both kinds of lookup files */

static int lku_zero(const uint8_t *b, uint32_t a, uint32_t z) { for (; a < z; a++) if (b[a]) return 0; return 1; }
/* b: n bytes from the start of the file, PLK_OFF_DIR when it has so many; lku_sniff said 1. -> NULL, or what is wrong */
static const char *lku_head_get(const uint8_t *b, uint64_t n, PlkHead *h) {
    memset(h, 0, sizeof *h);
    h->old = !vcol_hdr_magic_ok(b);
    if (h->old) {
        if (n < PLK_OLD_HEAD) return "too short for a lookup file";
        memcpy(h->set, b + 32, 16); h->state = pgen_get64(b + 48); h->time = (int64_t)pgen_get64(b + 56); h->base_len = pgen_get64(b + 64);
        h->next_part = pgen_get64(b + 72); h->limit_bytes = pgen_get64(b + 80); h->limit_rows = pgen_get64(b + 88);
        memcpy(h->sha, b + 96, 32); h->sections = plk_g32(b + 128); h->width = b[132]; h->h = b[133]; h->zero = (uint16_t)(b[134] | b[135] << 8); h->flags = plk_g32(b + 136); h->ecc = plk_g32(b + 140);
        return NULL;
    }
    if (n < PLK_OFF_DIR) return "too short for a lookup file";
    uint8_t d[32];
    hdr_digest(b, VCOL_HDR_SIDE, d);
    if (!SUMS_OFF && memcmp(d, b + VCOL_OFF_HDR_SHA, 32)) return "its header is damaged (its SHA-256 is wrong)";
    if (lku_zero(b, VCOL_OFF_UID, VCOL_OFF_PLACE) || !lku_zero(b, VCOL_OFF_TYPES, VCOL_OFF_HDR_SHA) || !lku_zero(b, VCOL_OFF_HDR_ECC, VCOL_OFF_UID) || !lku_zero(b, VCOL_OFF_PLACE, VCOL_OFF_SIDE) ||
        !lku_zero(b, VCOL_OFF_SIDE + 48, PLK_OFF_OWN) || !lku_zero(b, PLK_OFF_OWN + 56, PLK_OFF_DIR)) return "its header has no uid, or something where nothing may be";
    const uint8_t *o = b + PLK_OFF_OWN;
    const uint64_t dir = pgen_get64(b + VCOL_OFF_SIDE + 16), dl = pgen_get64(b + VCOL_OFF_SIDE + 24), at = pgen_get64(b + VCOL_OFF_SIDE + 32), len = pgen_get64(b + VCOL_OFF_SIDE + 40);
    memcpy(h->uid, b + VCOL_OFF_UID, VCOL_UID_LEN); memcpy(h->sha, b + VCOL_OFF_HDR_SHA, 32);
    h->state = pgen_get64(b + VCOL_OFF_SIDE); h->time = (int64_t)pgen_get64(b + VCOL_OFF_SIDE + 8);
    memcpy(h->set, o, 16); h->next_part = pgen_get64(o + 16); h->limit_bytes = pgen_get64(o + 24); h->limit_rows = pgen_get64(o + 32);
    h->sections = plk_g32(o + 40); h->width = o[44]; h->h = o[45]; h->zero = (uint16_t)(o[46] | o[47] << 8); h->flags = plk_g32(o + 48); h->ecc = plk_g32(o + 52);
    if (dir != PLK_OFF_DIR || dl != (uint64_t)h->sections * PLK_DIR_LEN || at != dir + dl || at + len < at) return "the places of its directory and its sections are not right";
    h->base_len = at + len;
    return NULL;
}
static inline uint32_t lku_dir_at(const PlkHead *h) { return h->old ? PLK_OLD_HEAD : PLK_OFF_DIR; }
/* base: all base_len bytes. Are the digests over it right? */
static int lku_base_ok(const uint8_t *base, const PlkHead *h) {
    uint8_t d[32];
    if (SUMS_OFF) return 1;
    if (h->old) {
        static const uint8_t zero[32];
        Sha sh;
        sha_init_big(&sh);
        sha_update(&sh, base, 96); sha_update(&sh, zero, 32); sha_update(&sh, base + 128, h->base_len - 128);
        sha_final(&sh, d);
        return !memcmp(d, base + 96, 32);
    }
    const uint64_t at = PLK_OFF_DIR + (uint64_t)h->sections * PLK_DIR_LEN;
    v9_sha256(base + PLK_OFF_OWN, at - PLK_OFF_OWN, d);
    if (memcmp(d, base + VCOL_OFF_META_SHA, 32)) return 0;
    v9_sha256(base + at, h->base_len - at, d);
    return !memcmp(d, base + VCOL_OFF_DATA_SHA, 32);
}
/* o: a base whose directory and sections stand already, all else zero. h->uid zeros: it gets a new one. 0, or -1: no random numbers */
static int lku_head_put(uint8_t *o, PlkHead *h, int sort) {
    const uint64_t dl = (uint64_t)h->sections * PLK_DIR_LEN, at = PLK_OFF_DIR + dl;
    memcpy(o, VCOL_HDR_MAGIC, VCOL_HDR_MAGIC_LEN); memcpy(o + VCOL_HDR_MAGIC_LEN, VCOL_HDR_VERSION, VCOL_HDR_VERSION_LEN);
    o[VCOL_OFF_STATE] = VCOL_S_NEW | VCOL_S_GROWS | VCOL_S_IDENT; o[VCOL_OFF_MAY] = VCOL_MAY_ALL; o[VCOL_OFF_SORT] = (uint8_t)sort;
    memcpy(o + VCOL_OFF_UID, h->uid, VCOL_UID_LEN);
    pgen_put64(o + VCOL_OFF_SIDE, h->state); pgen_put64(o + VCOL_OFF_SIDE + 8, (uint64_t)h->time); pgen_put64(o + VCOL_OFF_SIDE + 16, PLK_OFF_DIR); pgen_put64(o + VCOL_OFF_SIDE + 24, dl);
    pgen_put64(o + VCOL_OFF_SIDE + 32, at); pgen_put64(o + VCOL_OFF_SIDE + 40, h->base_len - at);
    uint8_t *w = o + PLK_OFF_OWN;
    memcpy(w, h->set, 16); pgen_put64(w + 16, h->next_part); pgen_put64(w + 24, h->limit_bytes); pgen_put64(w + 32, h->limit_rows);
    plk_p32(w + 40, h->sections); w[44] = h->width; w[45] = h->h; plk_p32(w + 48, h->flags); plk_p32(w + 52, h->ecc);
    v9_sha256(w, at - PLK_OFF_OWN, o + VCOL_OFF_META_SHA); v9_sha256(o + at, h->base_len - at, o + VCOL_OFF_DATA_SHA);
    if (hdr_uid_make(o, VCOL_HDR_SIDE)) return -1;
    memcpy(h->uid, o + VCOL_OFF_UID, VCOL_UID_LEN);
    hdr_digest(o, VCOL_HDR_SIDE, o + VCOL_OFF_HDR_SHA);
    return 0;
}
/* the header of the lookup file at path. 1: it is one of this sort */
static int lku_peek(const char *path, int sort, PlkHead *h) {
    uint8_t b[PLK_OFF_DIR]; V9Stat st;
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return 0;
    uint64_t n = v9_fstat(fd, &st) ? 0 : (uint64_t)st.st_size;
    if (n > sizeof b) n = sizeof b;
    const int ok = n && !fec_read_all(fd, b, n, 0) && lku_sniff(b, n, sort) == 1 && !lku_head_get(b, n, h);
    v9_close_fd(fd);
    return ok;
}
/* rows of files of the older form, 168 bytes, as those of today: without a uid */
static void lku_files_up(uint8_t *to, const uint8_t *from, uint64_t rows) {
    for (; rows; rows--, to += sizeof(PlkFile), from += PLK_OLD_FILE) { memcpy(to, from, 64); memset(to + 64, 0, VCOL_UID_LEN); memcpy(to + 64 + VCOL_UID_LEN, from + 64, PLK_OLD_FILE - 64); }
}
/* the payload of a record behind a base of the older form, with rows of today; files: the number of that section. free(). What is not right in it stays so, for the one who lays it over */
static uint8_t *lku_log_up(const uint8_t *p, uint64_t n, uint32_t files, uint64_t *out) {
    uint8_t *o = (uint8_t *)box_xmalloc((size_t)(n + n / 2 + 64));    /* 232 for 168: less than half more */
    uint64_t at = 0, to = 0;
    while (n - at >= PLK_ITEM_HEAD) {
        const uint32_t what = plk_g32(p + at + 4);
        const uint64_t row = pgen_get64(p + at + 8), len = pgen_get64(p + at + 16), room = n - at - PLK_ITEM_HEAD;
        if (len > room || PLK_UP8(len) > room) break;
        if (plk_g32(p + at) == files && (what == PLK_WHAT_PUT || what == PLK_WHAT_ADD) && len % PLK_OLD_FILE == 0 && (what == PLK_WHAT_PUT || row % PLK_OLD_FILE == 0)) {
            const uint64_t rows = len / PLK_OLD_FILE;
            memcpy(o + to, p + at, 8);
            pgen_put64(o + to + 8, what == PLK_WHAT_PUT ? row : row / PLK_OLD_FILE * sizeof(PlkFile)); pgen_put64(o + to + 16, rows * sizeof(PlkFile));
            lku_files_up(o + to + PLK_ITEM_HEAD, p + at + PLK_ITEM_HEAD, rows);
            to += PLK_ITEM_HEAD + rows * sizeof(PlkFile);
        } else { memcpy(o + to, p + at, (size_t)(PLK_ITEM_HEAD + PLK_UP8(len))); to += PLK_ITEM_HEAD + PLK_UP8(len); }
        at += PLK_ITEM_HEAD + PLK_UP8(len);
    }
    memcpy(o + to, p + at, (size_t)(n - at));
    *out = to + (n - at);
    return o;
}

/* ================================================================ ECC (section 22): the size of it, and making it. Mending is recovery's */

typedef struct { uint64_t n, B, E, T, P; uint32_t s, k1, m1, n1, k2, m2, n2, G, k3, n3, W, C; } PlkGrid;
/* the grid of a piece of n bytes. -1: a level that is not known, or the piece is too large for its guide */
static int plk_grid(uint64_t n, uint32_t level, PlkGrid *g) {
    static const uint32_t lv[3] = {20, 50, 80};
    static const uint64_t upto[3] = {256u << 10, 64u << 10, 16u << 10};
    static const uint32_t tab[3][2][4] = {{{40, 24, 10, 32}, {180, 75, 96, 255}}, {{21, 43, 6, 32}, {110, 145, 72, 255}}, {{7, 57, 2, 32}, {36, 219, 16, 255}}};      /* k2 m2 k3 n3 */
    memset(g, 0, sizeof *g);
    if (!level) return 0;
    int L = -1;
    for (int i = 0; i < 3; i++) if (lv[i] == level) L = i;
    if (L < 0 || !n || n > (1ull << 50)) return -1;
    const uint32_t *t = tab[L][n > upto[L]];
    g->n = n; g->k2 = t[0]; g->m2 = t[1]; g->k3 = t[2]; g->n3 = t[3]; g->n2 = g->k2 + g->m2;
    uint64_t s = 64;
    while (s < 256 && PLK_CEIL(n, s * g->k2) > 224) s *= 2;           /* s = 64, doubled up to 256 while N / (s k2) > 224 */
    const uint64_t G = PLK_CEIL(n, s * g->k2 * 224);                  /* >= 1, for n >= 1 */
    const uint64_t k1 = PLK_CEIL(n, s * g->k2 * G);                   /* <= 224 */
    uint64_t m1 = PLK_CEIL(k1 * 6, 100);                              /* 6 % of k1, at least 2 */
    if (m1 < 2) m1 = 2;
    if (G > 0xFFFFFFFFull) return -1;
    g->s = (uint32_t)s; g->G = (uint32_t)G; g->k1 = (uint32_t)k1; g->m1 = (uint32_t)m1; g->n1 = g->k1 + g->m1;
    g->B = k1 * g->k2 * G;                                            /* every block of the grid, also those that are zeros behind the piece */
    g->E = G * g->k2 * m1 + G * g->m2 * g->n1;                        /* the rows get m1 each, then every column, also of ECC blocks, m2 */
    g->T = 4 * g->B;                                                  /* the guide: a CRC-32 per data block */
    const uint64_t W = PLK_CEIL(g->T, (uint64_t)g->k3 * 448);
    if (W > 65535) return -1;
    g->W = (uint32_t)W;
    g->P = PLK_CEIL(g->T, W);                                         /* bytes of one part, the last one is shorter */
    g->C = (uint32_t)PLK_UP8(PLK_CEIL(g->P, g->k3));                  /* content of a guide piece, <= 448 */
    return 0;
}
uint64_t plk_ecc_size(uint64_t n, uint32_t level) {
    PlkGrid g;
    if (plk_grid(n, level, &g)) return UINT64_MAX;
    if (!level) return 0;
    return g.E * (g.s + 8) + (uint64_t)g.W * g.n3 * (64 + g.C);
}
static const uint8_t *plk_block(const uint8_t *piece, uint64_t n, uint64_t x, uint32_t s, uint8_t *tmp) {      /* data block x, zeros behind the piece */
    const uint64_t at = x * s;
    if (at + s <= n) return piece + at;
    memset(tmp, 0, s);
    if (at < n) memcpy(tmp, piece + at, (size_t)(n - at));
    return tmp;
}
/* guide piece: "PECC" | CRC-32 of the rest | start u64 | N u64 | part u16 | number u16 | W u16 | level u8 | 0 base, 1 log record u8 | SHA-256 of the N bytes | content */
static void plk_guide_piece(uint8_t *o, const PlkGrid *g, uint64_t start, uint32_t part, uint32_t num, uint32_t level, int is_log, const uint8_t sha[32], const uint8_t *content) {
    memcpy(o, "PECC", 4);
    pgen_put64(o + 8, start); pgen_put64(o + 16, g->n);
    plk_p16(o + 24, part); plk_p16(o + 26, num); plk_p16(o + 28, g->W);
    o[30] = (uint8_t)level; o[31] = (uint8_t)(is_log != 0);
    memcpy(o + 32, sha, 32);
    memcpy(o + 64, content, g->C);
    plk_p32(o + 4, box_crc(o + 8, 56 + (uint64_t)g->C));
}
/* ORDER: ECC blocks of the rows (row, grid, column), then of the ECC rows (row, grid, column); between them, evenly, guide pieces 0 .. n3-k3-1 of every part (number by
 * number, part by part); at the very end pieces n3-k3 .. n3-1 of every part. ECC BLOCK: s bytes | its number in this order u32 | CRC-32 of both, begun with the CRC-32 of the
 * SHA-256 of the piece. Coefficients as in FEC5: Cauchy, 1 / (j xor i), j the place of the ECC block (k .. n-1), i that of the data (0 .. k-1) */
int plk_ecc_make(const uint8_t *piece, uint64_t n, uint64_t start, uint32_t level, int is_log, uint8_t *out, char *err, size_t errlen) {
    VU_ERR;
    PlkGrid g;
    if (plk_grid(n, level, &g)) return vu_fail(err, errlen, VU_E_LIMIT, "ECC of level %u for %llu bytes: not possible", level, (unsigned long long)n);
    if (!level) return VU_OK;
    fec_gf_init();
    const uint64_t s = g.s, G = g.G, k1 = g.k1, m1 = g.m1, n1 = g.n1, k2 = g.k2, m2 = g.m2;
    uint8_t sha[32], tmp[256];
    v9_sha256(piece, n, sha);
    const uint32_t seed = box_crc(sha, 32);
    uint8_t *re = (uint8_t *)box_xcalloc((size_t)(k2 * G * m1 * s)), *ce = (uint8_t *)box_xcalloc((size_t)(m2 * G * n1 * s));
    for (uint64_t r = 0; r < k2; r++)
        for (uint64_t gg = 0; gg < G; gg++)
            for (uint64_t c = 0; c < k1; c++) {
                const uint8_t *d = plk_block(piece, n, r * G * k1 + gg * k1 + c, g.s, tmp);
                for (uint64_t e = 0; e < m1; e++) fec_xor_mul_row(re + ((r * G + gg) * m1 + e) * s, d, fec_gf_inv((uint8_t)((k1 + e) ^ c)), s);
            }
    for (uint64_t e = 0; e < m2; e++)
        for (uint64_t gg = 0; gg < G; gg++)
            for (uint64_t c = 0; c < n1; c++) {
                uint8_t *dst = ce + ((e * G + gg) * n1 + c) * s;
                for (uint64_t r = 0; r < k2; r++) {
                    const uint8_t *src = c < k1 ? plk_block(piece, n, r * G * k1 + gg * k1 + c, g.s, tmp) : re + ((r * G + gg) * m1 + (c - k1)) * s;
                    fec_xor_mul_row(dst, src, fec_gf_inv((uint8_t)((k2 + e) ^ r)), s);
                }
            }
    /* the guide: CRC-32 of every data block, W parts, each k3 pieces coded to n3 */
    const uint64_t C = g.C, gp = 64 + C;
    uint8_t *crcs = (uint8_t *)box_xcalloc((size_t)(g.W * g.P)), *part = (uint8_t *)box_xmalloc((size_t)(g.k3 * C)), *par = (uint8_t *)box_xmalloc((size_t)C);
    uint8_t *guide = (uint8_t *)box_xmalloc((size_t)((uint64_t)g.W * g.n3 * gp));
    for (uint64_t x = 0; x < g.B; x++) plk_p32(crcs + 4 * x, box_crc(plk_block(piece, n, x, g.s, tmp), s));
    for (uint32_t w = 0; w < g.W; w++) {
        memset(part, 0, (size_t)(g.k3 * C));
        const uint64_t at = (uint64_t)w * g.P, len = at >= g.T ? 0 : g.T - at < g.P ? g.T - at : g.P;      /* the last parts may be short, or empty */
        if (len) memcpy(part, crcs + at, (size_t)len);
        for (uint32_t j = 0; j < g.n3; j++) {
            const uint8_t *content = part + (uint64_t)j * C;
            if (j >= g.k3) {
                memset(par, 0, (size_t)C);
                for (uint32_t i = 0; i < g.k3; i++) fec_xor_mul_row(par, part + (uint64_t)i * C, fec_gf_inv((uint8_t)(j ^ i)), C);
                content = par;
            }
            plk_guide_piece(guide + ((uint64_t)j * g.W + w) * gp, &g, start, w, j, level, is_log, sha, content);      /* by number, then part */
        }
    }
    /* out, in the order of the layout */
    uint8_t *o = out;
    const uint64_t Q = (uint64_t)(g.n3 - g.k3) * g.W;
    uint64_t q = 0;
    for (uint64_t b = 0; b < g.E; b++) {
        while (q < Q && (q + 1) * g.E / (Q + 1) <= b) { memcpy(o, guide + q * gp, (size_t)gp); o += gp; q++; }
        const uint64_t rows = k2 * G * m1;
        memcpy(o, b < rows ? re + b * s : ce + (b - rows) * s, (size_t)s);
        plk_p32(o + s, (uint32_t)b);
        plk_p32(o + s + 4, v5_crc(seed, o, s + 4));
        o += s + 8;
    }
    for (; q < Q; q++) { memcpy(o, guide + q * gp, (size_t)gp); o += gp; }
    memcpy(o, guide + Q * gp, (size_t)((uint64_t)g.k3 * g.W * gp));      /* the last k3 of every part */
    free(re); free(ce); free(crcs); free(part); free(par); free(guide);
    return VU_OK;
}

/* ================================================================ the checks (section 16). Everything an index names exists; nothing overflows */

typedef struct { uint64_t a, b, c, d; uint32_t i; } PlkKey4;
static int plk_cmp4(const void *x, const void *y) {
    const PlkKey4 *a = (const PlkKey4 *)x, *b = (const PlkKey4 *)y;
    if (a->a != b->a) return a->a < b->a ? -1 : 1;
    if (a->b != b->b) return a->b < b->b ? -1 : 1;
    if (a->c != b->c) return a->c < b->c ? -1 : 1;
    if (a->d != b->d) return a->d < b->d ? -1 : 1;
    return a->i < b->i ? -1 : a->i > b->i;
}
static int plk_cmp_keys(const void *x, const void *y) { return memcmp(*(const uint8_t *const *)x, *(const uint8_t *const *)y, 64); }
/* the row of column (table row, id): binary search in keys sorted by (table, id). -1: none */
static int64_t plk_col_find(const PlkKey4 *k, uint64_t n, uint64_t table, uint64_t id) {
    uint64_t lo = 0, hi = n;
    while (lo < hi) {
        const uint64_t m = lo + (hi - lo) / 2;
        if (k[m].a < table || (k[m].a == table && k[m].b < id)) lo = m + 1; else hi = m;
    }
    return lo < n && k[lo].a == table && k[lo].b == id ? (int64_t)k[lo].i : -1;
}
static int plk_zone_order(uint32_t kind, uint64_t a, uint64_t b) {    /* 1: a <= b in the order of the kind */
    switch (kind) {
    case PLK_ZONE_I64: return (int64_t)a <= (int64_t)b;
    case PLK_ZONE_F64: { double x, y; memcpy(&x, &a, 8); memcpy(&y, &b, 8); return x != x || y != y || x <= y; }      /* NaN as in SPEC 19.4: not judged here */
    default: return a <= b;                                           /* u64, and text: its first 8 bytes, highest first */
    }
}

/* base: also the slots and the order of the tiles, which a log does not keep (they are made new in memory) */
static int plk_check(const PlkState *s, int base, char *err, size_t errlen) {
    const PlkHead *h = &s->head;
    const PlkFile *f = PLK_ROWS(s, PLK_SEC_FILES, PlkFile);
    const PlkTable *t = PLK_ROWS(s, PLK_SEC_TABLES, PlkTable);
    const PlkColumn *c = PLK_ROWS(s, PLK_SEC_COLUMNS, PlkColumn);
    const PlkSet *cs = PLK_ROWS(s, PLK_SEC_SETS, PlkSet);
    const uint32_t *num = PLK_ROWS(s, PLK_SEC_NUMBERS, uint32_t);
    const PlkTile *ti = PLK_ROWS(s, PLK_SEC_TILES, PlkTile);
    const PlkGroup *gr = PLK_ROWS(s, PLK_SEC_GROUPS, PlkGroup);
    const PlkZone *z = PLK_ROWS(s, PLK_SEC_ZONES, PlkZone);
    const PlkPlace *pl = PLK_ROWS(s, PLK_SEC_PLACES, PlkPlace);
    const uint8_t *tx = s->sec[PLK_SEC_TEXTS].p;
    const uint64_t nf = s->sec[PLK_SEC_FILES].rows, nt = s->sec[PLK_SEC_TABLES].rows, nc = s->sec[PLK_SEC_COLUMNS].rows, ns = s->sec[PLK_SEC_SETS].rows;
    const uint64_t nn = s->sec[PLK_SEC_NUMBERS].rows, nti = s->sec[PLK_SEC_TILES].rows, ng = s->sec[PLK_SEC_GROUPS].rows, nz = s->sec[PLK_SEC_ZONES].rows;
    const uint64_t np = s->sec[PLK_SEC_PLACES].rows, ntx = s->sec[PLK_SEC_TEXTS].bytes;
    int rc = VU_OK;
    PlkKey4 *keys = NULL, *cols = NULL;
    const uint8_t **fk = NULL;
    uint64_t *cnt = NULL;
    uint8_t *mark = NULL;

    /* ---- header */
    if (h->flags & ~PLK_HEAD_FLAGS_KNOWN) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "lookup file: flags 0x%x in its header that this program does not know", h->flags);
    if (h->ecc != 0 && h->ecc != 20 && h->ecc != 50 && h->ecc != 80) return PLK_BAD("lookup file: ECC level %u (only 0, 20, 50, 80)", h->ecc);
    if (h->zero) return PLK_BAD("lookup file: two bytes of its header are not zero");
    if (nf >= PLK_NONE32 || nt >= PLK_NONE32 || nc >= PLK_NONE32 || ns >= PLK_NONE32 || nti >= PLK_NONE32 || ng >= PLK_NONE32 || nn >= PLK_NONE32)
        return vu_fail(err, errlen, VU_E_LIMIT, "lookup file: more rows than an index of 32 bits can name");

    /* ---- files */
    cnt = (uint64_t *)box_xcalloc((size_t)(nf + 1) * 8);
    for (uint64_t k = 0; k < nti; k++) if (ti[k].file < nf) cnt[ti[k].file]++;
    keys = (PlkKey4 *)box_xmalloc((size_t)(nf + 1) * sizeof *keys);
    fk = (const uint8_t **)box_xmalloc((size_t)(nf + 1) * sizeof *fk);
    uint64_t nk = 0, nlive = 0;
    for (uint64_t i = 0; i < nf && !rc; i++) {
        const PlkFile *x = &f[i];
        PtnId id;
        char e[160];
        if (x->flags & ~PLK_FILE_FLAGS_KNOWN) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "lookup file: file %llu has flags 0x%x that this program does not know", (unsigned long long)i, x->flags); break; }
        if (cnt[i] != x->tiles) { rc = PLK_BAD("lookup file: file %llu says %u tiles, %llu name it", (unsigned long long)i, x->tiles, (unsigned long long)cnt[i]); break; }
        if (x->flags & PLK_FILE_REMOVED) continue;                    /* the row is free: no tile names it (checked with the tiles) */
        const int r = ptn_id_get(x->id, &id, e, sizeof e);
        if (r) { rc = vu_fail(err, errlen, r, "lookup file: file %llu: %s", (unsigned long long)i, e); break; }
        if (memcmp(id.set, h->set, 16)) { rc = PLK_BAD("lookup file: file %llu belongs to another set", (unsigned long long)i); break; }
        if ((id.kind == PTN_KIND_DB) != !!(x->flags & PLK_FILE_DB)) { rc = PLK_BAD("lookup file: file %llu: its flags and its partition id do not agree on its kind", (unsigned long long)i); break; }
        if (!!(id.flags & PTN_ID_MAPS) != !!(x->flags & PLK_FILE_MAPS)) { rc = PLK_BAD("lookup file: file %llu: flag 16 and its partition id do not agree", (unsigned long long)i); break; }
        if (id.number >= h->next_part) { rc = PLK_BAD("lookup file: file %llu has partition number %llu, the next one is %llu", (unsigned long long)i, (unsigned long long)id.number, (unsigned long long)h->next_part); break; }
        if (x->end < 72 || x->end > x->size) { rc = PLK_BAD("lookup file: file %llu: its logical end is not inside it", (unsigned long long)i); break; }
        if (!plk_in(x->name_off, x->name_len, ntx) || !plk_name_ok(tx + x->name_off, x->name_len)) { rc = PLK_BAD("lookup file: file %llu: its name is outside of 'texts', absolute, or leads out of the folder", (unsigned long long)i); break; }
        if (x->flags & PLK_FILE_COPY) {
            if (x->current >= nf || x->current == i || (f[x->current].flags & (PLK_FILE_COPY | PLK_FILE_REMOVED)) || memcmp(f[x->current].id, x->id, 32) || x->tiles)
                { rc = PLK_BAD("lookup file: file %llu is a copy, but not of a current file with its id, or it has tiles", (unsigned long long)i); break; }
        } else {
            if (x->current != PLK_NONE64) { rc = PLK_BAD("lookup file: file %llu is no copy, but names a current file", (unsigned long long)i); break; }
            keys[nlive].a = id.number; keys[nlive].b = keys[nlive].c = keys[nlive].d = 0; keys[nlive].i = (uint32_t)i; nlive++;
        }
        fk[nk++] = x->hash;                                           /* the 64 bytes: hash, then id, back to back */
    }
    if (!rc && nlive > 1) {
        qsort(keys, (size_t)nlive, sizeof *keys, plk_cmp4);
        for (uint64_t k = 1; k < nlive && !rc; k++) if (keys[k].a == keys[k - 1].a) rc = PLK_BAD("lookup file: files %u and %u are both the current file of partition %llu", keys[k - 1].i, keys[k].i, (unsigned long long)keys[k].a);
    }
    if (!rc && nk > 1) {
        qsort(fk, (size_t)nk, sizeof *fk, plk_cmp_keys);
        for (uint64_t k = 1; k < nk && !rc; k++) if (!memcmp(fk[k], fk[k - 1], 64)) rc = PLK_BAD("lookup file: two files with the same key (header hash and partition id)");
    }
    if (rc) goto out;

    /* ---- tables */
    free(keys); keys = (PlkKey4 *)box_xmalloc((size_t)(nt + nc + 1) * sizeof *keys);
    uint64_t sum_cols = 0, sum_sets = 0;
    for (uint64_t i = 0; i < nt && !rc; i++) {
        const PlkTable *x = &t[i];
        if (x->cut >= PLK_CUT_KINDS) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "lookup file: table %llu is cut in a way (%u) this program does not know", (unsigned long long)i, x->cut); break; }
        if (x->rows > x->next_row) { rc = PLK_BAD("lookup file: table %llu has more rows than row ids", (unsigned long long)i); break; }
        if (!plk_in(x->first_column, x->columns, nc) || !plk_in(x->first_set, x->sets, ns)) { rc = PLK_BAD("lookup file: table %llu: its columns or column sets are not there", (unsigned long long)i); break; }
        const uint64_t tl = (uint64_t)x->name_len + x->db_name_len + x->rule_len;
        if (!plk_in(x->name_off, tl, ntx) || !plk_text_ok(tx + x->name_off, (uint64_t)x->name_len + x->db_name_len)) { rc = PLK_BAD("lookup file: table %llu: its names are outside of 'texts' or hold a zero byte", (unsigned long long)i); break; }
        for (uint64_t k = 0; k < x->columns && !rc; k++) if (c[x->first_column + k].table != i) rc = PLK_BAD("lookup file: column %llu stands in table %llu, but names another one", (unsigned long long)(x->first_column + k), (unsigned long long)i);
        for (uint64_t k = 0; k < x->sets && !rc; k++) if (cs[x->first_set + k].table != i) rc = PLK_BAD("lookup file: column set %llu stands in table %llu, but names another one", (unsigned long long)(x->first_set + k), (unsigned long long)i);
        sum_cols += x->columns; sum_sets += x->sets;
        keys[i].a = x->id; keys[i].b = keys[i].c = keys[i].d = 0; keys[i].i = (uint32_t)i;
    }
    if (!rc && (sum_cols != nc || sum_sets != ns)) rc = PLK_BAD("lookup file: not every column or column set belongs to exactly one table");
    if (!rc && nt > 1) {
        qsort(keys, (size_t)nt, sizeof *keys, plk_cmp4);
        for (uint64_t k = 1; k < nt && !rc; k++) if (keys[k].a == keys[k - 1].a) rc = PLK_BAD("lookup file: table id %llu is used twice", (unsigned long long)keys[k].a);
    }
    if (rc) goto out;

    /* ---- columns: (table, id) once each */
    cols = (PlkKey4 *)box_xmalloc((size_t)(nc + 1) * sizeof *cols);
    for (uint64_t i = 0; i < nc && !rc; i++) {
        const PlkColumn *x = &c[i];
        if (x->flags & ~PLK_COL_FLAGS_KNOWN) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "lookup file: column %llu has flags 0x%x that this program does not know", (unsigned long long)i, x->flags); break; }
        if (x->table >= nt || x->set >= ns || cs[x->set].table != x->table) { rc = PLK_BAD("lookup file: column %llu names a table or column set that is not there, or not its own", (unsigned long long)i); break; }
        if (!plk_in(x->name_off, x->name_len, ntx) || !plk_text_ok(tx + x->name_off, x->name_len)) { rc = PLK_BAD("lookup file: column %llu: its name is outside of 'texts' or holds a zero byte", (unsigned long long)i); break; }
        cols[i].a = x->table; cols[i].b = x->id; cols[i].c = cols[i].d = 0; cols[i].i = (uint32_t)i;
    }
    if (!rc && nc > 1) {
        qsort(cols, (size_t)nc, sizeof *cols, plk_cmp4);
        for (uint64_t k = 1; k < nc && !rc; k++) if (cols[k].a == cols[k - 1].a && cols[k].b == cols[k - 1].b) rc = PLK_BAD("lookup file: column id %llu is used twice in one table", (unsigned long long)cols[k].b);
    }
    if (rc) goto out;

    /* ---- column sets: every column in exactly one, all of one table */
    free(cnt); cnt = (uint64_t *)box_xcalloc((size_t)(ns + 1) * 8);
    for (uint64_t i = 0; i < nc; i++) cnt[c[i].set]++;
    mark = (uint8_t *)box_xcalloc((size_t)nc + 1);
    for (uint64_t i = 0; i < ns && !rc; i++) {
        const PlkSet *x = &cs[i];
        if (x->flags & ~PLK_SET_FLAGS_KNOWN) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "lookup file: column set %llu has flags 0x%x that this program does not know", (unsigned long long)i, x->flags); break; }
        if (!x->columns || x->columns != cnt[i]) { rc = PLK_BAD("lookup file: column set %llu says %u columns, %llu name it", (unsigned long long)i, x->columns, (unsigned long long)cnt[i]); break; }
        if (!(x->flags & PLK_SET_RUN) && !plk_in(x->first, x->columns, nn)) { rc = PLK_BAD("lookup file: column set %llu: its column ids are not in 'numbers'", (unsigned long long)i); break; }
        if ((x->flags & PLK_SET_RUN) && (uint64_t)x->first + x->columns - 1 > 0xFFFFFFFFull) { rc = PLK_BAD("lookup file: column set %llu: its column ids go beyond 32 bits", (unsigned long long)i); break; }
        for (uint32_t k = 0; k < x->columns && !rc; k++) {
            const uint64_t id = x->flags & PLK_SET_RUN ? (uint64_t)x->first + k : num[x->first + k];
            const int64_t r = plk_col_find(cols, nc, x->table, id);
            if (r < 0 || c[r].set != i || mark[r]) rc = PLK_BAD("lookup file: column set %llu names column id %llu, which is not one of its own, or twice", (unsigned long long)i, (unsigned long long)id);
            else mark[r] = 1;
        }
    }
    if (rc) goto out;

    /* ---- groups */
    for (uint64_t i = 0; i < ng && !rc; i++) {
        const PlkGroup *x = &gr[i];
        if (x->kind != PLK_GROUP_FORMULA && x->kind != PLK_GROUP_MAP) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "lookup file: group %llu of a kind (%u) this program does not know", (unsigned long long)i, x->kind); break; }
        if (x->set >= ns || !x->n || x->rows > x->n || !x->files || !plk_in(x->first_tile, x->files, nti) || x->zero || x->first_row + x->n < x->first_row)
            { rc = PLK_BAD("lookup file: group %llu: its column set, rows or tiles are not right", (unsigned long long)i); break; }
        if (x->map_file != PLK_NONE32 && (x->map_file >= nf || (f[x->map_file].flags & (PLK_FILE_REMOVED | PLK_FILE_COPY)) || !(f[x->map_file].flags & PLK_FILE_MAPS)))
            { rc = PLK_BAD("lookup file: group %llu: its map file is not a current file with maps", (unsigned long long)i); break; }
        if (x->kind == PLK_GROUP_MAP && x->map_file == PLK_NONE32) { rc = PLK_BAD("lookup file: group %llu is a map, but has no map file", (unsigned long long)i); break; }
        uint64_t place = 0, live = 0;
        for (uint32_t k = 0; k < x->files && !rc; k++) {
            const PlkTile *y = &ti[x->first_tile + k];
            if (y->group != i || y->slot != k || y->set != x->set) rc = PLK_BAD("lookup file: tile %llu is not slot %u of group %llu", (unsigned long long)(x->first_tile + k), k, (unsigned long long)i);
            else if (y->first_row != place) rc = PLK_BAD("lookup file: group %llu: the places of its slots do not touch", (unsigned long long)i);
            place += y->row_ids; live += y->rows;
        }
        if (!rc && (place != x->n || live != x->rows)) rc = PLK_BAD("lookup file: group %llu: its slots hold %llu places and %llu rows, not %llu and %llu", (unsigned long long)i,
                                                         (unsigned long long)place, (unsigned long long)live, (unsigned long long)x->n, (unsigned long long)x->rows);
    }
    if (rc) goto out;

    /* ---- tiles */
    free(keys); keys = (PlkKey4 *)box_xmalloc((size_t)(nti + ng + 1) * sizeof *keys);
    uint64_t nint = 0;
    for (uint64_t i = 0; i < nti && !rc; i++) {
        const PlkTile *x = &ti[i];
        if (x->file >= nf || (f[x->file].flags & (PLK_FILE_COPY | PLK_FILE_REMOVED)) || x->set >= ns) { rc = PLK_BAD("lookup file: tile %llu names a file or column set that is not there, a removed file or a copy", (unsigned long long)i); break; }
        if (!x->row_ids || x->rows > x->row_ids || x->first_row + x->row_ids < x->first_row || x->first_local + x->row_ids < x->first_local)
            { rc = PLK_BAD("lookup file: tile %llu: its row ids or rows are not right", (unsigned long long)i); break; }
        if ((x->image_off || x->image_len) && !plk_in(x->image_off, x->image_len, f[x->file].end)) { rc = PLK_BAD("lookup file: tile %llu: its image is not inside its file", (unsigned long long)i); break; }
        if (x->group == PLK_NONE32) {
            if (x->slot != PLK_NONE32) { rc = PLK_BAD("lookup file: tile %llu has a slot but no group", (unsigned long long)i); break; }
            keys[nint].a = x->set; keys[nint].b = x->first_row; keys[nint].c = x->row_ids; keys[nint].d = x->rows; keys[nint].i = (uint32_t)i; nint++;
        } else if (x->group >= ng || x->slot >= gr[x->group].files || gr[x->group].first_tile + (uint64_t)x->slot != i) {
            rc = PLK_BAD("lookup file: tile %llu: its group or slot is not there", (unsigned long long)i); break;
        }
    }
    for (uint64_t i = 0; i < ng && !rc; i++) { keys[nint].a = gr[i].set; keys[nint].b = gr[i].first_row; keys[nint].c = gr[i].n; keys[nint].d = gr[i].rows; keys[nint].i = (uint32_t)(nti + i); nint++; }
    if (rc) goto out;
    /* NO CELL TWICE, NONE MISSING: per column set, by row id: from 0, touching, up to 'next row id'; the rows there added up are those of the table */
    qsort(keys, (size_t)nint, sizeof *keys, plk_cmp4);
    for (uint64_t i = 0; i < ns && !rc; i++) {
        int miss = 0;
        for (uint64_t k = 0; k < nc; k++) if (c[k].set == i && (c[k].flags & PLK_COL_MAY_MISS)) miss = 1;
        uint64_t lo = 0, hi = nint;
        while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (keys[m].a < i) lo = m + 1; else hi = m; }
        uint64_t at = 0, live = 0;
        for (uint64_t k = lo; k < nint && keys[k].a == i && !rc; k++) {
            if (keys[k].b < at || (!miss && keys[k].b != at)) rc = PLK_BAD("lookup file: column set %llu: row id %llu is in two tiles, or missing", (unsigned long long)i, (unsigned long long)(keys[k].b < at ? keys[k].b : at));
            at = keys[k].b + keys[k].c; live += keys[k].d;
        }
        const PlkTable *x = &t[cs[i].table];
        if (!rc && (at > x->next_row || (!miss && at != x->next_row))) rc = PLK_BAD("lookup file: column set %llu ends at row id %llu, the table at %llu", (unsigned long long)i, (unsigned long long)at, (unsigned long long)x->next_row);
        if (!rc && (live > x->rows || (!miss && live != x->rows))) rc = PLK_BAD("lookup file: column set %llu has %llu rows, its table %llu", (unsigned long long)i, (unsigned long long)live, (unsigned long long)x->rows);
    }
    if (rc) goto out;
    /* local ids: inside one table of one file a local id names one row. Tiles of one table may share them only for the same rows (the same row id - local id) */
    nint = 0;
    for (uint64_t i = 0; i < nti; i++) {
        const PlkTile *x = &ti[i];
        keys[nint].a = (uint64_t)x->file << 32 | x->db; keys[nint].b = x->table; keys[nint].c = x->first_local; keys[nint].d = x->row_ids; keys[nint].i = (uint32_t)i; nint++;
    }
    qsort(keys, (size_t)nint, sizeof *keys, plk_cmp4);
    for (uint64_t k = 0, top = 0, by = 0; k < nint && !rc; k++) {
        if (k && keys[k].a == keys[k - 1].a && keys[k].b == keys[k - 1].b && keys[k].c < top) {
            const PlkTile *x = &ti[keys[k].i], *y = &ti[by];
            if (x->group != PLK_NONE32 || y->group != PLK_NONE32 || cs[x->set].table != cs[y->set].table || x->first_local - x->first_row != y->first_local - y->first_row)
                rc = PLK_BAD("lookup file: tiles %u and %llu give one local id of file %u to different rows", keys[k].i, (unsigned long long)by, x->file);
        } else top = 0;
        if (keys[k].c + keys[k].d > top) { top = keys[k].c + keys[k].d; by = keys[k].i; }
    }
    if (rc) goto out;
    /* the base: a column set names its tiles, plain ones by row id, then those of its groups by group and slot */
    if (base) {
        uint64_t sum = 0;
        for (uint64_t i = 0; i < ns && !rc; i++) {
            const PlkSet *x = &cs[i];
            if (!plk_in(x->first_tile, x->tiles, nti)) { rc = PLK_BAD("lookup file: column set %llu: its tiles are not there", (unsigned long long)i); break; }
            for (uint32_t k = 0; k < x->tiles && !rc; k++) {
                const PlkTile *y = &ti[x->first_tile + k], *p = k ? y - 1 : NULL;
                if (y->set != i) rc = PLK_BAD("lookup file: column set %llu names tile %llu of another set", (unsigned long long)i, (unsigned long long)(x->first_tile + k));
                else if (p && ((p->group != PLK_NONE32 && y->group == PLK_NONE32) || (p->group == PLK_NONE32 && y->group == PLK_NONE32 && p->first_row >= y->first_row) ||
                               (p->group != PLK_NONE32 && y->group != PLK_NONE32 && (p->group > y->group || (p->group == y->group && p->slot >= y->slot)))))
                    rc = PLK_BAD("lookup file: the tiles of column set %llu are not in order", (unsigned long long)i);
            }
            sum += x->tiles;
        }
        if (!rc && sum != nti) rc = PLK_BAD("lookup file: not every tile belongs to exactly one column set");
    }
    if (rc) goto out;

    /* ---- zones, places */
    for (uint64_t i = 0; i < nz && !rc; i++) {
        const PlkZone *x = &z[i];
        if (x->tile >= nti || x->zero || !x->kind || x->kind > PLK_ZONE_TEXT) { rc = PLK_BAD("lookup file: zone %llu: its tile or kind is not there", (unsigned long long)i); break; }
        const int64_t r = plk_col_find(cols, nc, cs[ti[x->tile].set].table, x->column);
        if (r < 0 || c[r].set != ti[x->tile].set) rc = PLK_BAD("lookup file: zone %llu names a column that its tile does not hold", (unsigned long long)i);
        else if (!plk_zone_order(x->kind, x->least, x->most)) rc = PLK_BAD("lookup file: zone %llu: its smallest value is above its largest", (unsigned long long)i);
    }
    for (uint64_t i = 0; i < np && !rc; i++) {
        const PlkPlace *x = &pl[i];
        if (x->tile >= nti || x->zero) { rc = PLK_BAD("lookup file: place %llu: its tile is not there", (unsigned long long)i); break; }
        const PlkFile *y = &f[ti[x->tile].file];
        const int64_t r = plk_col_find(cols, nc, cs[ti[x->tile].set].table, x->column);
        if (!(y->flags & PLK_FILE_SEALED)) rc = PLK_BAD("lookup file: place %llu is in a file that is not sealed", (unsigned long long)i);
        else if (r < 0 || c[r].set != ti[x->tile].set) rc = PLK_BAD("lookup file: place %llu names a column that its tile does not hold", (unsigned long long)i);
        else if (!plk_in(x->off, x->len, y->end)) rc = PLK_BAD("lookup file: place %llu: its block is not inside its file", (unsigned long long)i);
    }
    if (rc) goto out;

    /* ---- slots: each file that is not removed once, found from its first slot without an empty one between; at most half used */
    if (base) {
        const PlkSec *sl = &s->sec[PLK_SEC_SLOTS];
        const uint32_t w = h->width;
        if (w > 3 || w < ptn_index_width(nf) || h->h > 40 || sl->rows != 1ull << h->h || sl->bytes != sl->rows << w) { rc = PLK_BAD("lookup file: its hash table does not have 2^h slots of its width"); goto out; }
        free(mark); mark = (uint8_t *)box_xcalloc((size_t)nf + 1);
        uint64_t used = 0;
        const uint64_t mask = sl->rows - 1;
        for (uint64_t k = 0; k < sl->rows && !rc; k++) {
            const uint64_t v = plk_slot_rd(sl->p, w, k);
            if (!v) continue;
            used++;
            if (v > nf || (f[v - 1].flags & PLK_FILE_REMOVED) || mark[v - 1]) { rc = PLK_BAD("lookup file: slot %llu names a file that is not there, removed, or named twice", (unsigned long long)k); break; }
            mark[v - 1] = 1;
            for (uint64_t j = ptn_slot_first(plk_number_of(&f[v - 1]), h->h); j != k && !rc; j = (j + 1) & mask)
                if (!plk_slot_rd(sl->p, w, j)) rc = PLK_BAD("lookup file: file %llu cannot be found from its first slot", (unsigned long long)(v - 1));
        }
        if (!rc && used * 2 > sl->rows) rc = PLK_BAD("lookup file: more than half of its slots are used");
        for (uint64_t i = 0; i < nf && !rc; i++) if (!(f[i].flags & PLK_FILE_REMOVED) && !mark[i]) rc = PLK_BAD("lookup file: file %llu has no slot", (unsigned long long)i);
    }
out:
    free(keys); free(cols); free(fk); free(cnt); free(mark);
    return rc;
}

/* ================================================================ the log (section 14) */

/* lays the items of one payload over s. commit: 'was' that does not fit is a conflict of the caller, not damage. *files: the files changed (slots must be made new) */
static int plk_apply(PlkState *s, const uint8_t *pay, uint64_t n, int commit, int *files, char *err, size_t errlen) {
    for (uint64_t at = 0; at < n;) {
        if (n - at < PLK_ITEM_HEAD) return PLK_BAD("lookup file: a log record ends inside an item");
        const uint32_t sec = plk_g32(pay + at), what = plk_g32(pay + at + 4);
        const uint64_t row = pgen_get64(pay + at + 8), len = pgen_get64(pay + at + 16);
        if (len > n - at - PLK_ITEM_HEAD || PLK_UP8(len) > n - at - PLK_ITEM_HEAD) return PLK_BAD("lookup file: an item of the log is longer than its record");
        const uint8_t *b = pay + at + PLK_ITEM_HEAD;
        for (uint64_t k = len; k < PLK_UP8(len); k++) if (b[k]) return PLK_BAD("lookup file: an item of the log is not padded with zeros");
        at += PLK_ITEM_HEAD + PLK_UP8(len);
        if (sec >= PLK_SECTIONS) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "lookup file: the log changes section %u, which this program does not know", sec);
        if (sec == PLK_SEC_SLOTS) return PLK_BAD("lookup file: the log changes the hash table, which is never in it");
        if (what == PLK_WHAT_SEAL) {
            if (sec != PLK_SEC_HEAD || row || !len || b != pay + PLK_ITEM_HEAD || at != n) return PLK_BAD("lookup file: a seal that does not stand alone in its record");
            plk_seal_drop(s);
            s->seal = (uint8_t *)box_xmalloc((size_t)len); s->seal_n = len;
            memcpy(s->seal, b, (size_t)len);
            continue;
        }
        if (what == PLK_WHAT_ROTATE && s->head.old) {
            if (sec != PLK_SEC_FILES || len != 64 || row >= s->sec[PLK_SEC_FILES].rows) return PLK_BAD("lookup file: a rotation in the log names no file");
            uint32_t k = 0;
            while (k < s->nrot && s->rot[k].file != row) k++;
            if (k == s->nrot) { s->rot = (PlkRot *)realloc(s->rot, (s->nrot + 1) * sizeof *s->rot); if (!s->rot) abort(); s->nrot++; }
            s->rot[k].file = row; memcpy(s->rot[k].salt, b, 32); memcpy(s->rot[k].hash, b + 32, 32);
            continue;
        }
        if (what != PLK_WHAT_PUT && what != PLK_WHAT_ADD) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "lookup file: an item of the log of a kind (%u) this program does not know", what);
        if (sec == PLK_SEC_HEAD) {
            if (what != PLK_WHAT_PUT || row || len != 24) return PLK_BAD("lookup file: the log changes the header in a way that is not allowed");
            s->head.next_part = pgen_get64(b); s->head.limit_bytes = pgen_get64(b + 8); s->head.limit_rows = pgen_get64(b + 16);
            continue;
        }
        PlkSec *t = &s->sec[sec];
        const uint32_t w = plk_width_of[sec];
        if (!len || len % w) return PLK_BAD("lookup file: the log puts %llu bytes into %s, not whole rows", (unsigned long long)len, plk_names[sec]);
        uint64_t first;
        if (what == PLK_WHAT_PUT) {
            first = sec == PLK_SEC_TEXTS ? row : row * w;
            if ((sec != PLK_SEC_TEXTS && row > t->rows) || !plk_in(first, len, t->bytes)) return PLK_BAD("lookup file: the log puts rows into %s that are not there", plk_names[sec]);
            plk_own(t, 0);
        } else {
            if (row != t->bytes) return vu_fail(err, errlen, commit ? VU_E_CONFLICT : VU_E_CORRUPT, "lookup file: %s has %llu bytes, the change expected %llu", plk_names[sec],
                                                (unsigned long long)t->bytes, (unsigned long long)row);
            if (t->bytes + len > PLK_LOG_MOST * 4) return vu_fail(err, errlen, VU_E_LIMIT, "lookup file: %s would get too large", plk_names[sec]);
            plk_own(t, len);
            first = t->bytes;
            t->bytes += len; t->rows += len / w;
        }
        memcpy(t->p + first, b, (size_t)len);
        plk_swap(plk_fields(sec, 0), t->p + first, len / w, w);
        if (sec == PLK_SEC_FILES) {
            *files = 1;
            const uint64_t r0 = first / w, r1 = r0 + len / w;
            for (uint32_t k = 0; k < s->nrot;) {                     /* what 1 for the row of the file ends its rotation */
                if (what == PLK_WHAT_PUT && s->rot[k].file >= r0 && s->rot[k].file < r1) s->rot[k] = s->rot[--s->nrot];
                else k++;
            }
        }
    }
    return VU_OK;
}
/* the record rec, which begins at `where` in the file, is in s now */
static void plk_chain(PlkState *s, const uint8_t *rec, uint64_t n, uint64_t where) {
    Sha sh;
    memcpy(s->before, s->chain, 32);
    sha_init_big(&sh); sha_update(&sh, s->before, 32); sha_update(&sh, rec, n); sha_final(&sh, s->chain);
    if (s->seal) s->seal_at = where;
}
/* one record at p: -> its whole length (header and payload), 0: not a whole record with this CRC chain */
static uint64_t plk_record(const uint8_t *p, uint64_t avail, uint32_t crc) {
    if (avail < PLK_REC_HEAD || memcmp(p, "PLOG", 4)) return 0;
    const uint64_t len = pgen_get64(p + 24);
    if (len % 8 || len > avail - PLK_REC_HEAD) return 0;
    return SUMS_OFF || v5_crc(crc, p + 8, PLK_REC_HEAD - 8 + len) == plk_g32(p + 4) ? PLK_REC_HEAD + len : 0;
}
/* reads the log behind the base: lays every whole record over p->st. A record that a crash left half ends it; damage before a whole record is an error */
static int plk_read_log(Plk *p, uint64_t size, char *err, size_t errlen) {
    PlkState *s = &p->st;
    const uint32_t level = s->head.ecc;
    s->end = p->log_at;
    s->crc = plk_g32(s->head.sha);
    if (size <= p->log_at) return VU_OK;
    if (size - p->log_at > PLK_LOG_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "%s: its log is larger than %llu bytes", p->path, (unsigned long long)PLK_LOG_MOST);
    const uint64_t n = size - p->log_at;
    uint8_t *b = (uint8_t *)box_xmalloc((size_t)n);
    errno = 0;
    if (fec_read_all(p->fd, b, n, p->log_at)) { free(b); return errno ? VU_SYS(p->path) : PLK_BAD("%s: it got shorter while it was read", p->path); }
    int rc = VU_OK, files = 0;
    uint64_t at = 0;
    for (;;) {
        const uint64_t r = plk_record(b + at, n - at, s->crc);
        const uint64_t e = r ? plk_ecc_size(r, level) : 0;
        if (!r || e == UINT64_MAX || e > n - at - r) break;           /* not whole, or its ECC was not written to its end: the commit did not finish */
        const uint64_t state = pgen_get64(b + at + 8);
        if (state != s->head.state + 1) { rc = PLK_BAD("%s: log record at %llu has state %llu after %llu", p->path, (unsigned long long)(p->log_at + at), (unsigned long long)state, (unsigned long long)s->head.state); break; }
        plk_seal_drop(s);
        {
            uint64_t up = r - PLK_REC_HEAD; uint8_t *own = s->head.old ? lku_log_up(b + at + PLK_REC_HEAD, up, PLK_SEC_FILES, &up) : NULL;
            rc = plk_apply(s, own ? own : b + at + PLK_REC_HEAD, up, 0, &files, err, errlen); free(own);
            if (rc) break;
        }
        plk_chain(s, b + at, r, p->log_at + at);
        s->head.state = state; s->head.time = (int64_t)pgen_get64(b + at + 16);
        s->crc = plk_g32(b + at + 4);
        s->records++;
        at += r + e;
    }
    if (!rc && at < n) {
        /* what is behind the last whole record: a crash, or damage? A whole record further on (8 bytes apart, as all pieces are) is damage; so is, with ECC, a record that
         * stands there whole with its ECC but whose CRC is wrong. Both: an error until recovery mended it. Else what is there is cut off by the next writer */
        int damage = 0;
        const uint64_t len = n - at >= PLK_REC_HEAD && !memcmp(b + at, "PLOG", 4) ? pgen_get64(b + at + 24) : UINT64_MAX;
        if (level && len % 8 == 0 && len <= n - at - PLK_REC_HEAD) {
            const uint64_t e = plk_ecc_size(PLK_REC_HEAD + len, level);
            if (e != UINT64_MAX && e <= n - at - PLK_REC_HEAD - len) damage = 1;
        }
        const uint32_t next = n - at >= 8 ? plk_g32(b + at + 4) : 0;
        for (uint64_t q = at + 8; !damage && q + PLK_REC_HEAD <= n; q += 8)
            if (!memcmp(b + q, "PLOG", 4) && (plk_record(b + q, n - q, next) || plk_record(b + q, n - q, s->crc))) damage = 1;
        if (damage) rc = PLK_BAD("%s: log record at %llu is damaged and records stand behind it%s", p->path, (unsigned long long)(p->log_at + at),
                                 level ? ": recovery can mend it from its ECC" : "");
    }
    free(b);
    if (rc) return rc;
    s->end = p->log_at + at;
    if (files) plk_slots_make(s);
    return s->records ? plk_check(s, 0, err, errlen) : VU_OK;
}

/* ================================================================ opening */

/* the base from the open fd into p: header, directory, sections, checks. Then the log */
static int plk_load(Plk *p, int flags, char *err, size_t errlen) {
    PlkState *s = &p->st;
    V9Stat st;
    uint8_t hb[PLK_OFF_DIR];
    if (v9_fstat(p->fd, &st)) return VU_SYS(p->path);
    if (!V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a file", p->path);
    const uint64_t size = (uint64_t)st.st_size, hn = size < sizeof hb ? size : sizeof hb;
    if (size < PLK_OLD_HEAD) return PLK_BAD("%s: too short for a lookup file", p->path);
    errno = 0;
    if (fec_read_all(p->fd, hb, hn, 0)) return errno ? VU_SYS(p->path) : PLK_BAD("%s: it got shorter while it was read", p->path);
    const int v = plk_sniff(hb, hn);
    if (v < 0) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a lookup file of a later version: a later program wrote it", p->path);
    if (!v && vcol_hdr_prefix_ok(hb) && hdr_enc(hb) == VCOL_F_ENC_ALL) return vu_fail(err, errlen, VU_E_PERM, "%s: sealed, and its structure is hidden: it opens only with the key", p->path);
    if (!v) return PLK_BAD("%s: no lookup file (*.ptn.lku)", p->path);
    PlkHead *h = &s->head;
    { const char *no = lku_head_get(hb, hn, h); if (no) return PLK_BAD("%s: %s", p->path, no); }
    if (h->ecc != 0 && h->ecc != 20 && h->ecc != 50 && h->ecc != 80) return PLK_BAD("%s: ECC level %u (only 0, 20, 50, 80)", p->path, h->ecc);
    if (!h->sections || h->sections > PLK_SECTIONS - 1) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: %u sections, this program knows %u", p->path, h->sections, PLK_SECTIONS - 1);
    const uint64_t dir_end = lku_dir_at(h) + (uint64_t)h->sections * PLK_DIR_LEN;
    if (h->base_len < dir_end || h->base_len % 8 || h->base_len > size) return PLK_BAD("%s: the length of its base (%llu) does not fit the file (%llu bytes)", p->path, (unsigned long long)h->base_len, (unsigned long long)size);
    const uint64_t ecc = plk_ecc_size(h->base_len, h->ecc);
    if (ecc == UINT64_MAX || ecc > size - h->base_len) return PLK_BAD("%s: it was cut off: the ECC of its base is not whole", p->path);
    p->log_at = h->base_len + ecc;
    /* the base, mapped or read: only now, its length checked against the file */
    int map = !(flags & PLK_NO_MAP) && !v9_get_no_mmap() && !v9_get_untrusted();
#if defined(_WIN32) || defined(PLK_BIG_ENDIAN)
    map = 0;
#endif
    const uint8_t *base = NULL;
    if (map && (base = (const uint8_t *)v9_mmap_ro(p->fd, 0, (size_t)h->base_len))) { p->map = base; p->map_len = h->base_len; }
    else {
        p->copy = (uint8_t *)box_xmalloc((size_t)h->base_len);
        errno = 0;
        if (fec_read_all(p->fd, p->copy, h->base_len, 0)) return errno ? VU_SYS(p->path) : PLK_BAD("%s: it got shorter while it was read", p->path);
        base = p->copy;
    }
    if (memcmp(base, hb, (size_t)(hn < h->base_len ? hn : h->base_len))) return vu_fail(err, errlen, VU_E_CONFLICT, "%s: it changed while it was opened", p->path);
    if (!lku_base_ok(base, h)) return PLK_BAD("%s: its base is damaged (its SHA-256 is wrong)%s", p->path, h->ecc ? ": recovery can mend it from its ECC" : "");
    /* directory: sections by rising number, each at the next multiple of 8, nothing but zeros between them, of rows of their width */
    if (h->width > 3) return PLK_BAD("%s: a file index of width code %u (only 0 .. 3)", p->path, h->width);
    uint64_t at = PLK_UP8(dir_end);
    uint32_t last = 0;
    for (uint64_t k = dir_end; k < at; k++) if (base[k]) return PLK_BAD("%s: bytes between its directory and its sections are not zero", p->path);
    for (uint32_t k = 0; k < h->sections; k++) {
        PlkDir d;
        memcpy(&d, base + lku_dir_at(h) + (uint64_t)k * PLK_DIR_LEN, sizeof d);
        plk_swap(plk_f_dir, (uint8_t *)&d, 1, PLK_DIR_LEN);
        if (d.section <= last || d.section >= PLK_SECTIONS) return vu_fail(err, errlen, d.section >= PLK_SECTIONS ? VU_E_UNSUPPORTED : VU_E_CORRUPT, "%s: section %u %s", p->path, d.section,
                                                                    d.section >= PLK_SECTIONS ? "is not known to this program" : "does not stand in order");
        last = d.section;
        const int up = h->old && d.section == PLK_SEC_FILES;
        const uint32_t w = up ? PLK_OLD_FILE : plk_row_width(d.section, h->width);
        if (d.row_bytes != w || d.off != at || !plk_in(d.off, d.len, h->base_len) || d.rows != d.len / w || d.len % w)
            return PLK_BAD("%s: section %s is not where, or not as long as, its entry says", p->path, plk_names[d.section]);
        const uint64_t next = PLK_UP8(d.off + d.len);
        if (next > h->base_len) return PLK_BAD("%s: section %s goes beyond the base", p->path, plk_names[d.section]);
        for (uint64_t q = d.off + d.len; q < next; q++) if (base[q]) return PLK_BAD("%s: the bytes behind section %s are not zero", p->path, plk_names[d.section]);
        PlkSec *t = &s->sec[d.section];
        t->rows = d.rows; t->bytes = d.len;
        t->p = (uint8_t *)base + d.off;                               /* not written: a change makes its own copy first */
        if (up) { t->bytes = t->cap = d.rows * sizeof(PlkFile); t->p = (uint8_t *)box_xmalloc((size_t)t->bytes + 1); t->own = 1; lku_files_up(t->p, base + d.off, d.rows); }
#ifdef PLK_BIG_ENDIAN
        plk_own(t, 0);
        plk_swap(plk_fields(d.section, h->width), t->p, t->rows, plk_row_width(d.section, h->width));
#endif
        at = next;
    }
    if (at != h->base_len) return PLK_BAD("%s: its base is longer than its sections", p->path);
    char e[400];
    int rc = plk_check(s, 1, e, sizeof e);
    if (rc) return vu_fail(err, errlen, rc, "%s: %s", p->path, e);
    return plk_read_log(p, size, err, errlen);
}
static void plk_unload(Plk *p) {
    plk_ix_drop(p);
    plk_state_free(&p->st);
    if (p->map) v9_munmap((void *)p->map, (size_t)p->map_len);
    free(p->copy);
    p->map = NULL; p->map_len = 0; p->copy = NULL;
}
void plk_close(Plk *p) {
    if (!p) return;
    plk_unload(p);
    if (p->fd >= 0) v9_close_fd(p->fd);
    if (p->locked) w5box_unlock(&p->lock);
    free(p->path);
    free(p);
}
int plk_open(const char *path, int flags, Plk **out, char *err, size_t errlen) {
    VU_ERR;
    *out = NULL;
    if (!path || !*path) return vu_fail(err, errlen, VU_E_ARG, "no lookup file named");
    Plk *p = (Plk *)box_xcalloc(sizeof *p);
    p->path = v9_strdup(path);
    p->fd = -1; p->lock.fd = p->lock.mutex = -1;
    p->writer = !!(flags & PLK_WRITE);
    p->flags = flags;
    int rc = VU_OK;
    if (p->writer) {
        if (lock_name(path, &p->lock, err, errlen)) { rc = vu_classify(errno, err); if (!rc) rc = VU_E_BUSY; }
        else p->locked = 1;
    }
    if (!rc && p->writer && vcf_take(path)) rc = VU_SYS(path);            /* what lies beside from earlier goes into Config.vcol */
    if (!rc && (p->fd = v9_open(path, (p->writer ? O_RDWR : O_RDONLY) | O_CLOEXEC | O_BINARY)) < 0) rc = VU_SYS(path);
    if (!rc) rc = plk_load(p, flags, err, errlen);
    if (!rc && p->writer) {                                           /* a record that a crash left half goes, so that the next one stands right behind the last whole one */
        V9Stat st;
        if (v9_fstat(p->fd, &st)) rc = VU_SYS(path);
        else if ((uint64_t)st.st_size > p->st.end) {
            if (v9_ftruncate(p->fd, p->st.end) || v9_fsync(p->fd)) rc = VU_SYS(path);
            else VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: a log record that a crash left half was cut off (%llu bytes)", path, (unsigned long long)((uint64_t)st.st_size - p->st.end));
        }
    }
    if (rc) { plk_close(p); return rc; }
    *out = p;
    return VU_OK;
}

/* ================================================================ what is in it */

const PlkHead *plk_head(const Plk *p) { return &p->st.head; }
const void *plk_rows(const Plk *p, uint32_t section, uint64_t *rows) {
    if (section < 1 || section >= PLK_SECTIONS || !p->st.sec[section].rows) { if (rows) *rows = 0; return NULL; }
    if (rows) *rows = p->st.sec[section].rows;
    return p->st.sec[section].p;
}
uint64_t plk_bytes(const Plk *p, uint32_t section) { return section >= 1 && section < PLK_SECTIONS ? p->st.sec[section].bytes : 0; }
int plk_text(const Plk *p, uint64_t off, uint64_t len, const uint8_t **out) {
    const PlkSec *t = &p->st.sec[PLK_SEC_TEXTS];
    if (!plk_in(off, len, t->bytes)) { *out = NULL; return VU_E_CORRUPT; }
    *out = t->p + off;
    return VU_OK;
}
int plk_rotation(const Plk *p, uint32_t k, uint64_t *file, uint8_t salt[32], uint8_t hash[32]) {
    if (k >= p->st.nrot) return 0;
    if (file) *file = p->st.rot[k].file;
    if (salt) memcpy(salt, p->st.rot[k].salt, 32);
    if (hash) memcpy(hash, p->st.rot[k].hash, 32);
    return 1;
}
const uint8_t *plk_seal(const Plk *p, uint64_t *n, uint64_t *at, uint8_t before[32]) {
    if (n) *n = p->st.seal_n;
    if (at) *at = p->st.seal_at;
    if (before) memcpy(before, p->st.before, 32);
    return p->st.seal;
}
void plk_chain_now(const Plk *p, uint8_t chain[32]) { memcpy(chain, p->st.chain, 32); }
uint64_t plk_size(const Plk *p) { return p->st.end; }

/* ================================================================ a new base */

void plk_base_of(const Plk *p, PlkBase *b) {
    const PlkState *s = &p->st;
    memset(b, 0, sizeof *b);
    memcpy(b->set, s->head.set, 16); memcpy(b->uid, s->head.uid, VCOL_UID_LEN);
    b->state = s->head.state; b->time = s->head.time;
    b->next_part = s->head.next_part; b->limit_bytes = s->head.limit_bytes; b->limit_rows = s->head.limit_rows;
    b->flags = s->head.flags; b->ecc = s->head.ecc;
#define PLK_TAKE(field, n, which, T) b->field = (const T *)(const void *)s->sec[which].p; b->n = s->sec[which].rows
    PLK_TAKE(files, nfiles, PLK_SEC_FILES, PlkFile); PLK_TAKE(tables, ntables, PLK_SEC_TABLES, PlkTable); PLK_TAKE(columns, ncolumns, PLK_SEC_COLUMNS, PlkColumn);
    PLK_TAKE(sets, nsets, PLK_SEC_SETS, PlkSet); PLK_TAKE(numbers, nnumbers, PLK_SEC_NUMBERS, uint32_t); PLK_TAKE(tiles, ntiles, PLK_SEC_TILES, PlkTile);
    PLK_TAKE(groups, ngroups, PLK_SEC_GROUPS, PlkGroup); PLK_TAKE(zones, nzones, PLK_SEC_ZONES, PlkZone); PLK_TAKE(places, nplaces, PLK_SEC_PLACES, PlkPlace);
    PLK_TAKE(texts, ntexts, PLK_SEC_TEXTS, uint8_t);
#undef PLK_TAKE
}
/* the bytes of a base: header, directory of all 11 sections, the sections. Checked first, as a reader would */
static int plk_base_bytes(const PlkBase *b, uint8_t **out, uint64_t *len, char *err, size_t errlen) {
    PlkState s;
    memset(&s, 0, sizeof s);
    memcpy(s.head.set, b->set, 16); memcpy(s.head.uid, b->uid, VCOL_UID_LEN);
    s.head.state = b->state ? b->state : 1;
    s.head.time = b->time ? b->time : vu_now_ms();
    s.head.next_part = b->next_part; s.head.limit_bytes = b->limit_bytes; s.head.limit_rows = b->limit_rows;
    s.head.flags = b->flags;
    s.head.ecc = b->ecc == PLK_ECC_DEFAULT ? 50 : b->ecc;
    s.head.sections = PLK_SECTIONS - 1;
    static const uint8_t zero16[16];
    if (!memcmp(b->set, zero16, 16)) return vu_fail(err, errlen, VU_E_ARG, "a lookup file without a set id");
#define PLK_GIVE(which, ptr, n) s.sec[which].p = (uint8_t *)(uintptr_t)(const void *)(ptr); s.sec[which].rows = (ptr) ? (n) : 0; s.sec[which].bytes = s.sec[which].rows * plk_width_of[which]
    PLK_GIVE(PLK_SEC_FILES, b->files, b->nfiles); PLK_GIVE(PLK_SEC_TABLES, b->tables, b->ntables); PLK_GIVE(PLK_SEC_COLUMNS, b->columns, b->ncolumns);
    PLK_GIVE(PLK_SEC_SETS, b->sets, b->nsets); PLK_GIVE(PLK_SEC_NUMBERS, b->numbers, b->nnumbers); PLK_GIVE(PLK_SEC_TILES, b->tiles, b->ntiles);
    PLK_GIVE(PLK_SEC_GROUPS, b->groups, b->ngroups); PLK_GIVE(PLK_SEC_ZONES, b->zones, b->nzones); PLK_GIVE(PLK_SEC_PLACES, b->places, b->nplaces);
    PLK_GIVE(PLK_SEC_TEXTS, b->texts, b->ntexts);
#undef PLK_GIVE
    for (int k = 2; k < PLK_SECTIONS; k++) if (s.sec[k].rows && s.sec[k].bytes / s.sec[k].rows != plk_width_of[k]) return vu_fail(err, errlen, VU_E_LIMIT, "lookup file: too many rows in %s", plk_names[k]);
    plk_slots_make(&s);                                               /* the only section that is s's own */
    int rc = plk_check(&s, 1, err, errlen);
    if (rc) { plk_state_free(&s); return rc; }
    /* where everything goes */
    PlkDir dir[PLK_SECTIONS];
    uint64_t at = PLK_OFF_DIR + (uint64_t)(PLK_SECTIONS - 1) * PLK_DIR_LEN;
    for (uint32_t k = 1; k < PLK_SECTIONS; k++) {
        dir[k].section = k; dir[k].row_bytes = plk_row_width(k, s.head.width);
        dir[k].off = at; dir[k].len = s.sec[k].bytes; dir[k].rows = s.sec[k].rows;
        at = PLK_UP8(at + dir[k].len);
    }
    s.head.base_len = at;
    uint8_t *o = (uint8_t *)box_xcalloc((size_t)at);
    for (uint32_t k = 1; k < PLK_SECTIONS; k++) {
        if (dir[k].len) memcpy(o + dir[k].off, s.sec[k].p, (size_t)dir[k].len);
        plk_swap(plk_fields(k, s.head.width), o + dir[k].off, dir[k].rows, dir[k].row_bytes);
        memcpy(o + PLK_OFF_DIR + (uint64_t)(k - 1) * PLK_DIR_LEN, &dir[k], PLK_DIR_LEN);
        plk_swap(plk_f_dir, o + PLK_OFF_DIR + (uint64_t)(k - 1) * PLK_DIR_LEN, 1, PLK_DIR_LEN);
    }
    rc = lku_head_put(o, &s.head, VCOL_SORT_PARTS);
    plk_state_free(&s);
    if (rc) { free(o); return vu_fail(err, errlen, VU_E_IO, "no random bytes for a uid"); }
    *out = o; *len = at;
    return VU_OK;
}
int plk_write(const char *path, const PlkBase *b, char *err, size_t errlen) {
    VU_ERR;
    if (b->ecc != PLK_ECC_DEFAULT && b->ecc != 0 && b->ecc != 20 && b->ecc != 50 && b->ecc != 80) return vu_fail(err, errlen, VU_E_ARG, "ECC level %u: only 0, 20, 50, 80", b->ecc);
    V9Stat st; PlkBase own;
    if (!v9_stat(path, &st)) {                                        /* only a lookup file of the same set is replaced */
        PlkHead was;
        const int ok = lku_peek(path, VCOL_SORT_PARTS, &was) && !memcmp(was.set, b->set, 16);
        if (ok && lku_zero(b->uid, 0, VCOL_UID_LEN)) { own = *b; memcpy(own.uid, was.uid, VCOL_UID_LEN); b = &own; }
        if (!ok) return vu_fail(err, errlen, VU_E_EXISTS, "%s: there is a file of that name that is no lookup file of this set", path);
    }
    uint8_t *base = NULL;
    uint64_t n = 0;
    int rc = plk_base_bytes(b, &base, &n, err, errlen);
    if (rc) return rc;
    const uint32_t level = b->ecc == PLK_ECC_DEFAULT ? 50 : b->ecc;
    const uint64_t e = plk_ecc_size(n, level);
    if (e == UINT64_MAX) { free(base); return vu_fail(err, errlen, VU_E_LIMIT, "%s: its base is too large for ECC of level %u", path, level); }
    uint8_t *ecc = (uint8_t *)box_xmalloc((size_t)(e ? e : 1));
    if ((rc = plk_ecc_make(base, n, 0, level, 0, ecc, err, errlen))) { free(base); free(ecc); return rc; }
    char *tmp = tmp_name(path, "new");
    if (!tmp) { free(base); free(ecc); return vu_fail(err, errlen, VU_E_IO, "no random bytes for a file name"); }
    int fd = v9_open(tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
    if (fd < 0) rc = VU_SYS(tmp);
    else {
        if (wall(fd, base, n, 0) || (e && wall(fd, ecc, e, n)) || v9_fsync(fd)) rc = VU_SYS(tmp);
        v9_close_fd(fd);
        if (!rc && v9_rename_replace(tmp, path)) rc = VU_SYS(path);
        if (rc) v9_unlink(tmp);
        else { char *d = vu_dir_of(path); v9_fsync_dir(d); free(d); }
    }
    free(tmp); free(base); free(ecc);
    return rc;
}
/* the log adds tiles at the end; a base has them in the order of section 9: by column set, its plain tiles by first row id, then those of its groups by group and slot.
 * Puts them so, with the tile numbers in groups, sets, zones and places to match. The five new arrays go to *own (free each) */
static void plk_base_order(PlkBase *b, void *own[5]) {
    const uint64_t n = b->ntiles;
    memset(own, 0, 5 * sizeof *own);
    PlkKey4 *k = (PlkKey4 *)box_xmalloc((size_t)(n + 1) * sizeof *k);
    for (uint64_t i = 0; i < n; i++) {
        const PlkTile *t = &b->tiles[i];
        k[i].a = t->set; k[i].b = t->group != PLK_NONE32;
        k[i].c = t->group == PLK_NONE32 ? t->first_row : (uint64_t)t->group << 32 | t->slot;
        k[i].d = 0; k[i].i = (uint32_t)i;
    }
    qsort(k, (size_t)n, sizeof *k, plk_cmp4);
    uint64_t *to = (uint64_t *)box_xmalloc((size_t)(n + 1) * 8);
    PlkTile *ti = (PlkTile *)box_xmalloc((size_t)(n + 1) * sizeof *ti);
    for (uint64_t i = 0; i < n; i++) { to[k[i].i] = i; ti[i] = b->tiles[k[i].i]; }
    PlkSet *cs = (PlkSet *)box_xmalloc((size_t)(b->nsets + 1) * sizeof *cs);
    for (uint64_t i = 0; i < b->nsets; i++) { cs[i] = b->sets[i]; cs[i].first_tile = 0; cs[i].tiles = 0; }
    for (uint64_t i = n; i-- > 0;) if (ti[i].set < b->nsets) { cs[ti[i].set].first_tile = (uint32_t)i; cs[ti[i].set].tiles++; }
    PlkGroup *gr = (PlkGroup *)box_xmalloc((size_t)(b->ngroups + 1) * sizeof *gr);
    for (uint64_t i = 0; i < b->ngroups; i++) { gr[i] = b->groups[i]; if (gr[i].first_tile < n) gr[i].first_tile = (uint32_t)to[gr[i].first_tile]; }
    PlkZone *z = (PlkZone *)box_xmalloc((size_t)(b->nzones + 1) * sizeof *z);
    for (uint64_t i = 0; i < b->nzones; i++) { z[i] = b->zones[i]; if (z[i].tile < n) z[i].tile = (uint32_t)to[z[i].tile]; }
    PlkPlace *pl = (PlkPlace *)box_xmalloc((size_t)(b->nplaces + 1) * sizeof *pl);
    for (uint64_t i = 0; i < b->nplaces; i++) { pl[i] = b->places[i]; if (pl[i].tile < n) pl[i].tile = (uint32_t)to[pl[i].tile]; }
    free(k); free(to);
    b->tiles = ti; b->sets = cs; b->groups = gr; b->zones = z; b->places = pl;
    own[0] = ti; own[1] = cs; own[2] = gr; own[3] = z; own[4] = pl;
}
int plk_rewrite(Plk *p, char *err, size_t errlen) {
    VU_ERR;
    if (!p->writer) return vu_fail(err, errlen, VU_E_ARG, "%s: not opened for changes", p->path);
    if (p->st.nrot) return vu_fail(err, errlen, VU_E_BUSY, "%s: a rotation is open: its base is not written anew until it ended", p->path);
    if (p->st.seal && !seal_pass) return vu_fail(err, errlen, VU_E_PERM, SEAL_SAYS, p->path);
    PlkBase b;
    void *own[5];
    plk_base_of(p, &b);
    plk_base_order(&b, own);
    b.time = vu_now_ms();
#ifdef _WIN32
    v9_close_fd(p->fd);                                               /* an open file cannot be replaced there; the base is in memory, not mapped */
    p->fd = -1;
#endif
    int rc = plk_write(p->path, &b, err, errlen);                     /* from the state of p, which stays as it is until the new file stands */
    for (int i = 0; i < 5; i++) free(own[i]);
    if (rc) {
#ifdef _WIN32
        if ((p->fd = v9_open(p->path, (O_RDWR | O_CLOEXEC) | O_BINARY)) < 0) VCOL_LOG_ERROR(VCOL_SUB_UTILS, "%s: could not be opened again: %s", p->path, strerror(errno));
#endif
        return rc;
    }
    plk_unload(p);
    if (p->fd >= 0) v9_close_fd(p->fd);
    if ((p->fd = v9_open(p->path, (O_RDWR | O_CLOEXEC) | O_BINARY)) < 0) return VU_SYS(p->path);
    return plk_load(p, p->flags, err, errlen);
}

/* ================================================================ changes */

void plk_log_init(PlkLog *l) { memset(l, 0, sizeof *l); }
void plk_log_free(PlkLog *l) { free(l->p); memset(l, 0, sizeof *l); }
static uint8_t *plk_log_item(PlkLog *l, uint32_t sec, uint32_t what, uint64_t row, uint64_t n) {      /* -> where its n bytes go */
    const uint64_t need = PLK_ITEM_HEAD + PLK_UP8(n);
    if (l->n + need > l->cap) {
        uint64_t cap = l->cap ? l->cap : 256;
        while (cap < l->n + need) cap *= 2;
        l->p = (uint8_t *)realloc(l->p, (size_t)cap);
        if (!l->p) abort();
        l->cap = cap;
    }
    uint8_t *o = l->p + l->n;
    memset(o, 0, (size_t)need);
    plk_p32(o, sec); plk_p32(o + 4, what); pgen_put64(o + 8, row); pgen_put64(o + 16, n);
    l->n += need; l->items++;
    return o + PLK_ITEM_HEAD;
}
static void plk_log_rows(PlkLog *l, uint32_t sec, uint32_t what, uint64_t row, const void *bytes, uint64_t n) {
    uint8_t *o = plk_log_item(l, sec, what, row, n);
    if (n) memcpy(o, bytes, (size_t)n);
    if (sec >= 2 && sec < PLK_SECTIONS && n % plk_width_of[sec] == 0) plk_swap(plk_fields(sec, 0), o, n / plk_width_of[sec], plk_width_of[sec]);
}
void plk_log_put(PlkLog *l, uint32_t section, uint64_t row, const void *bytes, uint64_t n) { plk_log_rows(l, section, PLK_WHAT_PUT, row, bytes, n); }
void plk_log_add(PlkLog *l, uint32_t section, uint64_t was, const void *bytes, uint64_t n) { plk_log_rows(l, section, PLK_WHAT_ADD, was, bytes, n); }
void plk_log_head(PlkLog *l, uint64_t next_part, uint64_t limit_bytes, uint64_t limit_rows) {
    uint8_t *o = plk_log_item(l, PLK_SEC_HEAD, PLK_WHAT_PUT, 0, 24);
    pgen_put64(o, next_part); pgen_put64(o + 8, limit_bytes); pgen_put64(o + 16, limit_rows);
}
int plk_log_seal(PlkLog *l, const uint8_t *seal, uint64_t n) {
    if (l->items || !n || n > PLK_SEAL_MOST) return VU_E_ARG;
    memcpy(plk_log_item(l, PLK_SEC_HEAD, PLK_WHAT_SEAL, 0, n), seal, (size_t)n);
    return VU_OK;
}
int plk_commit(Plk *p, PlkLog *l, char *err, size_t errlen) {
    VU_ERR;
    int rc = VU_OK, files = 0;
    if (!p->writer) { plk_log_free(l); return vu_fail(err, errlen, VU_E_ARG, "%s: not opened for changes", p->path); }
    if (!l->items) { plk_log_free(l); return VU_OK; }
    if (p->st.seal && !seal_pass) { plk_log_free(l); return vu_fail(err, errlen, VU_E_PERM, SEAL_SAYS, p->path); }
    if (p->st.head.old && plk_g32(l->p + 4) == PLK_WHAT_SEAL) { plk_log_free(l); return vu_fail(err, errlen, VU_E_CONFLICT, "%s: a lookup file of the older form is written anew before it is sealed", p->path); }
    PlkState t;
    plk_state_clone(&p->st, &t);
    rc = plk_apply(&t, l->p, l->n, 1, &files, err, errlen);
    if (!rc && files) plk_slots_make(&t);
    if (!rc) rc = plk_check(&t, 0, err, errlen);
    if (p->st.head.old) {                                             /* the change goes into a new base in the form of today, in one step */
        plk_log_free(l);
        if (!rc && t.nrot) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: file %llu was getting a new salt when a program was stopped, and is not here. Put it back first", p->path, (unsigned long long)t.rot[0].file);
        if (rc) { plk_state_free(&t); return rc; }
        t.head.state = p->st.head.state + 1; t.head.time = vu_now_ms();
        plk_ix_drop(p);
        plk_state_adopt(&p->st, &t);
        if ((rc = plk_rewrite(p, err, errlen)) && p->fd >= 0) { char e2[300]; plk_unload(p); if (plk_load(p, p->flags, e2, sizeof e2)) p->writer = 0; }      /* as it stands on the disk */
        return rc;
    }
    const uint64_t total = PLK_REC_HEAD + l->n, e = rc ? 0 : plk_ecc_size(total, t.head.ecc);
    if (!rc && e == UINT64_MAX) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: one change too large for its ECC", p->path);
    uint8_t *rec = NULL;
    if (!rc) {
        rec = (uint8_t *)box_xmalloc((size_t)(total + e));
        const int64_t now = vu_now_ms();
        memcpy(rec, "PLOG", 4);
        pgen_put64(rec + 8, p->st.head.state + 1); pgen_put64(rec + 16, (uint64_t)now); pgen_put64(rec + 24, l->n);
        memcpy(rec + PLK_REC_HEAD, l->p, (size_t)l->n);
        plk_p32(rec + 4, v5_crc(p->st.crc, rec + 8, total - 8));
        rc = plk_ecc_make(rec, total, p->st.end, t.head.ecc, 1, rec + total, err, errlen);
        if (!rc) {
            /* the record and its ECC at once, then one flush: from here on the change exists */
            if (wall(p->fd, rec, total + e, p->st.end) || v9_ftruncate(p->fd, p->st.end + total + e) || v9_fsync(p->fd)) {
                rc = VU_SYS(p->path);
                if (v9_ftruncate(p->fd, p->st.end) == 0) v9_fsync(p->fd);   /* as it was: a later writer would cut it off anyway */
            } else {
                t.head.state = p->st.head.state + 1; t.head.time = now;
                t.crc = plk_g32(rec + 4); t.records = p->st.records + 1; t.end = p->st.end + total + e;
                plk_chain(&t, rec, total, p->st.end);
            }
        }
    }
    free(rec);
    plk_log_free(l);
    if (rc) { plk_state_free(&t); return rc; }
    plk_ix_drop(p);
    plk_state_adopt(&p->st, &t);
    /* a long log: the base anew. The change stands already; this is only for speed */
    const uint64_t logged = p->st.end - p->log_at;
    if (logged > PLK_REWRITE_AT && logged > p->st.head.base_len / 4 && !p->st.nrot && !p->st.seal) {      /* a seal is over the base and the log as they stand */
        char e2[256];
        if (plk_rewrite(p, e2, sizeof e2)) VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: its log could not be written into a new base: %s", p->path, e2);
    }
    return VU_OK;
}

#undef PLK_REC_HEAD
#undef PLK_LOG_MOST
#undef PLK_REWRITE_AT
#undef PLK_SEAL_MOST
#undef PLK_BAD
#endif
