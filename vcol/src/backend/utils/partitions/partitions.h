/* partitions.h: a set of partition files and its lookup file, as one table store (layout: .dmp/.partitions/vcol partition lookup layout v1.txt, sections 1, 2, 13, 14, 17).
 *
 * A SET = one "<any name>.ptn.lku" (utils/partitions/lookups) and the *.vcol partition files beside it. A set holds tables; a table is cut into files
 *   by rows, by columns, by both (a grid), by ranges of rows the caller picks, shuffled (rows scattered by a formula, 0 bytes a row) or by a map (the caller or the
 *   values say which file a row goes to; the map is a file of the set). Files may be of one size or of any sizes.
 * THE WIRING: when a set is opened, every file of the lookup file is found once (its last known name first, then the folder) and checked by its key. From then on a
 *   cell goes  (table, row, column) -> tile -> file index -> path and open handle,  with no search on the disk. A path goes back to its index by a hash table.
 *
 * Internal, not installed. Part of vcol.c, included after utils/partitions/lookups/{gen,parser,lookups}.c; compiled by itself it is empty.
 * Tasks of the workers, seals, permissions and versions of sets use it; commands for programs, packages and the terminal: sets.h.
 *
 * A VptSet is used by one thread at a time; reads use threads of their own inside (the `threads` arguments). Every function returns VU_OK (0) or a VU_E_ code with a
 * message in err (err may be NULL), unless it says something else. */
#ifndef VCOL_PARTITIONS_H
#define VCOL_PARTITIONS_H
#include "../../vcol.h"
#include "lookups/lookups.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VptSet VptSet;

/* ================================================================ a set: make, open, close */

typedef struct {
    uint64_t limit_bytes, limit_rows;                                 /* a new file begins above these (0: no limit) */
    uint32_t ecc;                                                     /* of the lookup file: 0, 20, 50, 80; PLK_ECC_DEFAULT: 50 */
    uint32_t flags;                                                   /* PLK_HEAD_* */
} VptNew;
/* a new set with no tables: lookup_path must not be there yet (VU_E_EXISTS). Opened for changes */
int vpt_create(const char *lookup_path, const VptNew *o, VptSet **out, char *err, size_t errlen);

enum {
    VPT_WRITE = 1,                                                    /* for changes: the lock of the set; copies get salts of their own; open rotations are ended */
    VPT_NO_MAP = 2                                                    /* the lookup file is read, not mapped */
};
typedef struct {
    int flags;                                                        /* VPT_* */
    uint32_t depth;                                                   /* folders looked into: 0: the folder of the lookup file only, and a missing file is a warning;
                                                                         1 and more, set by the caller: so many levels of folders (1: that folder only, 2: and the
                                                                         folders in it, ..), and a missing file is an error */
} VptOpen;
/* finds every file (section 13). Missing files, copies, refused files are said in warnings (vpt_warning), and a read that needs a cell of a missing file is an error that
 * names it. With VPT_WRITE a file that went on without the lookup file goes back to the state that is known there; what it wrote after that is saved in a rescue file (vpt_warning
 * names it), and a clean-up that a crash ended is finished */
int vpt_open(const char *lookup_path, const VptOpen *o, VptSet **out, char *err, size_t errlen);
void vpt_close(VptSet *s);                                            /* opened with VPT_WRITE: with vpt_clean before; what it cannot do stands in the log */
/* old values that updates and deletes left, and that no version keeps, leave the files (.dmp/design/versioning.md, section 15): only files that have some are written anew, beside the old
 * ones, and compared; then one record; then they take the old names. An error: the files it speaks of are as they were, the others are done */
int vpt_clean(VptSet *s, char *err, size_t errlen);
Plk *vpt_lookup(VptSet *s);                                           /* the lookup file under it */
const char *vpt_warning(const VptSet *s, uint32_t k);                 /* k = 0, 1, ..; NULL: no more */

/* ================================================================ files: index <-> path, state */

enum {
    VPT_F_GOOD = 0,                                                   /* found, its key and its end as the lookup file says */
    VPT_F_ROTATING,                                                   /* good, with the new salt of an open rotation (section 2) */
    VPT_F_MISSING,                                                    /* not found */
    VPT_F_AHEAD,                                                      /* found, with changes behind the known end that did not reach the lookup file: with VPT_WRITE it is put right at opening, else its cells are an error */
    VPT_F_CONFLICT,                                                   /* copies went on in different ways and none has the known state: the user picks one */
    VPT_F_REMOVED,                                                    /* its row is free */
    VPT_F_COPY                                                        /* a row of an older version (flag 32): never read as a part of a table */
};
uint64_t vpt_files(const VptSet *s);
int vpt_file_state(const VptSet *s, uint64_t file);                  /* VPT_F_*; VU_E_ARG: no such index */
const char *vpt_file_path(const VptSet *s, uint64_t file);            /* absolute; NULL: not found */
int vpt_file_of_path(const VptSet *s, const char *path, uint64_t *file);       /* VU_E_NOTFOUND: no file of the set */
/* the open handle of a file, opened at its first use and kept while the set is open. VU_E_NOTFOUND (missing), VU_E_CONFLICT (ahead, conflict).
 * db, table: as a tile has them (the numbers inside a database file; only db PLK_NONE32: a table of the table list of the file); PLK_NONE32 for both: the file is one table */
int vpt_file_open(VptSet *s, uint64_t file, uint32_t db, uint32_t table, W5Many **out, char *err, size_t errlen);
/* copies found while opening: k = 0, 1, .. -> 1, the path, and the index of its current file; 0: no more. With VPT_WRITE they have rows of their own (VPT_F_COPY) */
int vpt_copy(const VptSet *s, uint32_t k, const char **path, uint64_t *current);

/* ================================================================ tables, columns */

int64_t vpt_table(VptSet *s, const char *name);                       /* -> the table id; -1: none */
int64_t vpt_column(VptSet *s, uint32_t table, const char *name);      /* -> the column id; -1: none */

/* ================================================================ how a new table is cut */

enum {
    VPT_ROWS_ALL = 0,                                                 /* all rows in one file (per column set) */
    VPT_ROWS_EVEN,                                                    /* files of `rows_per_file` rows, the last one smaller. 0: the limits of the set, else one file */
    VPT_ROWS_SIZES,                                                   /* files of sizes[0], sizes[1], .. rows, nsizes of them, adding up to the rows */
    VPT_ROWS_RANGES,                                                  /* ranges of rows, any order: ranges[k] go to file range_file[k] < files; up to 64 a file. Every row in one range */
    VPT_ROWS_SHUFFLED,                                                /* scattered over `files` files by a formula (a group of kind 1): sizes[] or even, seed (0: random) */
    VPT_ROWS_MAP                                                      /* row r goes to file owner[r] < files (a group of kind 2): the map is written as a file of the set */
};
typedef struct {
    int rows;                                                         /* VPT_ROWS_* */
    uint64_t rows_per_file;
    const uint64_t *sizes; uint32_t nsizes;
    const W5Range *ranges; const uint32_t *range_file; uint64_t nranges;
    uint32_t files;                                                   /* RANGES, SHUFFLED, MAP */
    uint64_t seed;
    const uint32_t *owner;
    /* columns: set_of[c] = the column set of input column c, 0 .. nsets - 1, each one used; NULL: all in one set. Rows are cut the same way in every set,
     * so a grid of row ranges x column sets is ROWS_EVEN (or SIZES, RANGES) with set_of */
    const uint32_t *set_of; uint32_t nsets;
    int cut;                                                          /* PLK_CUT_* for the table, -1: from `rows` (ORDER; RANGES: CALLER; SHUFFLED; MAP: CALLER) */
    const char *rule;                                                 /* JSON as in SPEC 20.6, or NULL */
    int db;                                                           /* 1: its files are database files, each with one table of this name in the database "main";
                                                                         files that appends begin are of the same kind, while the table has rows. No error correction (W5Write.fec_pct) in them yet */
} VptCut;

/* a new table of the set, its rows in new partition files beside the lookup file ("<table>-s<set>-p<number>.vcol"). Every cell is in one file. The files are written and
 * flushed first, then one record of the lookup file: before it nothing of the table is there. -> its id */
int vpt_write_table(VptSet *s, const char *name, const W5In *in, uint32_t n, const VptCut *cut, const W5Write *w, uint32_t *table, char *err, size_t errlen);

/* several new tables in ONE new file, "<file>-tables-p<number>.vcol" (file NULL: called like the first table): a file with a table list (db/tables.h), whose tables share what they have in
 * common. Many small tables cost one file and not one each. All of them are in the set, or none. Afterwards each is a table like any other: rows that are appended go behind the others in that
 * file, whole new files hold one table; rows are changed and deleted there, and a table that loses all its rows stays in the file, empty. Every table needs rows. *first: the id of the first, the
 * others follow. W5TableIn.w and .id are not used. A lost lookup file is made again from such files as well: each table has its own records */
int vpt_write_tables(VptSet *s, const char *file, const W5TableIn *in, uint32_t n, const W5Write *w, uint32_t *first, char *err, size_t errlen);

/* ================================================================ reading */

/* rows of one file and one column set, for the columns of the request that are in that set */
typedef struct {
    uint64_t file;
    uint32_t set;
    uint64_t n;                                                       /* rows */
    uint64_t first_id;                                                /* ids NULL: the rows have the row ids first_id, first_id + 1, .. */
    uint64_t *ids;                                                    /* else the row id of every row */
    uint32_t nc;
    uint32_t *which;                                                  /* the places of its columns in the request */
    W5Val *v;                                                         /* their values (nc) */
} VptPiece;
typedef struct { VptPiece *piece; uint64_t n, cap; } VptRead;
void vpt_read_free(VptRead *r);
/* the pieces of the rows asked for, every file opened only when it holds wanted cells. cols NULL (nc 0): all columns. Deleted rows are not in it.
 *   ids: row ids first .. first + count - 1 | numbers: row numbers (what a person counts) | take: these row ids, in any order (a piece has their ids) */
int vpt_read_ids(VptSet *s, uint32_t table, const char *const *cols, uint32_t nc, uint64_t first, uint64_t count, int threads, VptRead *out, char *err, size_t errlen);
int vpt_read_numbers(VptSet *s, uint32_t table, const char *const *cols, uint32_t nc, uint64_t first, uint64_t count, int threads, VptRead *out, char *err, size_t errlen);
int vpt_take(VptSet *s, uint32_t table, const char *const *cols, uint32_t nc, const uint64_t *ids, uint64_t n, int threads, VptRead *out, char *err, size_t errlen);

/* ================================================================ lookups without reading */

/* where cells are: for row ids[k] of a column, out[k] (map groups read in their map file). The file of out[k] holds it at position pos[k] (may be NULL); pos[k] =
 * PLK_NONE64: the row is deleted. Sorted ids cost one binary search for each tile, not for each row */
int vpt_locate(VptSet *s, uint32_t table, uint32_t column, const uint64_t *ids, uint64_t n, PlkAt *out, uint64_t *pos, char *err, size_t errlen);

/* ================================================================ changes (opened with VPT_WRITE). Each: the files first, then one record of the lookup file */

/* rows at the end, all columns of the table by name: into the last file of each column set while the limits allow, else into a new one.
 * W5Write.safe (here and in vpt_write_table): the files are safe files (SPEC-SAFE); then an append always begins new ones, for nothing goes behind the rows of a safe file.
 * vpt_update and vpt_delete refuse it, and no database file can be one */
int vpt_append(VptSet *s, uint32_t table, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);
/* cells of row ids first .. first + rows - 1, for the columns given by name. A deleted row is an error */
int vpt_update(VptSet *s, uint32_t table, uint64_t first, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);
/* rows by id, in every file that has cells of them. Ids that are gone already are no error. A plain file that loses all its rows is taken out of the set and removed from the
 * disk after the record (older copies of it stay on the disk, out of the set); a table in a database file stays there, empty. Their row ids are never given again: a small
 * file "<table>-gone-p<number>.vcol" of the set says that they were deleted.
 * In a shuffled or mapped table the map file learns which rows are gone ('blocks'; a shuffled table gets a map file at its first deletion), so row numbers still work */
int vpt_delete(VptSet *s, uint32_t table, const uint64_t *ids, uint64_t n, const W5Write *w, char *err, size_t errlen);
/* a new salt for a file (section 2, three steps): its key changes, its data stay */
int vpt_rotate(VptSet *s, uint64_t file, char *err, size_t errlen);

/* ================================================================ the lookup file is lost (section 17) */

typedef struct {
    const uint8_t *set;                                               /* 16 bytes: the set to look for; NULL: the only one whose files are there (two: VU_E_CONFLICT) */
    uint32_t depth;                                                   /* folders: 0 and 1: that of the lookup file only, 2: and the folders in it, .. */
    uint64_t limit_bytes, limit_rows;                                 /* as in VptNew: the files do not hold these */
    uint32_t ecc, flags;
} VptRebuild;
/* makes the lookup file again from the partition files beside it: what each says about itself ("vcol.part"), and its rows as they are now. lookup_path must not be there
 * (VU_E_EXISTS: put a damaged one aside first). No partition file is changed. o NULL: this folder, no limits, ECC 50.
 * Names, rules and deleted rows come back as they were. Row ids that no file has, and no file "gone" names, are VU_E_NOTFOUND: a file is missing.
 * What the files do not hold is not in it: zones, places, rows for copies
 * (of several files of one partition the newest is taken: generation, then time). The next partition number is 1,025 above the highest found */
int vpt_rebuild(const char *lookup_path, const VptRebuild *o, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
