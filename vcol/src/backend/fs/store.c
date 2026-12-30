/* store.c: the tables of the file system: what they are, reading and writing their rows, transactions, and what is kept in memory between calls. Part of vcol.c.
 * ONE STATE: every call is one transaction. The table "state" has one row with a number that rises with each commit. What is in memory came from one such number and is thrown away when
 *   the file has another one. All changes of "tree" and "contents" are gathered in memory and written at the end, table by table, so row numbers always mean the state at the begin.
 * TRUST: nothing. Types and sizes are tested here, the rules of branches and pieces in branch.c and content.c, and all of it once more in Rust (check.h), on reading and before writing. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_store_part_of_vcol_c;
#else
#include "fs.h"
#include "check.h"

#define FST_DB "fs"
#define FST_COLS 24
#define FST_BATCH 65536u
#define FST_KEEP 4096u                                                /* branches, rows of pieces and blobs kept in memory from call to call; to be measured */
#define FST_FRAMES 64u                                                /* unpacked frames kept: 8 MiB */
#define FST_SAID 64u                                                  /* calls that are remembered so that they are not written down again and again */
#define FST_FILES 8u                                                  /* data files that are open at the same time */
#define FST_ROOT 1ull                                                 /* the row of the branch with the entries of "/" */
#define FST_FIRST 16ull                                               /* the first free id; those below have a meaning of their own */
#define FST_BAD(...) vu_fail(err, errlen, VU_E_CORRUPT, __VA_ARGS__)
#define FST_ARG(...) vu_fail(err, errlen, VU_E_ARG, __VA_ARGS__)
#define FST_W5(call) ((call) ? vu_classify(0, err) : VU_OK)

/* ================================================================ what is in memory */

/* marks of a node: GRANTs from above end here; the name is no UTF-8; the file has or had several names: link is a row of "shared", which has all but the name; there is a row of "attributes",
 * of "versions" for it. The last two hang on the id of the entry, that of a shared one is the id of its row */
enum { FS_OWN_GRANTS = 1, FS_RAW_NAME = 2, FS_SHARED = 4, FS_ATTRS = 8, FS_VERSIONS = 16 };
typedef struct {
    uint32_t kind; int32_t parent;                                    /* -1: directly in the folder of the branch */
    char *name; uint32_t name_len, target_len; uint8_t *target;
    uint32_t mode, marks;
    uint64_t key, ext, link, size;                                    /* link: of a file its bytes (0: none), of a folder the branch with its entries (0: they are here), of VFS_BRANCH the row */
    int64_t mtime;
    uint64_t perm, owner, group, policy;
} FsNode;
/* What is gathered in memory and written at the end begins like this: to be written; not in the file yet; to be taken out. It is looked at only through fst_head */
typedef struct { uint64_t id; int dirty, fresh, gone; } FsHead;
/* a branch. The nodes stand breadth first, those of one folder side by side and by name */
typedef struct {
    uint64_t id; int dirty, fresh, gone, seen;                        /* seen: its place in its folder was looked at */
    uint64_t tenant; uint32_t form;                                   /* form 1: a range of the entries of a folder */
    uint64_t *path; uint32_t npath;                                   /* the folders above, the last one is that whose entries are here. "/" is not in it */
    FsNode *node; uint32_t n, cap;
} FsBranch;
enum { FS_BYTES = 1, FS_ZEROS = 2, FS_ROW = 3 };
typedef struct { uint32_t kind, raw; uint64_t where, off, len; } FsPiece;      /* where: blob or row; raw: length of that blob */
typedef struct {
    uint64_t id; int dirty, fresh, gone, checked;
    uint64_t file, tenant, version, size; uint32_t level;             /* id == file: the row on top; the size of the file stands there. level 0: bytes and zeros, above: rows */
    uint64_t sum; uint8_t check[32];                                  /* SHA-256 of all bytes, only on top and only when checked; sum: its first 8 bytes */
    FsPiece *p; uint32_t n, cap;
} FsRow;
typedef struct { uint64_t id; int dirty, fresh, gone; uint64_t names, tenant; FsNode x; } FsShared;      /* a file with several names. x: all but a name; link: its bytes */
typedef struct { uint64_t id; int dirty, fresh, gone; uint8_t *p; uint64_t n; } FsSide;      /* all attributes, or all versions, of one entry: side.c */
typedef struct { uint64_t id; int dirty, fresh, gone, suspended; uint64_t home, bytes_most, entries_most, bytes, entries; char *name; } FsTenant;      /* home: the id of its top folder, which lies in "/" */
typedef struct { uint64_t id, file; uint32_t raw, packed, n; uint32_t *len, *crc; uint64_t *at; uint8_t *own; } FsBlob;      /* file: of the data file, 0: this one. Frames: packed length, CRC-32C of the unpacked bytes, place.
 * own: the packed bytes of a new blob, until its change is committed: nobody can read them from the database before that */
typedef struct { void **p; uint32_t n, cap; } FsCache;                /* by id; everything in it begins with one */
typedef struct { uint64_t blob; uint32_t no, n; uint8_t *p; } FsFrame;
typedef struct { uint64_t id; char *name; } FsExt;
typedef struct FsPeople FsPeople;                                     /* people.c */
typedef struct { uint64_t no; Vdb *d; int in; uint64_t used; } FsData;      /* files.c: a data file that is open. in: a transaction for writing */

enum { FSS_LAYOUT, FSS_NEXT, FSS_BLOB, FSS_COMMITS, FSS_RIGHTS, FSS_MODE, FSS_PERM, FSS_OWNER, FSS_GROUP, FSS_POLICY, FSS_MTIME,
       FSS_KEEP, FSS_GAP, FSS_FILE_MOST, FSS_FILE, FSS_FILE_BYTES, FSS_SET_A, FSS_SET_B, FSS_ALIKE, FSS_MARKS, FSS_LOG, FSS_COLS };
typedef struct { uint64_t s[FSS_COLS]; } FsState;                     /* FSS_MODE to FSS_MTIME: the top folder, which has no node. KEEP: older versions of a file, GAP: ms between two of them.
 * FILE_MOST: packed bytes of a data file, 0: all blobs lie here; FILE: the one that gets the new blobs, FILE_BYTES: what it has; SET_A, SET_B: a random number that all files of the set have.
 * ALIKE: files whose blobs all have smaller numbers were compared with each other already. MARKS: of the top folder. LOG: VFS_LOG_READ .. */
enum { FST_STATE, FST_TREE, FST_CONTENTS, FST_BLOBS, FST_DATA, FST_EXTENSIONS, FST_PRINCIPALS, FST_MEMBERS, FST_POLICIES, FST_RULES, FST_TENANTS, FST_SHARED, FST_ATTRIBUTES, FST_VERSIONS, FST_TABS };

struct Vfs {
    Vdb *d; char *file; VfsOpt o; uint64_t user;
    uint64_t want;                                                    /* mount/: the entry at the end of the next path has to have this id, 0: whichever is there */
    pthread_mutex_t mu;
    int later; uint64_t owes;                                         /* mount/: later 1: fst_end does not wait for the disk, owes: the commit that fsg_wait has to wait for */
    pthread_mutex_t log_mu; struct { uint64_t user, id, ms; const char *what; } said_at[FST_SAID]; uint32_t said_next;      /* what went into the audit just now */
    int in, write, known;                                             /* known: st says what the memory below came from */
    FsState st, was;                                                  /* was: at the begin of this transaction */
    W5Many *set[FST_TABS]; int asked[FST_TABS];                       /* open for this transaction */
    uint64_t held;                                                    /* so many bytes of new blobs are in memory: FsBlob.own */
    struct { int on; uint64_t id, tenant; uint8_t *p; uint32_t n, cap; struct FsBeside *seen; uint32_t nseen, cseen; } beside;      /* vfs_many: the blob that small files share; it is made when it is full, or at the end: content.c */
    W5Many *data; W5Blob *piece; uint64_t data_id;                    /* the blob that was read last, open */
    FsCache branch, row, blob, shared, attrs, versions, tenant;
    FsData file_of[FST_FILES]; uint64_t file_used;                    /* the data files */
    FsFrame frame[FST_FRAMES]; uint32_t frame_at;
    uint64_t seq_blob; uint32_t seq_no;                               /* the frame that was read last: who reads in order gets more than asked for */
    FsExt *ext; uint32_t next; int ext_known;
    FsPeople *people;
    void **cctx; int ncctx;                                           /* zstd, one for each thread */
    char *said; uint8_t *aimed;                                       /* the name and the target in the last VfsEntry */
};
static int fsb_check(const FsBranch *b, uint64_t next, char *err, size_t errlen);      /* branch.c */
static void fsn_free(FsNode *n);
static int fsc_check(const FsRow *r, uint64_t next, uint64_t blob, char *err, size_t errlen);      /* content.c */
static int fsc_blob(Vfs *v, uint64_t id, FsBlob **out, char *err, size_t errlen);
static int fsc_beside_out(Vfs *v, char *err, size_t errlen);
static void fsc_beside_drop(Vfs *v);
static int fsx_check(int table, uint64_t id, const uint8_t *p, uint64_t n, uint64_t next, char *err, size_t errlen);      /* side.c */
static int fsx_shared_check(const FsShared *s, uint64_t next, char *err, size_t errlen);
static int fsd_commit(Vfs *v, char *err, size_t errlen);              /* files.c */
static void fsd_rollback(Vfs *v);
static void fsr_forget(Vfs *v);                                       /* people.c */
static int fsr_load(Vfs *v, char *err, size_t errlen);

/* ================================================================ the tables. k: 'u' u64, 'i' i64, 'b' bytes, 't' a tree. null: may be missing */

typedef struct { const char *name; char k; int null; } FsCol;
typedef struct { const char *name, *storage; FsCol col[FST_COLS + 1]; } FsTab;
enum { FST_TR_ID, FST_TR_FORM, FST_TR_TENANT, FST_TR_PATH, FST_TR_NODES };
enum { FST_CO_ID, FST_CO_FILE, FST_CO_LEVEL, FST_CO_VERSION, FST_CO_SIZE, FST_CO_TENANT, FST_CO_SUM, FST_CO_CHECK, FST_CO_PIECES };
enum { FST_BL_ID, FST_BL_RAW, FST_BL_PACKED, FST_BL_FILE, FST_BL_FRAMES };
enum { FST_DA_BLOB, FST_DA_BYTES };
enum { FST_EX_ID, FST_EX_NAME, FST_EX_KIND };
enum { FST_PR_ID, FST_PR_KIND, FST_PR_NAME, FST_PR_TENANT, FST_PR_SUSPENDED, FST_PR_SIGNIN };
enum { FST_ME_MEMBER, FST_ME_OF, FST_ME_FROM, FST_ME_TO };
enum { FST_PO_ID, FST_PO_NAME, FST_PO_TENANT, FST_PO_ENABLED, FST_PO_USES };
enum { FST_RU_ID, FST_RU_POLICY, FST_RU_PRINCIPAL, FST_RU_EFFECT, FST_RU_MASK, FST_RU_REACH, FST_RU_FROM, FST_RU_TO, FST_RU_BY };
enum { FST_TE_ID, FST_TE_NAME, FST_TE_HOME, FST_TE_SUSPENDED, FST_TE_BYTES_MOST, FST_TE_ENTRIES_MOST, FST_TE_BYTES, FST_TE_ENTRIES };
enum { FST_SH_ID, FST_SH_NAMES, FST_SH_TENANT, FST_SH_LINK, FST_SH_SIZE, FST_SH_MTIME, FST_SH_MODE, FST_SH_PERM, FST_SH_OWNER, FST_SH_GROUP, FST_SH_POLICY, FST_SH_MARKS };
enum { FST_SI_ID, FST_SI_LIST };                                      /* attributes, versions */
static const FsTab fst_tab[FST_TABS] = {
    [FST_STATE] = {"state", NULL, {{"layout", 'u', 0}, {"next_id", 'u', 0}, {"next_blob", 'u', 0}, {"commits", 'u', 0}, {"rights", 'u', 0}, {"perm_mode", 'u', 0}, {"perm", 'u', 0},
                                   {"owner", 'u', 0}, {"owner_group", 'u', 0}, {"policy", 'u', 0}, {"mtime", 'i', 0},
                                   {"versions_most", 'u', 0}, {"versions_gap", 'u', 0}, {"file_most", 'u', 0}, {"data_file", 'u', 0}, {"data_bytes", 'u', 0}, {"set_a", 'u', 0}, {"set_b", 'u', 0}, {"compared", 'u', 0}, {"marks", 'u', 0}, {"access_log", 'u', 0}}},
    [FST_TREE] = {"tree", NULL, {{"id", 'u', 0}, {"form", 'u', 0}, {"tenant", 'u', 0}, {"path", 'b', 0}, {"nodes", 't', 0}}},
    [FST_CONTENTS] = {"contents", NULL, {{"id", 'u', 0}, {"file_idx", 'u', 0}, {"level", 'u', 0}, {"version", 'u', 0}, {"size", 'u', 0}, {"tenant", 'u', 0}, {"checksum", 'u', 0}, {"sha256", 'b', 1}, {"pieces", 't', 0}}},
    [FST_BLOBS] = {"blobs", NULL, {{"id", 'u', 0}, {"raw", 'u', 0}, {"packed", 'u', 0}, {"data_file", 'u', 0}, {"frames", 'b', 0}}},
    /* a partition for each blob, named data#<id>, like the groups of an archive */
    [FST_DATA] = {"data", "{\"layout\":\"partitioned\",\"by\":\"blob\",\"kind\":\"range\",\"step\":1}", {{"blob", 'i', 0}, {"bytes", 'b', 0}}},
    [FST_EXTENSIONS] = {"extensions", NULL, {{"id", 'u', 0}, {"name", 'b', 0}, {"kind", 'u', 0}}},
    [FST_PRINCIPALS] = {"principals", NULL, {{"id", 'u', 0}, {"kind", 'u', 0}, {"name", 'b', 0}, {"tenant", 'u', 0}, {"suspended", 'u', 0}, {"signin", 'u', 0}}},
    [FST_MEMBERS] = {"members", NULL, {{"member", 'u', 0}, {"member_of", 'u', 0}, {"valid_from", 'i', 0}, {"valid_to", 'i', 0}}},
    [FST_POLICIES] = {"policies", NULL, {{"id", 'u', 0}, {"name", 'b', 0}, {"tenant", 'u', 0}, {"enabled", 'u', 0}, {"uses", 'u', 0}}},
    [FST_RULES] = {"rules", NULL, {{"id", 'u', 0}, {"policy", 'u', 0}, {"principal", 'u', 0}, {"effect", 'u', 0}, {"mask", 'u', 0}, {"reach", 'u', 0}, {"valid_from", 'i', 0}, {"valid_to", 'i', 0}, {"made_by", 'u', 0}}},
    [FST_TENANTS] = {"tenants", NULL, {{"id", 'u', 0}, {"name", 'b', 0}, {"home", 'u', 0}, {"suspended", 'u', 0}, {"bytes_most", 'u', 0}, {"entries_most", 'u', 0}, {"bytes", 'u', 0}, {"entries", 'u', 0}}},
    [FST_SHARED] = {"shared", NULL, {{"id", 'u', 0}, {"names", 'u', 0}, {"tenant", 'u', 0}, {"file_idx", 'u', 0}, {"size", 'u', 0}, {"mtime", 'i', 0}, {"perm_mode", 'u', 0}, {"perm", 'u', 0}, {"owner", 'u', 0},
                                     {"owner_group", 'u', 0}, {"policy", 'u', 0}, {"marks", 'u', 0}}},
    [FST_ATTRIBUTES] = {"attributes", NULL, {{"id", 'u', 0}, {"list", 'b', 0}}},
    [FST_VERSIONS] = {"versions", NULL, {{"id", 'u', 0}, {"list", 'b', 0}}},
};
/* what the nodes of the two trees have */
enum { FSN_NAME, FSN_EXT, FSN_LINK, FSN_SIZE, FSN_MTIME, FSN_MODE, FSN_PERM, FSN_OWNER, FSN_GROUP, FSN_POLICY, FSN_MARKS, FSN_TARGET, FSN_COLS };
static const FsCol fst_node[FSN_COLS] = {{"name", 'b', 0}, {"ext", 'u', 0}, {"file_idx", 'u', 0}, {"size", 'u', 0}, {"mtime", 'i', 0}, {"perm_mode", 'u', 0}, {"perm", 'u', 0}, {"owner", 'u', 0},
                                         {"owner_group", 'u', 0}, {"policy", 'u', 0}, {"marks", 'u', 0}, {"target", 'b', 0}};
enum { FSQ_PLACE, FSQ_OFFSET, FSQ_LENGTH, FSQ_COLS };
static const FsCol fst_piece[FSQ_COLS] = {{"place", 'u', 0}, {"offset", 'u', 0}, {"length", 'u', 0}};
static const uint8_t fst_node_names[] = "folderfilelinkbranch", fst_piece_names[] = "allbyteszerosrow";      /* kinds, one after the other; the code of a kind of node is VFS_.. - 1, of a piece FS_.. (0: the root) */
static const uint64_t fst_node_ends[4] = {6, 10, 14, 20}, fst_piece_ends[4] = {3, 8, 13, 16};
static uint32_t fst_ncols(int table) { uint32_t n = 0; while (fst_tab[table].col[n].name) n++; return n; }

static inline void fst_put32(WJBuf *b, uint32_t x) { uint8_t p[4]; for (int k = 0; k < 4; k++) p[k] = (uint8_t)(x >> 8 * k); wjb_put(b, p, 4); }
static inline void fst_put64(WJBuf *b, uint64_t x) { uint8_t p[8]; for (int k = 0; k < 8; k++) p[k] = (uint8_t)(x >> 8 * k); wjb_put(b, p, 8); }
static inline uint32_t fst_get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint64_t fst_get64(const uint8_t *p) { return (uint64_t)fst_get32(p) | (uint64_t)fst_get32(p + 4) << 32; }
static void *fst_dup(const void *p, uint64_t n) { uint8_t *r = (uint8_t *)box_xmalloc((size_t)n + 1); if (n) memcpy(r, p, (size_t)n); r[n] = 0; return r; }      /* with a zero behind it */
static int64_t fst_now_ns(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec; }

/* ================================================================ things by id */

static uint64_t fst_cache_id(const FsCache *c, uint32_t k) { uint64_t id; memcpy(&id, c->p[k], 8); return id; }
static uint32_t fst_cache_at(const FsCache *c, uint64_t id) {         /* the first place whose id is not smaller */
    uint32_t lo = 0, hi = c->n;
    while (lo < hi) { const uint32_t m = lo + (hi - lo) / 2; if (fst_cache_id(c, m) < id) lo = m + 1; else hi = m; }
    return lo;
}
static void *fst_cache_get(const FsCache *c, uint64_t id) { const uint32_t k = fst_cache_at(c, id); return k < c->n && fst_cache_id(c, k) == id ? c->p[k] : NULL; }
static void fst_cache_put(FsCache *c, void *x) {                      /* its id is not in there yet */
    uint64_t id;
    memcpy(&id, x, 8);
    if (c->n == c->cap) {
        const uint32_t cap = c->cap ? 2 * c->cap : 64;
        void **q = (void **)box_xmalloc((size_t)cap * sizeof *q);
        if (c->n) memcpy(q, c->p, (size_t)c->n * sizeof *q);
        free(c->p); c->p = q; c->cap = cap;
    }
    const uint32_t k = fst_cache_at(c, id);
    memmove(c->p + k + 1, c->p + k, (size_t)(c->n - k) * sizeof *c->p);
    c->p[k] = x; c->n++;
}
static void fst_branch_free(FsBranch *b) { if (!b) return; for (uint32_t k = 0; k < b->n; k++) fsn_free(&b->node[k]); free(b->node); free(b->path); free(b); }
static void fst_row_free(FsRow *r) { if (r) { free(r->p); free(r); } }
/* the caches of what is gathered, and how each thing in them is read: by its first members, which are the same everywhere */
static FsCache *fst_cache_of(Vfs *v, int table) {
    switch (table) {
    case FST_TREE: return &v->branch;
    case FST_CONTENTS: return &v->row;
    case FST_SHARED: return &v->shared;
    case FST_ATTRIBUTES: return &v->attrs;
    case FST_VERSIONS: return &v->versions;
    case FST_TENANTS: return &v->tenant;
    default: return NULL;
    }
}
static const int fst_gathered[] = {FST_TREE, FST_CONTENTS, FST_SHARED, FST_ATTRIBUTES, FST_VERSIONS, FST_TENANTS};
#define FST_NGATHERED (sizeof fst_gathered / sizeof *fst_gathered)
#define FST_LIKE(T) _Static_assert(offsetof(T, dirty) == offsetof(FsHead, dirty) && offsetof(T, fresh) == offsetof(FsHead, fresh) && offsetof(T, gone) == offsetof(FsHead, gone), #T)
FST_LIKE(FsBranch); FST_LIKE(FsRow); FST_LIKE(FsShared); FST_LIKE(FsSide); FST_LIKE(FsTenant);
static FsHead fst_head(const void *x) { FsHead h; memcpy(&h, x, sizeof h); return h; }
static void fst_head_set(void *x, FsHead h) { memcpy(x, &h, offsetof(FsHead, gone) + sizeof h.gone); }
static void fst_thing_free(int table, void *x) {
    if (!x) return;
    if (table == FST_TREE) { fst_branch_free((FsBranch *)x); return; }
    if (table == FST_CONTENTS) { fst_row_free((FsRow *)x); return; }
    if (table == FST_ATTRIBUTES || table == FST_VERSIONS) free(((FsSide *)x)->p);
    if (table == FST_TENANTS) free(((FsTenant *)x)->name);
    free(x);                                                          /* the node of an FsShared has no texts */
}
static void fst_blob_free(FsBlob *b) { if (b) { free(b->len); free(b->crc); free(b->at); free(b->own); free(b); } }
static void fst_forget(Vfs *v) {                                      /* all but users and rules */
    for (uint32_t g = 0; g < FST_NGATHERED; g++) {
        FsCache *c = fst_cache_of(v, fst_gathered[g]);
        for (uint32_t k = 0; k < c->n; k++) fst_thing_free(fst_gathered[g], c->p[k]);
        c->n = 0;
    }
    for (uint32_t k = 0; k < v->blob.n; k++) fst_blob_free((FsBlob *)v->blob.p[k]);
    for (uint32_t k = 0; k < FST_FRAMES; k++) { free(v->frame[k].p); memset(&v->frame[k], 0, sizeof v->frame[k]); }
    for (uint32_t k = 0; k < v->next; k++) free(v->ext[k].name);
    free(v->ext); v->ext = NULL; v->next = 0; v->ext_known = 0;
    v->blob.n = 0;
}
static int fst_full(const Vfs *v) { return v->branch.n > FST_KEEP || v->row.n > FST_KEEP || v->blob.n > FST_KEEP || v->shared.n > FST_KEEP || v->attrs.n > FST_KEEP || v->versions.n > FST_KEEP; }
/* in the middle of a long transaction: what is as in the file goes, what waits to be written stays. No pointer to a branch, a row or a blob is good afterwards */
static void fst_trim(Vfs *v) {
    if (!fst_full(v)) return;
    for (uint32_t g = 0; g < FST_NGATHERED; g++) {
        FsCache *c = fst_cache_of(v, fst_gathered[g]);
        uint32_t n = 0;
        for (uint32_t k = 0; k < c->n; k++) { const FsHead h = fst_head(c->p[k]); if (h.dirty || h.fresh || h.gone) c->p[n++] = c->p[k]; else fst_thing_free(fst_gathered[g], c->p[k]); }
        c->n = n;
    }
    for (uint32_t k = 0; k < v->blob.n; k++) fst_blob_free((FsBlob *)v->blob.p[k]);
    v->blob.n = 0;
}
static int fst_id(Vfs *v, uint64_t *id, char *err, size_t errlen) {
    if (v->st.s[FSS_NEXT] >= VFS_ID_MOST) return vu_fail(err, errlen, VU_E_FULL, "file system: no free ids are left");
    *id = v->st.s[FSS_NEXT]++;
    return VU_OK;
}

/* ================================================================ reading rows */

typedef struct { W5Many *s; int table; uint32_t n, want; W5Val v[FST_COLS]; uint64_t rows, at, got; } FsRead;

static int fst_set(Vfs *v, int table, W5Many **out, char *err, size_t errlen) {      /* *out NULL: the table has no rows */
    if (!v->asked[table]) {
        err[0] = 0;
        v->set[table] = vdb_table(v->d, fst_tab[table].name, err, errlen);
        if (!v->set[table] && err[0]) return vu_classify(0, err);
        v->asked[table] = 1;
    }
    *out = v->set[table];
    return VU_OK;
}
static void fst_data_close(Vfs *v) { if (v->piece) w5blob_close(v->piece); if (v->data) w5set_close(v->data); v->piece = NULL; v->data = NULL; v->data_id = 0; }
static void fst_sets_close(Vfs *v) { fst_data_close(v); for (int k = 0; k < FST_TABS; k++) { if (v->set[k]) w5set_close(v->set[k]); v->set[k] = NULL; v->asked[k] = 0; } }
static int fst_col(W5Many *s, int table, uint32_t c, uint32_t *out, char *err, size_t errlen) {
    const char *name = fst_tab[table].col[c].name;
    const int64_t k = w5set_find_name(s, (const uint8_t *)name, (uint32_t)strlen(name));
    if (k < 0) return vu_fail(err, errlen, VU_E_SCHEMA, "file system: table '%s' has no column '%s'", fst_tab[table].name, name);
    *out = (uint32_t)k;
    return VU_OK;
}
static void fst_read_drop(FsRead *r) { for (uint32_t c = 0; c < r->n; c++) { w5v_free(&r->v[c]); memset(&r->v[c], 0, sizeof r->v[c]); } r->got = 0; }
/* want: a bit for each column; trees are read by fst_tree */
static int fst_read_begin(Vfs *v, int table, uint32_t want, FsRead *r, char *err, size_t errlen) {
    memset(r, 0, sizeof *r);
    r->table = table; r->n = fst_ncols(table); r->want = want;
    const int rc = fst_set(v, table, &r->s, err, errlen);
    if (!rc && r->s) r->rows = w5set_rows(r->s);
    return rc;
}
static int fst_read_rows(FsRead *r, uint64_t at, uint64_t n, char *err, size_t errlen) {
    fst_read_drop(r);
    for (uint32_t c = 0; c < r->n; c++) {
        const FsCol *w = &fst_tab[r->table].col[c];
        W5Val *v = &r->v[c];
        uint32_t col;
        if (!(r->want >> c & 1) || w->k == 't') continue;
        int rc = fst_col(r->s, r->table, c, &col, err, errlen);
        if (!rc) rc = FST_W5(w5set_values(r->s, col, at, n, v, err, errlen));
        if (rc) return rc;
        const int ok = v->rows == n && (w->k == 'b' ? v->kind == W5V_BYTES && !v->json : v->kind == W5V_NUMBERS && v->k == w->k && v->w == 8);
        if (!ok) return vu_fail(err, errlen, VU_E_SCHEMA, "file system: column '%s' of table '%s' has another type", w->name, fst_tab[r->table].name);
        if (!w->null && v->valid) for (uint64_t i = 0; i < n; i++) if (!v->valid[i]) return FST_BAD("file system: row %llu of table '%s' has no '%s'", VU_U(at + i), fst_tab[r->table].name, w->name);
    }
    r->at = at; r->got = n;
    return VU_OK;
}
/* the next rows -> 1, 0: there are no more, < 0 */
static int fst_read_next(FsRead *r, char *err, size_t errlen) {
    const uint64_t at = r->at + r->got;
    if (at >= r->rows) { fst_read_drop(r); r->at = at; return 0; }
    const int rc = fst_read_rows(r, at, r->rows - at < FST_BATCH ? r->rows - at : FST_BATCH, err, errlen);
    return rc ? rc : 1;
}
static inline uint64_t fst_u(const FsRead *r, uint32_t c, uint64_t i) { uint64_t x; memcpy(&x, r->v[c].data + 8 * i, 8); return x; }
static inline int64_t fst_i(const FsRead *r, uint32_t c, uint64_t i) { int64_t x; memcpy(&x, r->v[c].data + 8 * i, 8); return x; }
static inline const uint8_t *fst_b(const FsRead *r, uint32_t c, uint64_t i, uint64_t *n) {      /* NULL: missing */
    const uint64_t a = i ? r->v[c].ends[i - 1] : 0;
    *n = r->v[c].ends[i] - a;
    return r->v[c].valid && !r->v[c].valid[i] ? NULL : *n ? r->v[c].bytes + a : (const uint8_t *)"";
}
static int fst_find(W5Many *s, uint32_t col, uint64_t x, int64_t *row, char *err, size_t errlen) {      /* the last row with this number; -1: there is none */
    char t[24];
    uint64_t *rows = NULL, n = 0;
    const uint64_t len = (uint64_t)snprintf(t, sizeof t, "%llu", VU_U(x));
    *row = -1;
    if (w5set_find(s, col, (const uint8_t *)t, len, (const uint8_t *)t, len, &rows, &n, err, errlen)) return vu_classify(0, err);
    if (n) *row = (int64_t)rows[n - 1];
    free(rows);
    return VU_OK;
}
static int fst_row_of(W5Many *s, int table, uint64_t id, int64_t *row, char *err, size_t errlen) {      /* by the first column; -1: not there */
    uint32_t col = 0;
    *row = -1;
    if (!s) return VU_OK;
    const int rc = fst_col(s, table, 0, &col, err, errlen);
    if (rc) return rc;
    if (id > (uint64_t)INT64_MAX) return FST_BAD("file system: %llu is no id", VU_U(id));
    return fst_find(s, col, id, row, err, errlen);
}

/* ---- one tree value */
typedef struct { W5Keep keep; W5In in; uint64_t n; const W5In *f[FST_COLS]; } FsTree;
static void fst_tree_free(FsTree *t) { w5b_keep_free(&t->keep); memset(t, 0, sizeof *t); }
static int fst_number(const W5In *c, uint64_t i, uint64_t *o) {       /* 0: it is one */
    if (!c || c->kind != W5I_NUMBERS || (c->nk != 'u' && c->nk != 'i') || (c->valid && !c->valid[i])) return -1;
    const uint8_t *p = (const uint8_t *)c->values + i * (uint64_t)c->nw;
    uint8_t a; uint16_t b; uint32_t d;
    switch (c->nw) {
    case 1: memcpy(&a, p, 1); *o = c->nk == 'i' ? (uint64_t)(int64_t)(int8_t)a : a; return 0;
    case 2: memcpy(&b, p, 2); *o = c->nk == 'i' ? (uint64_t)(int64_t)(int16_t)b : b; return 0;
    case 4: memcpy(&d, p, 4); *o = c->nk == 'i' ? (uint64_t)(int64_t)(int32_t)d : d; return 0;
    case 8: memcpy(o, p, 8); return 0;
    default: return -1;
    }
}
static int fst_bytes(const W5In *c, uint64_t i, const uint8_t **p, uint64_t *n) {
    if (!c || (c->kind != W5I_FILES && c->kind != W5I_BYTES && c->kind != W5I_TEXT) || c->nw || !c->ends || (c->valid && !c->valid[i])) return -1;
    const uint64_t a = i ? c->ends[i - 1] : 0;
    if (c->ends[i] < a) return -1;
    *n = c->ends[i] - a; *p = c->bytes ? c->bytes + a : (const uint8_t *)"";
    return *n && !c->bytes ? -1 : 0;
}
/* the kind of node i as its place in these names; -1: another one */
static int fst_kind(const FsTree *t, uint64_t i, const uint8_t *names, const uint64_t ends[4]) {
    const W5In *c = t->in.tree->kind;
    if (!c || c->kind != W5I_LABELS || (c->valid && !c->valid[i]) || c->codes[i] >= c->nlevels) return -1;
    const uint64_t a = c->codes[i] ? c->lends[c->codes[i] - 1] : 0, n = c->lends[c->codes[i]] - a;
    for (int k = 0; k < 4; k++) { const uint64_t b = k ? ends[k - 1] : 0; if (ends[k] - b == n && !memcmp(names + b, c->lbytes + a, (size_t)n)) return k; }
    return -1;
}
static int fst_tree(W5Many *s, int table, uint32_t c, uint64_t row, const FsCol *want, uint32_t nwant, uint64_t most, FsTree *t, char *err, size_t errlen) {
    uint32_t col;
    memset(t, 0, sizeof *t);
    int rc = fst_col(s, table, c, &col, err, errlen);
    if (!rc && w5set_col_dtype(s, col) != W5T_TREE) rc = vu_fail(err, errlen, VU_E_SCHEMA, "file system: column '%s' of table '%s' holds no trees", fst_tab[table].col[c].name, fst_tab[table].name);
    if (!rc) rc = FST_W5(w5set_arrays(s, col, &row, 1, &t->in, &t->keep, err, errlen));
    if (rc) goto out;
    const W5In *in = &t->in;
    if (in->kind != W5I_TREE || in->rows != 1 || !in->tree || !in->ends || (in->valid && !in->valid[0]) || in->tree->given != W5TREE_PARENT) { rc = FST_BAD("file system: row %llu of table '%s' has no tree", VU_U(row), fst_tab[table].name); goto out; }
    t->n = in->ends[0];
    if (t->n > most) { rc = FST_BAD("file system: row %llu of table '%s' has %llu nodes, more than %llu", VU_U(row), fst_tab[table].name, VU_U(t->n), VU_U(most)); goto out; }
    for (uint32_t k = 0; k < nwant && t->n; k++) {
        for (uint32_t q = 0; q < in->tree->nfields && !t->f[k]; q++) {
            const W5In *f = &in->tree->fields[q];
            if (f->name_len == strlen(want[k].name) && !memcmp(f->name, want[k].name, f->name_len) && f->rows == t->n) t->f[k] = f;
        }
        if (!t->f[k]) { rc = vu_fail(err, errlen, VU_E_SCHEMA, "file system: the trees of table '%s' have no field '%s'", fst_tab[table].name, want[k].name); goto out; }
    }
out:
    if (rc) fst_tree_free(t);
    return rc;
}

/* ================================================================ rows to be written */

typedef struct { W5In in[FST_COLS]; uint32_t n; uint64_t rows; uint8_t *num[FST_COLS], *valid[FST_COLS]; uint64_t *ends[FST_COLS]; WJBuf text[FST_COLS]; } FsRows;
static void fst_rows_new(FsRows *c, const FsCol *col, uint32_t n, uint64_t rows) {
    memset(c, 0, sizeof *c);
    c->n = n; c->rows = rows;
    for (uint32_t k = 0; k < n; k++) {
        W5In *in = &c->in[k];
        in->name = (const uint8_t *)col[k].name; in->name_len = (uint32_t)strlen(col[k].name); in->rows = rows;
        if (col[k].k == 't') { in->kind = W5I_TREE; in->ends = c->ends[k] = (uint64_t *)box_xcalloc((size_t)rows * 8); }      /* the tree itself: fst_grow */
        else if (col[k].k == 'b') { in->kind = W5I_FILES; in->arr.code = 0xE1; in->ends = c->ends[k] = (uint64_t *)box_xcalloc((size_t)rows * 8); in->bytes = (const uint8_t *)""; }      /* 0xE1: any bytes */
        else { in->kind = W5I_NUMBERS; in->nk = col[k].k; in->nw = 8; in->values = c->num[k] = (uint8_t *)box_xcalloc((size_t)rows * 8); }
        if (col[k].null) in->valid = c->valid[k] = (uint8_t *)box_xcalloc((size_t)rows);
    }
}
static void fst_rows_free(FsRows *c) { for (uint32_t k = 0; k < c->n; k++) { free(c->num[k]); free(c->valid[k]); free(c->ends[k]); free(c->text[k].p); } memset(c, 0, sizeof *c); }
static void fst_set_u(FsRows *c, uint32_t k, uint64_t r, uint64_t x) { memcpy(c->num[k] + 8 * r, &x, 8); if (c->valid[k]) c->valid[k][r] = 1; }
static void fst_set_i(FsRows *c, uint32_t k, uint64_t r, int64_t x) { memcpy(c->num[k] + 8 * r, &x, 8); if (c->valid[k]) c->valid[k][r] = 1; }
static void fst_set_b(FsRows *c, uint32_t k, uint64_t r, const void *p, uint64_t n) {      /* every row once, in order. p NULL: missing */
    if (p && n) wjb_put(&c->text[k], p, n);
    if (p && c->valid[k]) c->valid[k][r] = 1;
    c->ends[k][r] = c->text[k].n;
    if (c->text[k].p) c->in[k].bytes = c->text[k].p;
}
static int fst_change(Vfs *v, int table, int put, const uint64_t *no, uint64_t nno, FsRows *c, char *err, size_t errlen) {      /* put: W5OP_APPEND (rows `no` go), W5OP_UPDATE (they get these values) */
    W5Op op[2];
    uint32_t n = 0;
    memset(op, 0, sizeof op);
    if (put == W5OP_UPDATE) { op[0].op = W5OP_UPDATE; op[0].rows = no; op[0].nrows = nno; op[0].in = c->in; op[0].ncols = c->n; n = nno != 0; }
    else {
        if (nno) { op[n].op = W5OP_DELETE; op[n].rows = no; op[n++].nrows = nno; }
        if (c && c->rows) { op[n].op = W5OP_APPEND; op[n].in = c->in; op[n++].ncols = c->n; }
    }
    return n ? vdb_change(v->d, fst_tab[table].name, op, n, err, errlen) : VU_OK;
}

/* the nodes of all trees of one column */
typedef struct { FsRows f; W5TreeIn t; W5In kind, key; int64_t *parent; uint32_t *code; uint64_t *id; uint64_t at; } FsGrow;
static void fst_grow_new(FsGrow *g, const FsCol *col, uint32_t ncol, const uint8_t *names, const uint64_t *ends, int keys, uint64_t total) {
    memset(g, 0, sizeof *g);
    fst_rows_new(&g->f, col, ncol, total);
    g->parent = (int64_t *)box_xmalloc((size_t)total * 8 + 8); g->code = (uint32_t *)box_xcalloc((size_t)total * 4 + 4);
    g->kind.kind = W5I_LABELS; g->kind.rows = total; g->kind.codes = g->code; g->kind.lbytes = names; g->kind.lends = ends; g->kind.nlevels = 4;
    g->t.given = W5TREE_PARENT; g->t.parent = g->parent; g->t.kind = &g->kind; g->t.fields = g->f.in; g->t.nfields = ncol; g->t.bfs = 1; g->t.many = 1; g->t.forget_order = 1; g->t.find = W5IDS_NEVER;
    if (keys) {
        g->id = (uint64_t *)box_xmalloc((size_t)total * 8 + 8);
        g->key.kind = W5I_NUMBERS; g->key.nk = 'u'; g->key.nw = 8; g->key.rows = total; g->key.values = g->id; g->t.key = &g->key;
    }
}
static void fst_grow_free(FsGrow *g) { fst_rows_free(&g->f); free(g->parent); free(g->code); free(g->id); memset(g, 0, sizeof *g); }

/* ================================================================ branches */

static int fst_branch_copy(const FsBranch *b, uint64_t next, const char *low, uint64_t nlow, const char *high, uint64_t nhigh, WJBuf *o, char *err, size_t errlen) {      /* check.h */
    uint64_t bytes = 0, at = 0;
    for (uint32_t k = 0; k < b->n; k++) bytes += (uint64_t)b->node[k].name_len + b->node[k].target_len;
    if (bytes > UINT32_MAX || nlow > VFS_NAME_MOST || nhigh > VFS_NAME_MOST) return FST_ARG("file system: branch %llu is too large", VU_U(b->id));
    wjb_put(o, "VFSB", 4); fst_put32(o, 1); fst_put64(o, b->id); fst_put64(o, next); fst_put32(o, b->form); fst_put32(o, b->npath); fst_put32(o, b->n); fst_put32(o, (uint32_t)bytes);
    fst_put32(o, (uint32_t)nlow); fst_put32(o, (uint32_t)nhigh);
    for (uint32_t k = 0; k < b->npath; k++) fst_put64(o, b->path[k]);
    for (uint32_t k = 0; k < b->n; k++) {
        const FsNode *x = &b->node[k];
        fst_put32(o, x->kind); fst_put32(o, (uint32_t)x->parent); fst_put32(o, (uint32_t)at); fst_put32(o, x->name_len); at += x->name_len;
        fst_put32(o, (uint32_t)at); fst_put32(o, x->target_len); at += x->target_len; fst_put32(o, x->mode); fst_put32(o, x->marks);
        fst_put64(o, x->key); fst_put64(o, x->ext); fst_put64(o, x->link); fst_put64(o, x->size); fst_put64(o, (uint64_t)x->mtime);
        fst_put64(o, x->perm); fst_put64(o, x->owner); fst_put64(o, x->group); fst_put64(o, x->policy);
    }
    for (uint32_t k = 0; k < b->n; k++) { wjb_put(o, b->node[k].name, b->node[k].name_len); if (b->node[k].target_len) wjb_put(o, b->node[k].target, b->node[k].target_len); }
    if (nlow) wjb_put(o, low, nlow);
    if (nhigh) wjb_put(o, high, nhigh);
    return VU_OK;
}
/* both looks at a branch. low, high: the range it has to keep to, 0 long: open. mine 1: it is about to be written, so a fault is not that of the file */
static int fst_branch_look(const FsBranch *b, uint64_t next, const char *low, uint64_t nlow, const char *high, uint64_t nhigh, int mine, char *err, size_t errlen) {
    int rc = fsb_check(b, next, err, errlen);
    if (!rc) {
        WJBuf o = {0};
        char why[300] = "";
        rc = fst_branch_copy(b, next, low, nlow, high, nhigh, &o, err, errlen);
        if (!rc && vcol_safe_fs_branch(o.p, o.n, why, sizeof why)) rc = FST_BAD("file system: branch %llu: %s", VU_U(b->id), why);
        free(o.p);
    }
    return rc == VU_E_CORRUPT && mine ? VU_E_OTHER : rc;
}
static int fst_branch_read(Vfs *v, uint64_t id, FsBranch **out, char *err, size_t errlen) {
    FsRead r;
    FsTree t;
    FsBranch *b = NULL;
    int64_t row;
    memset(&t, 0, sizeof t);
    int rc = fst_read_begin(v, FST_TREE, 1u << FST_TR_ID | 1u << FST_TR_FORM | 1u << FST_TR_TENANT | 1u << FST_TR_PATH, &r, err, errlen);
    if (!rc) rc = fst_row_of(r.s, FST_TREE, id, &row, err, errlen);
    if (!rc && row < 0) rc = FST_BAD("file system: branch %llu is not there", VU_U(id));
    if (!rc) rc = fst_read_rows(&r, (uint64_t)row, 1, err, errlen);
    if (!rc) rc = fst_tree(r.s, FST_TREE, FST_TR_NODES, (uint64_t)row, fst_node, FSN_COLS, VFS_NODES_MOST, &t, err, errlen);
    if (rc) goto out;
    uint64_t n;
    const uint8_t *p = fst_b(&r, FST_TR_PATH, 0, &n);
    if (fst_u(&r, FST_TR_ID, 0) != id || fst_u(&r, FST_TR_FORM, 0) > 1 || !p || n % 8 || n / 8 > VFS_DEEP_MOST) { rc = FST_BAD("file system: the row of branch %llu is damaged", VU_U(id)); goto out; }
    b = (FsBranch *)box_xcalloc(sizeof *b);
    b->id = id; b->form = (uint32_t)fst_u(&r, FST_TR_FORM, 0); b->tenant = fst_u(&r, FST_TR_TENANT, 0); b->npath = (uint32_t)(n / 8);
    b->path = (uint64_t *)box_xmalloc((size_t)n + 8);
    for (uint32_t k = 0; k < b->npath; k++) b->path[k] = fst_get64(p + 8 * (size_t)k);
    b->cap = (uint32_t)t.n; b->node = (FsNode *)box_xcalloc((size_t)(t.n + 1) * sizeof *b->node);
    for (uint64_t k = 0; k < t.n && !rc; k++) {
        FsNode *x = &b->node[k];
        const int kind = fst_kind(&t, k, fst_node_names, fst_node_ends);
        uint64_t u[FSN_COLS] = {0}, nl = 0, tl = 0;
        const uint8_t *np = NULL, *tp = NULL;
        int bad = kind < 0 || t.in.tree->parent[k] < -1 || t.in.tree->parent[k] >= (int64_t)t.n || fst_number(t.in.tree->key, k, &x->key)
               || fst_bytes(t.f[FSN_NAME], k, &np, &nl) || nl > VFS_NAME_MOST || fst_bytes(t.f[FSN_TARGET], k, &tp, &tl) || tl > VFS_TARGET_MOST;
        for (int c = FSN_EXT; c <= FSN_MARKS && !bad; c++) bad = fst_number(t.f[c], k, &u[c]);
        if (bad || u[FSN_MODE] > UINT32_MAX || u[FSN_MARKS] > UINT32_MAX) { rc = FST_BAD("file system: node %llu of branch %llu is damaged", VU_U(k), VU_U(id)); break; }
        x->kind = (uint32_t)kind + 1; x->parent = (int32_t)t.in.tree->parent[k];
        x->name = (char *)fst_dup(np, nl); x->name_len = (uint32_t)nl;
        if (tl) { x->target = (uint8_t *)fst_dup(tp, tl); x->target_len = (uint32_t)tl; }
        x->ext = u[FSN_EXT]; x->link = u[FSN_LINK]; x->size = u[FSN_SIZE]; memcpy(&x->mtime, &u[FSN_MTIME], 8); x->mode = (uint32_t)u[FSN_MODE]; x->perm = u[FSN_PERM];
        x->owner = u[FSN_OWNER]; x->group = u[FSN_GROUP]; x->policy = u[FSN_POLICY]; x->marks = (uint32_t)u[FSN_MARKS];
        b->n = (uint32_t)k + 1;
    }
    if (!rc) rc = fst_branch_look(b, v->was.s[FSS_NEXT], NULL, 0, NULL, 0, 0, err, errlen);
out:
    fst_read_drop(&r); fst_tree_free(&t);
    if (rc) { fst_branch_free(b); return rc; }
    *out = b;
    return VU_OK;
}
static int fst_branch(Vfs *v, uint64_t id, FsBranch **out, char *err, size_t errlen) {
    FsBranch *b = (FsBranch *)fst_cache_get(&v->branch, id);
    if (b && b->gone) return FST_BAD("file system: branch %llu was taken out and is still named", VU_U(id));
    if (!b) {
        const int rc = fst_branch_read(v, id, &b, err, errlen);
        if (rc) return rc;
        fst_cache_put(&v->branch, b);
    }
    *out = b;
    return VU_OK;
}
static int fst_branch_new(Vfs *v, uint32_t form, uint64_t tenant, const uint64_t *path, uint32_t npath, FsBranch **out, char *err, size_t errlen) {
    uint64_t id = 0;
    if (npath > VFS_DEEP_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "file system: more than %u folders in each other", VFS_DEEP_MOST);
    const int rc = fst_id(v, &id, err, errlen);
    if (rc) return rc;
    FsBranch *b = (FsBranch *)box_xcalloc(sizeof *b);
    b->id = id; b->form = form; b->tenant = tenant; b->npath = npath; b->dirty = b->fresh = b->seen = 1;
    b->path = (uint64_t *)fst_dup(path, (uint64_t)npath * 8);
    fst_cache_put(&v->branch, b);
    *out = b;
    return VU_OK;
}
static void fst_branch_rows(FsRows *c, FsGrow *g, FsBranch *const *b, uint32_t n) {
    uint64_t total = 0;
    for (uint32_t k = 0; k < n; k++) total += b[k]->n;
    fst_rows_new(c, fst_tab[FST_TREE].col, fst_ncols(FST_TREE), n);
    fst_grow_new(g, fst_node, FSN_COLS, fst_node_names, fst_node_ends, 1, total);
    c->in[FST_TR_NODES].tree = &g->t;
    for (uint32_t k = 0; k < n; k++) {
        const FsBranch *x = b[k];
        WJBuf path = {0};
        for (uint32_t q = 0; q < x->npath; q++) fst_put64(&path, x->path[q]);
        fst_set_u(c, FST_TR_ID, k, x->id); fst_set_u(c, FST_TR_FORM, k, x->form); fst_set_u(c, FST_TR_TENANT, k, x->tenant); fst_set_b(c, FST_TR_PATH, k, path.p ? (const void *)path.p : "", path.n);
        free(path.p);
        for (uint32_t q = 0; q < x->n; q++) {
            const FsNode *z = &x->node[q];
            const uint64_t at = g->at++;
            g->parent[at] = z->parent; g->code[at] = z->kind - 1; g->id[at] = z->key;
            fst_set_b(&g->f, FSN_NAME, at, z->name, z->name_len); fst_set_u(&g->f, FSN_EXT, at, z->ext); fst_set_u(&g->f, FSN_LINK, at, z->link); fst_set_u(&g->f, FSN_SIZE, at, z->size);
            fst_set_i(&g->f, FSN_MTIME, at, z->mtime); fst_set_u(&g->f, FSN_MODE, at, z->mode); fst_set_u(&g->f, FSN_PERM, at, z->perm); fst_set_u(&g->f, FSN_OWNER, at, z->owner);
            fst_set_u(&g->f, FSN_GROUP, at, z->group); fst_set_u(&g->f, FSN_POLICY, at, z->policy); fst_set_u(&g->f, FSN_MARKS, at, z->marks);
            fst_set_b(&g->f, FSN_TARGET, at, z->target_len ? (const void *)z->target : "", z->target_len);
        }
        c->ends[FST_TR_NODES][k] = g->at;
    }
}

/* ================================================================ pieces */

static int fst_row_look(const FsRow *r, const FsState *st, int mine, char *err, size_t errlen) {
    int rc = fsc_check(r, st->s[FSS_NEXT], st->s[FSS_BLOB], err, errlen);
    if (!rc) {
        WJBuf o = {0};
        char why[300] = "";
        uint64_t sum = 0;
        for (uint32_t k = 0; k < r->n; k++) sum += r->p[k].len;       /* fsc_check has seen that this is no more than VFS_SIZE_MOST */
        wjb_put(&o, "VFSP", 4); fst_put32(&o, 1); fst_put64(&o, r->file); fst_put64(&o, r->id); fst_put32(&o, r->level); fst_put32(&o, r->n);
        fst_put64(&o, r->id == r->file ? r->size : sum); fst_put64(&o, st->s[FSS_NEXT]); fst_put64(&o, st->s[FSS_BLOB]);
        for (uint32_t k = 0; k < r->n; k++) { fst_put32(&o, r->p[k].kind); fst_put32(&o, r->p[k].raw); fst_put64(&o, r->p[k].where); fst_put64(&o, r->p[k].off); fst_put64(&o, r->p[k].len); }
        if (vcol_safe_fs_pieces(o.p, o.n, why, sizeof why)) rc = FST_BAD("file system: pieces %llu: %s", VU_U(r->id), why);
        free(o.p);
    }
    return rc == VU_E_CORRUPT && mine ? VU_E_OTHER : rc;
}
static int fst_row_read(Vfs *v, uint64_t id, FsRow **out, char *err, size_t errlen) {
    FsRead r;
    FsTree t;
    FsRow *o = NULL;
    int64_t row;
    memset(&t, 0, sizeof t);
    int rc = fst_read_begin(v, FST_CONTENTS, (1u << FST_CO_PIECES) - 1, &r, err, errlen);
    if (!rc) rc = fst_row_of(r.s, FST_CONTENTS, id, &row, err, errlen);
    if (!rc && row < 0) rc = FST_BAD("file system: pieces %llu are not there", VU_U(id));
    if (!rc) rc = fst_read_rows(&r, (uint64_t)row, 1, err, errlen);
    if (!rc) rc = fst_tree(r.s, FST_CONTENTS, FST_CO_PIECES, (uint64_t)row, fst_piece, FSQ_COLS, VFS_NODES_MOST + 1, &t, err, errlen);
    if (rc) goto out;
    uint64_t n, x[FSQ_COLS], sum = 0;
    const uint8_t *p = fst_b(&r, FST_CO_CHECK, 0, &n);
    if (fst_u(&r, FST_CO_ID, 0) != id || fst_u(&r, FST_CO_LEVEL, 0) > VFS_LEVELS_MOST || (p && n != 32) || !t.n || t.in.tree->parent[0] != -1 || fst_kind(&t, 0, fst_piece_names, fst_piece_ends) != 0) {
        rc = FST_BAD("file system: the row of pieces %llu is damaged", VU_U(id)); goto out;
    }
    o = (FsRow *)box_xcalloc(sizeof *o);
    o->id = id; o->file = fst_u(&r, FST_CO_FILE, 0); o->level = (uint32_t)fst_u(&r, FST_CO_LEVEL, 0); o->version = fst_u(&r, FST_CO_VERSION, 0); o->size = fst_u(&r, FST_CO_SIZE, 0);
    o->tenant = fst_u(&r, FST_CO_TENANT, 0); o->sum = fst_u(&r, FST_CO_SUM, 0);
    if (p) { memcpy(o->check, p, 32); o->checked = 1; }
    o->n = o->cap = (uint32_t)t.n - 1;
    o->p = (FsPiece *)box_xcalloc((size_t)t.n * sizeof *o->p);
    for (uint64_t k = 0; k < t.n && !rc; k++) {
        const int kind = fst_kind(&t, k, fst_piece_names, fst_piece_ends);
        if (fst_number(t.f[FSQ_PLACE], k, &x[0]) || fst_number(t.f[FSQ_OFFSET], k, &x[1]) || fst_number(t.f[FSQ_LENGTH], k, &x[2]) || x[2] > VFS_SIZE_MOST) { rc = FST_BAD("file system: piece %llu of %llu is damaged", VU_U(k), VU_U(id)); break; }
        if (!k) { sum = x[2]; continue; }
        if (kind < 1 || t.in.tree->parent[k] != 0) { rc = FST_BAD("file system: piece %llu of %llu is damaged", VU_U(k), VU_U(id)); break; }
        o->p[k - 1] = (FsPiece){(uint32_t)kind, 0, x[0], x[1], x[2]};
        if (kind == FS_BYTES) { FsBlob *b; if (!(rc = fsc_blob(v, x[0], &b, err, errlen))) o->p[k - 1].raw = b->raw; }
        if (sum < x[2]) rc = FST_BAD("file system: the lengths of pieces %llu do not add up", VU_U(id));
        sum -= x[2];
    }
    if (!rc && sum) rc = FST_BAD("file system: the lengths of pieces %llu do not add up", VU_U(id));
    if (!rc) rc = fst_row_look(o, &v->was, 0, err, errlen);
out:
    fst_read_drop(&r); fst_tree_free(&t);
    if (rc) { fst_row_free(o); return rc; }
    *out = o;
    return VU_OK;
}
static int fst_row(Vfs *v, uint64_t id, FsRow **out, char *err, size_t errlen) {
    FsRow *r = (FsRow *)fst_cache_get(&v->row, id);
    if (r && r->gone) return FST_BAD("file system: pieces %llu were taken out and are still named", VU_U(id));
    if (!r) {
        const int rc = fst_row_read(v, id, &r, err, errlen);
        if (rc) return rc;
        fst_cache_put(&v->row, r);
    }
    *out = r;
    return VU_OK;
}
/* file 0: a new file, whose top row this is */
static int fst_row_new(Vfs *v, uint64_t file, uint32_t level, uint64_t tenant, FsRow **out, char *err, size_t errlen) {
    uint64_t id = 0;
    const int rc = fst_id(v, &id, err, errlen);
    if (rc) return rc;
    FsRow *r = (FsRow *)box_xcalloc(sizeof *r);
    r->id = id; r->file = file ? file : id; r->level = level; r->tenant = tenant; r->dirty = r->fresh = 1;
    fst_cache_put(&v->row, r);
    *out = r;
    return VU_OK;
}
static void fst_row_rows(FsRows *c, FsGrow *g, FsRow *const *r, uint32_t n) {
    uint64_t total = 0;
    for (uint32_t k = 0; k < n; k++) total += 1ull + r[k]->n;
    fst_rows_new(c, fst_tab[FST_CONTENTS].col, fst_ncols(FST_CONTENTS), n);
    fst_grow_new(g, fst_piece, FSQ_COLS, fst_piece_names, fst_piece_ends, 0, total);
    c->in[FST_CO_PIECES].tree = &g->t;
    for (uint32_t k = 0; k < n; k++) {
        const FsRow *x = r[k];
        const uint64_t top = g->at++;
        uint64_t sum = 0;
        fst_set_u(c, FST_CO_ID, k, x->id); fst_set_u(c, FST_CO_FILE, k, x->file); fst_set_u(c, FST_CO_LEVEL, k, x->level); fst_set_u(c, FST_CO_VERSION, k, x->version); fst_set_u(c, FST_CO_SIZE, k, x->size);
        fst_set_u(c, FST_CO_TENANT, k, x->tenant); fst_set_u(c, FST_CO_SUM, k, x->checked ? x->sum : 0); fst_set_b(c, FST_CO_CHECK, k, x->checked ? x->check : NULL, x->checked ? 32 : 0);
        for (uint32_t q = 0; q < x->n; q++) {
            const uint64_t at = g->at++;
            g->parent[at] = 0; g->code[at] = x->p[q].kind; sum += x->p[q].len;
            fst_set_u(&g->f, FSQ_PLACE, at, x->p[q].where); fst_set_u(&g->f, FSQ_OFFSET, at, x->p[q].off); fst_set_u(&g->f, FSQ_LENGTH, at, x->p[q].len);
        }
        g->parent[top] = -1; g->code[top] = 0; fst_set_u(&g->f, FSQ_LENGTH, top, sum);
        c->ends[FST_CO_PIECES][k] = g->at;
    }
}

/* ================================================================ transactions */

static void fst_state_rows(FsRows *c, const FsState *st) {
    fst_rows_new(c, fst_tab[FST_STATE].col, FSS_COLS, 1);
    for (uint32_t k = 0; k < FSS_COLS; k++) fst_set_u(c, k, 0, st->s[k]);
}
static int fst_state(Vfs *v, FsState *st, char *err, size_t errlen) {
    FsRead r;
    int rc = fst_read_begin(v, FST_STATE, (1u << FSS_COLS) - 1, &r, err, errlen);
    if (!rc && r.rows != 1) rc = vu_fail(err, errlen, VU_E_SCHEMA, "%s: this is no file system", v->file);
    if (!rc) rc = fst_read_rows(&r, 0, 1, err, errlen);
    if (!rc) {
        for (uint32_t k = 0; k < FSS_COLS; k++) st->s[k] = fst_u(&r, k, 0);
        if (st->s[FSS_LAYOUT] != VFS_LAYOUT) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file system of layout %llu, this library knows %u", v->file, VU_U(st->s[FSS_LAYOUT]), VFS_LAYOUT);
        else if (st->s[FSS_NEXT] < FST_FIRST || st->s[FSS_NEXT] > VFS_ID_MOST || !st->s[FSS_BLOB] || st->s[FSS_BLOB] > VFS_ID_MOST || st->s[FSS_MODE] > VFS_MASK16
                 || !vfs_perm_ok((int)st->s[FSS_MODE], st->s[FSS_PERM], VFS_FOLDER) || !st->s[FSS_OWNER] || st->s[FSS_KEEP] > VFS_VERSIONS_MOST || st->s[FSS_FILE] > VFS_ID_MOST || st->s[FSS_MARKS] & ~(uint64_t)FS_ATTRS || st->s[FSS_LOG] > 15) rc = FST_BAD("file system: the row of its state is damaged");
    }
    fst_read_drop(&r);
    return rc;
}
/* ---- One flush for many commits. The file is opened with VDB_NORMAL: a commit is written while its writer has the turn, and flushed here after the turn and the handle were given back. Whoever comes
 * first flushes all that was written until then; those who waited meanwhile find theirs on the disk already. It works like vf_flush of the database, for several threads with ONE handle as well.
 * The number of a commit is that of the table "state". When the log went into the file since, that was flushed there. A flush that failed is never tried again: nobody knows what it left. */
typedef struct FsFlush { uint64_t a, b, want, done; int refs, bad; pthread_mutex_t mu; struct FsFlush *next; } FsFlush;
static FsFlush *fsg_all;
static pthread_mutex_t fsg_mu = PTHREAD_MUTEX_INITIALIZER;
#ifndef _WIN32
static void fsg_forked(void) { pthread_mutex_init(&fsg_mu, NULL); fsg_all = NULL; }      /* a thread of the parent may have held it */
static void fsg_first(void) { pthread_atfork(NULL, NULL, fsg_forked); }
#endif
static int fsg_bad(const FsState *st) {
    int bad = 0;
    pthread_mutex_lock(&fsg_mu);
    for (const FsFlush *f = fsg_all; f; f = f->next) bad |= f->a == st->s[FSS_SET_A] && f->b == st->s[FSS_SET_B] && f->bad;
    pthread_mutex_unlock(&fsg_mu);
    return bad;
}
static int fsg_sync(const char *file) {
    char *p = vu_join(file, ".wal");
    const int fd = v9_open(p, O_RDWR | O_CLOEXEC | O_BINARY, 0);
    int rc = fd < 0 && errno != ENOENT ? -1 : 0;                      /* no log: every commit went into the file, flushed */
    if (fd >= 0) { rc = v9_fsync(fd); v9_close_fd(fd); }
    free(p);
    return rc;
}
static int fsg_wait(const Vfs *v, uint64_t a, uint64_t b, uint64_t to, char *err, size_t errlen) {
#ifndef _WIN32
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, fsg_first);
#endif
    pthread_mutex_lock(&fsg_mu);
    FsFlush *f = fsg_all;
    while (f && (f->a != a || f->b != b)) f = f->next;
    if (!f) { f = (FsFlush *)box_xcalloc(sizeof *f); f->a = a; f->b = b; pthread_mutex_init(&f->mu, NULL); f->next = fsg_all; fsg_all = f; }
    f->refs++;
    if (to > f->want) f->want = to;
    pthread_mutex_unlock(&fsg_mu);
    pthread_mutex_lock(&f->mu);                                       /* one flushes, the others stand here */
    if (!f->bad && f->done < to) {
        pthread_mutex_lock(&fsg_mu); const uint64_t all = f->want; pthread_mutex_unlock(&fsg_mu);
        const int bad = fsg_sync(v->d->file) != 0;
        pthread_mutex_lock(&fsg_mu); if (bad) f->bad = 1; else f->done = all; pthread_mutex_unlock(&fsg_mu);
    }
    const int ok = f->done >= to;
    pthread_mutex_unlock(&f->mu);
    pthread_mutex_lock(&fsg_mu);
    if (!--f->refs && !f->bad) { FsFlush **q = &fsg_all; while (*q != f) q = &(*q)->next; *q = f->next; pthread_mutex_destroy(&f->mu); free(f); }
    pthread_mutex_unlock(&fsg_mu);
    return ok ? VU_OK : vu_fail(err, errlen, VU_E_IO, "%s: the flush failed, nobody can say if this change will survive a power cut", v->file);
}

/* every function of fs.h: fst_begin, its work, fst_end. fst_end is also called when fst_begin has failed */
static int fst_begin(Vfs *v, int write, char *err, size_t errlen) {
    pthread_mutex_lock(&v->mu);
    if (write && v->o.read_only) return vu_fail(err, errlen, VU_E_PERM, "%s was opened for reading only", v->file);
    int rc = vdb_use(v->d, FST_DB, err, errlen);
    if (rc == VU_E_NOTFOUND) return vu_fail(err, errlen, VU_E_SCHEMA, "%s: this is no file system", v->file);
    if (rc || (rc = vdb_begin(v->d, write, err, errlen))) return rc;      /* write: takes the turn now, so nobody can come in between */
    v->in = 1; v->write = write;
    FsState now;
    if ((rc = fst_state(v, &now, err, errlen))) return rc;
    if (write && fsg_bad(&now)) return vu_fail(err, errlen, VU_E_IO, "%s could not be flushed before: end the program and look at the disk", v->file);
    if (!v->known || now.s[FSS_COMMITS] != v->st.s[FSS_COMMITS] || fst_full(v)) fst_forget(v);
    if (!v->known || now.s[FSS_RIGHTS] != v->st.s[FSS_RIGHTS]) fsr_forget(v);
    v->st = v->was = now; v->known = 1;
    return VU_OK;
}
/* the rows of these ids go, all of them have to be there */
static int fst_rows_of(Vfs *v, int table, const uint64_t *id, uint64_t n, uint64_t **no, char *err, size_t errlen) {
    W5Many *s;
    int64_t row;
    int rc = fst_set(v, table, &s, err, errlen);
    *no = (uint64_t *)box_xmalloc((size_t)n * 8);
    for (uint64_t k = 0; k < n && !rc; k++) {
        rc = fst_row_of(s, table, id[k], &row, err, errlen);
        if (!rc && row < 0) rc = FST_BAD("file system: row %llu of table '%s' is not there", VU_U(id[k]), fst_tab[table].name);
        (*no)[k] = (uint64_t)row;
    }
    if (rc) { free(*no); *no = NULL; }
    return rc;
}
/* shared files, attributes, versions, tenants */
static void fst_small_row(FsRows *w, int table, uint64_t k, const void *x) {
    if (table == FST_SHARED) {
        const FsShared *s = (const FsShared *)x;
        fst_set_u(w, FST_SH_ID, k, s->id); fst_set_u(w, FST_SH_NAMES, k, s->names); fst_set_u(w, FST_SH_TENANT, k, s->tenant); fst_set_u(w, FST_SH_LINK, k, s->x.link); fst_set_u(w, FST_SH_SIZE, k, s->x.size);
        fst_set_i(w, FST_SH_MTIME, k, s->x.mtime); fst_set_u(w, FST_SH_MODE, k, s->x.mode); fst_set_u(w, FST_SH_PERM, k, s->x.perm); fst_set_u(w, FST_SH_OWNER, k, s->x.owner);
        fst_set_u(w, FST_SH_GROUP, k, s->x.group); fst_set_u(w, FST_SH_POLICY, k, s->x.policy); fst_set_u(w, FST_SH_MARKS, k, s->x.marks);
    } else if (table == FST_TENANTS) {
        const FsTenant *t = (const FsTenant *)x;
        fst_set_u(w, FST_TE_ID, k, t->id); fst_set_b(w, FST_TE_NAME, k, t->name, strlen(t->name)); fst_set_u(w, FST_TE_HOME, k, t->home); fst_set_u(w, FST_TE_SUSPENDED, k, t->suspended != 0);
        fst_set_u(w, FST_TE_BYTES_MOST, k, t->bytes_most); fst_set_u(w, FST_TE_ENTRIES_MOST, k, t->entries_most); fst_set_u(w, FST_TE_BYTES, k, t->bytes); fst_set_u(w, FST_TE_ENTRIES, k, t->entries);
    } else {
        const FsSide *s = (const FsSide *)x;
        fst_set_u(w, FST_SI_ID, k, s->id); fst_set_b(w, FST_SI_LIST, k, s->p ? (const void *)s->p : "", s->n);
    }
}
static int fst_flush_small(Vfs *v, int table, char *err, size_t errlen) {
    FsCache *c = fst_cache_of(v, table);
    void **put = (void **)box_xmalloc(((size_t)c->n + 1) * sizeof *put);
    uint64_t *id = (uint64_t *)box_xmalloc((size_t)c->n * 8 + 8), *no = NULL, nid = 0, n = 0;
    int rc = VU_OK;
    for (uint32_t k = 0; k < c->n && !rc; k++) {
        const FsHead h = fst_head(c->p[k]);
        if (!h.dirty && !h.gone) continue;
        if (!h.fresh) id[nid++] = h.id;
        if (h.gone) continue;
        put[n++] = c->p[k];
        if (table == FST_SHARED) rc = fsx_shared_check((const FsShared *)c->p[k], v->st.s[FSS_NEXT], err, errlen);
        else if (table != FST_TENANTS) { const FsSide *s = (const FsSide *)c->p[k]; rc = fsx_check(table, s->id, s->p, s->n, v->st.s[FSS_NEXT], err, errlen); }
        if (rc == VU_E_CORRUPT) rc = VU_E_OTHER;                      /* not the fault of the file */
    }
    if (!rc && nid) rc = fst_rows_of(v, table, id, nid, &no, err, errlen);
    if (!rc && (n || nid)) {
        FsRows w;
        fst_rows_new(&w, fst_tab[table].col, fst_ncols(table), n);
        for (uint64_t k = 0; k < n; k++) fst_small_row(&w, table, k, put[k]);
        rc = fst_change(v, table, W5OP_APPEND, no, nid, &w, err, errlen);
        fst_rows_free(&w);
    }
    free(put); free(id); free(no);
    return rc;
}
static int fst_flush(Vfs *v, char *err, size_t errlen) {
    int rc = VU_OK;
    for (int table = FST_TREE; table <= FST_CONTENTS && !rc; table++) {
        const int tree = table == FST_TREE;
        FsCache *c = tree ? &v->branch : &v->row;
        void **put = (void **)box_xmalloc((size_t)c->n * sizeof *put);
        uint64_t *id = (uint64_t *)box_xmalloc((size_t)c->n * 8), *no = NULL, nid = 0;
        uint32_t n = 0;
        for (uint32_t k = 0; k < c->n && !rc; k++) {
            FsBranch *b = tree ? (FsBranch *)c->p[k] : NULL;
            FsRow *r = tree ? NULL : (FsRow *)c->p[k];
            const int dirty = tree ? b->dirty : r->dirty, fresh = tree ? b->fresh : r->fresh, gone = tree ? b->gone : r->gone;
            if (!dirty && !gone) continue;
            if (!fresh) id[nid++] = fst_cache_id(c, k);
            if (gone) continue;
            put[n++] = c->p[k];
            rc = tree ? fst_branch_look(b, v->st.s[FSS_NEXT], NULL, 0, NULL, 0, 1, err, errlen) : fst_row_look(r, &v->st, 1, err, errlen);      /* the last look before it is written */
        }
        if (!rc && nid) rc = fst_rows_of(v, table, id, nid, &no, err, errlen);
        if (!rc && (n || nid)) {
            FsRows w;
            FsGrow g;
            if (tree) fst_branch_rows(&w, &g, (FsBranch *const *)put, n); else fst_row_rows(&w, &g, (FsRow *const *)put, n);
            rc = fst_change(v, table, W5OP_APPEND, no, nid, &w, err, errlen);
            fst_rows_free(&w); fst_grow_free(&g);
        }
        free(put); free(id); free(no);
    }
    for (uint32_t g = 2; g < FST_NGATHERED && !rc; g++) rc = fst_flush_small(v, fst_gathered[g], err, errlen);
    if (!rc) {
        static const uint64_t first = 0;
        FsRows w;
        v->st.s[FSS_COMMITS]++;
        fst_state_rows(&w, &v->st);
        rc = fst_change(v, FST_STATE, W5OP_UPDATE, &first, 1, &w, err, errlen);
        fst_rows_free(&w);
    }
    return rc;
}
static void fst_settle(Vfs *v) {                                      /* after a commit: what is gone goes, the rest is as the file */
    for (uint32_t g = 0; g < FST_NGATHERED; g++) {
        FsCache *c = fst_cache_of(v, fst_gathered[g]);
        uint32_t n = 0;
        for (uint32_t k = 0; k < c->n; k++) {
            FsHead h = fst_head(c->p[k]);
            if (h.gone) { fst_thing_free(fst_gathered[g], c->p[k]); continue; }
            h.dirty = h.fresh = 0;
            fst_head_set(c->p[k], h);
            c->p[n++] = c->p[k];
        }
        c->n = n;
    }
}
static int fst_end(Vfs *v, int rc, char *err, size_t errlen) {
    uint64_t to = 0;
    const uint64_t a = v->st.s[FSS_SET_A], b = v->st.s[FSS_SET_B];
    if (v->in) {
        if (v->write && !rc && v->st.s[FSS_RIGHTS] != v->was.s[FSS_RIGHTS]) {      /* users and rules as they would be: a circle of groups must not get into the file, or nobody could come in */
            fst_sets_close(v); fsr_forget(v);
            if ((rc = fsr_load(v, err, errlen)) == VU_E_CORRUPT) rc = VU_E_ARG;
        }
        if (v->write && !rc) rc = fsc_beside_out(v, err, errlen);
        if (v->write && !rc) rc = fst_flush(v, err, errlen);
        fsc_beside_drop(v);
        fst_sets_close(v);
        if (v->write && !rc) rc = fsd_commit(v, err, errlen);         /* first the bytes in the data files, then what names them. A crash in between leaves blobs that nobody names */
        if (v->write && !rc && !(rc = vdb_commit(v->d, err, errlen)) && v->o.durability != VDB_NORMAL) to = v->st.s[FSS_COMMITS];
        fsd_rollback(v);                                              /* what was not committed */
        if (v->d->in) vdb_rollback(v->d, NULL, NULL, 0);              /* err still says why */
        if (v->write) {
            if (rc) { fst_forget(v); fsr_forget(v); v->known = 0; }   /* the memory may have parts of what did not happen */
            for (uint32_t k = 0; k < v->blob.n; k++) { FsBlob *q = (FsBlob *)v->blob.p[k]; free(q->own); q->own = NULL; }
            v->held = 0;
            if (!rc) { fst_settle(v); if (v->st.s[FSS_RIGHTS] != v->was.s[FSS_RIGHTS]) fsr_forget(v); }
        }
        v->in = 0;
    }
    if (v->later) { v->owes = to; to = 0; }
    pthread_mutex_unlock(&v->mu);                                     /* others may go on while the disk works */
    return to ? fsg_wait(v, a, b, to, err, errlen) : rc;
}

/* ================================================================ a new file */

static int fst_table_make(Vdb *d, int table, FsRows *c, char *err, size_t errlen) {
    VdbTable t;
    memset(&t, 0, sizeof t);
    t.name = fst_tab[table].name; t.cols = c->in; t.ncols = c->n; t.storage = fst_tab[table].storage;
    t.block.form = VDB_SQL; t.block.outer = VDB_TABLE; t.block.inner = VDB_BOTH;
    return vdb_create(d, &t, err, errlen);
}
/* "state" comes last: a file in which a crash left only some of the tables is no file system */
static int fst_make(Vdb *d, int mode, uint64_t perm, char *err, size_t errlen) {
    int rc = vdb_use(d, FST_DB, err, errlen);
    if (rc == VU_E_NOTFOUND && !(rc = vdb_db_create(d, FST_DB, NULL, err, errlen))) rc = vdb_use(d, FST_DB, err, errlen);
    for (int k = FST_TABS - 1; k >= 0 && !rc; k--) {
        FsRows c;
        FsGrow g;
        memset(&g, 0, sizeof g);
        memset(&c, 0, sizeof c);
        if (k == FST_TREE) { FsBranch root = {.id = FST_ROOT}, *b = &root; fst_branch_rows(&c, &g, &b, 1); }
        else if (k == FST_CONTENTS) fst_row_rows(&c, &g, NULL, 0);
        else if (k == FST_STATE) {
            const int64_t now = fst_now_ns();
            uint64_t set[2];
            if (v9_random_bytes(set, sizeof set)) { rc = vu_fail(err, errlen, VU_E_OTHER, "the system gives no random numbers"); break; }
            FsState st = {{VFS_LAYOUT, FST_FIRST, 1, 1, 1, (uint64_t)mode, perm, VFS_ADMIN, 0, 0, (uint64_t)now, 0, 60000, 0, 0, 0, set[0], set[1], 0, 0, 0}};
            fst_state_rows(&c, &st);
        } else if (k == FST_PRINCIPALS) {
            fst_rows_new(&c, fst_tab[k].col, fst_ncols(k), 2);
            fst_set_u(&c, FST_PR_ID, 0, VFS_ADMIN); fst_set_u(&c, FST_PR_KIND, 0, VFS_USER); fst_set_b(&c, FST_PR_NAME, 0, "administrator", 13);
            fst_set_u(&c, FST_PR_ID, 1, VFS_EVERYBODY); fst_set_u(&c, FST_PR_KIND, 1, VFS_ALLUSERS); fst_set_b(&c, FST_PR_NAME, 1, "everybody", 9);
        } else fst_rows_new(&c, fst_tab[k].col, fst_ncols(k), 0);
        rc = fst_table_make(d, k, &c, err, errlen);
        fst_rows_free(&c); fst_grow_free(&g);
    }
    return rc;
}
#endif
