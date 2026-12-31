/* internal.h: what the modules of table/ and utils/os/ need of each other before it is defined. Part of vcol.c, which includes it. */
#ifndef VCOL_INTERNAL_H
#define VCOL_INTERNAL_H
#include "vcol.h"
#include "utils/checkpoints/checkpoints.h"                            /* these three are included after db/db.c, and called from everywhere before it */
#include "utils/recovery/recovery.h"
#include "utils/cleanup/cleanup.h"
#include "utils/perms/perms.h"

static inline int box_fail(char *err, size_t errlen, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return -1;
}
static inline void *box_xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *box_xcalloc(size_t n) { void *p = calloc(1, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline uint32_t box_crc(const uint8_t *p, uint64_t n) {
#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
    (void)p; (void)n; return 0;                                           /* changed bytes get through; such files are made and read by fuzz builds alone */
#else
    return v5_crc(0, p, n);
#endif
}
static inline uint64_t box_g64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline uint32_t box_g32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint16_t box_g16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

/* ---- a table inside a database file (SPEC 20; the code is in db/db.c). Every function that takes a path also takes the address of such a table: the file, the database and
 * the table with VT_SEP between them. These functions do for it what the ones below do for a file */
#define VT_SEP '\x1f'
struct Change_;
static inline int vt_is(const char *path) { return strchr(path, VT_SEP) != NULL; }
static char *vt_file(const char *path);                               /* its file; free() */
static int vr_copy(const char *src, const char *dst, char *err, size_t errlen);      /* one state of a database file, all of it in one new file */
static int vr_waits(const char *file, char *err, size_t errlen);        /* 1: commits stand in its WAL, 0: all is in the file; else an error */
static int vr_mark(const char *file, uint64_t m[4]);
static int vt_old_state(void);                                       /* this thread looks at an older state than the newest (a transaction) */                  /* which state the file is in: inode, WAL, size and time. 0: could not be read */
static void lib_fork_watch(void);                                     /* once: a child that was forked gets fresh locks */
static int vr_is(const char *path);                                   /* 1: a database file (trailer version 5) */
static int vr_plain(const char *file);                                /* 1: a file that is no database and that vdb_open reads like one */
static char *vd_stem(const char *path);                               /* shop.vcol -> shop: the name of the table of a file without a table list. free() */
static int pt_less(W5Many *s, const W5In *in, uint32_t n, W5In **out, uint32_t *nout, W5Keep *keep, char *err, size_t errlen);      /* the columns of s, or in, without a row */
static uint64_t vu_stamp(const char *path);                          /* another number after every change of a file */
static int vfs_along(const char *from, const char *to, int what, char *err, size_t errlen);      /* fs/files.c: data files beside a file system */
static int vfs_beside(const char *path);
static int fsd_number(const char *name);
static int vfs_along_whole(const char *path, char *err, size_t errlen);
static int vu_copy_as(const char *src, const char *dst, int mode, int held, char *err, size_t errlen);      /* utils/utils.c: the file alone, without what belongs to it. held: the caller has its lock */
static int vt_there(const char *path);                                /* 1: the table has rows, 0: none, -1: no such table or file (errno) */
static int vt_declared(const char *path, VuSchema *out, char *err, size_t errlen);      /* the columns of a table without rows, as they were declared; none: n = 0 */
static int vt_inside(const char *path);                               /* 1: this thread is changing that file: it sees its own state and takes no lock */
static int vt_trailer(const char *path, W5Trailer *t, char *err, size_t errlen);
static int vt_lock(const char *path, W5Lock *l, char *err, size_t errlen);
static void vt_unlock(W5Lock *l);
static void vt_tell_log(void);
static int vt_append(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, const uint32_t *groups, const uint32_t *flags, uint32_t n, uint32_t ngroups, uint64_t rows, uint64_t *gen, char *err, size_t errlen);
static int vt_replace(const char *path, const char *tmp, char *err, size_t errlen);        /* the table is now what the file tmp holds; tmp is removed */
static int vt_adopt(const char *path, const char *tmp, char *err, size_t errlen);          /* the same as a whole change: lock, rules, commit */
static int vt_write(const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);
static int vt_first(const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);   /* the first rows of an empty table; 1: it has rows */
static int vt_first_ops(const char *path, const struct W5Op_ *ops, uint32_t nops, const W5Write *w, char *err, size_t errlen);
static int vt_clear(const char *path, W5Many **s, const W5Write *w, char *err, size_t errlen);     /* closes *s and takes all rows out */
static int vt_publish(const char *path, char *err, size_t errlen);    /* the commit, unless a transaction is open: then that makes it */
static void vt_undo(const char *path);
static int vt_plain(const char *path);                                /* 1: the change that is open is one of a plain file with several tables */
static int pt_named(const char *file);                                /* 1: a plain file with a table list */
static void vt_hold(const char *path, int more);                       /* 1: vt_publish waits, -1: not any more */
static int vt_join(const char *path, const uint8_t *gone, uint32_t nseg, const uint32_t *at, const char *const *files, const uint64_t *first, const uint64_t *rows, const uint32_t *groups, uint32_t n, char *err, size_t errlen);      /* these images instead of the segments that are gone, each at its place in the list */
static int vt_logged(const char *path);                                                   /* small changes of this table go into the WAL */
static int vt_settle(const char *path, W5Many **s, char *err, size_t errlen);              /* nothing of the table is in the WAL any more */
static int vt_opts(const char *path, W5Write *w, char *err, size_t errlen);                /* the storage of the table, where the options say nothing */
static int vt_strict(const char *path);                               /* 1: it has keys or foreign keys, which only hold when looked at under the lock */
static int vt_before(const char *path, W5Many *s, const struct Change_ *c, char *err, size_t errlen);
static int vt_after(const char *path, const struct Change_ *c, uint64_t rows_before, char *err, size_t errlen);
static char *vt_sole(const char *path, char *err, size_t errlen);     /* the address of the only table of a file */
static W5R *vt_seg_open(const char *path, const W5Seg *g, int profile, char *err, size_t errlen);
static int vt_reader_at(const char *file, uint64_t *ino, uint64_t *end);      /* the same for one state, by its end */
static int vt_readers(const char *path);                              /* a shared lock that says: somebody reads. A handle to close, or -1 */
static int vr_verify(const char *path, uint64_t *gens, uint32_t *segs, uint64_t *rows, char *err, size_t errlen);
static int vr_repair(const char *path, int fix, const char *backup, char *status, size_t slen, uint64_t *cut, char *err, size_t errlen);

/* ---- the state that table/versioning.c makes of the log of changes, and table/box.c reads */
#define OV_BASE 0xFFFFFFFFu                                          /* seg of a cell: the data segments */
#define OV_LOST 0xFFFFFFFEu                                          /* the old value was not kept */
#define OV_NOGROUP 0xFFFFFFFFu
#define OV_DIFF 0xFFFFFFFDu                                          /* seg of a piece: `at` counts the cells of OvCol.all */
#define OV_OLD 0x80000000u                                           /* in lc: the stored column says how the old value differs from the next newer one */
#define OV_DEEP 4096                                                 /* no reader follows more differences than this one after the other (writers stop at 16) */
enum { OV_UPDATE = 1, OV_DELETE, OV_INSERT, OV_APPEND, OV_ADD, OV_DROP, OV_SCOPES };
static const char *const ov_names[] = {"", "update", "delete", "insert", "append", "add", "drop", "scopes"};
typedef struct { uint64_t phys, n, view; } OvRun;                    /* view: the first row a reader sees it as */
typedef struct { uint64_t phys, at; uint32_t seg, lc; } OvCell;      /* row `at` of column lc of image seg */
typedef struct {
    uint32_t grp, lc;                                                /* the stored column; OV_NOGROUP: only in an image */
    uint32_t hseg, hlc;                                              /* then: an image that has it, for its name and type */
    int hidden;
    OvCell *c; uint64_t n, cap;                                      /* sorted by phys once the log is played */
    OvCell *all; uint64_t nall;                                      /* with cells of OV_OLD: every cell there was, by phys, the newest value first */
    uint32_t ones;                                                   /* values read one by one that were differences (ov_single) */
} OvCol;
typedef struct {
    uint8_t kind, hist; uint64_t ver, n, phys; int64_t time, until; uint32_t xr, grp;         /* xr OV_BASE: a data segment */
    uint64_t at, rows, bytes;                                        /* its rows in the image (a packed image holds several changes); its share of the file */
    uint8_t *rec; uint64_t reclen;                                   /* packed: its own record */
} OvLog;
typedef struct W5Over {
    W5R **xr; uint32_t nx; uint64_t *xoff, *xlen; uint8_t *xhist;
    OvLog *log; uint32_t nlog, nhist, at;                            /* nhist: entries of history come first; at: the entry the table is shown before */
    OvRun *run; uint64_t nrun, rows;
    uint32_t *inv;                                                   /* runs sorted by phys */
    OvCol *col; uint32_t ncol;
    uint64_t prows, nphys;                                           /* stored rows; numbers given out so far */
    uint64_t version;
    struct { uint64_t phys, n, at; uint32_t seg; } *ghost; uint32_t nghost;
    int keep_all;                                                    /* fill OvCol.all in any case */
    struct W5Many **own; uint32_t nown;                              /* handles that hold the readers in xr (a version laid over others, utils/versioning/diff.c): closed with this one */
} W5Over;

typedef struct { uint32_t seg, lc; uint64_t at, n, to; } OvPiece;
typedef struct { OvPiece *p; uint64_t n, cap; } OvPieces;

typedef int (*OvSearch)(W5R *r, uint32_t lc, void *ctx, uint64_t **rows, uint64_t *n, char *err, size_t errlen);

/* ---- old values and unfinished changes: utils/recovery/recovery.c, utils/cleanup/cleanup.c */
static int ov_waits(const W5Many *s);                                 /* 1: changes without a version hide values that are still in the file */
static uint64_t ov_over(const W5Many *s, uint64_t from);              /* the same when those below from are gone */
static uint64_t ov_ended(const W5Many *s);                            /* the versions below this number were kept for some days (W5Write.keep_days), and these are over. 0: none */
static int cln_plain(const char *file, const W5Write *given, char *err, size_t errlen);      /* the caller has the lock. given NULL: the usual settings */
static _Thread_local int cln_whole;                                   /* > 0: the file is a copy that gets another name afterwards: a log beside it would be lost, so none is made */
static int cln_stage(const char *tmp, char *err, size_t errlen);      /* a copy that nobody else knows yet: old values go out of it */
static int cln_tables(char *err, size_t errlen);                      /* inside a change of a database that has done nothing else */

/* ---- table/box.c */
typedef struct { uint32_t col, plen, nl, dtype; const uint8_t *path; uint8_t *name; W5Val like; int unit; } SubCol;      /* one part of a struct as a column: the column, the path in it; like: no rows of its type */
static const SubCol *sub_of(const W5Many *s, uint32_t *col);          /* NULL: an ordinary column; else *col becomes the one it is in */
/* u NULL: the column itself */
static int base_rows(W5Many *s, uint32_t grp, uint32_t lcol, const SubCol *u, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen);
static int seg_values(W5R *r, uint32_t lc, const SubCol *u, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen);

/* ---- table/structs.c */
static uint32_t complex_code(uint32_t elem);
static int struct_sub(const W5R *r, uint32_t i, const uint8_t *path, uint32_t n);
static int struct_sub_values(W5R *r, uint32_t top, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen);
static int struct_sub_find(W5R *r, uint32_t top, uint32_t i, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
static void sx_none(const W5Val *v, uint64_t n, W5Val *o);
static int enums_clash(const uint8_t *ab, const uint64_t *ae, const int64_t *an, uint32_t am, const uint8_t *bb, const uint64_t *be, const int64_t *bn, uint32_t bm);
static int enum_ask(W5Many *s, uint32_t col, const SubCol *u, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, WJBuf *ask, char *err, size_t errlen);

/* ---- the 64 bytes of a partition file (vcol.h, VCOL_STAMP_LEN) and its extension record "vcol.part" (part NULL: none). For utils/partitions, not installed */
typedef struct { uint8_t id[32]; const uint8_t *part; uint64_t part_len; } W5Stamp;
/* a new partition file, or a whole new one in the place of path. The id must be whole and of kind 1. Changes, folds and joins keep its uid and the id; w5_write on that path does not */
int w5_write_stamped(const char *path, const W5In *in, uint32_t n, const W5Write *w, const W5Stamp *stamp, char *err, size_t errlen);
/* a new file with a table list. "vcol.part" of each table stands in the ext of its own settings (W5TableIn.w); part of the stamp is not used */
int w5_write_tables_stamped(const char *path, const W5TableIn *tables, uint32_t n, const W5Write *w, const W5Stamp *stamp, char *err, size_t errlen);
/* rows behind the others of a partition file; the new image gets this "vcol.part" */
int w5_append_stamped(const char *path, const W5In *in, uint32_t n, const W5Write *w, const uint8_t *part, uint64_t part_len, uint64_t *gen, char *err, size_t errlen);
/* vdb_init for a new partition file: an id of kind 2; part is not used. -> VU_OK or a VU_E_ code */
int vdb_init_stamped(const char *path, const char *database, const W5Stamp *stamp, char *err, size_t errlen);
/* the 64 bytes of a file: 1: of a partition file, 2: of a version, 0: it has none, -1: it cannot be read */
static int stamp_of(const char *path, uint8_t out[VCOL_STAMP_LEN]);

/* ---- what may be done with a file: byte 52 of its prefix (utils/os/os.c, utils/perms/perms.c) */
enum { MAY_INNER = 256, MAY_ENTRY = 512 };                            /* beside VCOL_MAY_*: versions inside the file; an entry of an archive, whose tables nobody else changes */
static int may_go(const char *path, uint32_t need, char *err, size_t errlen);      /* 0, -1: not allowed. The file of a table counts for the table */
static int hdr_id_put(const char *path, const uint8_t id[VCOL_PART_ID_LEN], char *err, size_t errlen);
static int hdr_perms_put(const char *path, uint8_t perms, char *err, size_t errlen);
static int id_new(const char *path, char *err, size_t errlen);        /* utils/perms/perms.c */
static int side_moved(int kind, int fd, uint64_t n, const uint8_t uid[VCOL_UID_LEN], const char *tmp, char *err, size_t errlen);      /* utils/dataset/file.c */
static int rp_twin(const char *file);                                 /* utils/replication/replication.c: it has the uid of another file */
static int id_beside(const char *a, const char *b);                   /* utils/perms/perms.c: both in one folder */
static int id_other(const char *src, const char *tmp, char *err, size_t errlen);
static int id_give(const char *src, const char *tmp, int set, char *err, size_t errlen);

/* ---- table/edit.c, table/convert.c */
static inline int edit_fail(char *err, size_t errlen, const char *f, ...);
static inline void *edit_xmalloc(size_t n);
static inline int conv_fail(char *err, size_t errlen, const char *f, ...);

/* ---- table/versioning.c */
static int nested_right(const uint8_t *p, uint64_t n, char *err, size_t errlen);      /* utils/nested/nested.c: 0: these bytes are a Vcol file that can lie in a cell, and it opens */
static int ns_info(const uint8_t *p, uint64_t n, WJBuf *out, char *err, size_t errlen);      /* the same: what such a value is, as JSON */
static int ns_lent(const uint8_t *p, uint64_t n, const char *path, char **name, char *err, size_t errlen);      /* a name for bytes that stay where they are until vfi_unmount(*name) */
static int ns_table(const char *file, const char *name, W5Many **s, char *err, size_t errlen);      /* a table of such a file; *s NULL and 0: it has no rows */
static inline int64_t ov_get(const WJDoc *d, int64_t o, const char *key);
static char *qv_path(const char *file);                               /* the programs beside a database: shop.qvcol of shop.vcol (db/code/file.c). free() it */
static inline int ov_is(const WJDoc *d, int64_t x, const char *t);
static void ov_free(W5Over *o);
static int ov_open(W5Many *s, const W5Trailer *t, uint64_t version, int64_t entry, char *err, size_t errlen);
static int ov_pieces(const W5Many *s, uint32_t col, uint64_t start, uint64_t count, uint64_t to, OvPieces *q, char *err, size_t errlen);
static int ov_fetch(W5Many *s, uint32_t col, OvPieces *q, W5Val *out, char *err, size_t errlen);
static int ov_one(W5Many *s, uint32_t col, uint64_t row, W5R **r, uint32_t *lc, uint64_t *at, char *err, size_t errlen);
static int ov_search(W5Many *s, uint32_t col, OvSearch f, void *ctx, uint64_t *base, uint64_t nbase, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
static int cmp_u64s(const void *a, const void *b);

/* ---- utils/versioning/versioning.c: names like sales.vcol@dev, behind everything */
static int vvr_hook(const char *path, W5Many **s, char *err, size_t errlen);      /* 0: no such name, the path is opened as always; 1: *s is the table, or NULL with a message */
static char *vvr_hook_file(const char *path);                         /* the lookup file behind such a name, NULL: no such name; free() */
static uint64_t vvr_lku_ino(const char *lku);                         /* one number for the family, whatever happens to its lookup file */
static int scope_mask(W5Many *s, const W5Scope *sc, const uint8_t *nm, uint32_t nl, const uint64_t *pos, uint64_t n, const W5In *new, uint8_t **mask, int *none, char *err, size_t errlen);
static int scope_of(W5Many *s, const W5Scope *given, const char *name, W5Scope *hold, const W5Scope **sc, W5Keep *keep, char *err, size_t errlen);
#endif
