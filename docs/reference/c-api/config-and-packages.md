# Configuration, packages and nested files

`Config.vcol`, packages and files as values.

> **Status:** draft for version 0.0.0. In development: these parts can still change. The declarations are taken from the headers.

## Configuration

Header: `utils/config/config.h`. Link with `libvcol`.
`Config.vcol` holds what belongs to the data of a folder and is no data. The library reads and writes it by itself; this function is for programs that show it.

```c
int vcol_config(const char *where, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

| `do` | Options | What it does |
|---|---|---|
| `list` | | What is in it, and what lies beside it |
| `check` | | Tests every file in it: `{"files":[{"name","ok","why"}],"wrong":n}` |
| `out` | `name to` | A copy as a file of its own |
| `take` | `name [replace]` | What lies beside the data goes in now |
| `drop` | `name` | Removes it. Nothing else has it then |
| `tidy` | | Closes the holes, when nobody reads it |

`where`: a folder, a file in it, or its `Config.vcol`.

### Saving by itself

Header: `utils/autosave/autosave.h`.

```c
/* ms: nobody makes a commit of every key press */
#define VCOL_AUTOSAVE_LEAST 1000u

#define VCOL_AUTOSAVE_MOST 86400000u

/* 0 ms: this one is off. own: the file has times of its own */
typedef struct { int on, own; uint32_t after_ms, every_ms; } VcolAutosave;

/* how `path` is saved (NULL: the default). What cannot be read counts as not there */
void vcol_autosave_of(const char *path, VcolAutosave *out);

/* options: {"do":"show|on|off|set|reset", "path", "after_ms", "every_ms"}: without path the default;
 * reset: the file has no times of its own any more; set and on take the times that are given, the others
 * stay. out: {"on","after_ms","every_ms","own","kept":"file|account|default","path"} as it is then */
int vcol_autosave(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

## Packages

Header: `utils/package/package.h`.

```c
int vcol_package(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

| `do` | Options | What it does |
|---|---|---|
| `pack` | `what to [part logs history versions repair]` | Files or folders into `NAME.pkg.vcol`, or parts of `part` bytes |
| `list` | `path` | What is in it. Of a set of parts the first one is enough |
| `check` | `path [untrusted]` | Every byte |
| `unpack` | `path to [as untrusted]` | Nothing is written when one of the names is there already |
| `join` | `path to` | The parts as one file |

Nothing in a package runs: its programs arrive without approval.

```c
/* 5: a package, 6: a part of one, 0 */
int vcol_package_is(const char *path);

/* the package as a folder, for reading: behind *folder and a / stand its files, and those of each
 * Config.vcol beside their data. *one: the only file of data in it, NULL: there are several. Every
 * function of the library takes these names, in this process. free both; vcol_package_unmount(folder) when
 * nothing is to be opened there any more: what is open stays readable */
int vcol_package_mount(const char *path, char **folder, char **one, char *err, size_t errlen);

void vcol_package_unmount(const char *folder);
```

## Nested files

Header: `utils/nested/nested.h`. Vcol files that lie in others: in a cell, in an archive, in a file system, in a package; at most eight deep.

```c
#define VCOL_IN_LEVELS 8

/* the file around and each one on the way are checked as files from somebody else before anything in them
 * is used */
enum { VCOL_IN_UNTRUSTED = 1 };

/* "big.vcol::files.data[7]" -> where the first "::" behind the name of a file stands, NULL: this names no
 * place in a file. A file that is really called so counts first */
const char *vcol_in_place(const char *name);

/* name: a name for what lies at `place` in the file host, for every function of the library that reads, in
 * this process; vcol_close_in(*name) and free it. Steps have "::" between them: table.column[7] column[7]
 * table.column[id=7] a cell: the first row is 0, or a value of another column 2026/sales.vcol a file of an
 * archive, a file system or a package orders a table, only at the end: *name is then an address as of
 * vdb_address What is open under the name stays readable when it is closed. An empty place: host itself */
int vcol_open_in(const char *host, const char *place, int flags, char **name, char *err, size_t errlen);

void vcol_close_in(const char *name);

/* host::place names a cell of the type vcol, or a file *.vcol in an archive or a file system; files around
 * it may be several deep. change gets a copy on the disk that is its own and changes it; 0: it is put
 * back, whole. VU_E_CONFLICT: somebody changed the value meanwhile, and nothing was done. What change left
 * beside the file (programs, pages) has no place in a cell: VU_E_ARG */
int vcol_change_in(const char *host, const char *place, int (*change)(void *who, const char *file, char *err,
    size_t errlen), void *who, char *err, size_t errlen);
```

```c
int vcol_nested(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

| `do` | Options | What it does |
|---|---|---|
| `info` | `path [place untrusted]` | `{"use","bytes","tables":[..]}` |
| `verify` | `path [place untrusted]` | Every byte of it and of all files in it |
| `open`, `close` | `path place`, `name` | A name that every function that reads takes |

---

[Back to the overview](README.md)
