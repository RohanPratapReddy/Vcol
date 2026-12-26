/* lookups.h: the lookup file of a set of partition files, "<any name>.ptn.lku" (layout: .dmp/.partitions/vcol partition lookup layout v1.txt, sections 3 .. 16, 22).
 *
 * parser.c   the file itself: detects it, maps it (or reads it), checks ALL of it (section 16), lays the log over it, writes a new base, appends log records, makes the ECC
 *            of section 22. It trusts nothing and searches nothing.
 * lookups.c  the searches: 64 bytes -> file index, (table, row id, column) -> tile -> file and local id, row number -> tile, formula groups, map groups (the caller reads the
 *            map file), zones, places; where new rows go.
 * gen.c      the numbers (ids, slots, shuffle, salts, header hashes). Its types are its own: this header does not need them.
 *
 * Internal, not installed. Part of vcol.c: the .c files are to be included after gen.c and before partitions/partitions.c; compiled by themselves they are empty.
 * STATE: written 2026-12-25, part of vcol.c, never compiled, nobody calls it yet. Mending from the ECC is not here: recovery/ is to do it (section 19). parser.c only makes the ECC and
 *   knows its size, so that it can step over it.
 *
 * EVERY ROW BELOW IS THE BYTES OF THE FILE: little endian, each field at a multiple of its width, no holes (the _Static_asserts say so). On a little endian machine they
 * are used where they lie in the mapped file. Every function returns VU_OK (0) or a VU_E_ code unless it says something else, with a message in err (err may be NULL). */
#ifndef VCOL_PTN_LOOKUPS_H
#define VCOL_PTN_LOOKUPS_H
#include "../../../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PLK_MAGIC "vcol.ptn.lku"                                      /* 12 bytes, then 4 zero bytes */
#define PLK_VERSION "v0001.0000.00000"                                /* 16 bytes: version 1 of the layout. A reader takes v0001.* */
#define PLK_EXT ".ptn.lku"
#define PLK_NONE32 0xFFFFFFFFu                                        /* "all bits 1" */
#define PLK_NONE64 0xFFFFFFFFFFFFFFFFull

/* ================================================================ 3. header (144) and 4. directory (32 per section) */

typedef struct {
    char magic[16];                                                   /* "vcol.ptn.lku" + 4 zero bytes */
    char version[16];
    uint8_t set[16];                                                  /* set id */
    uint64_t state;                                                   /* state number of the base; one more with every change of the set */
    int64_t time;                                                     /* of it, ms since 1970 */
    uint64_t base_len;                                                /* length of the base: its ECC begins here, then the log */
    uint64_t next_part;                                               /* next partition number               \                                */
    uint64_t limit_bytes;                                             /* a new file above this many bytes     | section 0 of the log: 72 .. 95 */
    uint64_t limit_rows;                                              /* the same in rows (0: no limit)      /                                */
    uint8_t sha[32];                                                  /* SHA-256 of the base, these 32 bytes as zero */
    uint32_t sections;                                                /* number of directory entries */
    uint8_t width;                                                    /* of a file index: 0 1 2 3 = 1 2 4 8 bytes */
    uint8_t h;                                                        /* 2^h slots */
    uint16_t zero;
    uint32_t flags;                                                   /* PLK_HEAD_* */
    uint32_t ecc;                                                     /* level in percent: 0, 20, 50, 80 */
} PlkHead;
enum { PLK_HEAD_GONE_AT_ONCE = 1 };                                   /* old values are to be gone at once (section 14) */
#define PLK_HEAD_FLAGS_KNOWN 1u

typedef struct { uint32_t section, row_bytes; uint64_t off, len, rows; } PlkDir;

enum {
    PLK_SEC_HEAD = 0,                                                 /* only in the log: bytes 72 .. 95 of the header */
    PLK_SEC_SLOTS = 1, PLK_SEC_FILES, PLK_SEC_TABLES, PLK_SEC_COLUMNS, PLK_SEC_SETS, PLK_SEC_NUMBERS, PLK_SEC_TILES, PLK_SEC_GROUPS, PLK_SEC_ZONES, PLK_SEC_PLACES, PLK_SEC_TEXTS,
    PLK_SECTIONS = 12                                                 /* 0 .. 11 */
};

/* ================================================================ 6. files (168) */

typedef struct {
    uint8_t hash[32];                                                 /* header hash  \ the KEY */
    uint8_t id[32];                                                   /* partition id / */
    uint64_t size;                                                    /* everything */
    uint64_t end;                                                     /* logical end: without signature and repair bytes */
    uint64_t gen;                                                     /* generation in its trailer, 0: one image alone */
    uint8_t end_hash[32];                                             /* section 2 */
    uint32_t tail_crc;                                                /* CRC-32 of the 72 bytes before the logical end */
    uint32_t flags;                                                   /* PLK_FILE_* */
    uint64_t state;                                                   /* of the set when it changed last */
    int64_t time;
    uint64_t name_off;                                                /* last known name in 'texts', relative to the folder, with '/': only a hint */
    uint32_t name_len;
    uint32_t tiles;                                                   /* number of its tiles; a copy has none */
    uint64_t current;                                                 /* flag 32: file index of the current file, else PLK_NONE64 */
} PlkFile;
enum { PLK_FILE_CONTAINER = 1, PLK_FILE_DB = 2, PLK_FILE_SEALED = 4, PLK_FILE_REMOVED = 8, PLK_FILE_MAPS = 16, PLK_FILE_COPY = 32 };
#define PLK_FILE_FLAGS_KNOWN 63u

/* ================================================================ 7. tables (64), columns (32) */

typedef struct {
    uint32_t id, columns;
    uint64_t first_column;                                            /* row in 'columns' */
    uint64_t rows;                                                    /* rows that are there now */
    uint64_t next_row;                                                /* next row id */
    uint32_t first_set, sets;
    uint64_t name_off;                                                /* in 'texts': name, then the name of its database, then the rule, back to back */
    uint32_t name_len;
    uint32_t db_name_len;                                             /* 0: a dataset */
    uint32_t cut;                                                     /* PLK_CUT_* */
    uint32_t rule_len;                                                /* JSON as in SPEC 20.6 */
} PlkTable;
enum { PLK_CUT_ORDER = 0, PLK_CUT_RANGE, PLK_CUT_LIST, PLK_CUT_HASH, PLK_CUT_SHUFFLED, PLK_CUT_CALLER, PLK_CUT_KINDS };

typedef struct {
    uint32_t id, dtype, set, flags;                                   /* flags: PLK_COL_* */
    uint64_t name_off;
    uint32_t name_len, table;
} PlkColumn;
enum { PLK_COL_MAY_MISS = 1 };                                        /* cells may be missing (null) */
#define PLK_COL_FLAGS_KNOWN 1u

/* ================================================================ 8. column sets (24), numbers (4 each) */

typedef struct { uint32_t table, columns, first, flags, first_tile, tiles; } PlkSet;
enum { PLK_SET_RUN = 1 };                                             /* the column ids follow each other from 'first'; else 'first' is a place in 'numbers' */
#define PLK_SET_FLAGS_KNOWN 1u

/* ================================================================ 9. tiles (72), 10. groups (64) */

typedef struct {
    uint32_t file, set;
    uint64_t first_row;                                               /* first row id; of a group tile: its first place */
    uint64_t row_ids;                                                 /* number of row ids, deleted ones too */
    uint64_t rows;                                                    /* rows that are there now */
    uint64_t first_local;                                             /* local id of its first row inside the file */
    uint32_t db, table;                                               /* database number, table number inside the file; PLK_NONE32: the file is one table */
    uint64_t image_off, image_len;                                    /* the image that holds the whole tile; 0, 0: open the table as usual */
    uint32_t group, slot;                                             /* PLK_NONE32: none */
} PlkTile;

typedef struct {
    uint32_t set, kind;                                               /* PLK_GROUP_* */
    uint64_t first_row;
    uint64_t n;                                                       /* number of row ids */
    uint64_t rows;                                                    /* rows that are there now */
    uint64_t seed;                                                    /* formula, else 0 */
    uint32_t files, first_tile;                                       /* F, its tiles one per slot */
    uint32_t map_file, map_table;                                     /* the file with the map, its table number there; PLK_NONE32: none */
    uint64_t zero;
} PlkGroup;
enum { PLK_GROUP_FORMULA = 1, PLK_GROUP_MAP = 2 };

/* ================================================================ 12. zones (40), places (40) */

typedef struct {
    uint32_t tile, column;                                            /* column id */
    uint64_t least, most;                                             /* bits of the value as PLK_ZONE_* says; text: the first 8 bytes, highest first */
    uint64_t nulls;
    uint32_t kind, zero;
} PlkZone;
enum { PLK_ZONE_I64 = 1, PLK_ZONE_U64, PLK_ZONE_F64, PLK_ZONE_TEXT };

typedef struct {
    uint32_t tile, column, part, zero;                                /* column id; partition number inside the file */
    uint64_t first_local, off, len;                                   /* of the partition block */
} PlkPlace;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(PlkHead) == 144 && sizeof(PlkDir) == 32, "header and directory of a lookup file");
_Static_assert(sizeof(PlkFile) == 168 && sizeof(PlkTable) == 64 && sizeof(PlkColumn) == 32 && sizeof(PlkSet) == 24, "rows of a lookup file");
_Static_assert(sizeof(PlkTile) == 72 && sizeof(PlkGroup) == 64 && sizeof(PlkZone) == 40 && sizeof(PlkPlace) == 40, "rows of a lookup file");
_Static_assert(offsetof(PlkHead, sha) == 96 && offsetof(PlkHead, sections) == 128 && offsetof(PlkHead, ecc) == 140, "header of a lookup file");
_Static_assert(offsetof(PlkFile, end_hash) == 88 && offsetof(PlkFile, current) == 160 && offsetof(PlkTable, name_off) == 40 && offsetof(PlkTile, group) == 64, "rows");
#endif

/* ================================================================ parser.c: detecting, opening, reading */

typedef struct Plk Plk;

int plk_is_name(const char *path);                                    /* 1: the name ends with ".ptn.lku" */
/* 1: these first bytes are those of a lookup file this program reads; 0: no lookup file; -1: one of a later version of the layout. n >= 32 */
int plk_sniff(const uint8_t *p, uint64_t n);
/* 1: a lookup file of a version this program reads (only its first 32 bytes are looked at; the name does not matter); 0: no such file; < 0: an error
 *   (VU_E_UNSUPPORTED: of a later version). plk_is_name and plk_detect together: "a *.ptn.lku file" */
int plk_detect(const char *path, char *err, size_t errlen);

enum {
    PLK_NO_MAP = 1,                                                   /* read the base into memory instead of mapping it (also: v9_set_no_mmap, untrusted, Windows, big endian) */
    PLK_WRITE = 2                                                     /* for changes: takes "<name>.ptn.lku.lock" (one writer per set) and cuts off a log record that a crash left half */
};
/* maps (or reads) the base, checks all of it (section 16), reads the log and lays it over. VU_E_CORRUPT with "ECC": damage that recovery/ may mend */
int plk_open(const char *path, int flags, Plk **out, char *err, size_t errlen);
void plk_close(Plk *p);
const char *plk_path(const Plk *p);
const PlkHead *plk_head(const Plk *p);                               /* the header with the log over it: state, time and section 0 are those of the last record */
const void *plk_rows(const Plk *p, uint32_t section, uint64_t *rows);  /* the rows of a section, as they stand now; NULL and 0 when it has none */
uint64_t plk_bytes(const Plk *p, uint32_t section);                   /* its length in bytes */
/* bytes of 'texts'. VU_E_CORRUPT: outside of it (never with a file that plk_open took, for it checks every name) */
int plk_text(const Plk *p, uint64_t off, uint64_t len, const uint8_t **out);
uint64_t plk_slot(const Plk *p, uint64_t k);                           /* slot k: 0 empty, else file index + 1 */
/* open rotations (section 2): k = 0, 1, .. -> 1 and the file index, the new salt and the new header hash; 0: no more */
int plk_rotation(const Plk *p, uint32_t k, uint64_t *file, uint8_t salt[32], uint8_t hash[32]);
uint64_t plk_log_records(const Plk *p);                               /* records laid over the base */
uint64_t plk_size(const Plk *p);                                      /* of the file, as far as whole: base, ECC, whole records and their ECC */

/* ================================================================ parser.c: a new base */

/* what a new lookup file holds. Every array is the caller's; nothing is taken over or freed. Slots, width and h are made by plk_write, never given */
typedef struct {
    uint8_t set[16];
    uint64_t state;                                                   /* 0: 1 */
    int64_t time;                                                     /* 0: now */
    uint64_t next_part, limit_bytes, limit_rows;
    uint32_t flags;                                                   /* PLK_HEAD_* */
    uint32_t ecc;                                                     /* 0, 20, 50, 80; PLK_ECC_DEFAULT: 50 */
    const PlkFile *files; uint64_t nfiles;
    const PlkTable *tables; uint64_t ntables;
    const PlkColumn *columns; uint64_t ncolumns;
    const PlkSet *sets; uint64_t nsets;
    const uint32_t *numbers; uint64_t nnumbers;
    const PlkTile *tiles; uint64_t ntiles;
    const PlkGroup *groups; uint64_t ngroups;
    const PlkZone *zones; uint64_t nzones;
    const PlkPlace *places; uint64_t nplaces;
    const uint8_t *texts; uint64_t ntexts;
} PlkBase;
#define PLK_ECC_DEFAULT 0xFFFFFFFFu
/* checks it as a reader would (section 16), then writes it beside path, flushes it and puts it in the place of path, in one step. The caller holds the lock of the set,
 * or path is new. A file that is there and is no lookup file of the same set is never replaced (VU_E_EXISTS) */
int plk_write(const char *path, const PlkBase *b, char *err, size_t errlen);
/* the state of an open file as a PlkBase, its arrays those of p (valid until p changes or is closed) */
void plk_base_of(const Plk *p, PlkBase *b);
/* writes the open file anew without its log (opened with PLK_WRITE; never while a rotation is open), and goes on with the new one */
int plk_rewrite(Plk *p, char *err, size_t errlen);

/* ================================================================ parser.c: changes, as log records (section 14) */

typedef struct { uint8_t *p; uint64_t n, cap; uint32_t items; } PlkLog;
void plk_log_init(PlkLog *l);
void plk_log_free(PlkLog *l);
/* rows put in place: rows `row` .. of `section` (2 .. 11), n bytes, a whole number of rows; texts: bytes at offset row */
void plk_log_put(PlkLog *l, uint32_t section, uint64_t row, const void *bytes, uint64_t n);
/* rows (or text) behind the end of a section. was: its length in bytes so far, as the writer saw it: they begin there (row was / row bytes; texts: offset was) */
void plk_log_add(PlkLog *l, uint32_t section, uint64_t was, const void *bytes, uint64_t n);
void plk_log_head(PlkLog *l, uint64_t next_part, uint64_t limit_bytes, uint64_t limit_rows);       /* section 0 */
void plk_log_rotation(PlkLog *l, uint64_t file, const uint8_t salt[32], const uint8_t hash[32]);    /* what 3: ended by a plk_log_put of that file's row */
/* one record: laid over a copy of the state, checked as a whole, written at the end with its ECC and flushed; only then the state of p. VU_E_CONFLICT: 'was' of an item is
 * not the length of its section. The log is emptied either way. Afterwards the base is written anew when the log is larger than 1 MiB and than a quarter of the base */
int plk_commit(Plk *p, PlkLog *l, char *err, size_t errlen);

/* ================================================================ parser.c: ECC (section 22) */

/* bytes of ECC behind a piece of n bytes at a level: 0 for level 0, UINT64_MAX for a level that is not 0, 20, 50, 80 or a piece too large for its guide (W > 65,535) */
uint64_t plk_ecc_size(uint64_t n, uint32_t level);
/* the ECC of a piece (the base, or one log record) that begins at `start` in the file: out holds plk_ecc_size bytes */
int plk_ecc_make(const uint8_t *piece, uint64_t n, uint64_t start, uint32_t level, int is_log, uint8_t *out, char *err, size_t errlen);

/* ================================================================ lookups.c: searches */

/* the file with these 64 bytes (header hash | partition id). -> its index; VU_E_NOTFOUND */
int plk_find_key(Plk *p, const uint8_t key[64], uint64_t *file);
/* files with this partition id, the current one and its copies: k = 0, 1, .. -> 1 and its index; 0 no more. Removed rows are not in it */
int plk_find_id(Plk *p, const uint8_t id[32], uint32_t k, uint64_t *file);
uint64_t plk_find_number(Plk *p, uint64_t number);                    /* the current file of a partition number; PLK_NONE64: none */

typedef struct {
    uint64_t file;                                                    /* file index */
    uint64_t local;                                                   /* local id inside the file (PLK_AT_MAP: not known yet) */
    uint32_t tile, set, db, table;                                    /* db, table: as in the tile */
    uint64_t image_off, image_len;
    uint32_t group;                                                   /* PLK_NONE32: a plain tile */
    uint32_t slot;
    uint64_t x;                                                       /* in a group: row id - its first row id */
    uint64_t k;                                                       /* by row number: the row is the k-th live row of the tile */
} PlkAt;
enum { PLK_AT_ROW = 0, PLK_AT_MAP = 1 };
/* (table id, row id, column id) -> where it is. 0: found (PLK_AT_ROW). PLK_AT_MAP: in a map group: file and local are not known, the caller reads owner[x] and the row of
 * 'blocks' in the map file and gives them to plk_at_map. VU_E_NOTFOUND: no such table, column or row id (a deleted row id is found: its file says that it is gone) */
int plk_at(Plk *p, uint32_t table, uint64_t row_id, uint32_t column, PlkAt *at);
/* a map group, from the map file: slot = owner[x], before = before[slot] of its block, rank = how often slot stands before x in its block */
int plk_at_map(Plk *p, PlkAt *at, uint32_t slot, uint64_t before, uint64_t rank);
/* (table id, row number, column id) -> the tile with that row and k: the row is the k-th live row of that tile; the file turns it into its row ("row of the first local id +
 * the rest"). PLK_AT_MAP: in a group with deleted rows, the map is needed. VU_E_NOTFOUND: no such row */
int plk_at_number(Plk *p, uint32_t table, uint64_t row_number, uint32_t column, PlkAt *at);
/* local id -> row id, for a row of a tile (formula groups backwards). PLK_NONE64: not in it */
uint64_t plk_row_id(Plk *p, uint32_t tile, uint64_t local);

/* zones: 1 the tile may hold the value, 0 it cannot. No zone for the tile and column: 1 */
int plk_zone_may(Plk *p, uint32_t tile, uint32_t column, uint32_t kind, uint64_t value);
int plk_zone_may_range(Plk *p, uint32_t tile, uint32_t column, uint32_t kind, uint64_t least, uint64_t most);
/* places of sealed files: the partition block of a local id. VU_E_NOTFOUND: no place for it (read the file as usual) */
int plk_place(Plk *p, uint32_t tile, uint32_t column, uint64_t local, const PlkPlace **out);

/* tiles of a column set in row id order, plain ones, then those of its groups. -> number; *out valid until p changes */
uint64_t plk_set_tiles(Plk *p, uint32_t set, const uint32_t **out);
int64_t plk_table(Plk *p, uint32_t table_id);                         /* row in 'tables'; -1: none */
int64_t plk_column(Plk *p, uint32_t table_id, uint32_t column_id);    /* row in 'columns'; -1: none */

/* where n new rows of a column set go (section 14 "append rows"): the file of its last tile, while it takes no more than the limits of the header and is not sealed.
 * -> 1 and a ready tile row: put it in place (extend = 1, *row: its row) or add it (extend = 0). 0: a new file is needed; the caller makes it and calls plk_new_tile */
int plk_append_where(Plk *p, uint32_t set, uint64_t n, uint64_t bytes, PlkTile *tile, int *extend, uint64_t *row);
void plk_new_tile(Plk *p, uint32_t set, uint64_t file, uint64_t first_local, uint64_t n, PlkTile *tile);

#ifdef __cplusplus
}
#endif
#endif
