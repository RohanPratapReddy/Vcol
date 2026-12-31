/* codec/header.c: the first 256 bytes of a file (vcol.h, SPEC.md 19.2): digest, types, state, permissions. Part of vcol.c, which includes it before codec/program.c.
 *
 * WHO WRITES THEM: write/write.c for a new image, db/db.c for a new database file; everything below changes them in place. A change is one write of 256 bytes (320 or 384 with the block), which
 *   lie in one sector of a disk, so a crash leaves the old or the new ones. The caller has the lock of the file.
 * WHO READS THEM: without a lock. In the moment of the write a reader may see half of it: the digest is wrong then, and it reads again (open_common in codec/program.c).
 * GROWING: before the first byte is put behind a finished image, hdr_grow says so in the prefix, and nothing in it depends on the end of the file any more.
 */

#define HDR_READ 512u                                                /* the prefix, the block of 64, 128 or 256 bytes, H and the length of the image: enough for everything here */
#define HDR_MOST (64ull << 20)                                       /* a longer header is refused, as MAX_HEAD in codec/program.c */

static inline uint64_t hdr_g64(const uint8_t *p) { uint64_t v = 0; for (int k = 0; k < 8; k++) v |= (uint64_t)p[k] << (8 * k); return v; }
static inline void hdr_p64(uint8_t *p, uint64_t v) { for (int k = 0; k < 8; k++) p[k] = (uint8_t)(v >> (8 * k)); }
static inline int hdr_grows(const uint8_t *h) { return (h[VCOL_OFF_STATE] & VCOL_S_GROWS) != 0; }
static inline int hdr_enc(const uint8_t *h) { return h[VCOL_OFF_FLAGS] & VCOL_F_ENC; }
/* what the prefix says about rows, sizes and digests of the content is left out */
static inline int hdr_vague(const uint8_t *h) { return hdr_grows(h) || hdr_enc(h); }
/* the digest covers only prefix and block: behind them stands no header of an image, or nothing that everybody may know */
static inline int hdr_short(const uint8_t *h) { return h[VCOL_OFF_FLAGS] & (VCOL_F_DB | VCOL_F_LOG | VCOL_F_ENC) ? 1 : 0; }

/* ================================================================ digest */

/* what counts as zero in the digest, in signatures and in seals. salt: the salt too, when there is one. A uid is always covered */
static void hdr_blank(uint8_t *h, int salt) {
    memset(h + VCOL_OFF_SIZE, 0, 8); memset(h + VCOL_OFF_HDR_SHA, 0, 32); memset(h + VCOL_OFF_HDR_ECC, 0, 48);
    if (salt && vcol_hdr_stamped(h)) memset(h + VCOL_OFF_SALT, 0, VCOL_SALT_LEN);
}
/* h: n bytes, prefix, block and header. n is at least vcol_hdr_at(h) */
static void hdr_digest(const uint8_t *h, uint64_t n, uint8_t out[32]) {
    uint8_t b[VCOL_HDR_SIDE];
    const uint32_t at = vcol_hdr_at(h);
    memcpy(b, h, at);
    hdr_blank(b, 1);
    Sha s;
    sha_init_big(&s);
    sha_update(&s, b, at);
    if (n > at) sha_update(&s, h + at, n - at);
    sha_final(&s, out);
}
/* The key hash of partition files and versions (SPEC of the lookup files, 01 section 6): what the file is, not what it may do or how long it is. n as u64 follows. root: the id of a database file, or NULL.
 * salt 0: the salt, or the uid, counts as zero */
static void hdr_key_hash(const uint8_t *h, uint64_t n, const uint8_t root[16], int salt, uint8_t out[32]) {
    uint8_t b[VCOL_HDR_SIDE], len[8];
    const uint32_t at = vcol_hdr_at(h);
    memcpy(b, h, at);
    b[VCOL_OFF_STATE] &= (uint8_t)~(VCOL_S_GROWS | VCOL_S_NO_INNER); b[VCOL_OFF_MAY] = 0;
    memset(b + VCOL_OFF_TYPES, 0, VCOL_HDR_PREFIX_LEN - VCOL_OFF_TYPES);
    if (!salt && vcol_hdr_stamped(h)) memset(b + VCOL_OFF_SALT, 0, VCOL_SALT_LEN);
    if (!salt && vcol_hdr_ident(h)) memset(b + VCOL_OFF_UID, 0, VCOL_UID_LEN);
    Sha s;
    sha_init_big(&s);
    sha_update(&s, b, at);
    if (root) { sha_update(&s, root, 16); n = at + 16; }
    else if (n > at) sha_update(&s, h + at, n - at);
    hdr_p64(len, n);
    sha_update(&s, len, 8);
    sha_final(&s, out);
}

/* ================================================================ identity */

/* h: prefix and block. NULL, or why an identity cannot be right */
static const char *hdr_ident_wrong(const uint8_t *h) {
    if (!vcol_hdr_ident(h)) return NULL;
    uint8_t is = 0, rest = 0;
    for (int k = 0; k < VCOL_UID_LEN; k++) is |= h[VCOL_OFF_UID + k];
    for (int k = VCOL_OFF_PLACE + (vcol_hdr_placed(h) ? VCOL_PART_ID_LEN : 0); k < VCOL_HDR_BLOCK; k++) rest |= h[k];      /* the id itself: hdr_id_ok */
    if (vcol_hdr_beside(h)) {
        uint8_t of = 0;
        for (int k = 0; k < VCOL_UID_LEN; k++) of |= h[VCOL_OFF_OF + k];
        if (vcol_hdr_history(h)) for (int k = VCOL_OFF_SIDE; k < VCOL_HDR_SIDE; k++) rest |= h[k];
        if (!of) return "bad header: it does not say which data it is about";
    }
    return !is ? "bad header: a file with an identity that has no uid" : rest ? "bad header: the bytes behind the uid" : NULL;
}
/* A header that is complete but for its uid and its digest gets the uid, if it is to have one and has none: what the digest would be is the first hash. h: n bytes. 0, or -1: no random numbers */
static int hdr_uid_make(uint8_t *h, uint64_t n) {
    uint8_t first[32];
    if (!vcol_hdr_ident(h)) return 0;
    for (int k = 0; k < VCOL_UID_LEN; k++) if (h[VCOL_OFF_UID + k]) return 0;
    hdr_digest(h, n, first);
    return vcol_uid_new(first, h + VCOL_OFF_UID);
}

/* ================================================================ types */

/* the bit of a type, -1: none. timed: the column has settings, which only dates have among the whole numbers */
static int hdr_type_of(uint32_t d, int timed) {
    if (d >= 0xC0004000u && d <= 0xC0004012u) return VCOL_T_DECIMAL;
    if (d >= 0xE1 && d <= 0xF2) {
        static const uint8_t t[18] = {VCOL_T_IMAGE, VCOL_T_VIDEO, VCOL_T_AUDIO, VCOL_T_VECTOR, VCOL_T_MATRIX, VCOL_T_TENSOR, VCOL_T_CLIP, VCOL_T_NOMINAL, VCOL_T_ORDINAL, VCOL_T_JSON, VCOL_T_YAML, VCOL_T_TABLE,
                                      VCOL_T_TREE, VCOL_T_GRAPH, VCOL_T_MACHINE, VCOL_T_CODE, VCOL_T_STRUCT, VCOL_T_ENUM};
        return t[d - 0xE1];
    }
    if (d == W5T_VCOL) return VCOL_T_VCOL;
    if (d == 0x99) return VCOL_T_BYTE;
    if (d == 0x43 && timed) return VCOL_T_TIME;
    switch (d >> 4) {
    case 0x3: return VCOL_T_BOOL;
    case 0x4: return VCOL_T_INT;
    case 0x5: return VCOL_T_UINT;
    case 0x6: return VCOL_T_FLOAT;
    case 0x7: return VCOL_T_CHAR;
    case 0x8: return VCOL_T_BYTE;
    case 0x9: return VCOL_T_STRING;
    case 0xA: return VCOL_T_COMPLEX;
    case 0xB: return VCOL_T_FRACTION;
    }
    return -1;
}
static inline void hdr_type_set(uint8_t bits[VCOL_TYPES_LEN], int t) { if (t >= 0) bits[t / 8] |= (uint8_t)(1u << (t % 8)); }
/* a stored column: only those with values of a type that a user gave, so columns of their own, fields and paths; not ends, validity, numbers of names and the like */
static void hdr_type_col(uint8_t bits[VCOL_TYPES_LEN], int role, uint32_t dtype, uint32_t tail_len) { if (role == W5R_VALUES || role == W5R_PATH) hdr_type_set(bits, hdr_type_of(dtype, tail_len != 0)); }
/* is every bit of a in b? */
static int hdr_types_in(const uint8_t *a, const uint8_t *b) { for (int k = 0; k < VCOL_TYPES_LEN; k++) if (a[k] & ~b[k]) return 0; return 1; }

/* ================================================================ a new prefix */

/* what a file keeps when it is written again: kind, state, permissions, salt and id or its uid. NULL where one is asked for: a new ordinary file without an identity, as every image inside of another file
 * is one. ident: it has one; its uid is made when these are zeros. fresh: the settings of the writer say what may be done with it */
typedef struct { uint8_t flags, state, may; int stamped; uint8_t stamp[VCOL_STAMP_LEN]; int ident, fresh; uint8_t uid[VCOL_UID_LEN]; int history; uint8_t hist[VCOL_HDR_PREFIX_LEN], of[VCOL_UID_LEN]; } VHead;      /* history: hist holds a prefix whose own fields are kept */
static const VHead hdr_plain = {.may = VCOL_MAY_ALL}, hdr_whole = {.may = VCOL_MAY_ALL, .ident = 1, .fresh = 1};      /* whole: a new file, not a part of one */
/* a file of a set, or a version: stamp + VCOL_SALT_LEN is its id. stamped: in the older form, with a salt before it */
static inline int hdr_in_set(const VHead *k) { return !k->history && (k->flags & VCOL_F_PARTITION || k->state & VCOL_S_VERSION); }
/* the head of a new file of a set, or of a new version */
static VHead hdr_set_new(uint8_t flags, uint8_t state, const uint8_t id[VCOL_PART_ID_LEN]) { VHead k = {.flags = flags, .state = state, .may = VCOL_MAY_ALL, .ident = 1}; memcpy(k.stamp + VCOL_SALT_LEN, id, VCOL_PART_ID_LEN); return k; }
/* the fields that only a history has, from one prefix into another */
static void hdr_history_copy(uint8_t *h, const uint8_t *from) {
    memcpy(h + VCOL_OFF_SORT, from + VCOL_OFF_SORT, VCOL_OFF_SIZE - VCOL_OFF_SORT);
    memcpy(h + VCOL_HIST_HELD, from + VCOL_HIST_HELD, 16); memcpy(h + VCOL_HIST_FIRST, from + VCOL_HIST_FIRST, VCOL_OFF_HDR_ECC - VCOL_HIST_FIRST);
}
/* why the fields of a history (256 bytes) cannot be right, NULL: they can */
static const char *hdr_history_wrong(const uint8_t *h) {
    const uint64_t most = hdr_g64(h + VCOL_HIST_MOST), held = hdr_g64(h + VCOL_HIST_HELD), ever = hdr_g64(h + VCOL_HIST_EVER);
    if (h[VCOL_HIST_WIDTH] != vcol_hist_width(most)) return "bad header: the index of the history does not fit its most entries";
    if (held > ever || (most && held > most)) return "bad header: the history holds more than it can";
    if (h[VCOL_HIST_OFF] > 1 || h[VCOL_HIST_USE] > 5) return "bad header of a history";
    for (int k = VCOL_HIST_END; k < VCOL_OFF_HDR_ECC; k++) if (h[k]) return "bad header of a history";
    return hdr_g64(h + VCOL_OFF_SIZE) ? "bad header: a file that grows gives no size" : NULL;
}
/* prefix and block of a new file into h (VCOL_HDR_FIRST bytes, with an identity VCOL_HDR_BLOCK, a history with one VCOL_HDR_SIDE), everything else in them zero. -> B */
static uint32_t hdr_new(uint8_t *h, const VHead *k) {
    if (!k) k = &hdr_plain;
    memset(h, 0, !k->ident ? VCOL_HDR_FIRST : k->history ? VCOL_HDR_SIDE : VCOL_HDR_BLOCK);
    memcpy(h, VCOL_HDR_MAGIC, VCOL_HDR_MAGIC_LEN);
    memcpy(h + VCOL_HDR_MAGIC_LEN, VCOL_HDR_VERSION, VCOL_HDR_VERSION_LEN);
    h[VCOL_OFF_FLAGS] = k->flags & (VCOL_F_PARTITION | VCOL_F_ARCHIVE | VCOL_F_FS | VCOL_F_DB | VCOL_F_LOG | VCOL_F_CHECKPOINT);
    h[VCOL_OFF_STATE] = (uint8_t)(VCOL_S_NEW | (k->state & (VCOL_S_VERSION | VCOL_S_DIFF | VCOL_S_NO_INNER)));
    h[VCOL_OFF_MAY] = k->may;
    if (k->history) { h[VCOL_OFF_STATE] |= VCOL_S_GROWS; hdr_history_copy(h, k->hist); }
    if (k->ident) {
        h[VCOL_OFF_STATE] |= VCOL_S_IDENT; memcpy(h + VCOL_OFF_UID, k->uid, VCOL_UID_LEN);
        if (k->history) memcpy(h + VCOL_OFF_OF, k->of, VCOL_UID_LEN);
        if (vcol_hdr_placed(h)) memcpy(h + VCOL_OFF_PLACE, k->stamp + VCOL_SALT_LEN, VCOL_PART_ID_LEN);
    } else if (vcol_hdr_stamped(h)) memcpy(h + VCOL_OFF_SALT, k->stamp, VCOL_STAMP_LEN);      /* a file from before: it keeps its form */
    return vcol_hdr_at(h);
}
/* no repair bytes: the rule for the size holds all the same */
static void hdr_size_put(uint8_t *h, uint64_t size) {
    memset(h + VCOL_OFF_HDR_ECC, 0, 48);
    hdr_p64(h + VCOL_OFF_SIZE, size);
    hdr_p64(h + VCOL_OFF_DATA_ECC, size);
}
/* why the size and the places of the repair bytes cannot be right, NULL: they can. size: that of the file. Without a look at the repair bytes themselves (hdr_file_wrong in codec/program.c does that) */
static const char *hdr_size_wrong(const uint8_t *h, uint64_t size) {
    uint64_t e[6];
    const uint64_t n = hdr_g64(h + VCOL_OFF_SIZE);
    for (int k = 0; k < 6; k++) e[k] = hdr_g64(h + VCOL_OFF_HDR_ECC + 8 * k);
    if (hdr_grows(h)) return n || e[0] || e[1] || e[2] || e[3] || e[4] || e[5] ? "bad header: a file that grows gives no size" : NULL;
    if (n > size) return "the file was cut off";
    if (n < size) return "something was put behind the file, or its last change did not end";
    if (e[4] > n || e[5] != n - e[4]) return "bad header: the places of the repair bytes";
    if (!e[5]) return e[0] || e[1] || e[2] || e[3] ? "bad header: the places of the repair bytes" : NULL;
    if (e[0] % 8 || e[2] % 8 || e[4] % 8 || e[0] > e[2] || e[1] != e[2] - e[0] || e[2] > e[4] || e[3] != e[4] - e[2]) return "bad header: the places of the repair bytes";
    return NULL;
}

/* ================================================================ in place */

static int hdr_rd(int fd, uint8_t *p, uint64_t n, uint64_t at) {
    while (n) {
        const int64_t k = v9_pread(fd, p, n > 1u << 28 ? 1u << 28 : (size_t)n, at);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) { if (!k) errno = EIO; return -1; }
        p += k; at += (uint64_t)k; n -= (uint64_t)k;
    }
    return 0;
}
static int hdr_wr(int fd, const uint8_t *p, uint64_t n, uint64_t at) {
    while (n) {
        const int64_t k = v9_pwrite(fd, p, (size_t)n, at);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) { if (!k) errno = EIO; return -1; }
        p += k; at += (uint64_t)k; n -= (uint64_t)k;
    }
    return 0;
}
/* the first HDR_READ bytes, zeros where the file is shorter. 1: they are a right prefix. 0: they are not. -1: errno */
static int hdr_get(int fd, uint8_t h[HDR_READ]) {
    V9Stat st;
    memset(h, 0, HDR_READ);
    if (v9_fstat(fd, &st)) return -1;
    if ((uint64_t)st.st_size < VCOL_HDR_PREFIX_LEN) return 0;
    if (hdr_rd(fd, h, (uint64_t)st.st_size < HDR_READ ? (uint64_t)st.st_size : HDR_READ, 0)) return -1;
    return vcol_hdr_prefix_ok(h) && (uint64_t)st.st_size >= vcol_hdr_at(h);
}
/* files with a list of objects: where the list begins */
static inline uint32_t hdr_first(const uint8_t *h) { return vcol_hdr_ident(h) ? VCOL_HDR_SIDE : VCOL_HDR_FIRST; }
/* the same, but a file with a list of objects has a right prefix too: for what only looks after size and repair bytes */
static int hdr_get_any(int fd, uint8_t h[HDR_READ]) {
    const int is = hdr_get(fd, h); V9Stat st;
    return is || !vcol_hdr_listed(h) ? is : v9_fstat(fd, &st) ? -1 : (uint64_t)st.st_size >= hdr_first(h);
}
/* how many bytes the digest covers, 0: H cannot be right */
static uint64_t hdr_span(const uint8_t h[HDR_READ]) {
    const uint32_t at = vcol_hdr_at(h);
    if (hdr_short(h)) return at;
    const uint64_t n = hdr_g64(h + at + VCOL_B_HLEN);
    return n % 8 || n < VCOL_HDR_LEAST + vcol_hdr_more(h) || n > HDR_MOST ? 0 : n;
}
/* the digest over the file as it is, but with the first bytes from h. 0, or -1 and errno (EINVAL: no header there) */
static int hdr_sum(int fd, const uint8_t h[HDR_READ], uint8_t out[32]) {
    const uint64_t n = hdr_span(h);
    const uint32_t at = vcol_hdr_at(h);
    if (!n) { errno = EINVAL; return -1; }
    uint8_t *b = (uint8_t *)malloc((size_t)n);
    if (!b) { errno = ENOMEM; return -1; }
    const int bad = n > at && hdr_rd(fd, b + at, n - at, at);
    memcpy(b, h, at);
    if (!bad) hdr_digest(b, n, out);
    free(b);
    return bad ? -1 : 0;
}
/* h with a new digest goes into the file, in one write, and to the disk. id: the block behind the prefix too */
static int hdr_store(int fd, uint8_t h[HDR_READ], int id) {
    if (hdr_sum(fd, h, h + VCOL_OFF_HDR_SHA)) return -1;
    return hdr_wr(fd, h, id ? vcol_hdr_at(h) : VCOL_HDR_PREFIX_LEN, 0) || v9_fsync(fd) ? -1 : 0;
}
/* Before the first byte goes behind a finished image, and when a new type comes into the file: the prefix says that the file grows, and which types are in it (types: more of them, or NULL).
 * 0: it said so already, 1: it was written, -1: errno (EINVAL: no prefix there) */
static int hdr_grow(int fd, const uint8_t *types) {
    uint8_t h[HDR_READ];
    const int is = hdr_get(fd, h);
    if (is <= 0) { if (!is) errno = EINVAL; return -1; }
    if (vcol_hdr_history(h)) return 0;                               /* it says nothing about types */
    if (hdr_grows(h) && (!types || hdr_types_in(types, h + VCOL_OFF_TYPES))) return 0;
    if (types) for (int k = 0; k < VCOL_TYPES_LEN; k++) h[VCOL_OFF_TYPES + k] |= types[k];
    h[VCOL_OFF_STATE] |= VCOL_S_GROWS;
    memset(h + VCOL_OFF_SIZE, 0, 24); memset(h + VCOL_OFF_META_SHA, 0, 64); memset(h + VCOL_OFF_HDR_ECC, 0, 48);
    return hdr_store(fd, h, 0) ? -1 : 1;
}
/* what stands in the prefix of a file. 1, 0: no prefix, -1: errno */
static int hdr_head_fd(int fd, VHead *o) {
    uint8_t h[HDR_READ];
    const int is = hdr_get(fd, h);
    if (is <= 0) return is;
    o->flags = h[VCOL_OFF_FLAGS]; o->state = h[VCOL_OFF_STATE]; o->may = h[VCOL_OFF_MAY];
    o->history = vcol_hdr_history(h); if (o->history) memcpy(o->hist, h, VCOL_HDR_PREFIX_LEN);
    o->stamped = vcol_hdr_stamped(h); o->ident = vcol_hdr_ident(h);
    memset(o->of, 0, VCOL_UID_LEN); if (o->ident && o->history) memcpy(o->of, h + VCOL_OFF_OF, VCOL_UID_LEN);
    if (o->ident) memcpy(o->uid, h + VCOL_OFF_UID, VCOL_UID_LEN); else memset(o->uid, 0, VCOL_UID_LEN);
    memset(o->stamp, 0, VCOL_STAMP_LEN);
    if (o->stamped) memcpy(o->stamp, h + VCOL_OFF_SALT, VCOL_STAMP_LEN); else if (vcol_hdr_placed(h)) memcpy(o->stamp + VCOL_SALT_LEN, h + VCOL_OFF_PLACE, VCOL_PART_ID_LEN);
    return 1;
}
static int hdr_head(const char *path, VHead *o) {
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return -1;
    const int is = hdr_head_fd(fd, o), e = errno;
    v9_close_fd(fd);
    errno = e;
    return is;
}
/* ================================================================ files beside the data */

/* which data a .qvcol or a .dvcol is about. uid zeros: the older form, for data without a uid, with the id of the database. Else id is a short name for the uid */
typedef struct { uint8_t id[16], uid[VCOL_UID_LEN]; } HdrOf;
typedef struct { HdrOf of; uint8_t own[VCOL_UID_LEN]; uint64_t rev, at, n; int64_t ms; } HdrBeside;      /* at, n: the contents */
static int hdr_of_is(const HdrOf *o) { for (int k = 0; k < VCOL_UID_LEN; k++) if (o->uid[k]) return 1; return 0; }
static void hdr_of_set(HdrOf *o, const uint8_t uid[VCOL_UID_LEN]) { uint8_t d[32]; v9_sha256(uid, VCOL_UID_LEN, d); memcpy(o->uid, uid, VCOL_UID_LEN); memcpy(o->id, d, 16); }
/* that of the data file at path. 0: it has no uid, or is not there */
static int hdr_of_path(const char *path, HdrOf *o) { VHead k; if (hdr_head(path, &k) <= 0 || !k.ident || k.history) return 0; hdr_of_set(o, k.uid); return 1; }
/* b: a whole file that the reader in Rust has taken */
static void hdr_beside_get(const uint8_t *b, HdrBeside *o) {
    memset(o, 0, sizeof *o); const int is = vcol_hdr_ident(b); const uint8_t *p = b + (is ? VCOL_OFF_SIDE : VCOL_HDR_PREFIX_LEN + 16);
    if (is) { hdr_of_set(&o->of, b + VCOL_OFF_OF); memcpy(o->own, b + VCOL_OFF_UID, VCOL_UID_LEN); } else memcpy(o->of.id, b + VCOL_HDR_PREFIX_LEN, 16);
    o->rev = hdr_g64(p); o->ms = (int64_t)hdr_g64(p + 8); o->at = hdr_g64(p + 32); o->n = hdr_g64(p + 40);
}
/* The first bytes of a new one, zeros but for what it is. -> how many. hdr_beside_put does the rest when the prefix has all of its own fields: list bytes behind them, then the contents up to end */
static uint32_t hdr_beside_new(uint8_t h[VCOL_HDR_SIDE], int sort, const HdrBeside *o) {
    const int is = hdr_of_is(&o->of); memset(h, 0, VCOL_HDR_SIDE); hdr_new(h, NULL); h[VCOL_OFF_SORT] = (uint8_t)sort; if (is) h[VCOL_OFF_STATE] |= VCOL_S_IDENT;
    return hdr_first(h);
}
static int hdr_beside_put(uint8_t h[VCOL_HDR_SIDE], HdrBeside *o, uint64_t list, uint64_t end, uint8_t hash[32]) {
    const uint32_t first = hdr_first(h); uint8_t *p = h + (first == VCOL_HDR_SIDE ? VCOL_OFF_SIDE : VCOL_HDR_PREFIX_LEN + 16);
    if (first == VCOL_HDR_SIDE) { memcpy(h + VCOL_OFF_OF, o->of.uid, VCOL_UID_LEN); memcpy(h + VCOL_OFF_UID, o->own, VCOL_UID_LEN); } else memcpy(h + VCOL_HDR_PREFIX_LEN, o->of.id, 16);
    hdr_p64(p, o->rev); hdr_p64(p + 8, (uint64_t)o->ms); hdr_p64(p + 16, first); hdr_p64(p + 24, list); hdr_p64(p + 32, first + list); hdr_p64(p + 40, end - first - list);
    if (hdr_uid_make(h, first)) return -1;
    if (first == VCOL_HDR_SIDE) memcpy(o->own, h + VCOL_OFF_UID, VCOL_UID_LEN);      /* it keeps the uid with every change */
    hdr_digest(h, first, hash); memcpy(h + VCOL_OFF_HDR_SHA, hash, 32); hdr_size_put(h, end); return 0;
}

/* the types of these files too. 0, or -1 and errno (EINVAL: one of them is no file of ours) */
static int hdr_types_of(const char *const *files, uint32_t n, uint8_t bits[VCOL_TYPES_LEN]) {
    for (uint32_t k = 0; k < n; k++) {
        uint8_t h[HDR_READ];
        const int fd = v9_open(files[k], (O_RDONLY | O_CLOEXEC) | O_BINARY);
        if (fd < 0) return -1;
        const int is = hdr_get(fd, h), e = errno;
        v9_close_fd(fd);
        if (is <= 0) { errno = is ? e : EINVAL; return -1; }
        for (int q = 0; q < VCOL_TYPES_LEN; q++) bits[q] |= h[VCOL_OFF_TYPES + q];
    }
    return 0;
}
/* 1: a version file, 2: a diff. 0: neither, or no file of ours */
static int hdr_version(const char *path) {
    VHead k;
    if (hdr_head(path, &k) <= 0 || !(k.state & VCOL_S_VERSION)) return 0;
    return k.state & VCOL_S_DIFF ? 2 : 1;
}

/* ================================================================ Vcol files as values */

/* What a Vcol file is that lies in a cell, from its first bytes: 1 dataset, 2 database, 3 version, 4 file system, 5 archive, 6 package; 0: it cannot lie there, and *why says it */
static uint8_t hdr_use(const uint8_t *p, uint64_t n, const char **why) {
    const char *no = NULL; uint8_t use = 0;
    if (n < VCOL_HDR_PREFIX_LEN || !vcol_hdr_magic_ok(p) || !vcol_hdr_version_ok(p + VCOL_HDR_MAGIC_LEN)) no = "this is no Vcol file";
    else if (vcol_hdr_objects(p, VCOL_SORT_PACKAGE)) use = 6;
    else if (vcol_hdr_history(p)) no = "a history (.vcol.hist) alone is no value: put the file in as a package";
    else if (!(no = vcol_hdr_wrong(p))) {
        const uint8_t f = p[VCOL_OFF_FLAGS], s = p[VCOL_OFF_STATE];
        if (s & VCOL_S_DIFF) no = "a version that holds only differences is no value: put the file in as a package, with its versions";
        else if (f & VCOL_F_PARTITION) no = "one file of a set is no value: put the set in as a package";
        else if (f & VCOL_F_LOG) no = "this is a log, not data";
        else use = f & VCOL_F_ARCHIVE ? 5 : f & VCOL_F_FS ? 4 : s & VCOL_S_VERSION ? 3 : f & VCOL_F_DB ? 2 : 1;
    }
    if (why) *why = no;
    return use;
}
