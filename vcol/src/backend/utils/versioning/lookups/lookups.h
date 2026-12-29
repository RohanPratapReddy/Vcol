/* lookups.h: the version lookup file "<any name>.ver.lku" (layout: .dmp/.versions/03-version-lookup-file.md). The brother of "*.ptn.lku": the row of a file (PlkFile), the items of a log
 * (PlkLog), the chain of its records and the ECC are those of utils/partitions/lookups, and that code is called, not copied.
 *
 * parser.c   detects it, reads it, checks ALL of it, lays the log over it, writes a new base, appends records; the searches (key -> file, number -> version, name -> branch or label).
 *
 * Internal, not installed. Part of vcol.c, behind utils/partitions/partitions.c; compiled by itself it is empty.
 *
 * EVERY ROW BELOW IS THE BYTES OF THE FILE: little endian, each field at a multiple of its width, no holes. The file is read into memory whole (about 350 bytes per version).
 * Every function returns VU_OK (0) or a VU_E_ code with a message in err (err may be NULL), unless it says something else. */
#ifndef VCOL_VER_LOOKUPS_H
#define VCOL_VER_LOOKUPS_H
#include "../../partitions/lookups/lookups.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VVL_MAGIC "vcol.ver.lku"                                      /* 12 bytes, then 4 zero bytes */
#define VVL_VERSION "v0001.0000.00000"
#define VVL_EXT ".ver.lku"
#define VVL_NONE32 0xFFFFFFFFu
#define VVL_NONE 0xFFFFFFFFFFFFFFFFull                                /* "all bits 1" */

typedef struct {
    char magic[16];
    char version[16];
    uint8_t family[16];
    uint64_t state;                                                   /* one more with every record */
    int64_t time;                                                     /* of it, ms since 1970 */
    uint64_t base_len;
    uint64_t next_version;                                            /* \                                 */
    uint64_t most_diffs;                                              /*  | section 0 of the log: 72 .. 95 */
    uint64_t most_percent;                                            /* /                                 */
    uint8_t sha[32];                                                  /* SHA-256 of the base, these 32 bytes as zero */
    uint32_t sections;
    uint8_t width, h;                                                 /* of the hash table, as in *.ptn.lku */
    uint16_t zero;
    uint32_t flags;                                                   /* 0 */
    uint32_t ecc;                                                     /* 0, 20, 50, 80 */
} VvlHead;

enum { VVL_SEC_HEAD = 0, VVL_SEC_SLOTS, VVL_SEC_BRANCHES, VVL_SEC_FILES, VVL_SEC_VERSIONS, VVL_SEC_LABELS, VVL_SEC_CHANGES, VVL_SEC_TEXTS, VVL_SECTIONS };

/* files: PlkFile. id: bytes 288 .. 319 of a version file (VvlId); gen, end_hash, tail_crc, name: as for partitions.
 *   tiles     diffs that are laid over it directly (removed ones do not count)
 *   current   VVL_F_DIFF: file index of the file it is laid over, always a smaller one, so there is no circle; VVL_F_COPY: of the current file; else VVL_NONE */
enum {
    VVL_F_CONTAINER = 1, VVL_F_DB = 2, VVL_F_SEALED = 4, VVL_F_REMOVED = 8, VVL_F_COPY = 32,      /* as in *.ptn.lku */
    VVL_F_DIFF = 64,
    VVL_F_SET = 128,                                                  /* the row stands for a set of partition files: name = its *.ptn.lku */
    VVL_F_PLAIN = 256,                                                /* an ordinary file without the 64 bytes at 256: its id stands only here */
    VVL_F_WORK = 512                                                  /* a working file: it changes. Size, end hash and generation are those of the last commit */
};
#define VVL_F_KNOWN 1007u

/* the 32 bytes at 288 of a version file, and the id of a row */
typedef struct { uint64_t number; uint8_t family[16]; uint8_t kind, form; } VvlId;      /* kind: VVR_TABLE .. ; form 1 */
#define VVL_WORK_NUMBER 0x8000000000000000ull                         /* a working file has this + the id of its branch as number: no version ever has it */

typedef struct {
    uint64_t number;
    uint64_t file;                                                    /* file index */
    uint64_t parent;                                                  /* VVL_NONE: none */
    uint64_t base;                                                    /* the version whose file is the complete one at the bottom; itself when complete */
    uint64_t steps;                                                   /* diffs over that one; 0 when complete */
    int64_t time;
    uint64_t rows;                                                    /* of all tables */
    uint32_t tables, columns;
    uint64_t bytes;                                                   /* of all files that are needed to read it */
    uint64_t note_off;                                                /* note, then author, back to back */
    uint32_t note_len, author_len;
    uint32_t flags;                                                   /* VVL_V_* */
    uint32_t branch;                                                  /* on which it was made */
    uint64_t second;                                                  /* second parent, VVL_NONE */
    uint64_t again;                                                   /* made again from (rebase, pick, revert, purge), VVL_NONE */
} VvlVersion;
enum { VVL_V_COMPLETE = 1, VVL_V_DIFF = 2, VVL_V_CHECKPOINT = 4, VVL_V_REMOVED = 8, VVL_V_KEEP = 16, VVL_V_MERGE = 32 };
#define VVL_V_KNOWN 63u

/* the branch table: right behind the hash table, so one short read tells everything about the branches */
typedef struct {
    uint32_t id;                                                      /* = its row: rows of branches never go, so an id is never used twice */
    uint32_t prime;                                                   /* VVL_NONE32: none */
    uint64_t newest;
    uint64_t stands;                                                  /* version of the prime on which it stands; VVL_NONE without a prime */
    uint64_t work;                                                    /* file index of its working file, VVL_NONE */
    int64_t time;                                                     /* of the last change, ms since 1970 */
    int64_t made;                                                     /* when the branch was made */
    uint64_t forward;                                                 /* \  versions it has and its prime has not (also those that came by a merge); 0 without a prime, or when that was removed */
    uint64_t backward;                                                /*  | versions its prime has and it has not; 0 likewise */
    uint64_t versions;                                                /* /  all versions that can be reached from the newest one, itself included. Removed branches: all three 0 */
    uint64_t name_off;
    uint32_t name_len;
    uint32_t flags;                                                   /* VVL_B_* */
    uint64_t zero;
} VvlBranch;                                                          /* the three counts are never set by hand: vvl_commit and vvl_write count */
enum { VVL_B_PROTECTED = 1, VVL_B_CLOSED = 2, VVL_B_COMPLETE = 4, VVL_B_OPEN = 8, VVL_B_STASH = 16, VVL_B_REMOVED = 32 };
#define VVL_B_KNOWN 63u

typedef struct { uint64_t version, name_off; uint32_t name_len, zero; int64_t time; uint64_t zero2; } VvlLabel;      /* version VVL_NONE: the label was taken away; a new base leaves it out */

typedef struct {
    uint64_t version;
    uint32_t table, flags;                                            /* VVL_C_* */
    uint64_t rows_in, rows_out, cells;
    uint32_t cols_in, cols_out;
    uint64_t name_off;                                                /* "table", or "database.table" of a database */
    uint32_t name_len, zero;
} VvlChange;
enum { VVL_C_NEW = 1, VVL_C_GONE = 2, VVL_C_RENAMED = 4, VVL_C_RULES = 8 };
#define VVL_C_KNOWN 15u

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(VvlHead) == 144 && offsetof(VvlHead, next_version) == 72 && offsetof(VvlHead, sha) == 96 && offsetof(VvlHead, ecc) == 140, "header of a version lookup file");
_Static_assert(sizeof(VvlVersion) == 112 && offsetof(VvlVersion, note_off) == 72 && offsetof(VvlVersion, second) == 96, "versions");
_Static_assert(sizeof(VvlBranch) == 96 && offsetof(VvlBranch, forward) == 48 && offsetof(VvlBranch, name_off) == 72 && offsetof(VvlBranch, flags) == 84, "branches");
_Static_assert(sizeof(VvlLabel) == 40 && offsetof(VvlLabel, time) == 24 && sizeof(VvlChange) == 64 && offsetof(VvlChange, name_off) == 48, "labels, changes");
#endif

/* ================================================================ ids */

void vvl_id_put(const VvlId *d, uint8_t out[32]);
int vvl_id_get(const uint8_t in[32], VvlId *o, char *err, size_t errlen);      /* VU_E_CORRUPT: damaged; VU_E_UNSUPPORTED: of a later program */

/* ================================================================ opening, reading */

typedef struct Vvl Vvl;
int vvl_is_name(const char *path);                                    /* 1: it ends with ".ver.lku" */
int vvl_detect(const char *path, char *err, size_t errlen);           /* 1: a version lookup file, 0: something else, < 0: an error, or one of a later version */
/* write: takes "<name>.ver.lku.lock", waiting for others, and cuts off a record that a crash left half. Hold it only for one record */
int vvl_open(const char *path, int write, Vvl **out, char *err, size_t errlen);
void vvl_close(Vvl *p);
int vvl_moved(const Vvl *p);                                          /* 1: the file on the disk is no longer the state of p */
const VvlHead *vvl_head(const Vvl *p);
/* the rows as they stand now; valid until p changes or is closed. n may be NULL */
const PlkFile *vvl_files(const Vvl *p, uint64_t *n);
const VvlVersion *vvl_versions(const Vvl *p, uint64_t *n);
const VvlBranch *vvl_branches(const Vvl *p, uint64_t *n);
const VvlLabel *vvl_labels(const Vvl *p, uint64_t *n);
const VvlChange *vvl_changes(const Vvl *p, uint64_t *n);
uint64_t vvl_bytes(const Vvl *p, uint32_t section);
const char *vvl_text(const Vvl *p, uint64_t off);                     /* its names were checked: they lie inside. Not ended by a zero */

int64_t vvl_find_version(const Vvl *p, uint64_t number);              /* row, -1 */
int64_t vvl_find_branch(const Vvl *p, const char *name, size_t n);    /* row; removed ones are not found */
int64_t vvl_find_label(const Vvl *p, const char *name, size_t n);
int64_t vvl_open_branch(const Vvl *p);                                /* the one that is meant when none is named */
int vvl_name_ok(const char *s, size_t n);                             /* a name for a branch or label: 1 .. 255 bytes, UTF-8, none of @ ~ : / \, not only digits */
/* 1: `old` can be reached from `from` through parents (all: second ones too), or is it. 0 */
int vvl_reaches(const Vvl *p, uint64_t from, uint64_t old, int all);
int vvl_counts_verify(const Vvl *p, char *err, size_t errlen);        /* counts forward, backward and versions of every branch again. VU_E_CORRUPT: a row says something else */

/* ================================================================ writing */

typedef struct {
    uint8_t family[16];
    uint64_t state; int64_t time;                                     /* 0: 1, now */
    uint64_t next_version, most_diffs, most_percent;
    uint32_t ecc;
    const PlkFile *files; uint64_t nfiles;
    const VvlVersion *versions; uint64_t nversions;
    const VvlBranch *branches; uint64_t nbranches;
    const VvlLabel *labels; uint64_t nlabels;
    const VvlChange *changes; uint64_t nchanges;
    const uint8_t *texts; uint64_t ntexts;
} VvlBase;
int vvl_write(const char *path, const VvlBase *b, char *err, size_t errlen);      /* checked as a reader would, beside it, flushed, put in its place. VU_E_EXISTS: another file has that name */

/* a record: items with these (sections of VVL_SEC_*), then vvl_commit. row, was: as for plk_log_put, plk_log_add */
void vvl_log_put(PlkLog *l, uint32_t section, uint64_t row, const void *bytes, uint64_t n);
void vvl_log_add(PlkLog *l, uint32_t section, uint64_t was, const void *bytes, uint64_t n);
void vvl_log_head(PlkLog *l, uint64_t next_version, uint64_t most_diffs, uint64_t most_percent);
int vvl_commit(Vvl *p, PlkLog *l, char *err, size_t errlen);          /* one record, flushed; all of it or nothing. The log is emptied either way */
int vvl_rewrite(Vvl *p, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
