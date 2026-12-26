/* db.h: database files. One .vcol file with many databases, each with many tables; every table has its own columns, chunks, versions, storage and rules.
 * The layout is SPEC section 20. The code is in db.c, sql/sql.c and nosql/nosql.c, which vcol.c includes: there is nothing more to compile or to link.
 *
 * A table inside such a file has an address (vdb_address): the file, the database and the table in one string. Every function of vcol.h and utils.h that takes the path of a
 * table takes it as well - w5set_open, w5_append, w5_apply, w5_upsert, w5_compact, w5_versions, w5sw_open_opt ... - and the rules of the table hold for all of them.
 *
 * Creating, altering, renaming and dropping are refused inside a transaction. A commit that ends with VU_E_BUSY leaves the transaction open: commit again. Every other failure of
 * a commit ends it, with nothing written. A partitioned table is read partition by partition (vdb_parts), named "table#part"; new rows go to the table, which finds the partition.
 * "foreign" in the rules may name the other table by number or by name; the number is what is kept.
 *
 * Functions return VU_OK (0) or a VU_E_ code (< 0) unless it says something else, with a message in err. A Vdb belongs to one thread at a time. */
#ifndef VCOL_DB_H
#define VCOL_DB_H
#include "../vcol.h"
#include "../utils/utils.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================ 1. files, databases, tables */

typedef struct Vdb Vdb;
enum { VDB_SQL = 1, VDB_NOSQL = 2 };                                  /* form: which commands the table was made for */
enum { VDB_TABLE = 1, VDB_STREAM = 2 };                               /* outer: how its rows are shown first */
enum { VDB_STRUCTURED = 1, VDB_UNSTRUCTURED = 2, VDB_BOTH = 3 };      /* inner: a rule for the columns. Text counts as structured; key columns never count */
enum { VDB_F_COMPANION = 2 };                                         /* flags: the table expects the companion file; without it nothing is written */

/* the vcol.db block of a table. body: JSON {"key","unique","columns","checks","foreign","view","app"}, see SPEC 20.5. id, version and time are set by the library */
typedef struct { int form, outer, inner; uint32_t flags; uint8_t id[16]; uint64_t version; int64_t time_ms; char *body; uint64_t len; } VdbBlock;
void vdb_block_free(VdbBlock *b);

/* storage: JSON or NULL: {"layout":"contiguous"|"chunked","chunk_bytes","partition_rows","level"} or {"layout":"partitioned","by":"day","kind":"range"|"list"|"hash",
 * "step":"1 month" | 1000,"parts":16,"part":{..}}. cols: names and types; if they have rows, these are the first rows */
typedef struct { const char *name; VdbBlock block; const W5In *cols; uint32_t ncols; const char *storage; } VdbTable;

enum { VDB_FULL = 0, VDB_NORMAL = 1 };                                /* with a WAL: a commit is on the disk when the call returns, or a power cut may take the last ones */
/* wait_ms: for the writers' lock, 0: ten seconds. no_companion: write although the companion file is missing.
 * UPDATE and DELETE do not write the table again: the old values stay in the file, where nothing names them, until the file was left alone for idle_ms (0: 2 seconds, and more for
 * a large file; UINT32_MAX: never by itself), until a handle that wrote is closed, or until vdb_fold or vdb_vacuum. Then the table is written once without them.
 * keep_days: 0, or for so many days what a change of rows or columns deletes or replaces can be got back, as with W5Write.keep_days: each such change makes a version that ends by
 * itself. Not for the tables of keys (db0, db1, ..). A change that would take every row out of a table is refused then, for that cannot be kept
 * purge_now: they are gone when the call returns; every change of some rows costs as much as the table is large */
typedef struct { uint32_t wait_ms; int durability; int read_only; int create; int no_companion; int purge_now; uint32_t idle_ms, keep_days; } VdbOpt;

/* a new file with one empty database (NULL: "main"), or a plain .vcol file that becomes one: its table is called like the file, and its data stays as it is */
int vdb_init(const char *path, const char *database, char *err, size_t errlen);
int vdb_open(const char *path, const VdbOpt *o, Vdb **out, char *err, size_t errlen);     /* create = 1: vdb_init when there is no file */
int vdb_close(Vdb *d, char *err, size_t errlen);                      /* rolls an open transaction back; empties the WAL when nobody else reads */
int vdb_is(const char *path);                                         /* 1: a database file, 0 */
/* the address of a table; free() */
char *vdb_address(const char *path, const char *database, const char *table);
W5Many *w5set_open_table(const char *path, const char *database, const char *table, int profile, char *err, size_t errlen);     /* w5set_open of that address */

int vdb_db_create(Vdb *d, const char *name, const char *settings /* JSON or NULL: {"form","storage","app"} */, char *err, size_t errlen);
int vdb_db_rename(Vdb *d, const char *name, const char *to, char *err, size_t errlen);
int vdb_db_drop(Vdb *d, const char *name, char *err, size_t errlen);
int vdb_db_list(Vdb *d, WJBuf *out, char *err, size_t errlen);        /* [{"name","number","id","tables","rows","bytes","generation"}] */
int vdb_db_attach(Vdb *d, const char *path, const char *name, const char *as, char *err, size_t errlen);        /* copies a database of another file in. as NULL: the same name */
int vdb_db_detach(Vdb *d, const char *name, const char *path, int keep, char *err, size_t errlen);              /* into a new file of its own; keep: it also stays here */
int vdb_use(Vdb *d, const char *name, char *err, size_t errlen);      /* the database in which the names of tables below are looked up */
const char *vdb_using(const Vdb *d);

int vdb_create(Vdb *d, const VdbTable *t, char *err, size_t errlen);
/* new rules. A rule that is new or stricter is tested on all rows first; if one breaks it, nothing changes. if_version: the schema version this is based on, 0: any */
int vdb_alter(Vdb *d, const char *table, const VdbBlock *b, uint64_t if_version, char *err, size_t errlen);
int vdb_storage(Vdb *d, const char *table, const char *storage, char *err, size_t errlen);                      /* takes effect with the next fold */
int vdb_rename_column(Vdb *d, const char *table, const char *from, const char *to, char *err, size_t errlen);      /* in the rules of all tables too; the data is written again */
int vdb_rename(Vdb *d, const char *table, const char *to, char *err, size_t errlen);
int vdb_drop(Vdb *d, const char *table, char *err, size_t errlen);
int vdb_tables(Vdb *d, WJBuf *out, char *err, size_t errlen);         /* [{"name","number","rows","bytes","segments","form",..,"storage","columns","rules"}] */
int vdb_block(Vdb *d, const char *table, VdbBlock *out, char *err, size_t errlen);
int64_t vdb_rows(Vdb *d, const char *table, char *err, size_t errlen);                    /* of a partitioned table: of all partitions; < 0: error */
/* for all reading functions there are; close it with w5set_close. NULL with an empty err: the table has no rows. In a transaction: as it was at its begin, with its own changes */
W5Many *vdb_table(Vdb *d, const char *table, char *err, size_t errlen);
/* the partitions of a table as JSON [{"name","rows","low","high"}]; each is a table of that name */
int vdb_parts(Vdb *d, const char *table, WJBuf *out, char *err, size_t errlen);
int vdb_to_plain(Vdb *d, const char *table, const char *path, char *err, size_t errlen);  /* a table as a file of its own that every program for .vcol can read */

/* ================================================================ 2. rules */

/* tests the rows of a batch against not_null, values, shape and checks (not keys, which need the table). bad: a byte per row, or NULL -> how many rows are bad, < 0: error */
int64_t vdb_check(const VdbBlock *b, const W5In *cols, uint32_t n, uint8_t *bad, char *err, size_t errlen);
/* every rule on every row. table NULL: all tables of all databases. report: [{"database","table","rule","row","detail"}] -> how many rows break one, < 0: error */
int64_t vdb_verify(Vdb *d, const char *table, WJBuf *report, char *err, size_t errlen);

/* ================================================================ 3. changes and transactions */

/* ops as for w5_apply. A column that an append or upsert leaves out gets its default, or null. Outside a transaction: one of its own */
int vdb_change(Vdb *d, const char *table, const W5Op *ops, uint32_t n, char *err, size_t errlen);
int vdb_begin(Vdb *d, int immediate, char *err, size_t errlen);       /* immediate: takes the writers' lock now, so the commit cannot conflict */
int vdb_savepoint(Vdb *d, const char *name, char *err, size_t errlen);
int vdb_release(Vdb *d, const char *name, char *err, size_t errlen);
int vdb_rollback(Vdb *d, const char *to, char *err, size_t errlen);   /* to NULL: all of it */
int vdb_commit(Vdb *d, char *err, size_t errlen);                     /* VU_E_CONFLICT: somebody changed the same rows (other rows of the table are no conflict): nothing was done, begin again */
/* the next value for a whole number column: one more than the largest, or than the last one given out. Gaps are allowed */
int vdb_next_id(Vdb *d, const char *table, const char *column, uint64_t count, int64_t *first, char *err, size_t errlen);
uint64_t vdb_data_version(Vdb *d);                                    /* changes whenever somebody has committed */

/* ================================================================ 4. care of the file */

int vdb_wal(Vdb *d, int on, char *err, size_t errlen);                /* small commits go to path.wal, with one flush */
int vdb_checkpoint(Vdb *d, char *err, size_t errlen);                 /* what is in the WAL goes into the file */
int vdb_fold(Vdb *d, const char *table, const W5Write *w, char *err, size_t errlen);      /* one table: its old bytes are dead, and overwritten once nobody reads them */
int vdb_vacuum(Vdb *d, const char *into, char *err, size_t errlen);   /* the file without dead bytes, every table in one piece. into: as another file, this one stays */
int vdb_backup(const char *path, const char *dst, char *err, size_t errlen);              /* one state of the whole file, WAL included, while others go on */
/* {"bytes","live","dead","waiting","wal","generation","databases","tables"}; waiting: dead bytes that still hold old values because somebody reads */
int vdb_state(Vdb *d, WJBuf *out, char *err, size_t errlen);

/* ================================================================ 5. the companion file, path.db */

/* what does not belong inside: {"triggers","views","checks","rights",...} of one table (table NULL: of the database), as JSON. Nothing of it is ever run by this library.
 * get -> 1: there, 0: nothing said, VU_E_CONFLICT: it was made for another table. stale (may be NULL): 1 when the rules inside changed since */
int vdb_note_get(Vdb *d, const char *table, WJBuf *out, int *stale, char *err, size_t errlen);
int vdb_note_set(Vdb *d, const char *table, const char *json /* NULL: takes it out */, char *err, size_t errlen);

/* ================================================================ 5b. commands */

enum { VDB_T_NULL, VDB_T_BOOL, VDB_T_INT, VDB_T_FLOAT, VDB_T_DECIMAL, VDB_T_DATE, VDB_T_TEXT, VDB_T_BYTES, VDB_T_JSON };
typedef struct { int type; int64_t i; double f; const char *p; uint64_t n; } VdbCell;      /* i: bool, int; f: float; p, n: the value as text (bytes: as they are). As a parameter: decimal, date and JSON as text */
typedef struct VdbResult VdbResult;
/* one reading command (SELECT, VALUES, WITH) in the style of kind: VDB_POSTGRES, VDB_MYSQL or VDB_SQLITE. In a transaction it sees the changes of the transaction, else one state of the whole file.
 * Every value from outside belongs into params, never into the text */
int vdb_query(Vdb *d, int kind, const char *sql, const VdbCell *params, uint32_t nparams, VdbResult **out, char *err, size_t errlen);
/* any command: SELECT, INSERT, UPDATE, DELETE, CREATE, ALTER, DROP, BEGIN, SHOW .. A command alone is a transaction of its own; when another writer was faster it is run again.
 * One that fails inside a transaction leaves nothing behind (in the style of PostgreSQL the transaction must then be rolled back). rest: where the next command of the text begins;
 * NULL: more than one command is an error */
int vdb_exec(Vdb *d, int kind, const char *sql, const VdbCell *params, uint32_t nparams, const char **rest, VdbResult **out, char *err, size_t errlen);
uint64_t vdb_result_changed(const VdbResult *s);                      /* rows added, changed or removed */
int64_t vdb_result_last_id(const VdbResult *s);                       /* the last number that a counting column was given, 0: none */
const char *vdb_result_notice(const VdbResult *s);                    /* what the command did not do as its words say, "" */
void vdb_limits(Vdb *d, uint64_t max_memory, const volatile int *stop);      /* for one command: memory (0: 256 MiB), and a flag of the caller that ends it when it is not 0 (NULL: none) */
uint64_t vdb_result_rows(const VdbResult *s);
uint32_t vdb_result_cols(const VdbResult *s);
const char *vdb_result_name(const VdbResult *s, uint32_t col);
const VdbCell *vdb_result_cell(VdbResult *s, uint64_t row, uint32_t col);      /* lasts until the next call */
void vdb_result_free(VdbResult *s);

/* 5c. for the ports and the server: whole values in one piece of bytes, so that a language crosses into C once for a batch and not once for a value. Little-endian.
 * A cell: u8 type (VDB_T_), then nothing (NULL), u8 (BOOL), i64 (INT), f64 (FLOAT), or u64 length and bytes. A list of cells: u32 number, cells.
 * A result: u32 columns, u64 rows of all of it, u64 changed, i64 last id, u32 length + bytes of the notice, u32 length + bytes of every name, u64 rows that follow, their cells */
int vdb_pack_result(VdbResult *s, uint64_t from, uint64_t count, WJBuf *out, char *err, size_t errlen);     /* goes behind what is in out */
int vdb_unpack_cells(const uint8_t *p, uint64_t n, VdbCell **out, uint32_t *count, char *err, size_t errlen);      /* the cells point into p; free(*out) */
/* the calls that have only names as arguments. a, b: text or NULL; out: JSON where there is some. VERIFY returns how many rows break a rule */
enum { VDB_DO_USE = 1, VDB_DO_BEGIN, VDB_DO_BEGIN_NOW, VDB_DO_COMMIT, VDB_DO_ROLLBACK /* a: savepoint */, VDB_DO_SAVEPOINT, VDB_DO_RELEASE, VDB_DO_WAL_ON, VDB_DO_WAL_OFF, VDB_DO_CHECKPOINT,
    VDB_DO_VACUUM /* a: into */, VDB_DO_VERIFY /* a: table */, VDB_DO_STATE, VDB_DO_DATABASES, VDB_DO_TABLES, VDB_DO_CREATE_DB /* b: settings */, VDB_DO_RENAME_DB, VDB_DO_DROP_DB,
    VDB_DO_RENAME, VDB_DO_DROP, VDB_DO_FOLD, VDB_DO_BLOCK /* a: table; out: its rules */, VDB_DO_TO_PLAIN /* a: table, b: path */ };
int64_t vdb_do(Vdb *d, int what, const char *a, const char *b, WJBuf *out, char *err, size_t errlen);

/* ================================================================ 6. dumps of other databases */

enum { VDB_AUTO, VDB_POSTGRES, VDB_MYSQL, VDB_SQLITE, VDB_MONGO, VDB_REDIS };
typedef struct {
    int kind;                                   /* VDB_AUTO: from the first bytes (import) */
    int strict;                                 /* the first value that cannot be kept as it is ends the conversion */
    const char *database;                       /* import: the name when the dump has none; export: this one (NULL: the only one, or all) */
    const char *target;                         /* import: the one database of the dump gets this name, whatever the dump calls it */
    const char *const *tables; uint32_t ntables;        /* 0: all */
    uint64_t batch_rows;                        /* 0: 65536 */
    uint64_t max_value, max_tables;             /* limits for files from others; 0: 1 GiB, 100000 */
    const W5Write *w;
    const VuReadOpt *read;                      /* export: only these rows and columns of one table (then tables has one name, or the file has one table): also from older versions, from files
                                                 * of others and from encrypted plain files. Its keys, checks and defaults go along where they still hold, else the report names them */
    int replace;                                /* export: a file of that name is replaced when the dump is whole; a folder never */
} VdbConvert;
/* a dump into a database file: SQL text of pg_dump, mysqldump or sqlite3 (.dump), a folder or .bson file of mongodump, JSON lines of mongoexport, a Redis append-only file.
 * dst: a new file, or one that exists and gets further databases. All of it, or nothing. No statement of a dump is ever run.
 * report: JSON; statements that were left out go to dst.import/other.sql, word for word */
int vdb_import(const char *dump, const char *dst, const VdbConvert *o, WJBuf *report, char *err, size_t errlen);
/* a database file or a plain file as a dump: SQL text for psql, mysql or sqlite3, a folder for mongorestore, commands for redis-cli --pipe */
int vdb_export(const char *src, const char *dump, const VdbConvert *o, WJBuf *report, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#include "sql/sql.h"
#include "nosql/nosql.h"
#endif
