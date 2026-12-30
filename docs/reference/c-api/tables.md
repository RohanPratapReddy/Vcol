# Tables: `vcol.h`, `utils/utils.h`

Write, read and change tables.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Header: `vcol.h`. Link with `libvcol`.
It includes `utils/utils.h` and `db/db.h`.

Examples stand on the page for [C and C++](../../sdk/c.md).

### Columns to write

One `W5In` is one column. Fill it with zeros and set only the fields that its kind needs.

```c
/* The columns a user gives -> the stored columns and row spaces of a version 5 file. The input refers to
 * the caller's memory; nothing is copied until the stored columns are made. */
enum { W5I_NUMBERS, W5I_DATETIME, W5I_TEXT, W5I_CHAR, W5I_DECIMAL, W5I_LABELS, W5I_DOCS, W5I_TABLE, W5I_ARRAY,
    W5I_FILES, W5I_CLIPS, W5I_URL, W5I_EMAIL, W5I_PHONE, W5I_TREE, W5I_GRAPH, W5I_MACHINE, W5I_CODE,
       W5I_STRUCT, W5I_COMPLEX, W5I_FRACTION, W5I_BYTES, W5I_ENUM };

#define W5T_TEXT 0x90
#define W5T_JSON 0xEA
#define W5T_YAML 0xEB
#define W5T_AV 0xE7
#define W5T_TABLE 0xEC
#define W5T_TREE 0xED
#define W5T_GRAPH 0xEE
#define W5T_MACHINE 0xEF
#define W5T_CODE 0xF0
#define W5T_STRUCT 0xF1
#define W5T_ENUM 0xF2

/* whole Vcol files, one in each row: W5I_FILES with this code */
#define W5T_VCOL 0xF3

#define W5T_BYTE 0x80                            /* one byte, or n of them, per row */
#define W5T_BYTES 0x99                           /* any number of bytes */

/* two numbers, real and imaginary: 0xA1 .. 0xA3 floats, 0xA8 .. 0xAB with sign, 0xAC .. 0xAF without. A
 * fraction of two numbers without sign: 0xB0 .. 0xB3 */
#define W5T_IS_COMPLEX(d) (((d) >= 0xA1 && (d) <= 0xA3) || ((d) >= 0xA8 && (d) <= 0xAF))

#define W5T_IS_FRACTION(d) ((d) >= 0xB0 && (d) <= 0xB3)

/* made of columns of their own, one row each: fields; re, im; neg, num, den */
#define W5T_IS_STRUCT(d) ((d) == W5T_STRUCT || W5T_IS_COMPLEX(d) || W5T_IS_FRACTION(d))

#define W5T_DECIMAL 0xC0004000u

typedef struct {
    int code;                                   /* 0xE1 image .. 0xE6 tensor */
    char ek; int ew;                            /* element: 'i' 'u' 'f', width */
    const void *data; uint32_t ndim;
    /* one shape for all rows, or one per row (NULL rows have any) */
    const uint32_t *shape, *shapes;
    int lossy; double max_rmse;
    int has_similarity; double similarity;
} W5Arr;

typedef struct W5In {
    int kind;
    const uint8_t *name; uint32_t name_len;
    uint64_t rows; const uint8_t *valid;
    char nk; int nw; const void *values;        /* numbers: 'i' 'u' 'f' 'b' and width; datetime: int64 */
    int unit;                                   /* datetime: 0 .. 9 */
    const uint8_t *bytes; const uint64_t *ends; /* text, documents, tables, files */
    const uint32_t *codes;                      /* chars (code points), labels */
    int places;                                 /* decimals (values: int64) */
    const uint8_t *lbytes; const uint64_t *lends; uint32_t nlevels; int ordered;
    int yaml, mode;                             /* documents: mode 0 text, 1 shredded, 2 hashed */
    /* 1: keep verbatim YAML comments/formatting in "vcol.rawyaml" */
    int lossless_yaml;
    const uint8_t *key; uint32_t key_len;       /* hashed: the key column */
    const uint8_t *types; uint64_t types_len;   /* documents: typed paths; tables: column types (JSON) */
    W5Arr arr, audio;                           /* arrays, files (arr.code), clips (video, audio) */
    double fps, sample_rate; int has_fps, has_rate;
    const struct W5TreeIn *tree;                /* trees: utils/graphs/graph.h */
    const struct W5GraphIn *graph;              /* graphs, the same */
    const struct W5MachineIn *machine;          /* state machines: utils/statemachine/statemachine.h */
    const struct W5CodeIn *code;                /* code, which nothing runs: utils/graphs/code.h */
    /* structs, complex numbers and fractions: their parts, columns with the same rows. A struct: its fields,
        by their names. Complex: re and im, two columns of numbers of one type, or two vectors,
        matrices or tensors of one shape. Fraction: neg (bool), num and den (both u1, u2, u4 or u8);
        it is reduced when it is written. Under a null the parts may hold anything, but for trees, graphs,
        machines and code, which are null or empty there */
    const struct W5In *field; uint32_t nfield;
    const uint8_t *sname; uint32_t sname_len;          /* structs: the name of the type ("Point"), or nothing */
    /* bytes: nw = how many each row has (values: rows x nw of them), or nw 0: any number (bytes, ends) */
    /* enum: codes, and all names there may be in lbytes, lends,
        nlevels. A row cannot have a name that is not in the list,
        or one that was withdrawn (with old_names 1: it may, for rows that were there before) */
    /* per name: 1 = withdrawn (NULL: none is); its own number (NULL: they have none) */
    const uint8_t *states; const int64_t *numbers;
    int old_names;
    /* 1: a list that only says how something is undone (what changed, and where): it is stored as it is,
     * as the lists of a step are (W5Step.list) */
    int plain;
    /* of trees, graphs, machines, code and those with parts, when they were read from a file: the values
     * as JSON, to look at. The writer does not need them */
    const uint8_t *text; const uint64_t *text_ends;
} W5In;
```

### Options of a write or change

`w5_write_defaults` sets the usual values.

```c
typedef struct {
    int level;                    /* default 3; < 0: nothing is compressed */
    int optimize;                 /* 0, 1 size, 2 best */
    double read_speed;            /* MB/s, default 100 */
    uint64_t chunk_bytes;         /* 0 or at most 8 MiB */
    uint64_t partition_rows;      /* default 2^20 */
    int threads, vocabulary;      /* vocabulary: -1 with optimize, 0, 1 */
    /* equal stretches of values inside trees, graphs and state machines. 0: stored once where the file
     * gets smaller, 1: never, -1: wherever there are any */
    int no_sharing;
    int filters;                  /* default 1 */
    const uint8_t *cluster_by; uint32_t cluster_len;
    const W5Ext *ext; uint32_t next;
    const W5Event *events; uint32_t nevents;
    int collection;
    const uint8_t *seed;          /* tests: 16 bytes for the key index */
    /* with cluster_by: the rows are sorted already, order[r] is the row number row r had before */
    const uint64_t *order;
    /* seconds, 0: none. Passes of more effort (optimize 0, 1, 2) while time is left; the smallest file is
     * kept. A pass that runs out of time finishes with leaf coders. Files then depend on the speed of the
     * machine */
    double budget;
    /* column names to build an optional "vcol.hashdir" extension record for (NULL = off) */
    const char *const *hash_dir;
    uint32_t nhash_dir;
    uint8_t fec_pct;              /* optional systematic Cauchy RS FEC redundancy percentage (0 = off, 1..50) */
    uint32_t max_shred_cols;      /* max promoted W5R_PATH columns per document column (0 = default 256) */
    /* changes of a file (w5_update, w5_delete, w5_delete_rows, w5_upsert, w5_append, w5_append_columns,
        w5_drop_columns, w5_restore) */
    int versioned;                /* 0: permanent, old values are not kept; 1: this change keeps a version */
    const struct W5Scope *scope;  /* with versioned = 1: which of the touched cells to keep (NULL: all) */
    const char *scope_name;       /* or a scope saved in the file */
    const char *version_label;    /* a text stored with the version */
    /* when old values that no version keeps leave the file. Nobody can read them from the moment the call
     * returns. W5_PURGE_AUTO (what w5_write_defaults sets): the bytes go in one rewrite when the file was
     * left alone for a while, when the program ends, before the file is signed or sealed, when many
     * changes wait, or with w5_compact; a copy never has them. A program that was killed leaves them until
     * the file is changed again; `vcol stat` says so. A table of a database, named by its address: when
     * the call returns. W5_PURGE_NOW: always when the call returns. W5_PURGE_LATER: as AUTO, for a table
     * of a database too */
    int purge;
    /* 0: off. n: what a change deletes or replaces can be got back for n days: it makes a version that
     * ends by itself (versioned = 1 beside it: that version ends too). Afterwards nobody can open it, and
     * the next clean-up takes its values out of the file; while an older version that does not end is
     * still there, it stays with it. New rows alone make no version. The clock of the computer counts */
    uint32_t keep_days;
    uint32_t max_changes;         /* change segments that may wait before a change folds them in (0: 64) */
    uint64_t *version_made;       /* out: the number of the new version */
    /* 1: a safe file for w5set_open_safe and the Rust reader: nothing compressed, the same bytes for the
     * same input. Column kinds and options outside of that class are refused. Tables of a database file
     * can be safe too ("storage": {"safe": true}), and a safe table can be changed in place, but it keeps
     * no old values: no versions */
    int safe;
    /* 1: a safe file also holds the SHA-256 of every group of chunks (vcol.hashes), so that a part of it
     * can be read and checked without the rest */
    int hashes;
    /* 1: Intel QAT finds the repetitions for zstd (levels 1 to 12): the same values, but other bytes than
     * without it. The write fails where there is no such device. Not together with safe */
    int qat;
    /* 1, with cluster_by: the rows stay sorted and nobody can know any more how they were given: the
     * hidden column with their old numbers (up to about 2.5 bytes a row) is not stored. When a sorted file
     * is written again (w5_compact), it loses that column too */
    int forget_order;
    /* of a new file: 256 + the bits VCOL_MAY_*, so that it is never open to more, not even for a moment; +
     * 512: no versions inside it. 0: all are allowed, and a file that takes the place of another keeps
     * those of the other. Later: vcol_perms_change (utils/perms/perms.h) */
    uint32_t permissions;
    /* 1: new rows or values of an enum may bring names behind those the column has, and withdraw names
     * (W5In.states). 0: such a change is refused */
    int new_names;
    /* 1: JPEG files in columns of images are stored as Lepton files where that is smaller: about a fifth
     * less, back byte for byte, but every read makes the file again. A table that has such files keeps
     * this when it is folded or compacted. Not together with safe */
    int lepton;
} W5Write;

enum { W5_PURGE_NOW = 0, W5_PURGE_LATER = 1, W5_PURGE_AUTO = 2 };

/* a scope: cells = rows x columns, several parts together. Rows by id (w5set_row_ids), by tests on
 * columns, or both. A name "doc.orders[].sku" of a document column doc and a path in it means the
 * documents whose value at that path changes; the version keeps those documents whole - op: W5_OP_* */
typedef struct { const char *col; uint8_t op; const uint8_t *val; uint64_t val_len; const uint8_t *val2;
    uint64_t val2_len; } W5ScopeTest;

/* NULL rows, 0 cols: all */
typedef struct { const uint64_t *rows; uint64_t nrows; const char *const *cols; uint32_t ncols;
    const W5ScopeTest *tests; uint32_t ntests; } W5ScopePart;

typedef struct W5Scope { const W5ScopePart *parts; uint32_t nparts; } W5Scope;

/* name: column NUL path. table: 1 + the id of its table in a file with a table list, else 0 */
typedef struct { uint32_t number; uint8_t kind; uint32_t was, now; uint64_t rows; const uint8_t *name;
    uint32_t name_len; uint32_t table; } W5Event;

/* column: -1 or a column number. table: 1 + the id of the table that a record without a column is for,
 * only in a file with a table list */
typedef struct { const uint8_t *name; uint32_t name_len; int32_t column; int critical, follows;
    const uint8_t *data; uint64_t len; uint32_t table; } W5Ext;
```

### Values that were read

```c
/* Reading a version 5 file: the stored columns put together into the values of the named columns, as flat
 * arrays. The core (vcol9v5.c) gives the rows of stored columns; this file makes texts, labels, documents,
 * nested tables, arrays and clips of them. A W5R is not safe for use by two threads at once. */
enum { W5V_NUMBERS = 1, W5V_DATETIME, W5V_DECIMAL, W5V_CHAR, W5V_LABELS, W5V_BYTES, W5V_ARRAY, W5V_CLIPS };

/* values of rows [start, start + count) of one column. Everything is owned by the value (w5v_free) but the
 * label names, which belong to the file. */
typedef struct W5Val {
    int kind;                       /* W5V_* */
    uint32_t dtype;                 /* the type code of the column */
    uint64_t rows;
    uint8_t *valid;                 /* NULL: no nulls; else one byte per row, 0 = null */
    /* NUMBERS (k 'i' 'u' 'f' 'b'), DATETIME (int64, INT64_MIN = none), DECIMAL (int64 = value * 10^places),
        CHAR (u32 code points), LABELS (u32 codes) */
    uint8_t *data; int w; char k; int unit, places;
    /* BYTES: texts (UTF-8), files, documents and nested tables as JSON text, and plain bytes (dtype W5T_BYTE,
        W5T_BYTES); row r is bytes[ends[r-1] .. ends[r]) */
    /* json: the texts are JSON (documents, nested tables, structs, complex numbers, fractions) */
    uint8_t *bytes; uint64_t *ends; int json;
    uint8_t *formats;               /* files: the format of every file (w5_format_name), 0 for none */
    /* LABELS: the names of the codes: code c is lbytes[lends[c-1] .. lends[c]) */
    const uint8_t *lbytes; const uint64_t *lends; uint32_t nlevels;
    /* ARRAY: elements of kind k and width w back to back, every row in C order; shape: of every row (fixed),
        else shapes[r * ndim ..] (0s for a null row) */
    uint32_t ndim, shape[8]; uint32_t *shapes; int fixed;
    struct W5Val *video, *audio;    /* CLIPS */
    /* LABELS of an enum: per name 1 = withdrawn; its own number (NULL: they have none) */
    const uint8_t *states; const int64_t *numbers;
} W5Val;

void w5v_free(W5Val *v);
```

### Copies of columns

```c
/* sort order of the rows by one input column (stable; nulls last) -> malloc'ed row numbers, or NULL with
 * err */
uint64_t *w5b_order(const W5In *c, char *err, size_t errlen);

/* the input with its rows in this order: the copies live in *keep (free with w5b_keep_free) */
typedef struct { void **p; uint32_t n, cap; } W5Keep;

int w5b_permute(const W5In *c, const uint64_t *order, W5In *out, W5Keep *keep, char *err, size_t errlen);

/* a copy that shares nothing with c */
int w5b_copy(const W5In *c, W5In *out, W5Keep *keep, char *err, size_t errlen);

void w5b_keep_free(W5Keep *k);
```

## Writing

### A whole table

```c
void w5_write_defaults(W5Write *w);
int w5_write(const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);

/* May a file of data, or one that another program is to read, be called so? 0, or VU_E_ARG (-1):
 * "Config.vcol" is the name of the settings of a folder and "*.pkg.vcol" that of packages. Asks also where
 * a link leads to and what is there already. Whoever writes a file for somebody else without the calls
 * below (fopen) asks this first */
int vcol_name_free(const char *path, char *err, size_t errlen);
```

### With checks, modes and rejected rows

The functions `vu_` work with rows in batches. A file appears whole under its name or not at all.

```c
/* CREATE: the name must be free; that is decided at the end, by the file system */
enum { VU_CREATE, VU_REPLACE, VU_APPEND, VU_UPSERT };

/* a file that appears under its name at once, or not at all: write the file s->tmp, then commit */
typedef struct { char *path, *tmp; } VuStage;

int vu_stage_open(const char *path, VuStage *s, char *err, size_t errlen);

/* mode: VU_CREATE or VU_REPLACE. if_match: an ETag (part 5) the file must still have, or NULL. commit and
 * abort both free the stage */
int vu_stage_commit(VuStage *s, int mode, const char *if_match, char *err, size_t errlen);

void vu_stage_abort(VuStage *s);

typedef struct {
    int mode;                                   /* VU_CREATE .. */
    const char *key;                            /* VU_UPSERT: the key column */
    const W5Write *w;                           /* or NULL */
    const char *if_match;                       /* VU_REPLACE: an ETag */
    const struct VuMask *masks; uint32_t nmasks;
} VuWriteOpt;

typedef struct VuWriter VuWriter;
int vu_writer_open(const char *path, const VuWriteOpt *o, VuWriter **out, char *err, size_t errlen);
int vu_writer_push(VuWriter *w, const VuBatch *b, char *err, size_t errlen);

/* CREATE and REPLACE: nothing is seen before finish. APPEND and UPSERT: rows go out in batches, and what
 * is out stays, also after abort - frees w, also on failure; m may be NULL */
int vu_writer_finish(VuWriter *w, VuMetrics *m, char *err, size_t errlen);

void vu_writer_abort(VuWriter *w);

/* the rows of several files, in this order, into one; the first file says what the columns are: one that a
 * later file lacks becomes nulls there, one that only a later file has is an error. One file: a copy with
 * other options, columns or rows */
int vu_merge(const char *const *srcs, uint32_t n, const char *dst, const VuReadOpt *ro, const VuWriteOpt *wo,
    VuMetrics *m, char *err, size_t errlen);

/* one file into prefix-00000.vcol, ... of at most part_rows rows -> *parts of them. When it fails, the
 * parts it made are removed */
int vu_split(const char *src, const char *prefix, uint64_t part_rows, const VuReadOpt *ro, const W5Write *w,
    uint32_t *parts, char *err, size_t errlen);

/* which files to merge: neighbours are put together up to target bytes; group[k] is the group of file k ->
 * number of groups. A group of one file needs no work */
uint32_t vu_pack_plan(const uint64_t *sizes, uint32_t n, uint64_t target, uint32_t *group);

/* folds the waiting changes in when there are at least min_changes, or when they take min_share of the
 * file (0: that test is off) -> 1: done, 0: not needed, < 0 */
int vu_compact_if(const char *path, uint64_t min_changes, double min_share, const W5Write *w, char *err,
    size_t errlen);

/* byte for byte. VU_CREATE or VU_REPLACE; dst appears whole. Its summaries and pages (NAME.dvcol) go
 * along; when dst has some already: VU_E_EXISTS, and nothing is copied. vu_move too */
int vu_copy(const char *src, const char *dst, int mode, char *err, size_t errlen);

/* also from one file system to another */
int vu_move(const char *src, const char *dst, int mode, char *err, size_t errlen);

/* sets the time of a file to now */
int vu_touch(const char *path, char *err, size_t errlen);

/* waits for a writer. Its .lock file stays: others may be waiting on it. Its history (NAME.vcol.hist) goes
 * with it */
int vu_remove(const char *path, int missing_ok, char *err, size_t errlen);

int vu_mkdirs(const char *dir, char *err, size_t errlen);
```

### CSV, JSON lines and Excel

```c
/* CSV and JSON lines <-> the columns of a table. the columns of a CSV file (header row; types inferred:
 * bool, i8, f8, datetime, text; an empty cell is null) or a JSON lines file (one object per line; nested
 * values make a json column). The memory stays in *keep. -> number of columns, or -1 */
int w5_read_csv(const char *path, W5In **cols, uint32_t *n, W5Keep *keep, char *err, size_t errlen);

int w5_read_jsonl(const char *path, W5In **cols, uint32_t *n, W5Keep *keep, char *err, size_t errlen);

/* rows of a table as CSV or JSON lines. columns: NULL (all) or k names; rows: NULL (all) or m row numbers;
 * limit: -1 none. escape: CSV text that a spreadsheet would run as a formula (= + - @) gets a leading ' */
int w5_dump(W5Many *s, const char *const *columns, uint32_t k, const uint64_t *rows, uint64_t m, int64_t limit,
    int jsonl, int row_id, int escape, FILE *out, char *err, size_t errlen);

/* Excel files (.xlsx, .xlsm). The first row of a sheet with something in it has the names; the columns get
 * the types of their cells, also dates. Protected files, .xls and .xlsb are refused. sheet: its name, or
 * its number from 1 (NULL: the first one that is not hidden); no_names: the first row is data, the columns
 * are called A, B, ..; errors (out): cells like #N/A, which became nulls */
typedef struct { const char *sheet; int no_names; uint64_t errors; } W5XlsxRead;

/* how: may be NULL. As w5_read_csv */
int w5_read_xlsx(const char *path, W5XlsxRead *how, W5In **cols, uint32_t *n, W5Keep *keep, char *err,
    size_t errlen);

/* [{"name", "hidden", "cells"}]; cells false: a sheet that is only a chart */
int w5_xlsx_sheets(const char *path, WJBuf *out, char *err, size_t errlen);

/* a new workbook, written from front to back to path, or to f when it is given; every table becomes a
 * sheet. A sheet holds 1048575 rows: what is more goes to "name (2)", ... Numbers with more than 15
 * digits, times finer than a millisecond and dates before 1900 become texts, as Excel would change them. A
 * text of more than 32767 characters is an error, or cut off (cut). columns, rows, limit: as w5_dump. name
 * NULL: more rows for the sheet before (partitions of a table) */
typedef struct W5Xlsx W5Xlsx;

W5Xlsx *w5_xlsx_new(const char *path, FILE *f, int cut, char *err, size_t errlen);
int w5_xlsx_sheet(W5Xlsx *x, const char *name, W5Many *s, const char *const *columns, uint32_t k,
    const uint64_t *rows, uint64_t m, int64_t limit, char *err, size_t errlen);

/* always, also after an error; keep 0: the file is worth nothing, remove it */
int w5_xlsx_end(W5Xlsx *x, int keep, char *err, size_t errlen);
```

### Trees, structs, enums and other types from text

```c
/* trees, graphs, state machines or code (kind: W5I_TREE, W5I_GRAPH, W5I_MACHINE, W5I_CODE) from JSON, one
 * text per row, in the shapes in which Vcol shows them. The types of the fields come from their values, or
 * from types: a JSON object {"field": "i8".."u64", "f32", "f64", "bool", "text" or "json"}, NULL: none
 * given; "nodes.field" where two parts have the name */
int w5_nested_json(const W5In *texts, int kind, const char *types, size_t types_len, W5In *o, W5Keep *keep,
    char *err, size_t errlen);

/* a column of a struct, enum, bytes, complex or fraction (type) from texts, one per row. how: W5F_JSON:
 * each is JSON; W5F_TEXT: as people write it: the name of an enum, 1/3, x'0a1b', base64; W5F_RAW: the
 * bytes themselves, for bytes only. form: what the type consists of, a JSON object as in schemas; NULL
 * where nothing has to be said: struct {"fields": [{"name": "x", "type": "f8"}, ..]} or {"fields": {"x":
 * "f8", ..}}, "called": the name of the type enum {"names": [..], "numbers": [..], "withdrawn": [names]}
 * bytes {"size": n}, when every row has n complex {"of": "f8", "shape": [..]} fraction {"of": "u8"} */
enum { W5F_TEXT, W5F_JSON, W5F_RAW };

int w5_form_in(const W5In *texts, int how, const char *type, const char *form, W5In *o, W5Keep *keep,
    char *err, size_t errlen);

/* that description for a column of a table; free() it. NULL: a type without one */
char *w5set_form(W5Many *s, uint32_t col);

/* "struct", "enum", "bytes", "complex", "fraction", or NULL: a type without a form */
const char *w5_form_kind(uint32_t dtype);

/* an enum as it is read: codes, and the names in lbytes, lends, nlevels. form: as above; NULL: these
 * names, without numbers of their own */
int w5_enum_in(const W5In *c, const char *form, W5In *o, W5Keep *keep, char *err, size_t errlen);

/* the form of a complex or fraction type by its number; NULL: other types */
const char *w5_form_type(uint32_t dtype);

/* complex numbers from pairs of floats (w: 4 or 8 bytes), re im re im ..; of c: name, rows, valid */
void w5_complex_in(const W5In *c, const void *pairs, int w, W5In *o, W5Keep *keep);
```

### Repair bytes

```c
/* Forward Error Correction ("FEC5"): systematic Cauchy Reed-Solomon over GF(2^8) appended at EOF */
int w5_fec_add(const char *path, uint8_t fec_pct, char *err, size_t errlen);

/* 1: the prefix gives another size than the file has, or points to repair bytes that are gone: something
 * was cut off or added */
int w5_fec_stale(const char *path);

/* the redundancy of a file, 0: none */
uint8_t w5_fec_pct(const char *path);

int w5_fec_verify(const char *path, uint32_t *bad_shards, char *err, size_t errlen);
int w5_fec_repair(const char *path, int fix, uint32_t *repaired_shards, char *err, size_t errlen);
```

## Reading

### A table

`W5Many` reads a file as one table, whether it was written at once or has grown.

```c
/* a plain file or a container read as one table */
typedef struct W5Many W5Many;

W5Many *w5set_open(const char *path, int profile, char *err, size_t errlen);
void w5set_close(W5Many *s);
uint64_t w5set_rows(const W5Many *s);
uint32_t w5set_ncols(const W5Many *s);

/* the type of the column, 0: no such column */
uint32_t w5set_dtype(const W5Many *s, uint32_t col);

const uint8_t *w5set_col_name(const W5Many *s, uint32_t col, uint32_t *len);
uint32_t w5set_col_dtype(const W5Many *s, uint32_t col);
int64_t w5set_find_name(const W5Many *s, const uint8_t *name, uint32_t len);

/* the same, and also one part of a struct, a complex number or a fraction: place.x, z.re, price.den. Such
 * a number is not below w5set_ncols; it can be read, searched and filtered by like a column, with this
 * handle */
int64_t w5set_find_col(W5Many *s, const uint8_t *name, uint32_t len);

int w5set_values(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen);

/* Many ranges of rows and many columns in one call: outs[c] holds the rows of all ranges one after
 * another. threads 0: as many as useful. */
typedef struct { uint64_t start, count; } W5Range;

int w5set_read_ranges(W5Many *s, const uint32_t *cols, uint32_t nc, const W5Range *ranges, uint64_t nranges,
    int threads, W5Val *outs, char *err, size_t errlen);
int w5set_read_columns(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count,
    int threads, W5Val *outs, char *err, size_t errlen);
int w5set_take(W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *row_ids, uint64_t n, W5Val *outs,
    char *err, size_t errlen);
int w5set_verify(W5Many *s, char *err, size_t errlen);
int w5set_stats(const W5Many *s, W5FileStats *out, char *err, size_t errlen);
int w5set_col_info(const W5Many *s, uint32_t col, W5ColInfo *out);

typedef struct {
    uint64_t file_bytes;
    uint64_t logical_bytes;
    uint64_t rows;
    uint64_t fec_bytes;
    uint32_t ncols;
    uint32_t nsegments;
    uint32_t ngroups;
    int is_container;
    int has_fec;
    W5Integrity integrity;
} W5FileStats;

typedef struct {
    const uint8_t *name;
    uint32_t name_len;
    uint32_t dtype;
    uint32_t group_id;
    uint32_t nsegments;
    uint64_t width;
    uint64_t nulls;
    int has_hashdir;
    int has_timetree;
} W5ColInfo;
```

### Finding rows

```c
int w5set_find(W5Many *s, uint32_t col, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl,
    uint64_t **rows, uint64_t *n, char *err, size_t errlen);
int64_t w5set_row_of(W5Many *s, uint32_t col, int is_int, const uint8_t *key, uint64_t kl, int64_t ikey,
    char *err, size_t errlen);
int w5set_field(W5Many *s, uint32_t col, uint64_t row, const uint8_t *path, uint64_t pl, WJBuf *out, char *err,
    size_t errlen);
int w5set_doc_find(W5Many *s, uint32_t col, const char *path, const uint8_t *low, uint64_t low_len,
    const uint8_t *high, uint64_t high_len, uint64_t **rows, uint64_t *n, char *err, size_t errlen);

/* the lookups of w5r_url_find_domain, w5r_phone_find_cc and w5r_raw_yaml over all segments, with changes
 * laid over them */
int w5set_url_find_domain(W5Many *s, uint32_t col, const char *domain, const char *suffix, uint64_t **rows,
    uint64_t *n, char *err, size_t errlen);

int w5set_phone_find_cc(W5Many *s, uint32_t col, const char *cc, uint64_t **rows, uint64_t *n, char *err,
    size_t errlen);
int w5set_raw_yaml(W5Many *s, uint32_t col, uint64_t row, WJBuf *out, char *err, size_t errlen);

/* the paths of a document column, as JSON */
int w5set_fields(W5Many *s, uint32_t col, WJBuf *out, char *err, size_t errlen);

/* Compound predicate pushdown, sparse row delete, and key-based upsert */
enum {
    W5_OP_EQ = 0,
    W5_OP_NE = 1,
    W5_OP_LT = 2,
    W5_OP_LE = 3,
    W5_OP_GT = 4,
    W5_OP_GE = 5,
    W5_OP_BETWEEN = 6,
    W5_OP_IS_NULL = 7,
    W5_OP_IS_NOT_NULL = 8,
    W5_OP_PREFIX = 9
};

typedef struct {
    uint32_t col;
    uint8_t op;
    const uint8_t *val;
    uint64_t val_len;
    const uint8_t *val2;
    uint64_t val2_len;
} W5Pred;

int w5set_filter(W5Many *s, const W5Pred *preds, uint32_t npreds, int match_all, uint64_t **rows, uint64_t *n,
    char *err, size_t errlen);

/* Many keys in one pass over a column: the rows with key k are (*rows)[k ? ends[k - 1] : 0 .. ends[k]), in
 * order. ends has room for keys->rows numbers, *rows is freed with free(). A null key finds nothing. The
 * types of keys are those of w5_upsert. */
int w5set_find_many(W5Many *s, uint32_t col, const W5In *keys, uint64_t **rows, uint64_t *ends, char *err,
    size_t errlen);

/* the ids of rows: given once, kept while the row lives, whatever is deleted around it */
int w5set_row_ids(W5Many *s, uint64_t start, uint64_t count, uint64_t *out, char *err, size_t errlen);
```

### One file, without changes laid over it

`W5R` reads one image, from a file or from memory.

```c
typedef struct W5R W5R;

/* len 0: to the end of the file. profile 0: no decoder runs; 1: zstd and the simple steps; 2: everything */
W5R *w5r_open(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen);

W5R *w5r_open_buf(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen);
void w5r_close(W5R *r);
uint64_t w5r_rows(const W5R *r);

/* 0, or 1 .. 3 for a table of documents */
int w5r_mode(const W5R *r);

/* the named columns */
uint32_t w5r_ncols(const W5R *r);

const uint8_t *w5r_name(const W5R *r, uint32_t k, uint32_t *len);
int64_t w5r_find_name(const W5R *r, const uint8_t *name, uint32_t len);
uint32_t w5r_dtype(const W5R *r, uint32_t k);

/* "i8", "text", "json", ..., "decimal" */
const char *w5r_type_name(uint32_t dtype);

/* the named column the rows are sorted by, or -1 */
int64_t w5r_cluster(const W5R *r);

/* the shape of one value of an array column: -> ndim, 0 when it varies (then shape of row `row` when row
 * >= 0) */
int w5r_shape(W5R *r, uint32_t k, int64_t row, uint32_t shape[8], char *err, size_t errlen);

int w5r_values(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen);
int w5r_values_to(W5R *r, uint32_t k, uint64_t start, uint64_t count, const W5Val *like, uint8_t *to,
    uint8_t **valid, char *err, size_t errlen);

/* one value of row `row` as JSON text (ascii: \u escapes) into out */
int w5r_json(W5R *r, uint32_t k, uint64_t row, int ascii, WJBuf *out, char *err, size_t errlen);

/* row r of values as JSON text */
int w5v_json(const W5Val *v, uint64_t r, int ascii, WJBuf *out);

/* bytes (dtype W5T_BYTE, W5T_BYTES) in hexadecimal; JSON has them in base64 */
void w5v_hex(const W5Val *v, uint64_t r, WJBuf *out);

/* rows whose value lies in [low, high], as text (numbers, dates as ISO 8601 or numbers, decimals, texts,
 * label names, single characters) -> malloc'ed rows */
int w5r_find(W5R *r, uint32_t k, const uint8_t *low, uint64_t low_len, const uint8_t *high, uint64_t high_len,
    uint64_t **rows, uint64_t *n, char *err, size_t errlen);

/* structured URL/Email lookup by domain (and optional public suffix) using the shared host registry (HST5) */
int w5r_url_find_domain(W5R *r, uint32_t col, const char *domain, const char *suffix, uint64_t **rows,
    uint64_t *n, char *err, size_t errlen);

/* structured Phone lookup by calling code digits without '+' (e.g. "1", "39", "91") using PHN5 */
int w5r_phone_find_cc(W5R *r, uint32_t col, const char *calling_code, uint64_t **rows, uint64_t *n, char *err,
    size_t errlen);

/* the row of a hashed document column with this key (text, or a whole number when is_int) -> row, -1 none,
 * -2 error */
int64_t w5r_row_of(W5R *r, uint32_t k, int is_int, const uint8_t *key, uint64_t key_len, int64_t ikey,
    char *err, size_t errlen);

/* one field of one document (path: names joined by dots) as JSON text; 1: not there */
int w5r_field(W5R *r, uint32_t k, uint64_t row, const uint8_t *path, uint64_t path_len, WJBuf *out, char *err,
    size_t errlen);

/* columnar predicate pushdown on a JSON/YAML document path (supports promoted, lifted TableRef
 * orders[].sku, and fallback) */
int w5r_doc_find(W5R *r, uint32_t col, const char *path, const uint8_t *low, uint64_t low_len,
    const uint8_t *high, uint64_t high_len, uint64_t **rows, uint64_t *n, char *err, size_t errlen);

/* retrieve verbatim YAML bytes from optional "vcol.rawyaml" sidecar -> 0 ok, 1 absent, -1 error */
int w5r_raw_yaml(W5R *r, uint32_t col, uint64_t row, WJBuf *out, char *err, size_t errlen);

/* the paths of a document column with the types of their values, as a JSON object {path: [type names]} */
int w5r_fields(W5R *r, uint32_t k, WJBuf *out, char *err, size_t errlen);

/* schema changes as a JSON list [{change, what, column, path, old, new, rows}] */
int w5r_history(W5R *r, WJBuf *out, char *err, size_t errlen);

/* clustered: the row number every row had before sorting (malloc'ed), NULL when not clustered or on error
 * (err set) */
uint64_t *w5r_original_rows(W5R *r, char *err, size_t errlen);

/* extension records: count, and record k */
uint32_t w5r_next(const W5R *r);

void w5r_ext(const W5R *r, uint32_t k, const uint8_t **name, uint32_t *nl, int64_t *column, int *critical,
    int *follows, const uint8_t **data, uint64_t *len);

/* checks every hash, decodes every chunk, reads every column whole */
int w5r_verify(W5R *r, char *err, size_t errlen);

int w5r_integrity(const W5R *r, W5Integrity *out);
```

### Arrow

The [C data interface](https://arrow.apache.org/docs/format/CDataInterface.html) and the [C stream interface](https://arrow.apache.org/docs/format/CStreamInterface.html) of Apache Arrow. Vcol needs no Arrow library for them.

```c
int w5set_export_arrow(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count,
    struct ArrowSchema *schema_out, struct ArrowArray *array_out, char *err, size_t errlen);

/* the same; paths = 1: every document column becomes a struct with one typed column per path, straight
 * from the shredded columns. A path through a list ("orders[].sku") is a list with one entry per item,
 * null where an item lacks it. Values of mixed kinds come as their JSON text. A path that is missing and
 * one that is null look the same */
int w5set_export_arrow_docs(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count,
    int paths, struct ArrowSchema *schema_out, struct ArrowArray *array_out, char *err, size_t errlen);

int w5_write_arrow(const char *path, const struct ArrowSchema *schema, const struct ArrowArray *array,
    const W5Write *opts, char *err, size_t errlen);

/* the batches of a scan as an Arrow stream with its own handle on the file; the other way: every batch of
 * an Arrow stream into a writer (the caller releases the stream) */
int w5_arrow_stream(const char *path, int profile, uint64_t version, const W5ScanOpt *o, int paths,
    struct ArrowArrayStream *out, char *err, size_t errlen);

int w5sw_push_arrow(W5StreamWriter *sw, const struct ArrowSchema *schema, const struct ArrowArray *array,
    char *err, size_t errlen);
int w5sw_push_arrow_stream(W5StreamWriter *sw, struct ArrowArrayStream *stream, char *err, size_t errlen);
```

### Into the memory of a graphics card

```c
/* A column into the memory of a graphics card (NVIDIA; Linux, WSL, Windows). The memory is the caller's,
 * before and after: Vcol takes none on the card and frees none. Three steps: 1. w5set_card_ask fills the
 * first half of W5Card: what the values are, how many bytes they need, and how much working memory makes
 * it faster; 2. the caller takes memory for them, all of one CUDA context, and writes the addresses
 * (CUdeviceptr) and sizes into the second half; 3. w5set_card_read fills it. When it returns, everything
 * is there and nothing is on its way; after an error the memory holds anything. The context is found by
 * the address and need not be current. What goes to the card takes its place in the default stream: work
 * in streams made with CU_STREAM_NON_BLOCKING that still uses this memory must have ended. Numbers, times,
 * decimals (value * 10^places), labels (their codes), characters, and arrays of one shape; not texts. */
typedef struct {
    int kind; char k; int w, unit, places;          /* as in W5Val */
    uint32_t ndim, shape[8];                        /* of every row of an array */
    uint64_t rows, bytes;
    /* the rows may have nulls: without a mask they would be an error */
    int may_null;
    /* working memory, some 5 MB at most, 0 for small columns. Less is slower; the caller writes here how
     * much there is */
    uint64_t work_size;
    /* from the caller */
    uint64_t to, to_size;                           /* a multiple of w */
    uint64_t mask, mask_size;                       /* one byte per row, 0 = null; 0: none */
    /* free again after the call; 0: none, the processor decodes everything */
    uint64_t work;
    /* from w5set_card_read: how many rows are null. Their values are what the file holds, mostly 0 */
    uint64_t nulls;
} W5Card;

int w5set_card_ask(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *out, char *err,
    size_t errlen);
int w5set_card_read(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *card, char *err,
    size_t errlen);

/* The same onto a Vulkan device of the caller (cards of AMD and Intel). Not yet tested on a real AMD card,
 * so it is refused unless the environment has VCOL_UNTESTED=vulkan. 1. w5vk_open once for a device;
 * w5vk_close before the device is destroyed. In between Vcol keeps its kernel there, but no memory for
 * data; 2. w5set_card_ask as above. The addresses in W5Card are those of vkGetBufferDeviceAddress, and
 * block[0], [1], [2] say in which buffers values, mask and working memory lie; 3. w5set_card_read_vk. When
 * it returns, everything is there and nothing is on its way. Calls with the same W5Vk from several threads
 * wait for each other. The device: Vulkan 1.2 with bufferDeviceAddress, storageBuffer8BitAccess,
 * storageBuffer16BitAccess, scalarBlockLayout and shaderInt64 switched on, and groups of 256 invocations
 * (maxComputeWorkGroupInvocations, maxComputeWorkGroupSize[0]). The buffers: usage STORAGE_BUFFER,
 * TRANSFER_DST and SHADER_DEVICE_ADDRESS, of the same queue family or shared; no other work may use them
 * meanwhile. The driver does not say whether any of this is so: Vcol cannot check it. Graphics that share
 * the memory of the processor (VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) are slower than the processor at
 * this work: give no working memory (work = 0) there. */
typedef struct {
    void *get;                                      /* the address of vkGetDeviceProcAddr */
    void *device, *queue; uint32_t family;          /* VkDevice; VkQueue that can compute, and its family */
    /* VkBuffer with usage TRANSFER_SRC in memory that is HOST_VISIBLE and HOST_COHERENT: all bytes travel
     * through it */
    uint64_t staging_buffer;
    /* where offset 0 of that buffer is mapped, and how much Vcol may use: at least W5VK_STAGING_LEAST, 16
     * MiB is good */
    void *staging; uint64_t staging_size;
    /* called around vkQueueSubmit when other threads use the queue; or both NULL */
    void (*lock)(void *user), (*unlock)(void *user); void *user;
} W5Vulkan;

enum { W5VK_STAGING_LEAST = 65536 };

/* VkBuffer, its vkGetBufferDeviceAddress, its size */
typedef struct { uint64_t buffer, address, size; } W5VkBuffer;

typedef struct W5Vk W5Vk;
W5Vk *w5vk_open(const W5Vulkan *v, char *err, size_t errlen);
void w5vk_close(W5Vk *v);
int w5set_card_read_vk(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *card, W5Vk *vk,
    const W5VkBuffer block[3], char *err, size_t errlen);
```

### From other places than files

```c
/* Virtual I/O VTable for storage-backend neutrality (S3/GCS/HTTP/memory) */
typedef struct {
    int64_t (*pread)(void *ctx, void *buf, size_t n, uint64_t off);
    int64_t (*pwrite)(void *ctx, const void *buf, size_t n, uint64_t off);
    uint64_t (*size)(void *ctx);
    void (*close)(void *ctx);
    void *ctx;
} W5IO;

W5R *w5r_open_io(const W5IO *io, uint64_t off, uint64_t len, int profile, char *err, size_t errlen);
```

```c
typedef struct { const uint8_t *p; uint64_t n; int copied; } VuMap;

/* COPY: private memory. A mapped file that somebody cuts short kills the reader (SIGBUS); a copy does not */
enum { VU_MAP_WILLNEED = 1, VU_MAP_COPY = 2 };

/* for w5r_open_buf and the like */
int vu_map(const char *path, int flags, VuMap *m, char *err, size_t errlen);

void vu_unmap(VuMap *m);

/* memory that goes all at once. Zero it; block_bytes 0: 1 MiB */
typedef struct { uint8_t **block; uint64_t *size; uint32_t n; uint64_t used, block_bytes; } VuArena;

/* aligned to 64; NULL: no memory */
void *vu_arena_get(VuArena *a, uint64_t n);

/* keeps the first block */
void vu_arena_reset(VuArena *a);

void vu_arena_free(VuArena *a);

/* sorts ranges of bytes and joins those at most gap apart, up to max bytes each (0: no end) -> how many
 * are left. For storage where a request costs more than bytes */
uint32_t vu_ranges_join(W5Range *r, uint32_t n, uint64_t gap, uint64_t max);

/* reads ranges with as few requests as that gives; out[k] points at range k. The memory is in *keep */
int vu_ranges_read(const W5IO *io, const W5Range *r, uint32_t n, uint64_t gap, uint64_t max,
    const uint8_t **out, W5Keep *keep, char *err, size_t errlen);

/* a local file as a W5IO, for reading */
int vu_io_file(const char *path, W5IO *out, char *err, size_t errlen);

/* a store with a cache of nblocks blocks in front, for w5r_open_io: a miss reads that block and `ahead`
 * more in one request. Safe for several threads. Closing it closes in. Give in->close to it alone after
 * that */
int vu_io_cached(const W5IO *in, uint32_t block, uint32_t nblocks, uint32_t ahead, W5IO *out, char *err,
    size_t errlen);
```

### Files from others

See also [Security](../../guides/security.md).

```c
typedef struct W5SafeOpt {
    /* public key files that are trusted: one of them must have signed the file; 0: a signature is not
     * asked for */
    const char *const *keys; uint32_t nkeys;
    /* a detached signature; NULL: the block inside the file (w5_sign_inside), else path + ".sig" */
    const char *sig_path;
    /* the columns and types the file must have, in any order; NULL: any */
    const VuSchema *schema;
    /* 0 fields: 4 GiB of file, 65,536 columns, rows and values as many as fit */
    VuLimits limits;
    /* 1: a file with vcol.hashes is not read whole: its description is checked now, every group of chunks
     * when it is read. Its size has no limit then. A file without the record is checked whole as always */
    int parts;
    int no_nan;                                 /* 1: NaN and infinities are refused */
    /* 32 bytes: the file is encrypted with them (w5_seal); NULL: it is not */
    const uint8_t *secret;
    /* with keys, and a signature inside: the signed name, and the lowest signed version (0: any). An old
     * file sent again is refused */
    const char *file; uint64_t min_version;
    /* out, room for 4097 bytes, or NULL: the signed lines "name=value" */
    char *attributes;
    /* a seal (utils/seal/seal.h): files NAME.pub, or NAME.key. One of them must have sealed the file,
        and what others of them say to have sealed must be right */
    const char *const *seal_keys; uint32_t nseal_keys;
    /* the password it was sealed with; with private keys that have one, theirs. NULL: none */
    const char *seal_password;
    /* a file without a seal is refused, also without keys. Then nobody has proven it */
    int need_seal;
    /* the lowest number that is taken; only with keys or a password */
    uint64_t min_seal;
    /* NULL, or 65 bytes: fingerprint or "password" of who has proven it, "" */
    char *sealed_by;
    /* the lookup file (*.ptn.lku) of a sealed set: the file has to be one of those that were sealed with
     * it. NULL: it has a proof of its own */
    const char *seal_set;
    /* 1: WHO SEALED IT IS TRUSTED WITH WHAT IS IN IT. Then a file that is no safe file is taken as well,
     * if one of the keys or the password has sealed it: any table, one with changes, a table of a database
     * or an archive (path: as vdb_address makes it). The reader in Rust proves the seal, compares every
     * byte with it and decrypts what is hidden; but the bytes are decoded by the readers in C, which
     * nobody has judged them for. 0: such files are refused, for a key says who made a file, not that it
     * does no harm */
    int trust_sealed;
} W5SafeOpt;

/* reads the file into private memory, checks every byte and value of it there, and gives a table of that
 * copy: what was checked is what is read, whatever happens to the file. fp: the fingerprint of the key
 * that signed it, or "" */
W5Many *w5set_open_safe(const char *path, const W5SafeOpt *o, char fp[65], char *err, size_t errlen);

/* b: malloc'ed, freed with the table or on error. No signature */
W5Many *w5set_open_safe_buf(uint8_t *b, uint64_t len, const W5SafeOpt *o, char *err, size_t errlen);

/* FILES THAT ARE NOT IN THE SAFE CLASS: compressed ones, tables with old versions, documents, archives.
 * The reader in Rust does not know what is packed, so it refuses them. When a program is named here,
 * w5set_open_safe has that one unpack them: a process of its own that sees nothing but the bytes of the
 * file and can do nothing but send bytes back (safe/box.c; Linux on x86-64 and ARM64, macOS, FreeBSD,
 * OpenBSD, elsewhere they are refused as before). What comes back for a table is a safe file, which the
 * reader in Rust judges like any other; labels are texts in it, and documents, nested tables, trees,
 * graphs, state machines and code their JSON. A clip comes as two columns, NAME.video and NAME.audio. It
 * is held in memory (max_file_bytes: of what comes out). A seal is checked first, and so are a signature
 * (keys) and a secret: such a file is held in memory for that by the reader in Rust. A database whose last
 * commits are still in NAME.wal is refused: it has to be closed where it was made. path: the program vcol
 * of the same version; NULL: the one that VCOL_BOX in the environment names, or none. For all threads. The
 * program vcol names itself */
void vcol_box_program(const char *path);

/* what that program does then: for main(), when it is started as "vcol __box" */
int vcol_box_serve(void);

/* the tables of a file from somebody else, with the checks of w5set_open_safe; of a file that is one
 * table: one without a name. columns 0: not known. w5set_open_safe opens vdb_address(path, database,
 * name). -> VU_OK or VU_E_ */
typedef struct { char *database, *name; uint64_t rows, columns; } W5SafeTable;

int w5_safe_tables(const char *path, const W5SafeOpt *o, W5SafeTable **out, uint32_t *n, char *err,
    size_t errlen);
void w5_safe_tables_free(W5SafeTable *t, uint32_t n);
```

## Changing

Every change is one step: whole or not at all, and those who read go on.

```c
/* rows of the table as a new segment: the columns must have the names and types the file has */
int w5_append(const char *path, const W5In *in, uint32_t n, const W5Write *w, uint64_t *gen, char *err,
    size_t errlen);

/* append new columns as a new column group (ngroups + 1) without rewriting existing bytes */
int w5_append_columns(const char *path, const W5In *in, uint32_t n, const W5Write *w, uint64_t *gen, char *err,
    size_t errlen);

/* rows [start, start + rows of in) of the columns named in `in` get these values; other columns stay */
int w5_update(const char *path, uint64_t start, const W5In *in, uint32_t n, const W5Write *w, char *err,
    size_t errlen);

/* takes rows [start, start + count) out */
int w5_delete(const char *path, uint64_t start, uint64_t count, const W5Write *w, char *err, size_t errlen);

/* the same for single rows, in any order */
int w5_update_rows(const char *path, const uint64_t *rows, uint64_t nrows, const W5In *in, uint32_t n,
    const W5Write *w, char *err, size_t errlen);

int w5_drop_columns(const char *path, const char *const *names, uint32_t n, const W5Write *w, char *err,
    size_t errlen);

/* folds waiting changes in: writes a container (or file) again as one segment, with its history if it has
 * versions; lossy values are kept as they are now - writes the file again; not with versions or scopes */
int w5_rename_column(const char *path, const char *from, const char *to, char *err, size_t errlen);

int w5_compact(const char *path, const W5Write *w, char *err, size_t errlen);
int w5_delete_rows(const char *path, const uint64_t *row_ids, uint64_t n, const W5Write *opts, char *err,
    size_t errlen);
int w5_upsert(const char *path, const char *key_col, const W5In *in, uint32_t ncols, const W5Write *opts,
    char *err, size_t errlen);

/* Many changes in one: all of them or none, one change segment and at most one version however many there
 * are. Row numbers are those of the table before the call. The operations count in their order: of a cell
 * updated twice the last value stays, and a row gives way to a later upsert with its key; a deleted row
 * stays deleted. All upserts of a call use one key column. */
enum { W5OP_APPEND = 1, W5OP_UPDATE = 2, W5OP_DELETE = 3, W5OP_UPSERT = 4 };

typedef struct W5Op_ {
    int op;
    const uint64_t *rows; uint64_t nrows;       /* update, delete */
    const W5In *in; uint32_t ncols;             /* append, update, upsert */
    const char *key;                            /* upsert */
} W5Op;

int w5_apply(const char *path, const W5Op *ops, uint32_t nops, const W5Write *opts, char *err, size_t errlen);

/* Changing a version 5 file or container: append rows, update rows, delete rows, compact (vcol.v5.append /
 * update / delete / compact). every change is appended; a fold writes the table again, under another name
 * first, and replaces the file at once. the values of column k of a table as write takes them; the memory
 * stays in *keep (and *hold) until w5b_keep_free */
int w5_column_in(W5Many *s, uint32_t k, W5In *out, W5Keep *keep, char *err, size_t errlen);
```

### Versions within a file

Versions that lie beside a file are on [a page of their own](versions.md).

```c
/* the table as it was before change `version` (w5_versions lists them): every w5set_ function reads it.
 * Old values that were not kept are refused */
W5Many *w5set_open_at(const char *path, int profile, uint64_t version, char *err, size_t errlen);

/* 0: the table as it is now */
uint64_t w5set_version(const W5Many *s);

/* one byte per row: 1 the value can be read, 0 it is an old value that was not kept */
int w5set_kept(W5Many *s, uint32_t col, uint64_t start, uint64_t count, uint8_t *out, char *err, size_t errlen);

/* Versions. Version v is the table as it was before change v; w5set_open_at reads it - rows: touched;
 * time: ms since 1970; pending: not folded yet; until: when it ends (keep_days), 0: never */
typedef struct { uint64_t version, rows, bytes; int64_t time; int pending; char *what, *label, *scope;
    int64_t until; } W5VersionInfo;

int w5_versions(const char *path, W5VersionInfo **out, uint32_t *n, char *err, size_t errlen);
void w5_versions_free(W5VersionInfo *v, uint32_t n);

/* versions below `before` go, from the bytes too */
int w5_versions_drop(const char *path, uint64_t before, const W5Write *w, char *err, size_t errlen);

/* writes all versions again in as few and as small history images as possible. deep: how many old values
 * in a row may be stored as differences (0: 16); more: smaller, older versions read slower */
int w5_versions_pack(const char *path, uint32_t deep, const W5Write *w, char *err, size_t errlen);

/* for a job that folds when nothing else is going on */
int w5_changes_pending(const char *path, uint64_t *changes, uint64_t *bytes, char *err, size_t errlen);

/* what differs between two versions (0: now), as JSON: row ids added and removed, columns added and
 * removed, and per column the ids of rows whose value differs */
int w5_diff(const char *path, uint64_t from, uint64_t to, const char *scope_name, WJBuf *out, char *err,
    size_t errlen);

/* makes the table (or the cells of a saved scope) what it was before change `version`; w says whether that
 * is a version too */
int w5_restore(const char *path, uint64_t version, const char *scope_name, const W5Write *w, char *err,
    size_t errlen);

int w5_scope_save(const char *path, const char *name, const W5Scope *s, char *err, size_t errlen);
int w5_scope_drop(const char *path, const char *name, char *err, size_t errlen);

/* JSON {name: parts} */
int w5_scopes(const char *path, WJBuf *out, char *err, size_t errlen);
```

### Options for callers in other languages

```c
/* options for a change without the struct above, for callers in other languages; free() it. The texts must
 * live as long as it is used */
W5Write *w5_change_options(int versioned, const char *scope, const char *label, int purge,
    uint64_t *version_made);

/* sets keep_days in it */
void w5_change_days(W5Write *w, uint32_t days);

/* new_names; and permissions of a new file: a name or letters (utils/perms/perms.h), NULL: all. no_inner
 * 1: it never keeps versions of its own */
int w5_change_more(W5Write *w, int new_names, const char *permissions, int no_inner, char *err, size_t errlen);

/* sets lepton in it */
void w5_change_lepton(W5Write *w, int on);
```

## Several tables in one file

A plain file can hold several tables. Each has an address, `vdb_address(path, "main", name)`, that every function for tables takes.

```c
/* The tables of a plain file. A file without a table list holds one table, which is called like the file
 * here (named 0). To open one of several: w5set_open_table(file, "main", name) or the address vdb_address
 * gives. Names are compared byte for byte. A call that gets only the file and finds several tables says
 * their names. w5file_tables_free */
typedef struct { uint32_t id; char *name; uint64_t rows; } W5TableInfo;

typedef struct { W5TableInfo *t; uint32_t n; int named; } W5FileTables;
int w5file_tables(const char *path, W5FileTables *out, char *err, size_t errlen);
void w5file_tables_free(W5FileTables *t);

/* Changes of such a file. One of its tables is changed with the functions for tables (w5_append,
 * w5_update_rows, w5_delete, w5_apply, w5_write ..) and its address: vdb_address(path, "main", name). Each
 * of these is one change of the file: whole or not at all, and readers go on meanwhile. add: a file with
 * one table without a name gets a list, in which that table is called like the file; a file that is not
 * there is made. rows may be 0. drop writes the file again without the values of the table. Names are
 * compared byte for byte. -> VU_OK (0), VU_E_EXISTS, VU_E_NOTFOUND, VU_E_PERM .. */
int w5file_table_add(const char *path, const char *name, const W5In *in, uint32_t n,
    const W5Write *w /* NULL: defaults */, char *err, size_t errlen);

int w5file_table_drop(const char *path, const char *name, char *err, size_t errlen);
int w5file_table_rename(const char *path, const char *name, const char *to, char *err, size_t errlen);

/* a new plain file with these tables, which takes the place of one that is there. All of them are in one
 * image: one digest, and vocabularies and models that they share */
int w5_write_tables(const char *path, const W5TableIn *tables, uint32_t n, const W5Write *w, char *err,
    size_t errlen);

/* One of several tables of a plain file. name: 1 to 1000 bytes of UTF-8 without control characters,
 * compared byte for byte. w: how this table is written, of which only cluster_by, order, forget_order,
 * collection, max_shred_cols, ext, events and hash_dir count; NULL: nothing of these. id: 0 when a file is
 * written whole */
typedef struct { const char *name; const W5In *in; uint32_t n; const W5Write *w; uint32_t id; } W5TableIn;
```

### With questions in JSON

Header: `db/tables.h`.

```c
/* out: JSON behind what is in it. 0 or a VU_E_ code with a message */
int vcol_tables(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

| `do` | Options | What it does |
|---|---|---|
| `list` | `path` | `{"tables": [{"name", "id", "rows"}, ..], "named": false for a file with one table that has no name inside}` |
| `add` | `path table, rows or from [..]` | `{"rows"}`. A file that is not there is made. One with a single table gets a list; that table is called like the file then |
| `drop` | `path table` | `{}`. The last one stays |
| `rename` | `path table to` | `{}` |
| `pack` | `path files [append replace level]` | `{"tables": [{"name", "rows"}, ..]}`: tables of other files into one file, all of them or none |
| `unpack` | `path to [tables replace]` | `{"tables": [{"name", "file", "rows"}, ..]}`: a file for each table, in the folder to (made when it is not there) |

`rows`: a list of objects. `from`: a file with CSV, JSON lines (`.jsonl`), Excel or `.vcol`. `files`: each one a path, or an object with `path` and, if wanted, `name`, `table` and `database`.

## Streams and batches

### Reading in batches

```c
/* Streaming reader cursor, streaming writer, and sparse row gather */
typedef struct W5Scan W5Scan;

W5Scan *w5scan_open(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t batch_rows, int threads, char *err,
    size_t errlen);

/* Returns 1 with a batch in outs[0..nc), 0 at EOF, -1 on error. Caller frees outs with w5v_free. */
int w5scan_next(W5Scan *sc, W5Val *outs, uint64_t *got_rows, char *err, size_t errlen);

void w5scan_close(W5Scan *sc);

/* Reading in batches. A batch ends at batch_rows rows, or before that where its values would take more
 * than batch_bytes (always at least one row). Texts and files are measured before they are read; other
 * types of varying size (split documents, arrays of varying shape, clips) by the mean of what was read
 * before */
typedef struct {
    const uint32_t *cols; uint32_t nc;          /* 0: all columns */
    uint64_t start, count;                      /* rows of the table; count 0: to the last one */
    uint64_t batch_rows, batch_bytes;           /* 0: 65536 rows, no limit in bytes */
    const W5Pred *preds; uint32_t npreds;       /* only rows that pass (w5set_filter) */
    int match_any;                              /* 1: one test is enough, 0: all */
    int threads;
} W5ScanOpt;

/* s must stay open. Read with w5scan_next */
W5Scan *w5scan_open_opt(W5Many *s, const W5ScanOpt *o, char *err, size_t errlen);

/* the row numbers of the last batch (out may be NULL) -> how many */
uint64_t w5scan_rows(const W5Scan *sc, uint64_t *out);

/* the next batch starts at this row of the table, or the next one that passes */
void w5scan_seek(W5Scan *sc, uint64_t row);
```

### One long value in pieces

```c
/* One value in pieces: a text, document or file. Only what a piece needs is decoded, so a value may be
 * larger than memory and than the limit (a split document is held whole). Bytes as they are stored: texts
 * are not tested for UTF-8 here. s must stay open and is used by the reads */
typedef struct W5Blob W5Blob;

/* 0, 1: the value is null (*out NULL), -1 */
int w5blob_open(W5Many *s, uint32_t col, uint64_t row, W5Blob **out, uint64_t *size, char *err, size_t errlen);

/* -> bytes, 0 at the end, -1 */
int64_t w5blob_read(W5Blob *b, uint8_t *out, uint64_t cap, char *err, size_t errlen);

void w5blob_seek(W5Blob *b, uint64_t at);
uint64_t w5blob_size(const W5Blob *b);
void w5blob_close(W5Blob *b);
```

### Writing in batches

```c
typedef struct W5StreamWriter W5StreamWriter;
W5StreamWriter *w5sw_open(const char *path, const W5Write *opts, char *err, size_t errlen);
int w5sw_push(W5StreamWriter *sw, const W5In *batch, uint32_t ncols, char *err, size_t errlen);
int w5sw_finish(W5StreamWriter *sw, uint64_t *total_rows, char *err, size_t errlen);

/* Writing in batches of any size: rows are gathered and written once batch_rows or batch_bytes are
 * waiting. What the options point to must live until the end. with 2 threads or more a full batch is
 * written while the caller gathers the next one, so up to two batches are in memory, and what goes wrong
 * is said by a later call, w5sw_flush or w5sw_finish at the latest. The bytes are the same. the table
 * appears under its name at w5sw_finish, all at once; until then, and after w5sw_abort or a failure, a
 * file of that name stays as it was. APPEND, UPSERT, UPDATE: what has been written out stays, each time as
 * one change (with versioned = 1: one version). Append to a path without a file makes a new table. Of rows
 * with one key (upsert) or number (update) the last one pushed counts. DELETE: all numbers mean the table
 * as it is at the start; the rows go at w5sw_finish, together */
enum { W5SW_NEW, W5SW_APPEND, W5SW_UPSERT, W5SW_UPDATE, W5SW_DELETE };

typedef struct {
    int mode;
    const char *key;                            /* upsert: the key column */
    uint64_t batch_rows, batch_bytes;           /* 0: 2^20 rows, 64 MiB */
} W5StreamOpt;

W5StreamWriter *w5sw_open_opt(const char *path, const W5Write *opts, const W5StreamOpt *o, char *err,
    size_t errlen);

/* update; delete: batch NULL, ncols 0 */
int w5sw_push_rows(W5StreamWriter *sw, const uint64_t *rows, uint64_t n, const W5In *batch, uint32_t ncols,
    char *err, size_t errlen);

/* a row whose texts, documents or files come in pieces: begin with the first pieces (or empty or null
 * values), more for any of its columns, end. The value is gathered in memory */
int w5sw_begin(W5StreamWriter *sw, const uint64_t *row /* update: its number, else NULL */, const W5In *in,
    uint32_t ncols, char *err, size_t errlen);

int w5sw_more(W5StreamWriter *sw, uint32_t col /* of in */, const uint8_t *p, uint64_t n, char *err,
    size_t errlen);
int w5sw_end(W5StreamWriter *sw, char *err, size_t errlen);

/* all that is left of a scan: a copy, filter or change of one table into another */
int w5sw_push_scan(W5StreamWriter *sw, W5Scan *sc, char *err, size_t errlen);

/* writes the waiting rows now */
int w5sw_flush(W5StreamWriter *sw, char *err, size_t errlen);

/* rows pushed so far */
uint64_t w5sw_rows(const W5StreamWriter *sw, uint64_t *waiting);

/* instead of w5sw_finish; both free sw, w5sw_finish also when it fails */
void w5sw_abort(W5StreamWriter *sw);
```

### Readers with checks

```c
/* rows as the write functions take them; everything belongs to keep - first: the row number of its first
 * row */
typedef struct { W5In *in; uint32_t n; uint64_t rows, first; W5Keep keep; } VuBatch;

void vu_batch_free(VuBatch *b);

/* cell r of a column as JSON; -1: a value JSON cannot hold (clips) */
int vu_cell_json(const W5In *c, uint64_t r, WJBuf *out);

/* op: W5_OP_*. Values as text. Nulls pass W5_OP_IS_NULL only */
typedef struct { const char *col; int op; const char *val, *val2; } VuTest;

/* a row with a value that does not fit: ends the read; is left out and counted; also goes to reject_path */
enum { VU_BAD_FAIL, VU_BAD_SKIP, VU_BAD_KEEP };

struct VuMask;

typedef struct {
    const char *const *cols; uint32_t ncols;    /* 0: all */
    const VuTest *tests; uint32_t ntests; int match_any;
    uint64_t batch_rows, batch_bytes;           /* 0: 65536 rows, 64 MiB */
    /* the columns and types to deliver (then without cols), NULL: those of the file */
    const VuSchema *schema;
    /* with a schema: columns of the file it does not name are 0 left out, 1 an error */
    int extra;
    /* VU_BAD_; a .vcol file with the rows as they were, and "vu.row" and "vu.reason" */
    int bad_rows; const char *reject_path;
    uint64_t max_bad;                           /* give up after so many (0: never) */
    const struct VuMask *masks; uint32_t nmasks;       /* part 8: applied to every batch */
    VuLimits limits;
    uint64_t version;                           /* the table before this change (0: now) */
    int threads;
    /* at most so many rows, of all files together in vu_merge (0: all) */
    uint64_t most;
    /* the file is from somebody else: w5set_open_safe with these options, signature included. Not with
     * version */
    const struct W5SafeOpt *safe;
    /* 32 bytes: the file is encrypted with them (w5_seal). With safe: safe->secret */
    const uint8_t *secret;
} VuReadOpt;

typedef struct VuReader VuReader;

/* what the options point to must live as long as the reader. The reader stays with the state the file had
 * when it was opened */
int vu_open(const char *path, const VuReadOpt *o, VuReader **out, char *err, size_t errlen);

/* 1: a batch (vu_batch_free), 0: the end, < 0 */
int vu_next(VuReader *r, VuBatch *b, char *err, size_t errlen);

const VuMetrics *vu_reader_metrics(const VuReader *r);
void vu_close(VuReader *r);

/* 1: a file of that name, 0, < 0: cannot be told */
int vu_exists(const char *path);

/* exact, from the metadata */
int vu_count(const char *path, uint64_t *rows, char *err, size_t errlen);

/* 1: no rows, 0, < 0 */
int vu_is_empty(const char *path, char *err, size_t errlen);

enum { VU_HEAD, VU_TAIL, VU_SAMPLE };

/* n rows in the order of the table, without reading the others. SAMPLE: spread over the whole table, the
 * same rows for the same seed. Of o: cols and version count */
int vu_peek(const char *path, int which, uint64_t n, uint64_t seed, const VuReadOpt *o, VuBatch *out,
    char *err, size_t errlen);

/* rows, sizes, segments, columns, nulls, extension records, waiting changes as JSON. deep = 1: the table
 * is read whole for the smallest and largest value of every column */
int vu_stats(const char *path, int deep, WJBuf *out, char *err, size_t errlen);
```

### Batches over a connection

```c
/* frames for pipes and sockets: "VUF1", kind u8, 3 zero bytes, length u64, CRC-32 of the payload, CRC-32
 * of these 20 bytes; then the payload. All little-endian */
#define VU_FRAME_HEAD 24

enum { VU_FRAME_BATCH = 1, VU_FRAME_JSON = 2, VU_FRAME_ERROR = 3, VU_FRAME_END = 4 };
typedef struct { int kind; const uint8_t *p; uint64_t n; } VuFrame;
void vu_frame_put(WJBuf *out, int kind, const void *p, uint64_t n);

/* -> bytes used, 0: more bytes are needed, < 0: VU_E_CORRUPT, or VU_E_LIMIT when the frame is longer than
 * max (0: 1 GiB) */
int64_t vu_frame_get(const uint8_t *p, uint64_t n, uint64_t max, VuFrame *f);

/* a batch as one frame: its payload is a complete .vcol image */
int vu_batch_frame(const VuBatch *b, int level, WJBuf *out, char *err, size_t errlen);

int vu_frame_batch(const VuFrame *f, VuBatch *out, char *err, size_t errlen);
```

## Schemas

```c
/* types as w5r_type_name says them ("bool", "i1" .. "i8", "u1" .. "u8", "f4", "f8", "text", "json", ...),
 * and "datetime" (with a unit) and "decimal" (with places) */
typedef struct {
    char *name; uint32_t name_len;
    char type[12];
    int unit;                 /* datetime: 0 .. 9 = Y M W D h m s ms us ns */
    int places;               /* decimal */
    /* read from a file: it has nulls (or is a datetime, whose nulls are not counted) */
    int nullable;
    int pii;                  /* VU_PII_, 0: not known */
    char *paths;              /* documents: {path: [types]} as JSON, or NULL */
    /* structs, enums, bytes, complex numbers, fractions: what they consist of, as JSON (utils/forms.c), or
     * NULL */
    char *form;
} VuField;

typedef struct { VuField *f; uint32_t n; } VuSchema;
void vu_schema_free(VuSchema *s);
int vu_schema_add(VuSchema *s, const char *name, const char *type, int unit_or_places, int nullable);
int64_t vu_schema_find(const VuSchema *s, const char *name, uint64_t len);

/* no column is read whole */
int vu_schema_read(const char *path, VuSchema *out, char *err, size_t errlen);

void vu_schema_json(const VuSchema *s, WJBuf *out);
int vu_schema_parse(const uint8_t *json, uint64_t n, VuSchema *out, char *err, size_t errlen);

/* 1: every value of type a can be held by type b without loss */
int vu_widens(const VuField *a, const VuField *b);

/* {"added":[..],"removed":[..],"changed":[{"name","from","to","safe"}]}. -> 1: what was written with a can
 * be read as b, 0: not */
int vu_schema_diff(const VuSchema *a, const VuSchema *b, WJBuf *out);

/* a batch with the columns and types of another schema, by name and in its order. A column that is missing
 * becomes nulls when it may. on_bad: VU_BAD_FAIL, or VU_BAD_SKIP: rows with a value that does not fit are
 * taken out, their places in the batch go to *bad (free it; may be NULL) */
int vu_coerce(VuBatch *b, const VuSchema *to, int extra, int on_bad, uint64_t **bad, uint64_t *nbad, char *err,
    size_t errlen);

/* json: [{"level","what","column","detail"}] */
typedef struct { int ok; uint32_t errors, warnings; uint64_t rows, bad_rows; WJBuf json; } VuReport;

void vu_report_free(VuReport *r);

/* every checksum and every value, then the columns against expected (or NULL). -> VU_OK when it could be
 * judged; the verdict is in out->ok */
int vu_validate(const char *path, const VuSchema *expected, const VuLimits *lim, VuReport *out, char *err,
    size_t errlen);
```

```c
int w5_schema_diff(const W5Many *a, const W5Many *b, WJBuf *out);
int w5_schema_compatible(const W5Many *s, const W5In *in, uint32_t ncols, char *err, size_t errlen);
```

### Checks, digests and listings

```c
/* by the first bytes: 1, 0, < 0: cannot be read */
int vu_is_vcol(const char *path);

/* header, footer, lists and their checksums, without the data: is the file complete? */
int vu_check_ends(const char *path, char *err, size_t errlen);

/* SHA-256 of the file */
int vu_digest(const char *path, char hex64[65], uint64_t *size, char *err, size_t errlen);

/* VU_E_CORRUPT when it differs */
int vu_check_digest(const char *path, const char *hex64, char *err, size_t errlen);

/* {"append": true, ...}: what the format can do, and which codecs and extras this build has
 * (w5_capabilities) */
void vu_capabilities_json(WJBuf *out);

/* a key of that object -> 1, 0; not known: 0 */
int vu_supports(const char *what);

/* val NULL: a null value (__HIVE_DEFAULT_PARTITION__) */
typedef struct { char *key, *val; } VuPart;

/* "dt=2026-12-23/region=us", odd bytes as %XX; a zero byte follows that out->n does not count */
void vu_part_path(const VuPart *p, uint32_t n, WJBuf *out);

/* the key=value folders of a path -> how many */
uint32_t vu_part_parse(const char *path, VuPart **out);

void vu_part_free(VuPart *p, uint32_t n);

/* ? [a-z] within a name, ** over folders */
int vu_match(const char *pattern, const char *path);

typedef struct { char *path; uint64_t size; int64_t mtime_ms; } VuFile;

/* the files below dir whose path from dir matches (NULL: all that end in .vcol), sorted. Links to folders
 * are not followed; names that start with a dot or "_" are left out */
int vu_list(const char *dir, const char *pattern, VuFile **out, uint32_t *n, char *err, size_t errlen);

void vu_files_free(VuFile *f, uint32_t n);

/* keeps the files whose folders pass all tests on partition keys; a file without the key stays -> how many
 * are left */
uint32_t vu_prune(VuFile *f, uint32_t n, const VuTest *tests, uint32_t ntests);
```

### Locks, leases and folders of files

```c
/* the writers' lock of the library (path.lock), for changes made from outside it. The w5_ functions that
 * change a file take it themselves: do not call them while holding it */
int vu_lock(const char *path, uint32_t wait_ms, W5Lock *l, char *err, size_t errlen);

void vu_unlock(W5Lock *l);

/* changes whenever the file does. strong = 1: from the content (read whole), else from inode, size and
 * time */
int vu_etag(const char *path, int strong, char out[80], char *err, size_t errlen);

/* a lease: a lock that runs out, for processes that may die or hang. Every new holder gets a higher token;
 * give it to whatever is written, and refuse lower ones there. Leases compare clocks: all machines must
 * agree on the time to well within ttl_ms */
typedef struct { char *path; char owner[33]; uint64_t token; int64_t until_ms; } VuLease;

/* VU_E_BUSY: somebody has it. The state is in path.lease */
int vu_lease_take(const char *path, uint32_t ttl_ms, VuLease *l, char *err, size_t errlen);

/* VU_E_FENCED: lost */
int vu_lease_renew(VuLease *l, uint32_t ttl_ms, char *err, size_t errlen);

int vu_lease_check(const VuLease *l, char *err, size_t errlen);
void vu_lease_drop(VuLease *l);

/* a dataset: a folder of .vcol files that never change, and dir/_vcol/manifest-N.json, one for every
 * state. A state is there whole or not at all; readers of an old one are not disturbed until vu_ds_vacuum
 * takes it away. The name of a file that was removed must not be used again - path: from dir, with /.
 * sha256 "": not taken */
typedef struct { char *path; uint64_t rows, bytes; char sha256[65]; } VuRef;

typedef struct {
    char *dir; uint64_t snapshot; int64_t time_ms; char *op;
    VuRef *f; uint32_t n;
    /* the deliveries that are in: the last VU_KEEP_IDS */
    char **ids; uint64_t *id_snapshot; uint32_t nids;
} VuDataset;

#define VU_KEEP_IDS 10000

/* 0: the newest; a folder without a state: snapshot 0, no files */
int vu_ds_open(const char *dir, uint64_t snapshot, VuDataset *out, char *err, size_t errlen);

void vu_ds_close(VuDataset *d);

typedef struct {
    const char *const *add; uint32_t nadd;      /* paths from dir of files that are there already */
    const char *const *remove; uint32_t nremove;
    const char *op;                             /* "append", "compact", ... for people */
    /* a name for this delivery: a second commit with it does nothing */
    const char *batch_id;
    uint64_t if_snapshot;                       /* only on top of this state (0: on the newest) */
    int digest;                                 /* 1: with the SHA-256 of the added files */
} VuCommit;

/* -> VU_OK, 1: batch_id was in already (*snapshot: since where), VU_E_CONFLICT: a removed file is gone or
 * if_snapshot is not the newest. Added files must have the columns of the others */
int vu_ds_commit(const char *dir, const VuCommit *c, uint64_t *snapshot, char *err, size_t errlen);

/* merges small files of one folder up to target bytes, as one commit -> *merged: files that went into
 * others. They stay on disk until vu_ds_vacuum */
int vu_ds_compact(const char *dir, uint64_t target, const W5Write *w, uint32_t *merged, char *err,
    size_t errlen);

/* removes states that are not among the newest `keep` and were replaced more than min_age_ms ago (choose
 * it longer than any reader runs), the files only they had, and temporary files that old. apply 0: only
 * says what it would do. Files it does not know are counted and never touched. out:
 * {"snapshots","files","temporary","unknown","bytes"} */
int vu_ds_vacuum(const char *dir, uint32_t keep, int64_t min_age_ms, int apply, WJBuf *out, char *err,
    size_t errlen);
```

### Hiding values, personal data, ages of files

```c
/* NULL: no value. FIXED: "***". LAST: stars but for the last `keep` characters (values that short become
 * stars whole). HASH: 32 hex digits, the same for the same value and key, so that tables can still be
 * joined; the key is needed because hashes of phone numbers and the like can be guessed. All but NULL make
 * a text column */
enum { VU_MASK_NULL, VU_MASK_FIXED, VU_MASK_LAST, VU_MASK_HASH };

typedef struct VuMask { const char *col; int how; uint32_t keep; const uint8_t *key; uint64_t key_len; } VuMask;

/* a mask for a column that is not there is an error */
int vu_mask(VuBatch *b, const VuMask *m, uint32_t n, char *err, size_t errlen);

enum { VU_PII_NONE, VU_PII_EMAIL, VU_PII_PHONE, VU_PII_CARD, VU_PII_IP, VU_PII_ID, VU_PII_NAME, VU_PII_ADDRESS,
    VU_PII_BIRTH };

const char *vu_pii_name(int pii);

/* a guess from the name and up to 200 values. It misses things: a help for people who tag columns, not a
 * proof that a column is harmless */
int vu_pii_guess(const W5In *c);

/* sets pii of the fields that have none -> how many */
uint32_t vu_schema_tag(VuSchema *s, const VuBatch *b);

/* files by age: of the rules that fit a file, the one with the highest age is told to fn, which moves,
 * archives or removes it */
typedef struct { const char *pattern; int64_t after_ms; const char *action; } VuRule;

/* not 0: stop */
typedef int (*VuRuleFn)(void *ctx, const char *dir, const VuFile *f, const char *action);

int vu_lifecycle(const char *dir, const VuRule *rules, uint32_t n, int64_t now_ms /* 0: now */, VuRuleFn fn,
    void *ctx, char *err, size_t errlen);
```

---

[Back to the overview](README.md)
