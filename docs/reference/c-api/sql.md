# SQL: `db/sql/sql.h`

Running commands and reading results.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

The functions that run commands are in `db/db.h`; `db/sql/sql.h` has those that only look at a text.

```c
enum { VDB_T_NULL, VDB_T_BOOL, VDB_T_INT, VDB_T_FLOAT, VDB_T_DECIMAL, VDB_T_DATE, VDB_T_TEXT, VDB_T_BYTES,
    VDB_T_JSON };

/* i: bool, int; f: float; p, n: the value as text (bytes: as they are). As a parameter: decimal, date and
 * JSON as text */
typedef struct { int type; int64_t i; double f; const char *p; uint64_t n; } VdbCell;

typedef struct VdbResult VdbResult;
```

## Running

```c
/* one reading command (SELECT, VALUES, WITH) in the SQL of Vcol. In a transaction it sees the changes of
 * the transaction, else one state of the whole file. Every value from outside belongs into params, never
 * into the text: ? is the next one, $2 the second one, :name one with a name */
int vdb_query(Vdb *d, const char *sql, const VdbCell *params, uint32_t nparams, VdbResult **out, char *err,
    size_t errlen);

/* any command: SELECT, INSERT, UPDATE, DELETE, CREATE, ALTER, DROP, BEGIN, SHOW .. A command alone is a
 * transaction of its own; when another writer was faster it is run again. One that fails inside a
 * transaction leaves nothing behind (the transaction must then be rolled back, or taken back to a
 * savepoint). rest: where the next command of the text begins; NULL: more than one command is an error */
int vdb_exec(Vdb *d, const char *sql, const VdbCell *params, uint32_t nparams, const char **rest,
    VdbResult **out, char *err, size_t errlen);

/* for one command: memory (0: 256 MiB), and a flag of the caller that ends it when it is not 0 (NULL:
 * none) */
void vdb_limits(Vdb *d, uint64_t max_memory, const volatile int *stop);
```

What commands there are stands in the [SQL reference](../sql/README.md).

## Results

```c
/* rows added, changed or removed */
uint64_t vdb_result_changed(const VdbResult *s);

/* the last number that a counting column was given, 0: none */
int64_t vdb_result_last_id(const VdbResult *s);

/* what the command did not do as its words say, "" */
const char *vdb_result_notice(const VdbResult *s);

uint64_t vdb_result_rows(const VdbResult *s);
uint32_t vdb_result_cols(const VdbResult *s);
const char *vdb_result_name(const VdbResult *s, uint32_t col);

/* lasts until the next call */
const VdbCell *vdb_result_cell(VdbResult *s, uint64_t row, uint32_t col);

void vdb_result_free(VdbResult *s);

/* 5c. for the ports and the server: whole values in one piece of bytes, so that a language crosses into C
 * once for a batch and not once for a value. Little-endian. A cell: u8 type (VDB_T_), then nothing (NULL),
 * u8 (BOOL), i64 (INT), f64 (FLOAT), or u64 length and bytes. A list of cells: u32 number, cells. A
 * result: u32 columns, u64 rows of all of it, u64 changed, i64 last id, u32 length + bytes of the notice,
 * u32 length + bytes of every name, u64 rows that follow, their cells - goes behind what is in out */
int vdb_pack_result(VdbResult *s, uint64_t from, uint64_t count, WJBuf *out, char *err, size_t errlen);

/* the cells point into p; free(*out) */
int vdb_unpack_cells(const uint8_t *p, uint64_t n, VdbCell **out, uint32_t *count, char *err, size_t errlen);
```

## Parameters

Every value that comes from outside belongs into the parameters, never into the text of the command.

```c
VdbCell p[2] = {{.type = VDB_T_INT, .i = 7}, {.type = VDB_T_TEXT, .p = "Rome", .n = 4}};
VdbResult *r = NULL;
int rc = vdb_query(d, "SELECT name FROM people WHERE id = ? AND city = ?", p, 2, &r, err, sizeof err);
```

### Looking at commands and conditions

```c
int vdb_sql_to_test(const char *sql, int kind, WJBuf *json, char *err, size_t errlen);
int vdb_test_to_sql(const char *json, int kind, WJBuf *sql, char *err, size_t errlen);

/* can this one reading command (SELECT, VALUES, WITH) be read? params: how many parameters it has.
 * vdb_query (db.h) runs it */
int vdb_sql_check(const char *sql, uint32_t *params, char *err, size_t errlen);
```

---

[Back to the overview](README.md)
