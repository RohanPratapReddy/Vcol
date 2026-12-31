/* db.h: database files. One .vcol file with many databases, each with many tables; every table has its own columns, chunks, versions, storage and rules.
 * The layout is SPEC section 20. The code is in db.c, sql/sql.c and nosql/nosql.c, which vcol.c includes: there is nothing more to compile or to link.
 *
 * A table inside such a file has an address (vdb_address): the file, the database and the table in one string. Every function of vcol.h and utils.h that takes the path of a
 * table takes it as well - w5set_open, w5_append, w5_apply, w5_upsert, w5_compact, w5_versions, w5sw_open_opt ... - and the rules of the table hold for all of them.
 *
 * The commands of vdb_exec and vdb_doc create, alter, rename and drop tables inside a transaction too: from the first of them on it has the lock of the writers. The functions of this
 * file that do so are refused there. A commit that ends with VU_E_BUSY leaves the transaction open: commit again. Every other failure of a commit ends it, with nothing written.
 * SELECT .. FOR UPDATE and FOR SHARE lock single rows, in the file path.rows, until the transaction ends or its program dies; other writers wait for them, VdbOpt.wait_ms at most. A partitioned table is read partition by partition (vdb_parts), named "table#part"; new rows go to the table, which finds the partition.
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
enum { VDB_F_COMPANION = 2, VDB_F_PROGRAMS = 4 };                    /* flags: the table expects the companion file, or its triggers (section 6); without them nothing is written */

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
/* create = 1: vdb_init when there is no file. A plain .vcol file is opened for reading only: a database "main" with one table, called like the file */
int vdb_open(const char *path, const VdbOpt *o, Vdb **out, char *err, size_t errlen);
int vdb_close(Vdb *d, char *err, size_t errlen);                      /* rolls an open transaction back; empties the WAL when nobody else reads */
int vdb_is(const char *path);                                         /* 1: a database file, 0 */
/* the address of a table; free(). database NULL: "main", that of plain files with several tables */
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
/* another file for reading in commands: SELECT .. FROM name.table is a table of it. Not while a transaction is open; it is closed with d */
int vdb_link(Vdb *d, const char *name, const char *path, char *err, size_t errlen);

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
/* from here on every vdb_change keeps what it replaces and deletes as a version: versioned, keep_days (0: for good), version_label, scope_name and version_made of w, which stays the caller's and
 * has to last until the change is committed. NULL: nothing is kept. Triggers and computed columns work as ever; what a trigger changes in other tables is not kept */
void vdb_keep(Vdb *d, const W5Write *w);
/* the table becomes what it was before the change `version` (w5_versions lists them), or only the scope of it. No trigger runs: computed columns have to agree. Outside of a transaction */
int vdb_restore(Vdb *d, const char *table, uint64_t version, const char *scope, const W5Write *w, char *err, size_t errlen);
/* from the next command on: VdbOpt.keep_days of this handle; 0: nothing is kept any more. keys: also what commands for keys replace and delete, which that option leaves out */
void vdb_keep_days(Vdb *d, uint32_t days, int keys);
int vdb_begin(Vdb *d, int immediate, char *err, size_t errlen);       /* immediate: takes the writers' lock now, so the commit cannot conflict */
int vdb_savepoint(Vdb *d, const char *name, char *err, size_t errlen);
int vdb_release(Vdb *d, const char *name, char *err, size_t errlen);
int vdb_rollback(Vdb *d, const char *to, char *err, size_t errlen);   /* to NULL: all of it */
int vdb_commit(Vdb *d, char *err, size_t errlen);                     /* VU_E_CONFLICT: somebody changed the same rows (other rows of the table are no conflict): nothing was done, begin again */
/* the next value for a whole number column: one more than the largest, or than the last one given out. Gaps are allowed */
int vdb_next_id(Vdb *d, const char *table, const char *column, uint64_t count, int64_t *first, char *err, size_t errlen);
uint64_t vdb_data_version(Vdb *d);                                    /* changes whenever somebody has committed */
/* the state of every table of every database of the file: it differs as soon as somebody has changed that table. Cheap: nothing of the tables is read. *notes: the same for what stands beside them (views, comments) */
typedef struct { char *database, *table; uint8_t id[16]; uint64_t state; } VdbMark;
int vdb_marks(Vdb *d, VdbMark **out, uint32_t *n, uint64_t *notes, char *err, size_t errlen);
void vdb_marks_free(VdbMark *m, uint32_t n);

/* ================================================================ 4. care of the file */

int vdb_wal(Vdb *d, int on, char *err, size_t errlen);                /* small commits go to path.wal, with one flush */
int vdb_checkpoint(Vdb *d, char *err, size_t errlen);                 /* what is in the WAL goes into the file */
int vdb_fold(Vdb *d, const char *table, const W5Write *w, char *err, size_t errlen);      /* one table: its old bytes are dead, and overwritten once nobody reads them */
int vdb_vacuum(Vdb *d, const char *into, char *err, size_t errlen);   /* the file without dead bytes, every table in one piece. into: as another file, this one stays */
/* another name for a file, a database or a plain one, on the same disk. Its programs and rights (.qvcol), history and signatures go along; a file that is there is never replaced (VU_E_EXISTS).
 * VU_E_BUSY: somebody reads it. Not for files that others know by their name: those of a set, versions, replicas */
int vdb_move(const char *path, const char *to, char *err, size_t errlen);
int vdb_backup(const char *path, const char *dst, char *err, size_t errlen);              /* one state of the whole file, WAL included, while others go on */
/* {"bytes","live","dead","waiting","wal","generation","databases","tables","deleted"}; dead: what vdb_vacuum gives back, new rows do not go there; waiting: dead bytes that still hold
 * old values because somebody reads; deleted: about how many of the live bytes belong to deleted rows, which become dead when the table is written again */
int vdb_open_change(const Vdb *d);                                    /* 1: a transaction is open */
int vdb_state(Vdb *d, WJBuf *out, char *err, size_t errlen);

/* ================================================================ 5. the companion file, path.db */

/* what does not belong inside: {"triggers","views","checks","rights",...} of one table (table NULL: of the database), as JSON. Nothing of it is ever run: these are notes. What runs is in 7.
 * get -> 1: there, 0: nothing said, VU_E_CONFLICT: it was made for another table. stale (may be NULL): 1 when the rules inside changed since */
int vdb_note_get(Vdb *d, const char *table, WJBuf *out, int *stale, char *err, size_t errlen);
int vdb_note_set(Vdb *d, const char *table, const char *json /* NULL: takes it out */, char *err, size_t errlen);

/* ================================================================ 5b. commands */

enum { VDB_T_NULL, VDB_T_BOOL, VDB_T_INT, VDB_T_FLOAT, VDB_T_DECIMAL, VDB_T_DATE, VDB_T_TEXT, VDB_T_BYTES, VDB_T_JSON };
typedef struct { int type; int64_t i; double f; const char *p; uint64_t n; } VdbCell;      /* i: bool, int; f: float; p, n: the value as text (bytes: as they are). As a parameter: decimal, date and JSON as text */
typedef struct VdbResult VdbResult;
/* one reading command (SELECT, VALUES, WITH) in the SQL of Vcol. In a transaction it sees the changes of the transaction, else one state of the whole file.
 * Every value from outside belongs into params, never into the text: ? is the next one, $2 the second one, :name one with a name */
int vdb_query(Vdb *d, const char *sql, const VdbCell *params, uint32_t nparams, VdbResult **out, char *err, size_t errlen);
/* any command: SELECT, INSERT, UPDATE, DELETE, CREATE, ALTER, DROP, BEGIN, SHOW .. A command alone is a transaction of its own; when another writer was faster it is run again.
 * One that fails inside a transaction leaves nothing behind (the transaction must then be rolled back, or taken back to a savepoint). rest: where the next command of the text begins;
 * NULL: more than one command is an error */
int vdb_exec(Vdb *d, const char *sql, const VdbCell *params, uint32_t nparams, const char **rest, VdbResult **out, char *err, size_t errlen);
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
    VDB_DO_RENAME, VDB_DO_DROP, VDB_DO_FOLD, VDB_DO_BLOCK /* a: table; out: its rules */, VDB_DO_TO_PLAIN /* a: table, b: path */,
    VDB_DO_CODE_LIST /* a: anything: with the texts */, VDB_DO_CODE_APPROVE /* a: hash */, VDB_DO_CODE_PUT /* a: text, b: revision or NULL */, VDB_DO_CODE_DROP /* a: kind, b: name */, VDB_DO_CODE_CHECK /* a: text */,
    VDB_DO_LOGIN /* a: name, NULL: out; b: password */,
    VDB_DO_CODE_LOOK /* a: text */, VDB_DO_CODE_SET /* a: text, b: settings */, VDB_DO_CODE_CHANGES, VDB_DO_CODE_USES /* a: kind, b: name */, VDB_DO_CODE_ALTER /* a: {"kind","name","to","off"}, b: revision or NULL */,
    VDB_DO_CODE_IMPORT /* a: commands, b: revision or NULL */, VDB_DO_TRIAL /* a: anything: begin, NULL: end */, VDB_DO_CODE_STEP /* a: {"do",..} */, VDB_DO_CODE_RIGHTS /* a: commands, b: revision or NULL */, VDB_DO_CODE_SHEET /* a: {"do",..} */, VDB_DO_CODE_TEXT /* a: {"do",..} */, VDB_DO_FAULTS };
/* the rows that the last vdb_exec was refused for, beside its message, which names only the first: {"faults":[{"database","table","kind","rule","text",..,"values"}],"total","more"}; -> how many are listed, 0 when it was refused for something else.
 * kind: "not_null", "values", "shape", "check" (with "test", its text), "key", "unique", "foreign" (the value is not in the table "other"), "referenced" (rows of "other" still point to it).
 * "columns": the ones the rule is about. "given": which of the rows that the command brought, from 0; "row": its place in the table; each only when it is known. "values": of these columns and of the key, as text, null: no value or none that is text; without the right to read the table there are none.
 * At most 20 are listed, "total" counts them; "more": rows behind them were not looked at. */
int vdb_faults(Vdb *d, WJBuf *out);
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
/* a dump into a database file: SQL text of pg_dump, mysqldump or sqlite3 (.dump), a database file of SQLite itself, a folder or .bson file of mongodump, JSON lines of mongoexport, a Redis append-only file.
 * dst: a new file, or one that exists and gets further databases. All of it, or nothing. No statement of a dump is ever run.
 * report: JSON; statements that were left out go to dst.import/other.sql, word for word */
int vdb_import(const char *dump, const char *dst, const VdbConvert *o, WJBuf *report, char *err, size_t errlen);
/* a database file or a plain file as a dump: SQL text for psql, mysql or sqlite3, a folder for mongorestore, commands for redis-cli --pipe */
int vdb_export(const char *src, const char *dump, const VdbConvert *o, WJBuf *report, char *err, size_t errlen);
/* workbooks of Excel (w5_read_xlsx, w5_xlsx_new in vcol.h say what becomes of the cells). All of it, or nothing. report: {"sheets": [{"sheet", "table", "rows", "columns", "errors"}]}; errors: cells like #N/A, which became nulls */
typedef struct {
    const char *sheet; int every, no_names;     /* in: one sheet (NULL: the first one that is not hidden), or every sheet with something in it as a table of its name; no_names: the first row is data */
    const char *table, *database;               /* in: the name of the table (NULL: that of the workbook); with one of them, or every, a new dst becomes a database file, else a plain file. out: database */
    int plain;                                  /* in: with table or every a plain file with several tables, no database. One that is there gets more tables without it, too */
    const char *const *tables; uint32_t ntables;/* out: these tables, each one a sheet (0: all) */
    const char *const *columns; uint32_t ncolumns; uint64_t limit;      /* out: only these columns; at most so many rows of every table (0: all) */
    int cut, replace;                           /* out: texts of more than 32767 characters are cut off, else they are an error; replace: a file of that name */
} VdbExcel;
int vdb_excel_in(const char *book, const char *dst, const VdbExcel *o, WJBuf *report, char *err, size_t errlen);      /* dst: a new file, or a database file that gets more tables */
int vdb_excel_out(const char *src, const char *book, const VdbExcel *o, WJBuf *report, char *err, size_t errlen);     /* src: a database file, or a plain file */

/* ================================================================ 6. programs: triggers, functions, procedures, scripts */

/* They are made with commands (CREATE FUNCTION ..) and lie in <name>.qvcol beside the file. What was made here runs at once; a file of programs that came from elsewhere, or that was
 * changed by something else than Vcol, runs only after it was approved once on this computer. Until then everything can be read, and tables with triggers are not written.
 * vdb_code_list: {"revision","approved","hash","objects":[{"kind","name","database","table","off","text"}]}, with text = 0 without the texts. vdb_code_approve: hash is the one of the state that
 * the user was shown. vdb_code_put: a CREATE [OR REPLACE] command; revision: the state it was made from (VU_E_CONFLICT when somebody was faster), -1: whichever.
 * vdb_code_check: {"ok":true,"kind","name"} or {"ok":false,"line","column","length","message"}; nothing is saved, nothing runs */
int vdb_code_list(Vdb *d, int text, WJBuf *out, char *err, size_t errlen);
int vdb_code_approve(Vdb *d, const char *hash, char *err, size_t errlen);
/* may views, pages and sheets stored in this file call the functions of the add-on `prefix` (shop for SHOP.PRICE), for this account? what: 0 is it said, 1 say yes, 3 take it back. 1: yes, 0: no, < 0 VU_E_ */
int vdb_addon_yes(Vdb *d, const char *prefix, int what, char *err, size_t errlen);
int vdb_code_put(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen);
int vdb_code_drop(Vdb *d, const char *kind, const char *name, int64_t revision, char *err, size_t errlen);
int vdb_code_check(const char *text, WJBuf *out, char *err, size_t errlen);
/* Going through a program: step is called before each of its steps, in the thread that runs the command; while it does not return, the program stands still. Anything but 0 stops the program,
 * and with it the command. step NULL: no more. vdb_code_state, only from within step: the calls, the inner one first: [{"kind","name","line","column","values":{name: value}}], a row (NEW,
 * OLD, of a loop) is an object. Who only tries something runs it between BEGIN and ROLLBACK: then nothing stays, and AFTER COMMIT does not happen */
void vdb_code_watch(Vdb *d, int (*step)(void *who, Vdb *d), void *who);
int vdb_code_state(Vdb *d, WJBuf *out, char *err, size_t errlen);
/* For a tool that edits programs. Places are lines and columns from 1 and lengths, in characters.
 * vdb_code_look: a text of one program or of many commands (a script), nothing runs: {"ok","kind","name","head","errors":[up to 20: {"line","column","length","message"}], "commands":[{"kind","name",place}],
 *   "words":[{"kind",place}],"missing":[{"kind","name",place}]}; missing: tables, functions and procedures that are not in the file (d NULL: not looked at).
 *   head: {"time","events","columns","table","each","condition"} of a trigger, {"parameters":[{"name","mode","type"}],"returns"} of the others. vdb_code_list gives it too, of a script the number of commands
 * vdb_code_set: the text with other settings: {"name","time","events","columns","table","each","condition","parameters","returns","body"}, those that are named; everything else stays, comments too -> {"text"}
 * vdb_code_alter: {"kind","name","to": new name,"off": true | false} as one change; to and off can come together. Rights go with the new name, texts that name it do not change: vdb_code_uses shows them
 * vdb_code_uses: kind table, function, procedure or script -> {"uses":[{"kind","name","database",place}]}
 * vdb_code_import: CREATE commands of programs, one after the other: all, or none
 * vdb_code_changes: what is different from the state approved last on this computer: {"known","approved","revision","was_revision","objects":[{as in the list,"state":"new"|"changed"|"gone","was","was_off"}]} */
int vdb_code_look(Vdb *d, const char *text, WJBuf *out, char *err, size_t errlen);
int vdb_code_set(const char *text, const char *settings, WJBuf *out, char *err, size_t errlen);
int vdb_code_alter(Vdb *d, const char *spec, int64_t revision, char *err, size_t errlen);
int vdb_code_uses(Vdb *d, const char *kind, const char *name, WJBuf *out, char *err, size_t errlen);
int vdb_code_import(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen);
/* GRANT and REVOKE, of rights and of roles, one after the other as one change: all, or none. An error begins with "command N, at line M: " */
int vdb_code_rights(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen);
int vdb_code_changes(Vdb *d, WJBuf *out, char *err, size_t errlen);
/* A test run: from on to off nothing is saved. BEGIN, COMMIT and ROLLBACK of the commands work on what they would see; each COMMIT, and the triggers that would run after it, are listed:
 * {"not_done":[{"what":"commit"} | {"what":"trigger","name","database","table","times"}]}. Commands that use other files or change programs and rights are refused */
int vdb_trial(Vdb *d, int on, WJBuf *out, char *err, size_t errlen);
/* A run that is looked at from outside, with a handle and a thread of its own, in this process. ask: {"do":"start","text","database","trial": true,"pause": false,"breaks":[{"line"} | {"kind","name","line"}],"rows": 100};
 * then with "run": look ("seq": what was seen, "ms": wait for something newer), go, into, over, out (each with "until": a place), pause (a run that is going), more, breaks, stop, end. The answer is always
 * {"run","seq","state":"running"|"paused"|"done","reason","pausing","left","at","trial","commands":[..],"calls": as vdb_code_state,"not_done"}. A pause ends after 60 seconds, and with it the run, unless "more" is said */
int vdb_code_step(Vdb *d, const char *ask, WJBuf *out, char *err, size_t errlen);
/* Sheets: saved views of blocks (steps, a chart, parameters ..), a JSON object with a name, about one table. Vcol keeps the object and does not look inside; nothing runs from it, so reading needs no
 * approval. Names are compared byte for byte, in the database ("database", else the one in use). ask -> answer:
 * {"do":"save","name","table","sheet":{..},"replace": false}, {"do":"rename","name","to"}, {"do":"drop","name"} -> {"revision": the new one}; {"do":"get","name"} -> {"revision","name","database","table","sheet"};
 * {"do":"list"[,"table"]} -> {"revision","sheets":[{"name","database","table"}]}, those that may be read. "table" null: it is gone. With "revision" a change is only made to that state of the
 * .qvcol (VU_E_CONFLICT). Reading needs select on the table; changing needs grant on it, no open transaction, and that the .qvcol is approved here, as every change of it */
int vdb_code_sheet(Vdb *d, const char *ask, WJBuf *out, char *err, size_t errlen);
/* Commands that are written and run in <name>.qvcol itself, which only Vcol can write (it has header, digests and repair bytes like a .vcol): SQL, document, key and cluster commands in one text, or in
 * several with names ("main" when none is given). vdb_open takes the path of a .qvcol as well: it opens the .vcol beside it, and with "create" makes one that belongs to it. ask -> answer:
 * {"do":"save","name","text"}: in the place of what is there, {"do":"add",..}: behind it, {"do":"drop","name"}, {"do":"clear","name"}: takes the done commands out -> {"revision"};
 * {"do":"get","name"} -> {"revision","approved","name","text", STATES}; {"do":"list"} -> {"revision","approved","texts":[{"name","bytes", STATES}]}. STATES: "done","waiting": how many; "error": null, or why the
 * text cannot be taken apart (a command without its end holds all behind it); "commands":[{"number": from 1,"kind","goes":"vcol"|"qvcol","stays","line","column","length","state":"done"|"waiting"|"always"}].
 * {"do":"run","name","rows": of each answer, 100} -> {"ok","done": now,"before": done by earlier runs,"waiting","error": null or {"message","line","column","length","code"},"commands": as above, with
 * "state":"ok"|"error"|"done": before|"waiting", and "ms","changed","columns","rows","count","notice" of those that ran}. {"do":"again","name","command": its number} -> the same.
 * A run carries out one command after the other. Data goes into the .vcol; triggers, functions, procedures, scripts, users, rights and sheets become objects of the .qvcol. The text stays as it was
 * written: what was carried out is marked as done together with what it changed, and no later run repeats it, also when the power goes in between. Commands that only look, USE and SET ("stays") run every
 * time. At a mistake the run ends: it and all behind it wait. BEGIN .. COMMIT is all or nothing, and is done or not done as a whole. "again" carries out one done command once more, after the USE and SET
 * that stand before it; it stays done, also when it fails now. A command that is changed by "save" counts as a new one; whatever is still there letter by letter stays done, wherever it stands. A text that
 * cannot be taken apart (a quote without its end) is not saved when several done commands would become new ones by that. Done commands count for the 64 MiB that a .qvcol can have.
 * With "revision" everything but get and list only touches that state of the .qvcol (VU_E_CONFLICT). It needs the right to grant on the file, no open transaction, and that the .qvcol is approved here */
int vdb_code_text(Vdb *d, const char *ask, WJBuf *out, char *err, size_t errlen);

/* ================================================================ 7. rights */

/* Users, roles and what they may do lie in <name>.qvcol as well and are made with commands: CREATE USER ann ACCOUNT '1000' KEY 'FINGERPRINT' PASSWORD '..', CREATE ROLE, GRANT select ON t TO ann,
 * REVOKE, SHOW GRANTS. SET RIGHTS says whom they go by: accounts (of the computer, and keys of the network), network (keys only; whoever works here has all rights), passwords (LOGIN), off. From a server: SET RIGHTS passwords AS name PASSWORD '..', a user who may grant.
 * The account that owns the file has all rights until it logs in as somebody. Rights hold for everything that goes through a Vdb. Whoever may read a file that is not sealed can read it
 * with another program as well: against that the file has to be sealed, or to lie behind the network. Triggers, functions and procedures run with all rights, so only who may grant makes them.
 * vdb_as: who is at the other end, for a server, before anything else: "key:FINGERPRINT" or "account:NUMBER"; NULL: this program itself. vdb_login: name NULL logs out.
 * vdb_may: may it do all of this with the table (NULL: with the whole database in use)? 0: is there anything at all that it may do? VU_OK or VU_E_PERM.
 * vdb_whole_file: may who have the file as it is, byte by byte? Only with all rights; also VU_OK for a file without rights, and for one that is no database file */
enum { VDB_MAY_SELECT = 1, VDB_MAY_INSERT = 2, VDB_MAY_UPDATE = 4, VDB_MAY_DELETE = 8, VDB_MAY_CREATE = 16, VDB_MAY_ALTER = 32, VDB_MAY_DROP = 64, VDB_MAY_EXECUTE = 128, VDB_MAY_GRANT = 256 };
int vdb_as(Vdb *d, const char *who, char *err, size_t errlen);
int vdb_login(Vdb *d, const char *name, const char *password, char *err, size_t errlen);
int vdb_may(Vdb *d, const char *table, uint32_t rights, char *err, size_t errlen);
int vdb_whole_file(const char *path, const char *who, char *err, size_t errlen);

/* A program that lets people type commands can have each one looked at before it runs: lang 1 SQL (the text from this command on), 2 a document command as JSON, 3 the first words of a command for
 * keys. Not 0: it is refused with err. For the whole process; NULL: none (utils/settings/settings.h) */
typedef int (*VdbGate)(int lang, const void *text, uint64_t n, char *err, size_t errlen);
void vdb_gate_set(VdbGate g);

#ifdef __cplusplus
}
#endif
#include "sql/sql.h"
#include "nosql/nosql.h"
#endif
