# Versions: `utils/versioning/versioning.h`

Versions, branches and merging.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Header: `porting/tools/version/version.h`. One function takes a question in JSON. `path` is the data file or its `NAME.ver.lku`.

```c
/* out: NULL, or the result behind what is in it; nothing is added when there is no result. 0 or a VU_E_
 * code with a message */
int vcol_port_versions(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

A version is named by its number or by a text: `dev` (the newest of a branch), `release 1` (a label), `dev~2` (two before), or nothing (the newest of the open branch). Its tables are read as usual, from the address `sales.vcol@dev`.

These are versions that lie beside a file. Versions within a file are part of [Tables](tables.md#versions-within-a-file).

### Inside the library: `utils/versioning/versioning.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
typedef struct Vvr Vvr;
#define VVR_NONE 0xFFFFFFFFFFFFFFFFull                                /* no version */

/* kind of a dataset */
enum { VVR_TABLE = 1, VVR_DATABASE = 2, VVR_SET = 3 };

typedef struct {
    const char *branch;                                               /* name of the first branch, NULL: main */
    const char *author, *note;                                        /* of version 1 */
    /* 0: 16 diffs in a row, 50 % of the complete file */
    uint32_t most_diffs, most_percent;
    /* of the lookup file: 0, 20, 50, 80; UINT32_MAX: 50 */
    uint32_t ecc;
} VvrInit;

/* path: a table, a database file or a lookup file of a set (*.ptn.lku). Makes version 1 and the lookup
 * file; VU_E_EXISTS: there is a family already */
int vvr_init(const char *path, const VvrInit *o, Vvr **out, char *err, size_t errlen);

/* path: the dataset, or its *.ver.lku. VU_E_NOTFOUND: it has no versions */
int vvr_open(const char *path, Vvr **out, char *err, size_t errlen);

void vvr_close(Vvr *v);

/* what others did since. Every function that changes something does it itself */
int vvr_refresh(Vvr *v, char *err, size_t errlen);

/* 1: there is a family for this file, 0 */
int vvr_is(const char *path);

/* VVR_TABLE .. */
int vvr_kind(const Vvr *v);
```

## Saving

| `do` | Options | What it does |
|---|---|---|
| `init` | `[branch author note most_diffs most_percent ecc]` | Begins to keep versions |
| `is` | | True or false |
| `find` | `[version]` | `{"version":n}` |
| `tables` | `[version]` | The tables of a version |
| `address` | `[version database table]` | The address under which a table of it is read |
| `file` | `[version]` | `{"path","temporary"}`. Remove a temporary one after use |
| `export` | `to [version replace]` | An ordinary file of a version |
| `work` | `[branch]` | The working file of a branch: change this one |
| `commit` | `[branch note author complete checkpoint]` | Makes a version of the working file |
| `discard` | `[branch database table]` | Back to the newest version |
| `branch` | `name [from]` | A new branch |
| `rename`, `delete` | `name to`, `name [force]` | Of a branch |
| `protect`, `unprotect`, `close`, `reopen`, `switch` | `name` | Of a branch |
| `reset` | `name from [force]` | The branch points to another version |
| `label`, `unlabel` | `name [version]` | A name for a version |
| `keep` | `version [on]` | `clean` never takes it |

### Inside the library: `utils/versioning/versioning.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* "dev", "7", "release 1", "dev~2", "~1" (from the open branch), "" (its newest). VU_E_NOTFOUND, VU_E_ARG */
int vvr_find(Vvr *v, const char *name, uint64_t *version, char *err, size_t errlen);

/* a table of a version, all diffs laid over it. database, table: NULL in a family of one table, and where
 * a file has only one. *out NULL with VU_OK: the table has no rows. w5set_close it; it may live longer
 * than v. Not for sets */
int vvr_read(Vvr *v, uint64_t version, const char *database, const char *table, W5Many **out, char *err,
    size_t errlen);

/* the same as a name that w5set_open, vu_open .. take; free() it. NULL: no such table */
char *vvr_address(Vvr *v, uint64_t version, const char *database, const char *table, char *err, size_t errlen);

/* [{"id","database","table","rows","columns":[..],"rules"}] */
int vvr_tables(Vvr *v, uint64_t version, WJBuf *out, char *err, size_t errlen);

/* "sales.vcol@dev:work" and "sales.vcol@dev" taken apart: 1 and the path of the file, free(*file), and
 * where in path the name begins (behind the @); 0: no such name, or a file is called so */
int vvr_named(const char *path, char **file, const char **name);

/* the same names as vvr_find, and "dev:work", as the path of an ordinary complete file that is only read:
 * its own file, or (temporary 1) one that was laid together and that the caller removes after use. For
 * programs that need a whole file; tables are better read with vvr_read. free(*path). A set: always its
 * own lookup file */
int vvr_path(Vvr *v, const char *name, char **path, int *temporary, char *err, size_t errlen);

/* an ordinary complete file of a version. mode: VU_CREATE or VU_REPLACE. A set: path is a folder that is
 * not there yet, or empty */
int vvr_export(Vvr *v, uint64_t version, const char *path, int mode, char *err, size_t errlen);

/* the path of the working file of a branch (NULL: the open one), made when it is not there; free() it */
int vvr_work(Vvr *v, const char *branch, char **path, char *err, size_t errlen);

enum { VVR_FULL = 1, VVR_CHECKPOINT = 2 };
typedef struct { const char *branch, *note, *author; int flags; } VvrCommit;

/* 1: nothing has changed, no version. VU_E_CONFLICT: a merge waits for decisions. VU_E_PERM: the branch is
 * protected or closed */
int vvr_commit(Vvr *v, const VvrCommit *o, uint64_t *version, char *err, size_t errlen);

/* the working file (or one table in it) as the newest version */
int vvr_discard(Vvr *v, const char *branch, const char *database, const char *table, char *err, size_t errlen);

enum { VVR_B_NEW = 1, VVR_B_RENAME, VVR_B_DELETE, VVR_B_PROTECT, VVR_B_UNPROTECT, VVR_B_CLOSE, VVR_B_REOPEN,
    VVR_B_SWITCH, VVR_B_RESET };

/* from (NULL: the newest of the open branch); its prime is the branch of that version. RENAME: to. RESET:
 * the branch points to `from`; VU_E_CONFLICT when that would throw away changes that are not committed,
 * without force. DELETE without force: refused while it has versions that no other branch reaches */
typedef struct { int what; const char *name, *from, *to; int force; } VvrBranch;

int vvr_branch(Vvr *v, const VvrBranch *o, char *err, size_t errlen);

/* VVR_NONE: the label goes */
int vvr_label(Vvr *v, const char *name, uint64_t version, char *err, size_t errlen);

/* clean never takes it */
int vvr_keep(Vvr *v, uint64_t version, int on, char *err, size_t errlen);

/* 0: as it is */
int vvr_limits(Vvr *v, uint32_t most_diffs, uint32_t most_percent, char *err, size_t errlen);
```

## Comparing

| `do` | Options | What it does |
|---|---|---|
| `status` | `[branch]` | What is open |
| `log` | `[version most all table]` | The versions, the newest first |
| `show` | `[version]` | One version |
| `branches`, `labels` | | Lists |
| `diff` | `from [to\|work] [database table rows most]` | What is different. `work`: the working file of this branch |
| `who` | `table column row [version database]` | The version that changed this cell last |

### Inside the library: `utils/versioning/versioning.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* changed: 1: there are changes that are not committed, or a merge is open */
int vvr_status(Vvr *v, const char *branch, WJBuf *out, int *changed, char *err, size_t errlen);

/* the versions a branch (or any name) stands on, newest first, at most `most` (0: all). all: both parents
 * of merges. table: only versions that changed it */
int vvr_log(Vvr *v, const char *name, uint64_t most, int all, const char *table, WJBuf *out, char *err,
    size_t errlen);

int vvr_show(Vvr *v, uint64_t version, WJBuf *out, char *err, size_t errlen);
int vvr_branches(Vvr *v, WJBuf *out, char *err, size_t errlen);
int vvr_labels(Vvr *v, WJBuf *out, char *err, size_t errlen);

/* what is different between two versions, or a version and the working file of a branch (b VVR_NONE: work,
 * NULL: of the open one). rows: the places too, at most `most` per table. -> VU_OK the same, 1 different */
int vvr_compare(Vvr *v, uint64_t a, uint64_t b, const char *work, const char *database, const char *table,
    int rows, uint64_t most, WJBuf *out, char *err, size_t errlen);

/* {"version","value","before"}: the version that changed this cell last. row: its number in that version
 * of the table */
int vvr_who(Vvr *v, uint64_t version, const char *database, const char *table, const char *column,
    uint64_t row, WJBuf *out, char *err, size_t errlen);
```

## Merging

| `do` | Options | What it does |
|---|---|---|
| `merge` | `version [into]` | Brings a version into a branch |
| `rebase` | `[into onto]` | The versions of a branch on top of another |
| `pick` | `version [into]` | The change of one version |
| `revert` | `version [into]` | Takes the change of one version back |
| `squash` | `version [into]` | Several versions become one |
| `conflicts` | `[branch]` | `{"open":n,"conflicts":[..]}` |
| `resolve` | `take`, `which` or `table [column row database]` | `take`: `ours`, `theirs`, or `value` with a text |
| `finish` | `[branch]` | When everything is decided |
| `stop` | `[branch]` | Gives up; the branch is as it was |
| `stash`, `stashes`, `unstash`, `unstash_drop` | `[branch note]`, `[branch name]` | Puts changes aside and takes them back |

The first five also take `note author prefer dry force`. `prefer` is `ask`, `ours` or `theirs`. When the answer has `"waits": true`, nothing has changed yet and there is something to decide.

### Inside the library: `utils/versioning/versioning.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* what happens with a cell that both sides changed differently */
enum { VVR_ASK = 0, VVR_OURS = 1, VVR_THEIRS = 2 };

typedef struct { const char *into; uint64_t version; const char *note, *author; int prefer, dry;
    const char *onto; int force; } VvrMerge;

/* version: the new one, VVR_NONE: none; versions: how many were made; json: details. free(json.p) */
typedef struct { uint64_t version, conflicts, versions; int forward; WJBuf json; } VvrResult;

/* All of these: 1 when conflicts wait (vvr_conflicts, vvr_resolve, vvr_finish or vvr_stop); nothing of the
 * branch has changed until then. merge: version into the branch `into` | rebase: the versions of `into`
 * onto `onto` (a name; NULL: the newest of its prime) | pick: the change of one version | revert: the same
 * taken back squash: version .. the newest of the branch become one, `version` is the first of them */
int vvr_merge(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);

int vvr_rebase(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
int vvr_pick(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
int vvr_revert(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
int vvr_squash(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
enum { VVR_S_SAVE = 1, VVR_S_LIST, VVR_S_TAKE, VVR_S_DROP };
int vvr_stash(Vvr *v, int what, const char *branch, const char *name /* NULL: the last one */,
    const char *note, VvrResult *r, char *err, size_t errlen);

/* [{"n","kind","database","table","row","column","before","ours","theirs","take"}] */
int vvr_conflicts(Vvr *v, const char *branch, WJBuf *out, uint64_t *open, char *err, size_t errlen);

/* which: all, or those of a table, a column, a row, or one number n (from 1). take: VVR_OURS, VVR_THEIRS,
 * or VVR_ASK with a value as text (cells only) */
typedef struct { const char *branch; int all; uint64_t n; const char *database, *table, *column; int64_t row;
    int take; const char *value; } VvrResolve;

int vvr_resolve(Vvr *v, const VvrResolve *o, uint64_t *left, char *err, size_t errlen);

/* when everything is decided. VU_E_CONFLICT: it is not */
int vvr_finish(Vvr *v, const char *branch, VvrResult *r, char *err, size_t errlen);

/* gives up; the branch is as it was */
int vvr_stop(Vvr *v, const char *branch, char *err, size_t errlen);
```

## Removing

| `do` | Options | What it does |
|---|---|---|
| `clean` | `[days dry deep]` | Removes old versions that nothing needs |
| `complete` | `version` | A whole file for a version that is stored as a difference |
| `verify` | `[version]` | `{"bad":n,"details":..}` |
| `rebuild` | | The lookup file again, when it is lost |
| `purge` | `where [any database table]` | Rows leave **every** version |

### Inside the library: `utils/versioning/versioning.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* days: UINT32_MAX: 30 */
typedef struct { uint32_t days; int dry, deep; } VvrClean;

int vvr_clean(Vvr *v, const VvrClean *o, VvrResult *r, char *err, size_t errlen);

/* a complete file for a version that is a diff; diffs over the old file go on using that */
int vvr_complete(Vvr *v, uint64_t version, char *err, size_t errlen);

/* rows that pass the tests (all of them, or one with any) are taken out of EVERY version and working file;
 * versions that had such rows are made again and get new numbers */
int vvr_purge(Vvr *v, const char *database, const char *table, const VuTest *t, uint32_t nt, int any,
    VvrResult *r, char *err, size_t errlen);

int vvr_verify(Vvr *v, uint64_t version /* VVR_NONE: all */, WJBuf *out, uint64_t *bad, char *err,
    size_t errlen);

/* the lookup file is lost: made again from the version files */
int vvr_rebuild(const char *path, WJBuf *out, char *err, size_t errlen);
```

---

[Back to the overview](README.md)
