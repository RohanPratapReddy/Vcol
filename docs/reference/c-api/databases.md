# Databases: `db/db.h`

Database files, transactions and rules.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Header: `db/db.h`. Link with `libvcol`.
`vcol.h` includes it. Every table in a database file has an address (`vdb_address`) that all functions for [tables](tables.md) take as well.

```c
typedef struct Vdb Vdb;

/* form: which commands the table was made for */
enum { VDB_SQL = 1, VDB_NOSQL = 2 };

/* outer: how its rows are shown first */
enum { VDB_TABLE = 1, VDB_STREAM = 2 };

/* inner: a rule for the columns. Text counts as structured; key columns never count */
enum { VDB_STRUCTURED = 1, VDB_UNSTRUCTURED = 2, VDB_BOTH = 3 };

/* flags: the table expects the companion file, or its triggers (section 6); without them nothing is
 * written */
enum { VDB_F_COMPANION = 2, VDB_F_PROGRAMS = 4 };

/* the vcol.db block of a table. body: JSON {"key","unique","columns","checks","foreign","view","app"}. id,
 * version and time are set by the library */
typedef struct { int form, outer, inner; uint32_t flags; uint8_t id[16]; uint64_t version; int64_t time_ms;
    char *body; uint64_t len; } VdbBlock;

void vdb_block_free(VdbBlock *b);

/* storage: JSON or NULL: {"layout":"contiguous"|"chunked","chunk_bytes","partition_rows","level"} or
 * {"layout":"partitioned","by":"day","kind":"range"|"list"|"hash", "step":"1 month" |
 * 1000,"parts":16,"part":{..}}. cols: names and types; if they have rows, these are the first rows */
typedef struct { const char *name; VdbBlock block; const W5In *cols; uint32_t ncols; const char *storage;
    } VdbTable;

/* with a WAL: a commit is on the disk when the call returns, or a power cut may take the last ones */
enum { VDB_FULL = 0, VDB_NORMAL = 1 };

/* wait_ms: for the writers' lock, 0: ten seconds. no_companion: write although the companion file is
 * missing. UPDATE and DELETE do not write the table again: the old values stay in the file, where nothing
 * names them, until the file was left alone for idle_ms (0: 2 seconds, and more for a large file;
 * UINT32_MAX: never by itself), until a handle that wrote is closed, or until vdb_fold or vdb_vacuum. Then
 * the table is written once without them. keep_days: 0, or for so many days what a change of rows or
 * columns deletes or replaces can be got back, as with W5Write.keep_days: each such change makes a version
 * that ends by itself. Not for the tables of keys (db0, db1, ..). A change that would take every row out
 * of a table is refused then, for that cannot be kept purge_now: they are gone when the call returns;
 * every change of some rows costs as much as the table is large */
typedef struct { uint32_t wait_ms; int durability; int read_only; int create; int no_companion; int purge_now;
    uint32_t idle_ms, keep_days; } VdbOpt;
```

## Opening and closing

```c
/* a new file with one empty database (NULL: "main"), or a plain .vcol file that becomes one: its table is
 * called like the file, and its data stays as it is */
int vdb_init(const char *path, const char *database, char *err, size_t errlen);

/* create = 1: vdb_init when there is no file. A plain .vcol file is opened for reading only: a database
 * "main" with one table, called like the file */
int vdb_open(const char *path, const VdbOpt *o, Vdb **out, char *err, size_t errlen);

/* rolls an open transaction back; empties the WAL when nobody else reads */
int vdb_close(Vdb *d, char *err, size_t errlen);

/* 1: a database file, 0 */
int vdb_is(const char *path);

/* the address of a table; free(). database NULL: "main", that of plain files with several tables */
char *vdb_address(const char *path, const char *database, const char *table);

/* w5set_open of that address */
W5Many *w5set_open_table(const char *path, const char *database, const char *table, int profile, char *err,
    size_t errlen);
```

### Databases in a file

```c
int vdb_db_create(Vdb *d, const char *name, const char *settings /* JSON or NULL: {"form","storage","app"} */,
    char *err, size_t errlen);
int vdb_db_rename(Vdb *d, const char *name, const char *to, char *err, size_t errlen);
int vdb_db_drop(Vdb *d, const char *name, char *err, size_t errlen);

/* [{"name","number","id","tables","rows","bytes","generation"}] */
int vdb_db_list(Vdb *d, WJBuf *out, char *err, size_t errlen);

/* copies a database of another file in. as NULL: the same name */
int vdb_db_attach(Vdb *d, const char *path, const char *name, const char *as, char *err, size_t errlen);

/* into a new file of its own; keep: it also stays here */
int vdb_db_detach(Vdb *d, const char *name, const char *path, int keep, char *err, size_t errlen);

/* the database in which the names of tables below are looked up */
int vdb_use(Vdb *d, const char *name, char *err, size_t errlen);

const char *vdb_using(const Vdb *d);

/* another file for reading in commands: SELECT .. FROM name.table is a table of it. Not while a
 * transaction is open; it is closed with d */
int vdb_link(Vdb *d, const char *name, const char *path, char *err, size_t errlen);
```

### Tables

```c
int vdb_create(Vdb *d, const VdbTable *t, char *err, size_t errlen);

/* new rules. A rule that is new or stricter is tested on all rows first; if one breaks it, nothing
 * changes. if_version: the schema version this is based on, 0: any */
int vdb_alter(Vdb *d, const char *table, const VdbBlock *b, uint64_t if_version, char *err, size_t errlen);

/* takes effect with the next fold */
int vdb_storage(Vdb *d, const char *table, const char *storage, char *err, size_t errlen);

/* in the rules of all tables too; the data is written again */
int vdb_rename_column(Vdb *d, const char *table, const char *from, const char *to, char *err, size_t errlen);

int vdb_rename(Vdb *d, const char *table, const char *to, char *err, size_t errlen);
int vdb_drop(Vdb *d, const char *table, char *err, size_t errlen);

/* [{"name","number","rows","bytes","segments","form",..,"storage","columns","rules"}] */
int vdb_tables(Vdb *d, WJBuf *out, char *err, size_t errlen);

int vdb_block(Vdb *d, const char *table, VdbBlock *out, char *err, size_t errlen);

/* of a partitioned table: of all partitions; < 0: error */
int64_t vdb_rows(Vdb *d, const char *table, char *err, size_t errlen);

/* for all reading functions there are; close it with w5set_close. NULL with an empty err: the table has no
 * rows. In a transaction: as it was at its begin, with its own changes */
W5Many *vdb_table(Vdb *d, const char *table, char *err, size_t errlen);

/* the partitions of a table as JSON [{"name","rows","low","high"}]; each is a table of that name */
int vdb_parts(Vdb *d, const char *table, WJBuf *out, char *err, size_t errlen);

/* a table as a file of its own that every program for .vcol can read */
int vdb_to_plain(Vdb *d, const char *table, const char *path, char *err, size_t errlen);
```

## Queries

Commands of SQL are on the page [SQL](sql.md), those for documents and keys under [Documents and keys](documents-and-keys.md).

## Transactions

```c
/* ops as for w5_apply. A column that an append or upsert leaves out gets its default, or null. Outside a
 * transaction: one of its own */
int vdb_change(Vdb *d, const char *table, const W5Op *ops, uint32_t n, char *err, size_t errlen);

/* immediate: takes the writers' lock now, so the commit cannot conflict */
int vdb_begin(Vdb *d, int immediate, char *err, size_t errlen);

int vdb_savepoint(Vdb *d, const char *name, char *err, size_t errlen);
int vdb_release(Vdb *d, const char *name, char *err, size_t errlen);

/* to NULL: all of it */
int vdb_rollback(Vdb *d, const char *to, char *err, size_t errlen);

/* VU_E_CONFLICT: somebody changed the same rows (other rows of the table are no conflict): nothing was
 * done, begin again */
int vdb_commit(Vdb *d, char *err, size_t errlen);

/* the next value for a whole number column: one more than the largest, or than the last one given out.
 * Gaps are allowed */
int vdb_next_id(Vdb *d, const char *table, const char *column, uint64_t count, int64_t *first, char *err,
    size_t errlen);

/* changes whenever somebody has committed */
uint64_t vdb_data_version(Vdb *d);

/* the state of every table of every database of the file: it differs as soon as somebody has changed that
 * table. Cheap: nothing of the tables is read. *notes: the same for what stands beside them (views,
 * comments) */
typedef struct { char *database, *table; uint8_t id[16]; uint64_t state; } VdbMark;

int vdb_marks(Vdb *d, VdbMark **out, uint32_t *n, uint64_t *notes, char *err, size_t errlen);
void vdb_marks_free(VdbMark *m, uint32_t n);
```

## Rules

What the block of a table can hold stands under [Database files](../../formats/layouts/database.md).

```c
/* tests the rows of a batch against not_null, values, shape and checks (not keys, which need the table).
 * bad: a byte per row, or NULL -> how many rows are bad, < 0: error */
int64_t vdb_check(const VdbBlock *b, const W5In *cols, uint32_t n, uint8_t *bad, char *err, size_t errlen);

/* every rule on every row. table NULL: all tables of all databases. report:
 * [{"database","table","rule","row","detail"}] -> how many rows break one, < 0: error */
int64_t vdb_verify(Vdb *d, const char *table, WJBuf *report, char *err, size_t errlen);

/* the rows that the last vdb_exec was refused for, beside its message, which names only the first:
 * {"faults":[{"database","table","kind","rule","text",..,"values"}],"total","more"}; -> how many are
 * listed, 0 when it was refused for something else. kind: "not_null", "values", "shape", "check" (with
 * "test", its text), "key", "unique", "foreign" (the value is not in the table "other"), "referenced"
 * (rows of "other" still point to it). "columns": the ones the rule is about. "given": which of the rows
 * that the command brought, from 0; "row": its place in the table; each only when it is known. "values":
 * of these columns and of the key, as text, null: no value or none that is text; without the right to read
 * the table there are none. At most 20 are listed, "total" counts them; "more": rows behind them were not
 * looked at. */
int vdb_faults(Vdb *d, WJBuf *out);

/* what does not belong inside: {"triggers","views","checks","rights",...} of one table (table NULL: of the
 * database), as JSON. Nothing of it is ever run: these are notes. What runs is in 7. get -> 1: there, 0:
 * nothing said, VU_E_CONFLICT: it was made for another table. stale (may be NULL): 1 when the rules inside
 * changed since */
int vdb_note_get(Vdb *d, const char *table, WJBuf *out, int *stale, char *err, size_t errlen);

int vdb_note_set(Vdb *d, const char *table, const char *json /* NULL: takes it out */, char *err,
    size_t errlen);
```

### Programs: triggers, functions, procedures and scripts

```c
/* They are made with commands (CREATE FUNCTION ..) and lie in <name>.qvcol beside the file. What was made
 * here runs at once; a file of programs that came from elsewhere, or that was changed by something else
 * than Vcol, runs only after it was approved once on this computer. Until then everything can be read, and
 * tables with triggers are not written. vdb_code_list:
 * {"revision","approved","hash","objects":[{"kind","name","database","table","off","text"}]}, with text =
 * 0 without the texts. vdb_code_approve: hash is the one of the state that the user was shown.
 * vdb_code_put: a CREATE [OR REPLACE] command; revision: the state it was made from (VU_E_CONFLICT when
 * somebody was faster), -1: whichever. vdb_code_check: {"ok":true,"kind","name"} or
 * {"ok":false,"line","column","length","message"}; nothing is saved, nothing runs */
int vdb_code_list(Vdb *d, int text, WJBuf *out, char *err, size_t errlen);

int vdb_code_approve(Vdb *d, const char *hash, char *err, size_t errlen);
int vdb_code_put(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen);
int vdb_code_drop(Vdb *d, const char *kind, const char *name, int64_t revision, char *err, size_t errlen);
int vdb_code_check(const char *text, WJBuf *out, char *err, size_t errlen);

/* Going through a program: step is called before each of its steps, in the thread that runs the command;
 * while it does not return, the program stands still. Anything but 0 stops the program, and with it the
 * command. step NULL: no more. vdb_code_state, only from within step: the calls, the inner one first:
 * [{"kind","name","line","column","values":{name: value}}], a row (NEW, OLD, of a loop) is an object. Who
 * only tries something runs it between BEGIN and ROLLBACK: then nothing stays, and AFTER COMMIT does not
 * happen */
void vdb_code_watch(Vdb *d, int (*step)(void *who, Vdb *d), void *who);

int vdb_code_state(Vdb *d, WJBuf *out, char *err, size_t errlen);

/* For a tool that edits programs. Places are lines and columns from 1 and lengths, in characters.
 * vdb_code_look: a text of one program or of many commands (a script), nothing runs:
 * {"ok","kind","name","head","errors":[up to 20: {"line","column","length","message"}],
 * "commands":[{"kind","name",place}], "words":[{"kind",place}],"missing":[{"kind","name",place}]};
 * missing: tables, functions and procedures that are not in the file (d NULL: not looked at). head:
 * {"time","events","columns","table","each","condition"} of a trigger,
 * {"parameters":[{"name","mode","type"}],"returns"} of the others. vdb_code_list gives it too, of a script
 * the number of commands vdb_code_set: the text with other settings:
 * {"name","time","events","columns","table","each","condition","parameters","returns","body"}, those that
 * are named; everything else stays, comments too -> {"text"} vdb_code_alter: {"kind","name","to": new
 * name,"off": true | false} as one change; to and off can come together. Rights go with the new name,
 * texts that name it do not change: vdb_code_uses shows them vdb_code_uses: kind table, function,
 * procedure or script -> {"uses":[{"kind","name","database",place}]} vdb_code_import: CREATE commands of
 * programs, one after the other: all, or none vdb_code_changes: what is different from the state approved
 * last on this computer: {"known","approved","revision","was_revision","objects":[{as in the
 * list,"state":"new"|"changed"|"gone","was","was_off"}]} */
int vdb_code_look(Vdb *d, const char *text, WJBuf *out, char *err, size_t errlen);

int vdb_code_set(const char *text, const char *settings, WJBuf *out, char *err, size_t errlen);
int vdb_code_alter(Vdb *d, const char *spec, int64_t revision, char *err, size_t errlen);
int vdb_code_uses(Vdb *d, const char *kind, const char *name, WJBuf *out, char *err, size_t errlen);
int vdb_code_import(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen);

/* GRANT and REVOKE, of rights and of roles, one after the other as one change: all, or none. An error
 * begins with "command N, at line M: " */
int vdb_code_rights(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen);

int vdb_code_changes(Vdb *d, WJBuf *out, char *err, size_t errlen);

/* A test run: from on to off nothing is saved. BEGIN, COMMIT and ROLLBACK of the commands work on what
 * they would see; each COMMIT, and the triggers that would run after it, are listed:
 * {"not_done":[{"what":"commit"} | {"what":"trigger","name","database","table","times"}]}. Commands that
 * use other files or change programs and rights are refused */
int vdb_trial(Vdb *d, int on, WJBuf *out, char *err, size_t errlen);

/* A run that is looked at from outside, with a handle and a thread of its own, in this process. ask:
 * {"do":"start","text","database","trial": true,"pause": false,"breaks":[{"line"} |
 * {"kind","name","line"}],"rows": 100}; then with "run": look ("seq": what was seen, "ms": wait for
 * something newer), go, into, over, out (each with "until": a place), pause (a run that is going), more,
 * breaks, stop, end. The answer is always
 * {"run","seq","state":"running"|"paused"|"done","reason","pausing","left","at","trial","commands":[..],"calls":
 * as vdb_code_state,"not_done"}. A pause ends after 60 seconds, and with it the run, unless "more" is said */
int vdb_code_step(Vdb *d, const char *ask, WJBuf *out, char *err, size_t errlen);

/* Sheets: saved views of blocks (steps, a chart, parameters ..), a JSON object with a name, about one
 * table. Vcol keeps the object and does not look inside; nothing runs from it, so reading needs no
 * approval. Names are compared byte for byte, in the database ("database", else the one in use). ask ->
 * answer: {"do":"save","name","table","sheet":{..},"replace": false}, {"do":"rename","name","to"},
 * {"do":"drop","name"} -> {"revision": the new one}; {"do":"get","name"} ->
 * {"revision","name","database","table","sheet"}; {"do":"list"[,"table"]} ->
 * {"revision","sheets":[{"name","database","table"}]}, those that may be read. "table" null: it is gone.
 * With "revision" a change is only made to that state of the .qvcol (VU_E_CONFLICT). Reading needs select
 * on the table; changing needs grant on it, no open transaction, and that the .qvcol is approved here, as
 * every change of it */
int vdb_code_sheet(Vdb *d, const char *ask, WJBuf *out, char *err, size_t errlen);

/* Commands that are written and run in <name>.qvcol itself, which only Vcol can write (it has header,
 * digests and repair bytes like a .vcol): SQL, document, key and cluster commands in one text, or in
 * several with names ("main" when none is given). vdb_open takes the path of a .qvcol as well: it opens
 * the .vcol beside it, and with "create" makes one that belongs to it. ask -> answer:
 * {"do":"save","name","text"}: in the place of what is there, {"do":"add",..}: behind it,
 * {"do":"drop","name"}, {"do":"clear","name"}: takes the done commands out -> {"revision"};
 * {"do":"get","name"} -> {"revision","approved","name","text", STATES}; {"do":"list"} ->
 * {"revision","approved","texts":[{"name","bytes", STATES}]}. STATES: "done","waiting": how many; "error":
 * null, or why the text cannot be taken apart (a command without its end holds all behind it);
 * "commands":[{"number": from
 * 1,"kind","goes":"vcol"|"qvcol","stays","line","column","length","state":"done"|"waiting"|"always"}].
 * {"do":"run","name","rows": of each answer, 100} -> {"ok","done": now,"before": done by earlier
 * runs,"waiting","error": null or {"message","line","column","length","code"},"commands": as above, with
 * "state":"ok"|"error"|"done": before|"waiting", and "ms","changed","columns","rows","count","notice" of
 * those that ran}. {"do":"again","name","command": its number} -> the same. A run carries out one command
 * after the other. Data goes into the .vcol; triggers, functions, procedures, scripts, users, rights and
 * sheets become objects of the .qvcol. The text stays as it was written: what was carried out is marked as
 * done together with what it changed, and no later run repeats it, also when the power goes in between.
 * Commands that only look, USE and SET ("stays") run every time. At a mistake the run ends: it and all
 * behind it wait. BEGIN .. COMMIT is all or nothing, and is done or not done as a whole. "again" carries
 * out one done command once more, after the USE and SET that stand before it; it stays done, also when it
 * fails now. A command that is changed by "save" counts as a new one; whatever is still there letter by
 * letter stays done, wherever it stands. A text that cannot be taken apart (a quote without its end) is
 * not saved when several done commands would become new ones by that. Done commands count for the 64 MiB
 * that a .qvcol can have. With "revision" everything but get and list only touches that state of the
 * .qvcol (VU_E_CONFLICT). It needs the right to grant on the file, no open transaction, and that the
 * .qvcol is approved here */
int vdb_code_text(Vdb *d, const char *ask, WJBuf *out, char *err, size_t errlen);
```

## Maintenance

```c
/* small commits go to path.wal, with one flush */
int vdb_wal(Vdb *d, int on, char *err, size_t errlen);

/* what is in the WAL goes into the file */
int vdb_checkpoint(Vdb *d, char *err, size_t errlen);

/* one table: its old bytes are dead, and overwritten once nobody reads them */
int vdb_fold(Vdb *d, const char *table, const W5Write *w, char *err, size_t errlen);

/* the file without dead bytes, every table in one piece. into: as another file, this one stays */
int vdb_vacuum(Vdb *d, const char *into, char *err, size_t errlen);

/* another name for a file, a database or a plain one, on the same disk. Its programs and rights (.qvcol),
 * history and signatures go along; a file that is there is never replaced (VU_E_EXISTS). VU_E_BUSY:
 * somebody reads it. Not for files that others know by their name: those of a set, versions, replicas */
int vdb_move(const char *path, const char *to, char *err, size_t errlen);

/* {"bytes","live","dead","waiting","wal","generation","databases","tables","deleted"}; dead: what
 * vdb_vacuum gives back, new rows do not go there; waiting: dead bytes that still hold old values because
 * somebody reads; deleted: about how many of the live bytes belong to deleted rows, which become dead when
 * the table is written again */
int vdb_state(Vdb *d, WJBuf *out, char *err, size_t errlen);
```

### Calls that have only names as arguments

```c
/* the calls that have only names as arguments. a, b: text or NULL; out: JSON where there is some. VERIFY
 * returns how many rows break a rule */
enum { VDB_DO_USE = 1, VDB_DO_BEGIN, VDB_DO_BEGIN_NOW, VDB_DO_COMMIT, VDB_DO_ROLLBACK /* a: savepoint */,
    VDB_DO_SAVEPOINT, VDB_DO_RELEASE, VDB_DO_WAL_ON, VDB_DO_WAL_OFF, VDB_DO_CHECKPOINT,
    VDB_DO_VACUUM /* a: into */, VDB_DO_VERIFY /* a: table */, VDB_DO_STATE, VDB_DO_DATABASES, VDB_DO_TABLES,
        VDB_DO_CREATE_DB /* b: settings */, VDB_DO_RENAME_DB, VDB_DO_DROP_DB,
    VDB_DO_RENAME, VDB_DO_DROP, VDB_DO_FOLD, VDB_DO_BLOCK /* a: table; out: its rules */,
        VDB_DO_TO_PLAIN /* a: table, b: path */,
    VDB_DO_CODE_LIST /* a: anything: with the texts */, VDB_DO_CODE_APPROVE /* a: hash */,
        VDB_DO_CODE_PUT /* a: text, b: revision or NULL */, VDB_DO_CODE_DROP /* a: kind, b: name */,
        VDB_DO_CODE_CHECK /* a: text */,
    VDB_DO_LOGIN /* a: name, NULL: out; b: password */,
    VDB_DO_CODE_LOOK /* a: text */, VDB_DO_CODE_SET /* a: text, b: settings */, VDB_DO_CODE_CHANGES,
        VDB_DO_CODE_USES /* a: kind, b: name */, VDB_DO_CODE_ALTER /* a: {"kind","name","to","off"},
        b: revision or NULL */,
    VDB_DO_CODE_IMPORT /* a: commands, b: revision or NULL */, VDB_DO_TRIAL /* a: anything: begin,
        NULL: end */, VDB_DO_CODE_STEP /* a: {"do",..} */, VDB_DO_CODE_RIGHTS /* a: commands,
        b: revision or NULL */, VDB_DO_CODE_SHEET /* a: {"do",..} */, VDB_DO_CODE_TEXT /* a: {"do",..} */,
        VDB_DO_FAULTS };

int64_t vdb_do(Vdb *d, int what, const char *a, const char *b, WJBuf *out, char *err, size_t errlen);
```

## Backup

```c
/* one state of the whole file, WAL included, while others go on */
int vdb_backup(const char *path, const char *dst, char *err, size_t errlen);
```

### Dumps of other databases and workbooks

```c
enum { VDB_AUTO, VDB_POSTGRES, VDB_MYSQL, VDB_SQLITE, VDB_MONGO, VDB_REDIS };

typedef struct {
    int kind;                                   /* VDB_AUTO: from the first bytes (import) */
    /* the first value that cannot be kept as it is ends the conversion */
    int strict;
    /* import: the name when the dump has none; export: this one (NULL: the only one, or all) */
    const char *database;
    /* import: the one database of the dump gets this name, whatever the dump calls it */
    const char *target;
    const char *const *tables; uint32_t ntables;        /* 0: all */
    uint64_t batch_rows;                        /* 0: 65536 */
    uint64_t max_value, max_tables;             /* limits for files from others; 0: 1 GiB, 100000 */
    const W5Write *w;
    /* export: only these rows and columns of one table (then tables has one name, or the file has one
     * table): also from older versions, from files of others and from encrypted plain files. Its keys,
     * checks and defaults go along where they still hold, else the report names them */
    const VuReadOpt *read;
    /* export: a file of that name is replaced when the dump is whole; a folder never */
    int replace;
} VdbConvert;

/* a dump into a database file: SQL text of pg_dump, mysqldump or sqlite3 (.dump), a database file of
 * SQLite itself, a folder or .bson file of mongodump, JSON lines of mongoexport, a Redis append-only file. dst: a new file, or one that exists
 * and gets further databases. All of it, or nothing. No statement of a dump is ever run. report: JSON;
 * statements that were left out go to dst.import/other.sql, word for word */
int vdb_import(const char *dump, const char *dst, const VdbConvert *o, WJBuf *report, char *err, size_t errlen);

/* a database file or a plain file as a dump: SQL text for psql, mysql or sqlite3, a folder for
 * mongorestore, commands for redis-cli --pipe */
int vdb_export(const char *src, const char *dump, const VdbConvert *o, WJBuf *report, char *err, size_t errlen);

/* workbooks of Excel (w5_read_xlsx, w5_xlsx_new in vcol.h say what becomes of the cells). All of it, or
 * nothing. report: {"sheets": [{"sheet", "table", "rows", "columns", "errors"}]}; errors: cells like #N/A,
 * which became nulls */
typedef struct {
    /* in: one sheet (NULL: the first one that is not hidden), or every sheet with something in it as a
     * table of its name; no_names: the first row is data */
    const char *sheet; int every, no_names;
    /* in: the name of the table (NULL: that of the workbook); with one of them, or every, a new dst
     * becomes a database file, else a plain file. out: database */
    const char *table, *database;
    /* in: with table or every a plain file with several tables, no database. One that is there gets more
     * tables without it, too */
    int plain;
    const char *const *tables; uint32_t ntables;/* out: these tables, each one a sheet (0: all) */
    /* out: only these columns; at most so many rows of every table (0: all) */
    const char *const *columns; uint32_t ncolumns; uint64_t limit;
    /* out: texts of more than 32767 characters are cut off, else they are an error; replace: a file of
     * that name */
    int cut, replace;
} VdbExcel;

/* dst: a new file, or a database file that gets more tables */
int vdb_excel_in(const char *book, const char *dst, const VdbExcel *o, WJBuf *report, char *err, size_t errlen);

/* src: a database file, or a plain file */
int vdb_excel_out(const char *src, const char *book, const VdbExcel *o, WJBuf *report, char *err,
    size_t errlen);
```

---

[Back to the overview](README.md)
