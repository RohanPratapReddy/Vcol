# Archives: `utils/archive/archive.h`

Folders as one file.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Header: `porting/tools/archive/archive.h`. One function takes a question in JSON.

```c
/* data: for "put" alone, else NULL. out: NULL, or the result behind what is in it. 0 or a VU_E_ code with
 * a message */
int vcol_port_archive(const char *options, uint64_t n, const void *data, uint64_t ndata, WJBuf *out, char *err,
    size_t errlen);
```

An archive is named by `path`, or by `handle`, a number that `open` gives. A call with `path` shows the newest state; one with a handle shows the state that it opened, until `refresh` or a change of its own.

- PACK, the options of packing: `owners`, `xattr`, `sha256`, `keep_packed` (packed files inside are not opened), `lepton` (JPEG files about a fifth smaller, slower to unpack), `cores`, `group`.
- OUT, the options of unpacking: `replace`, `links_out`, `restore` (owners and attributes), `setuid`, `flat`.
- For all: `threads`, `max_total`, `max_file`, `max_files`, `max_memory` (0: the usual limits, -1: none).
- REPORT: `{"files","bytes","packed","notes":[{"path","code","name","error"}]}`. The notes are single files with which something went wrong while the rest was done. Look at them.
- ENTRY: `{"path","kind","size","mode","mtime_ms","content","target","uid","gid"}`.

### Inside the library: `utils/archive/archive.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* "archive" in the head of the database. A higher one is VU_E_UNSUPPORTED */
#define VAC_VERSION 1u

/* raw bytes of a group, the largest chunk Vcol allows */
#define VAC_GROUP_MOST (16u << 20)

#define VAC_DICT_MOST (1u << 20)                                      /* raw bytes of a dictionary */

/* so deep may a content name a content that names a content .. */
#define VAC_STEPS_MOST 8u

/* packed files inside packed files that are opened */
#define VAC_NEST_MOST 4u

/* an opened stream has at most so many times its packed size, else it stays packed */
#define VAC_GROW_MOST 1000u

#define VAC_NAME_MOST 1024u                                           /* bytes of one name */
#define VAC_PATH_MOST 32767u                                          /* bytes of a path inside the archive */
#define VAC_DEPTH_MOST 1024u                                          /* folders in folders */

/* starting values, not part of the format (section 12.6) */
/* so many small groups of one kind of data: vac_clean makes them into one */
#define VAC_SMALL_JOIN 8u

/* raw bytes that vac_clean packs again before each commit */
#define VAC_CLEAN_RUN (256ull << 20)

/* percent above a fresh archive from which on repacking is suggested */
#define VAC_REPACK_AT 10u

#define VAC_NONE UINT64_MAX

/* For archives of strangers. Checked against the index before anything is unpacked. In each field 0: the
 * default named here, VAC_NONE: no limit. Above one: VU_E_LIMIT */
typedef struct {
    uint64_t total;                                                   /* bytes of all files together: 1 TiB */
    uint64_t file;                                                    /* bytes of one file: 1 TiB */
    uint64_t files;                                                   /* files and folders: 100 million */
    /* bytes used at a time, for packing and unpacking: a quarter of the RAM, at least 1 GiB. Fewer threads
     * run when it is short */
    uint64_t memory;
} VacLimits;

/* asked now and then, from one thread at a time. done and all are raw bytes; all is 0 while it is not
 * known. Anything but 0 stops the work: VU_E_OTHER, and nothing was changed */
typedef int (*VacGo)(void *who, uint64_t done, uint64_t all);

/* What went wrong with single files while the rest went on. The call returns VU_OK then, and n says how
 * many there are: a program should end with an error code when it is not 0. Files left out (unreadable,
 * changed while they were read twice, devices, sockets, pipes), files that are there already, names this
 * system cannot have, bytes that purge_now could not take away - code: a VU_E_ code */
typedef struct { char *path; int code; char *text; } VacNote;

/* files, bytes, packed: what was done: files, raw bytes, bytes in the archive */
typedef struct { VacNote *note; uint64_t n, cap; uint64_t files, bytes, packed; } VacReport;

/* r itself is the caller's. Start with {0}; every `report` below may be NULL */
void vac_report_free(VacReport *r);
```

## Packing

| `do` | Options | What it does |
|---|---|---|
| `pack` | `path from [PACK]` | A folder into a new file. Result: REPORT |

### Inside the library: `utils/archive/archive.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum {                                                                /* VacPack.flags */
    /* owner and group of every file are kept */
    VAC_OWNERS = 1,
    VAC_XATTR = 2,                                                    /* extended attributes too */
    /* packed files (zip, docx, pdf, gz, png) stay as they are (section 6). Files above 256 MiB always do */
    VAC_NO_OPEN = 4,
    /* a SHA-256 for every file of up to 256 MiB, 32 bytes each, beside the 8 bytes of the check */
    VAC_SHA256 = 8,
    /* JPEG files are packed as Lepton files: about a fifth smaller, and slower to unpack. The time for
     * that is not counted (section 4.2) */
    VAC_LEPTON = 32,
    /* repair bytes. An archive is a database file, and those cannot have them yet: VU_E_UNSUPPORTED */
    VAC_FEC = 16
};

/* All zero, or NULL in its place: the defaults. There is one mode and no level: the smallest result that
 * keeps the limit for unpacking (section 4.2) */
typedef struct {
    uint32_t flags;                                                   /* VAC_OWNERS .. */
    uint32_t threads;                                                 /* 0: all. Never changes the result */
    /* of the machine that the budget for unpacking is worked out for. 0: 8. Changes the result */
    uint32_t cores;
    /* raw bytes of a group at most. 0: VAC_GROUP_MOST. Smaller: single files are read faster, the archive
     * is larger */
    uint32_t group;
    /* memory changes the time and never the result: too little for one group is VU_E_LIMIT */
    VacLimits limits;
    VacGo go; void *who;
} VacPack;

/* dir may also be a .zip, .tar, .tar.gz or .tar.zst of another program: what is in it is packed, and the
 * report names what was left out (links and names that lead out of it, what is protected or damaged)
 * packs what is in the folder dir (dir itself is the root and gives no name). file must not be there yet
 * (VU_E_EXISTS). It is written beside itself, checked, and takes its name at the end: a crash or an error
 * leaves nothing under that name. An archive inside dir that is just being written is left out */
int vac_create(const char *dir, const char *file, const VacPack *o, VacReport *report, char *err,
    size_t errlen);

enum {
    /* for changes too. The writers' lock is taken by each commit, not here */
    VAC_WRITE = 1
};

typedef struct {
    int flags;                                                        /* VAC_WRITE .. */
    uint32_t threads;                                                 /* 0: all */
    /* for the writers' lock, 0: ten seconds, then VU_E_BUSY */
    uint32_t wait_ms;
    /* as in VdbOpt: removed bytes leave the file after so long without a change. 0: 2 seconds, more for a
     * large file; UINT32_MAX: never by itself, and not when it is closed */
    uint32_t idle_ms;
    /* as in VdbOpt: they are gone when the call returns. Each change then takes as long as packing the
     * groups it touches */
    int purge_now;
    /* bytes of unpacked groups that are kept, 0: 64 MiB, VAC_NONE: none are kept */
    uint64_t cache;
    VacLimits limits;
} VacOpen;

/* o NULL: for reading. Checks the index as far as it is read, never the groups: vac_test does.
 * VU_E_SCHEMA: a good Vcol file, but no archive */
int vac_open(const char *file, const VacOpen *o, Vac **out, char *err, size_t errlen);

/* an open transaction is given up. After changes: vac_clean before. That failing is no error here: it
 * stands in the log. a NULL: nothing */
int vac_close(Vac *a, char *err, size_t errlen);

/* shows the newest state from now on. -> 1: it is another one, 0: the same, < 0: error */
int vac_refresh(Vac *a, char *err, size_t errlen);

/* 1: an archive, 0 */
int vac_is(const char *file);

typedef struct {
    uint64_t files, folders, contents, groups;
    uint64_t bytes;                                                   /* of all files as they come out */
    uint64_t size;                                                    /* of the archive on the disk */
    uint64_t index;                                                   /* of that: names, contents, parts */
    /* of that: removed or replaced, still there. Groups that are dead in part are counted by their share,
     * and ranges that are zeros already too */
    uint64_t dead;
    /* percent it is about above a fresh one: from VAC_REPACK_AT on vac_repack is worth it. Dead bytes do
     * not count: vdb_vacuum takes them out */
    uint32_t above;
    /* 1: inside a wrapper: every change copies the whole file (section 13) */
    int encrypted;
} VacInfo;

/* from the index alone */
int vac_info(Vac *a, VacInfo *out, char *err, size_t errlen);
```

## Reading

| `do` | Options | What it does |
|---|---|---|
| `list` | `[name depth most]` | what is in the folder name; depth 0: all below it. result: `[ENTRY]` |
| `stat` | `name` | result: ENTRY |
| `find` | `pattern [most]` | * ? and ** as in archive.h. result: `[ENTRY]` |
| `grep` | `text [name nocase binary most]` | result: `[{"path","line","at","text"}]` |
| `read` | `name [start count]` | result: the bytes themselves. As a task: `{"bytes":n,"text":".."}`, and "data64" when it is no UTF-8 |

| `do` | Options | What it does |
|---|---|---|
| `info` |  | result: `{"files","folders","contents","groups","bytes","size","index","dead","above","encrypted"}` |
| `test` |  | every byte. result: REPORT, whose notes are the damaged files |

| `do` | Options | What it does |
|---|---|---|
| `is` | `path` | result: true or false |
| `open` | `path [write]` | result: `{"handle":n}` |
| `refresh` | `handle` | result: true: there is a newer state |

**Archives from somebody else.** With `"untrusted": true` the archive is read by a process of its own that can do nothing else. `vcol_box_program` or the variable `VCOL_BOX` has to name the program `vcol`, or the answer is an error. `seal_keys`, `seal_password`, `need_seal` and `min_seal` say who must have sealed it.

### Inside the library: `utils/archive/archive.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum { VAC_FILE = 1, VAC_FOLDER = 2, VAC_SYMLINK = 3, VAC_HARDLINK = 4 };

typedef struct {
    /* inside the archive; what these point to is good until the callback returns */
    const char *path;
    int kind;                                                         /* VAC_FILE .. */
    uint32_t mode;                                                    /* rights, 12 bits */
    /* raw bytes; a folder and a symbolic link: 0 */
    uint64_t size;
    int64_t mtime;
    /* its id, 0: none. The same id: the same bytes. A changed file gets another one */
    uint64_t content;
    /* of a symbolic link, bytes as they were; a hard link: the path of the first file; else NULL */
    const char *target;
    int64_t uid, gid;                                                 /* -1: not kept */
} VacEntry;

/* called for each entry, in order: a folder before what is in it, names by their bytes. Anything but 0
 * ends the walk, and the function returns VU_OK */
typedef int (*VacSee)(void *who, const VacEntry *e);

/* out is good until the next call with this handle. VU_E_NOTFOUND */
int vac_stat(Vac *a, const char *path, VacEntry *out, char *err, size_t errlen);

/* what is in the folder path (a file: itself). depth 0: everything below it, 1: only what is right in it,
 * .. */
int vac_list(Vac *a, const char *path, uint32_t depth, VacSee see, void *who, char *err, size_t errlen);

/* names that fit: '*' any bytes but '/', '**' any bytes, '?' one character. A pattern without '/' is held
 * against the name alone. Upper and lower case differ */
int vac_find(Vac *a, const char *pattern, VacSee see, void *who, char *err, size_t errlen);

/* count bytes of a file from byte `from` on into buf, as many as there are: *got. Only the groups that
 * hold them are unpacked. A symbolic link inside the archive is followed, at most 40 times, and never out
 * of it */
int vac_read(Vac *a, const char *path, uint64_t from, void *buf, uint64_t count, uint64_t *got, char *err,
    size_t errlen);

/* the same, piece by piece (count VAC_NONE: to the end), for files larger than the memory. When the whole
 * file went through, its check is compared at the end: VU_E_CORRUPT then means that what was handed out is
 * not to be used. Anything but 0 from sink stops it: VU_E_OTHER */
typedef int (*VacSink)(void *who, const uint8_t *p, uint64_t n);

int vac_show(Vac *a, const char *path, uint64_t from, uint64_t count, VacSink sink, void *who, char *err,
    size_t errlen);

/* A to Z like a to z; look into files with zero bytes too */
enum { VAC_GREP_NOCASE = 1, VAC_GREP_BINARY = 2 };

typedef struct {
    const char *path;
    /* from 1; the place of the hit in the file, from 0 */
    uint64_t line, at;
    /* the line without its end, at most 64 KiB around the hit */
    const char *text; uint64_t len;
} VacHit;

/* lines that hold the bytes text, in every file below path. A line with several hits comes once. No
 * patterns: plain bytes. hit: anything but 0 ends it, VU_OK */
int vac_grep(Vac *a, const char *path, const char *text, uint64_t len, int flags, int (*hit)(void *who,
    const VacHit *h), void *who, char *err, size_t errlen);
```

## Changing

| `do` | Options | What it does |
|---|---|---|
| `put` |  | name, and from: a file or folder on the disk, or text, or data64, or the bytes that the call was given; or items: a list of these. `[PACK]`. kind: "file", "folder", "symlink" (text: where it leads to), mode, mtime_ms: when it does not come from the disk. only_if: the "content" it must have now, 0: it must not be there; else the error "conflict", and nothing is changed. result: REPORT |
| `remove` | `names` | result: REPORT |
| `move` | `from to` |  |

| `do` | Options | What it does |
|---|---|---|
| `clean` |  | what was removed leaves the file now. result: `{"groups_gone","groups_new","bytes_gone"}` |
| `repack` | `path [to PACK]` | as small as a new one; to: into another file |

| `do` | Options | What it does |
|---|---|---|
| `begin`, `commit`, `rollback` | `handle` | the changes in between are one: all or nothing |
| `close` | `handle` | those left open are closed when the program ends |

### Inside the library: `utils/archive/archive.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* as vdb_begin, vdb_commit and vdb_rollback: the changes that follow go into one commit. This handle sees
 * them at once, others after it. A call that fails in between changes nothing and leaves the transaction
 * open. vac_commit: VU_E_BUSY leaves it open, commit again; VU_E_CONFLICT: somebody changed the same
 * files: nothing was done, begin again */
int vac_begin(Vac *a, char *err, size_t errlen);

int vac_commit(Vac *a, VacReport *report, char *err, size_t errlen);

/* none open: VU_OK */
int vac_rollback(Vac *a, char *err, size_t errlen);

typedef struct {
    /* its place in the archive. Folders above it are made */
    const char *path;
    /* on the disk: a file, a link, or a folder with all in it. NULL: the bytes below */
    const char *from;
    const void *data; uint64_t n;
    /* only when from is NULL: 0 or VAC_FILE, VAC_FOLDER (an empty one), VAC_SYMLINK (data: the target) */
    int kind;
    /* only when from is NULL. mode 0: 0644, folders 0755; mtime 0: now */
    uint32_t mode; int64_t mtime;
    /* 1: only when the file there has the content `was` (0: when there is none), else VU_E_CONFLICT and
     * nothing of the whole call is done. This is how a file is edited: vac_stat, vac_get, the editor,
     * vac_put */
    int only_if;
    uint64_t was;
} VacPut;

/* Adds files, or replaces them. Folders are joined: what is in the archive and not in `from` stays. A file
 * in the place of a folder, or a folder in that of a file: VU_E_EXISTS. Packs before it takes its turn as
 * a writer. Stretches that are in the old version of the file, or in others that are likely alike, are not
 * written again */
int vac_put(Vac *a, const VacPut *item, uint64_t n, const VacPack *o, VacReport *report, char *err,
    size_t errlen);

/* another name or folder. to must not be there (VU_E_EXISTS), nor lie in from (VU_E_ARG). Only names are
 * written */
int vac_move(Vac *a, const char *from, const char *to, char *err, size_t errlen);

/* Files, and folders with all in them. A path that is not there: VU_E_NOTFOUND, nothing is removed. Takes
 * the same time for every size: only the index is written. The bytes leave the file as VacOpen says
 * (idle_ms, purge_now, closing). Until then whoever has the file can read them. The same holds for the old
 * version of a file that vac_put replaces. With purge_now, what cannot go is a note with the path of the
 * removed file: VU_E_CONFLICT: a file named in the text has the same bytes (only whole files are compared,
 * not stretches); VU_E_BUSY: somebody still reads an old state, and the next writer writes the zeros.
 * Copies, backups and what the storage below keeps are out of reach */
int vac_remove(Vac *a, const char *const *paths, uint64_t n, VacReport *report, char *err, size_t errlen);

typedef struct { uint64_t groups_gone, groups_new, bytes_gone; } VacCleaned;

/* what db/tidy.c does for other tables, for the groups (section 12.4); called when the archive is idle, by
 * vac_close, with purge_now, or by hand. Contents that no file needs go; groups without a needed byte go;
 * every other group with bytes that nothing needs is packed again without them, and compared; small ones
 * are joined. Then the old ones are dead ranges and become zeros. Commits after each VAC_CLEAN_RUN raw
 * bytes, so a crash loses little. Readers and other writers do not wait: when one came first, it begins
 * that run again. THE ORDER: tables cannot be dropped inside a transaction (db/db.h). So the new index is
 * committed first, then the tables of the old groups are dropped. A crash in between leaves groups that
 * nothing names: the next run finds and drops them. The file does not become shorter: vdb_vacuum does
 * that, as for every database file, and copies the groups packed - out may be NULL */
int vac_clean(Vac *a, VacCleaned *out, char *err, size_t errlen);

/* packs the whole archive anew, as vac_create would, beside itself; compares every file; then takes its
 * place. Needs the space of the new one. No handle of the caller may be open on it. into: as another file,
 * and this one stays; NULL: in its place */
int vac_repack(const char *file, const char *into, const VacPack *o, char *err, size_t errlen);

/* the whole index and every group, every content put together and compared with its check. Damaged files
 * are notes (VU_E_CORRUPT), and it returns VU_E_CORRUPT when there is one. Changes nothing */
int vac_test(Vac *a, VacGo go, void *who, VacReport *report, char *err, size_t errlen);
```

## Unpacking

| `do` | Options | What it does |
|---|---|---|
| `unpack` | `path\|handle to [names OUT]` | `names`: files and folders; none: everything. Result: REPORT |

### Inside the library: `utils/archive/archive.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum {
    /* what is there already is replaced, each file in one step. Else it stays, with a note VU_E_EXISTS */
    VAC_OVER = 1,
    /* links may lead out of the target folder. Else they are left out, with a note VU_E_PERM */
    VAC_LINKS_OUT = 2,
    /* owner, group and extended attributes, when the archive has them */
    VAC_RESTORE = 4,
    /* setuid, setgid and sticky bits. Else they are taken away */
    VAC_SETUID = 8,
    /* without the folders above each path that was asked for */
    VAC_FLAT = 16
};

/* NULL: all zero */
typedef struct { int flags; uint32_t threads; VacLimits limits; VacGo go; void *who; } VacOut;

/* An archive from somebody else. No reader but the ones above can unpack it, so they do it in a process of
 * their own that can do nothing else (vcol_box_program in utils/utils.h, which has to name one; Linux on
 * x86-64 and ARM64, macOS, FreeBSD, OpenBSD, else VU_E_UNSUPPORTED). It sends names and bytes; every name
 * is tested and every file written by the caller's process. safe: a seal that has to be right first, or
 * NULL. Hard links come out as files of their own; owners and attributes are not kept but with VAC_RESTORE
 * the owner. text: the paths, or what is named below */
enum { VAC_DO_LIST = 3, VAC_DO_FIND, VAC_DO_GREP, VAC_DO_SHOW, VAC_DO_GET, VAC_DO_INFO, VAC_DO_TEST };

typedef struct {
    /* LIST: text a folder, number the depth. FIND: text a pattern. GREP: text a path, then what is looked
     * for; flags VAC_GREP_ */
    int op;
    /* SHOW: text the files. GET: text the paths (none: all). INFO, TEST: no text */
    const char *const *text; uint32_t ntext;
    int flags; uint64_t number;
    /* LIST and FIND; GREP; SHOW */
    VacSee see; int (*hit)(void *who, const VacHit *h); VacSink sink; void *who;
    /* GET. out->limits holds for all of them */
    const char *dir; const VacOut *out;
    VacReport *report; VacInfo *info;                                 /* GET and TEST; INFO */
} VacBoxed;

struct W5SafeOpt;
int vac_boxed(const char *file, const struct W5SafeOpt *safe, const VacBoxed *b, char *err, size_t errlen);

/* Files and folders (with all in them) into the folder dir, which is made when it is not there. n 0:
 * everything. A path that is not in the archive: VU_E_NOTFOUND before anything is written. Every name is
 * tested (vax_name_ok), links are made last, and nothing is ever written through a link */
int vac_get(Vac *a, const char *const *paths, uint64_t n, const char *dir, const VacOut *o, VacReport *report,
    char *err, size_t errlen);
```

---

[Back to the overview](README.md)
