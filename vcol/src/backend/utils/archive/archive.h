/* archive.h: a folder with everything in it as one Vcol file, as small as possible, that can be read and changed while it stays packed
 * (design: .dmp/.compressions/archive-design.md; the sections named below are its sections).
 *
 * THE FILE is a database file (db/db.h, SPEC 20) with one database, "archive". Names, contents and parts are tables; the packed bytes stand in groups, each in a small table of
 *   its own. A group never changes after it was written.
 * CHANGES work as in every other database file (SPEC 20): a commit writes what is new behind the old state. What was removed or replaced is hidden at once, and leaves the file when it was
 *   left alone for a while, when a handle that wrote is closed, or at once with purge_now. The groups are the one thing that needs more than that: vac_clean packs them without such bytes.
 * THE RULES: packing may be slow, unpacking may not: never slower than xz -9e, on a machine with VacPack.cores cores. Every file comes back byte for byte, and packing proves it before it writes. The same input with the
 *   same settings gives the same groups on every machine, with any number of threads.
 * WHO SEES WHAT: a handle shows the state it opened, until vac_refresh or a change of its own. Readers never wait. Writers take turns, first come, first served. A file that somebody
 *   removes meanwhile is still in the list of such a handle, but once its bytes have left the archive, reading it is VU_E_NOTFOUND: removing means that. A call that is reading, and an
 *   open transaction, keep the bytes they need until they are done.
 *
 * THE FILES HERE: archive.c does parts 1 to 6, parser.c part 7 (the index), algo/ part 8 (the methods). LZMA, zstd, ANS and patches are those of codec/.
 *
 * Internal, not installed. Part of vcol.c, which includes it after db/db.c; compiled by itself it is empty. Used by porting/tools/archive/archive.c (all languages, the workers) and cmd/archive.c.
 * Open until tests A and C
 *   (section 14 of the design): entry points, the recursive vocabulary. Their places are marked "test A", "test C". Test B (choices) was passed.
 *
 * A handle is used by one thread at a time; the work inside uses threads of its own. Every function returns VU_OK (0) or a VU_E_ code (< 0) with a message in err (err may be NULL),
 * unless it says something else. Paths on the disk are UTF-8 with a zero at the end. Paths INSIDE the archive are bytes with a zero at the end, parts divided by '/', without one in
 * front; "" is the root. They need not be UTF-8. Times are ns since 1970. */
#ifndef VCOL_ARCHIVE_H
#define VCOL_ARCHIVE_H
#include "../../vcol.h"
#include "../../db/db.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Vac Vac;                                               /* an open archive */

/* ================================================================ 1. fixed numbers */

#define VAC_VERSION 1u                                                /* "archive" in the head of the database. A higher one is VU_E_UNSUPPORTED */
#define VAC_GROUP_MOST (16u << 20)                                    /* raw bytes of a group, the largest chunk Vcol allows */
#define VAC_DICT_MOST (1u << 20)                                      /* raw bytes of a dictionary */
#define VAC_STEPS_MOST 8u                                             /* so deep may a content name a content that names a content .. */
#define VAC_NEST_MOST 4u                                              /* packed files inside packed files that are opened */
#define VAC_GROW_MOST 1000u                                           /* an opened stream has at most so many times its packed size, else it stays packed */
#define VAC_NAME_MOST 1024u                                           /* bytes of one name */
#define VAC_PATH_MOST 32767u                                          /* bytes of a path inside the archive */
#define VAC_DEPTH_MOST 1024u                                          /* folders in folders */
/* starting values, not part of the format (section 12.6) */
#define VAC_SMALL_JOIN 8u                                             /* so many small groups of one kind of data: vac_clean makes them into one */
#define VAC_CLEAN_RUN (256ull << 20)                                  /* raw bytes that vac_clean packs again before each commit */
#define VAC_REPACK_AT 10u                                             /* percent above a fresh archive from which on repacking is suggested */
#define VAC_NONE UINT64_MAX

/* For archives of strangers. Checked against the index before anything is unpacked. In each field 0: the default named here, VAC_NONE: no limit. Above one: VU_E_LIMIT */
typedef struct {
    uint64_t total;                                                   /* bytes of all files together: 1 TiB */
    uint64_t file;                                                    /* bytes of one file: 1 TiB */
    uint64_t files;                                                   /* files and folders: 100 million */
    uint64_t memory;                                                  /* bytes used at a time, for packing and unpacking: a quarter of the RAM, at least 1 GiB. Fewer threads run when it is short */
} VacLimits;

/* asked now and then, from one thread at a time. done and all are raw bytes; all is 0 while it is not known. Anything but 0 stops the work: VU_E_OTHER, and nothing was changed */
typedef int (*VacGo)(void *who, uint64_t done, uint64_t all);

/* What went wrong with single files while the rest went on. The call returns VU_OK then, and n says how many there are: a program should end with an error code when it is not 0.
 * Files left out (unreadable, changed while they were read twice, devices, sockets, pipes), files that are there already, names this system cannot have, bytes that purge_now could not take away */
typedef struct { char *path; int code; char *text; } VacNote;         /* code: a VU_E_ code */
typedef struct { VacNote *note; uint64_t n, cap; uint64_t files, bytes, packed; } VacReport;      /* files, bytes, packed: what was done: files, raw bytes, bytes in the archive */
void vac_report_free(VacReport *r);                                   /* r itself is the caller's. Start with {0}; every `report` below may be NULL */

/* ================================================================ 2. making, opening, closing */

enum {                                                                /* VacPack.flags */
    VAC_OWNERS = 1,                                                   /* owner and group of every file are kept */
    VAC_XATTR = 2,                                                    /* extended attributes too */
    VAC_NO_OPEN = 4,                                                  /* packed files (zip, docx, pdf, gz, png) stay as they are (section 6). Files above 256 MiB always do */
    VAC_SHA256 = 8,                                                   /* a SHA-256 for every file of up to 256 MiB, 32 bytes each, beside the 8 bytes of the check */
    VAC_STEPS = 64,                                                   /* vac_put of one file above 256 MiB: its bytes are written piece by piece and need no more memory than one. Only when nobody else writes this archive meanwhile (else VU_E_CONFLICT); after a crash vac_clean takes the pieces away */
    VAC_LEPTON = 32,                                                  /* JPEG files are packed as Lepton files: about a fifth smaller, and slower to unpack. The time for that is not counted (section 4.2) */
    VAC_FEC = 16                                                      /* repair bytes. An archive is a database file, and those cannot have them yet: VU_E_UNSUPPORTED */
};
/* All zero, or NULL in its place: the defaults. There is one mode and no level: the smallest result that keeps the limit for unpacking (section 4.2) */
typedef struct {
    uint32_t flags;                                                   /* VAC_OWNERS .. */
    uint32_t threads;                                                 /* 0: all. Never changes the result */
    uint32_t cores;                                                   /* of the machine that the budget for unpacking is worked out for. 0: 8. Changes the result */
    uint32_t group;                                                   /* raw bytes of a group at most. 0: VAC_GROUP_MOST. Smaller: single files are read faster, the archive is larger */
    VacLimits limits;                                                 /* memory changes the time and never the result: too little for one group is VU_E_LIMIT */
    VacGo go; void *who;
} VacPack;

/* dir may also be a .zip, .tar, .tar.gz or .tar.zst of another program: what is in it is packed, and the report names what was left out (links and names that lead out of it, what is protected or damaged)
 * packs what is in the folder dir (dir itself is the root and gives no name). file must not be there yet (VU_E_EXISTS). It is written beside itself, checked, and takes its name at the
 * end: a crash or an error leaves nothing under that name. An archive inside dir that is just being written is left out */
int vac_create(const char *dir, const char *file, const VacPack *o, VacReport *report, char *err, size_t errlen);

enum {
    VAC_WRITE = 1                                                     /* for changes too. The writers' lock is taken by each commit, not here */
};
typedef struct {
    int flags;                                                        /* VAC_WRITE .. */
    uint32_t threads;                                                 /* 0: all */
    uint32_t wait_ms;                                                 /* for the writers' lock, 0: ten seconds, then VU_E_BUSY */
    uint32_t idle_ms;                                                 /* as in VdbOpt: removed bytes leave the file after so long without a change. 0: 2 seconds, more for a large file;
                                                                         UINT32_MAX: never by itself, and not when it is closed */
    int purge_now;                                                    /* as in VdbOpt: they are gone when the call returns. Each change then takes as long as packing the groups it touches */
    uint64_t cache;                                                   /* bytes of unpacked groups that are kept, 0: 64 MiB, VAC_NONE: none are kept */
    VacLimits limits;
} VacOpen;
/* o NULL: for reading. Checks the index as far as it is read, never the groups: vac_test does. VU_E_SCHEMA: a good Vcol file, but no archive */
int vac_open(const char *file, const VacOpen *o, Vac **out, char *err, size_t errlen);
/* an open transaction is given up. After changes: vac_clean before. That failing is no error here: it stands in the log. a NULL: nothing */
int vac_close(Vac *a, char *err, size_t errlen);
int vac_refresh(Vac *a, char *err, size_t errlen);                    /* shows the newest state from now on. -> 1: it is another one, 0: the same, < 0: error */
int vac_is(const char *file);                                         /* 1: an archive, 0 */

typedef struct {
    uint64_t files, folders, contents, groups;
    uint64_t bytes;                                                   /* of all files as they come out */
    uint64_t size;                                                    /* of the archive on the disk */
    uint64_t index;                                                   /* of that: names, contents, parts */
    uint64_t dead;                                                    /* of that: removed or replaced, still there. Groups that are dead in part are counted by their share, and ranges that are zeros already too */
    uint32_t above;                                                   /* percent it is about above a fresh one: from VAC_REPACK_AT on vac_repack is worth it. Dead bytes do not count: vdb_vacuum takes them out */
    int encrypted;                                                    /* 1: inside a wrapper: every change copies the whole file (section 13) */
} VacInfo;
int vac_info(Vac *a, VacInfo *out, char *err, size_t errlen);         /* from the index alone */

/* ================================================================ 3. seeing: nothing is written to the disk */

enum { VAC_FILE = 1, VAC_FOLDER = 2, VAC_SYMLINK = 3, VAC_HARDLINK = 4 };
typedef struct {
    const char *path;                                                 /* inside the archive; what these point to is good until the callback returns */
    int kind;                                                         /* VAC_FILE .. */
    uint32_t mode;                                                    /* rights, 12 bits */
    uint64_t size;                                                    /* raw bytes; a folder and a symbolic link: 0 */
    int64_t mtime;
    uint64_t content;                                                 /* its id, 0: none. The same id: the same bytes. A changed file gets another one */
    const char *target;                                               /* of a symbolic link, bytes as they were; a hard link: the path of the first file; else NULL */
    int64_t uid, gid;                                                 /* -1: not kept */
} VacEntry;
/* called for each entry, in order: a folder before what is in it, names by their bytes. Anything but 0 ends the walk, and the function returns VU_OK */
typedef int (*VacSee)(void *who, const VacEntry *e);

int vac_stat(Vac *a, const char *path, VacEntry *out, char *err, size_t errlen);      /* out is good until the next call with this handle. VU_E_NOTFOUND */
/* what is in the folder path (a file: itself). depth 0: everything below it, 1: only what is right in it, .. */
int vac_list(Vac *a, const char *path, uint32_t depth, VacSee see, void *who, char *err, size_t errlen);
/* names that fit: '*' any bytes but '/', '**' any bytes, '?' one character. A pattern without '/' is held against the name alone. Upper and lower case differ */
int vac_find(Vac *a, const char *pattern, VacSee see, void *who, char *err, size_t errlen);

/* count bytes of a file from byte `from` on into buf, as many as there are: *got. Only the groups that hold them are unpacked. A symbolic link inside the archive is followed, at most
 * 40 times, and never out of it */
int vac_read(Vac *a, const char *path, uint64_t from, void *buf, uint64_t count, uint64_t *got, char *err, size_t errlen);
/* the same, piece by piece (count VAC_NONE: to the end), for files larger than the memory. When the whole file went through, its check is compared at the end: VU_E_CORRUPT then means
 * that what was handed out is not to be used. Anything but 0 from sink stops it: VU_E_OTHER */
typedef int (*VacSink)(void *who, const uint8_t *p, uint64_t n);
int vac_show(Vac *a, const char *path, uint64_t from, uint64_t count, VacSink sink, void *who, char *err, size_t errlen);

enum { VAC_GREP_NOCASE = 1, VAC_GREP_BINARY = 2 };                    /* A to Z like a to z; look into files with zero bytes too */
typedef struct {
    const char *path;
    uint64_t line, at;                                                /* from 1; the place of the hit in the file, from 0 */
    const char *text; uint64_t len;                                   /* the line without its end, at most 64 KiB around the hit */
} VacHit;
/* lines that hold the bytes text, in every file below path. A line with several hits comes once. No patterns: plain bytes. hit: anything but 0 ends it, VU_OK */
int vac_grep(Vac *a, const char *path, const char *text, uint64_t len, int flags, int (*hit)(void *who, const VacHit *h), void *who, char *err, size_t errlen);

/* ================================================================ 4. taking out */

enum {
    VAC_OVER = 1,                                                     /* what is there already is replaced, each file in one step. Else it stays, with a note VU_E_EXISTS */
    VAC_LINKS_OUT = 2,                                                /* links may lead out of the target folder. Else they are left out, with a note VU_E_PERM */
    VAC_RESTORE = 4,                                                  /* owner, group and extended attributes, when the archive has them */
    VAC_SETUID = 8,                                                   /* setuid, setgid and sticky bits. Else they are taken away */
    VAC_FLAT = 16                                                     /* without the folders above each path that was asked for */
};
typedef struct { int flags; uint32_t threads; VacLimits limits; VacGo go; void *who; } VacOut;      /* NULL: all zero */

/* An archive from somebody else. No reader but the ones above can unpack it, so they do it in a process of their own that can do nothing else (vcol_box_program in utils/utils.h, which has to name
 * one; Linux on x86-64 and ARM64, macOS, FreeBSD, OpenBSD, else VU_E_UNSUPPORTED). It sends names and bytes; every name is tested and every file written by the caller's process. safe: a seal that has to be right first, or
 * NULL. Hard links come out as files of their own; owners and attributes are not kept but with VAC_RESTORE the owner. text: the paths, or what is named below */
enum { VAC_DO_LIST = 3, VAC_DO_FIND, VAC_DO_GREP, VAC_DO_SHOW, VAC_DO_GET, VAC_DO_INFO, VAC_DO_TEST };
typedef struct {
    int op;                                                           /* LIST: text a folder, number the depth. FIND: text a pattern. GREP: text a path, then what is looked for; flags VAC_GREP_ */
    const char *const *text; uint32_t ntext;                          /* SHOW: text the files. GET: text the paths (none: all). INFO, TEST: no text */
    int flags; uint64_t number;
    VacSee see; int (*hit)(void *who, const VacHit *h); VacSink sink; void *who;      /* LIST and FIND; GREP; SHOW */
    const char *dir; const VacOut *out;                               /* GET. out->limits holds for all of them */
    VacReport *report; VacInfo *info;                                 /* GET and TEST; INFO */
} VacBoxed;
struct W5SafeOpt;
int vac_boxed(const char *file, const struct W5SafeOpt *safe, const VacBoxed *b, char *err, size_t errlen);
/* Files and folders (with all in them) into the folder dir, which is made when it is not there. n 0: everything. A path that is not in the archive: VU_E_NOTFOUND before anything is
 * written. Every name is tested (vax_name_ok), links are made last, and nothing is ever written through a link */
int vac_get(Vac *a, const char *const *paths, uint64_t n, const char *dir, const VacOut *o, VacReport *report, char *err, size_t errlen);

/* ================================================================ 5. changing (opened with VAC_WRITE). Each call outside a transaction is one of its own: all of it or nothing */

/* as vdb_begin, vdb_commit and vdb_rollback: the changes that follow go into one commit. This handle sees them at once, others after it. A call that fails in between changes nothing and
 * leaves the transaction open. vac_commit: VU_E_BUSY leaves it open, commit again; VU_E_CONFLICT: somebody changed the same files: nothing was done, begin again */
int vac_begin(Vac *a, char *err, size_t errlen);
int vac_commit(Vac *a, VacReport *report, char *err, size_t errlen);
int vac_rollback(Vac *a, char *err, size_t errlen);                   /* none open: VU_OK */

typedef struct {
    const char *path;                                                 /* its place in the archive. Folders above it are made */
    const char *from;                                                 /* on the disk: a file, a link, or a folder with all in it. NULL: the bytes below */
    const void *data; uint64_t n;
    int kind;                                                         /* only when from is NULL: 0 or VAC_FILE, VAC_FOLDER (an empty one), VAC_SYMLINK (data: the target) */
    uint32_t mode; int64_t mtime;                                     /* only when from is NULL. mode 0: 0644, folders 0755; mtime 0: now */
    int only_if;                                                      /* 1: only when the file there has the content `was` (0: when there is none), else VU_E_CONFLICT and nothing of
                                                                         the whole call is done. This is how a file is edited: vac_stat, vac_get, the editor, vac_put */
    uint64_t was;
    const char *like;                                                 /* a file in the archive that it is likely close to, when none stands at path; NULL: none. Only a hint: equal stretches are not written again */
} VacPut;
/* Adds files, or replaces them. Folders are joined: what is in the archive and not in `from` stays. A file in the place of a folder, or a folder in that of a file: VU_E_EXISTS.
 * Packs before it takes its turn as a writer. Stretches that are in the old version of the file, or in others that are likely alike, are not written again */
int vac_put(Vac *a, const VacPut *item, uint64_t n, const VacPack *o, VacReport *report, char *err, size_t errlen);
/* another name or folder. to must not be there (VU_E_EXISTS), nor lie in from (VU_E_ARG). Only names are written */
int vac_move(Vac *a, const char *from, const char *to, char *err, size_t errlen);

/* Files, and folders with all in them. A path that is not there: VU_E_NOTFOUND, nothing is removed. Takes the same time for every size: only the index is written.
 * The bytes leave the file as VacOpen says (idle_ms, purge_now, closing). Until then whoever has the file can read them. The same holds for the old version of a file that vac_put replaces.
 * With purge_now, what cannot go is a note with the path of the removed file: VU_E_CONFLICT: a file named in the text has the same bytes (only whole files are compared, not stretches); VU_E_BUSY: somebody still reads an old state, and
 * the next writer writes the zeros. Copies, backups and what the storage below keeps are out of reach */
int vac_remove(Vac *a, const char *const *paths, uint64_t n, VacReport *report, char *err, size_t errlen);

/* ================================================================ 6. looking after it */

typedef struct { uint64_t groups_gone, groups_new, bytes_gone; } VacCleaned;
/* what db/tidy.c does for other tables, for the groups (section 12.4); called when the archive is idle, by vac_close, with purge_now, or by hand. Contents that no file needs go; groups
 * without a needed byte go; every other group with bytes that nothing needs is packed again without them, and compared; small ones are joined. Then the old ones are dead ranges and become
 * zeros (SPEC 20.6). Commits after each VAC_CLEAN_RUN raw bytes, so a crash loses little. Readers and other writers do not wait: when one came first, it begins that run again.
 * THE ORDER: tables cannot be dropped inside a transaction (db/db.h). So the new index is committed first, then the tables of the old groups are dropped. A crash in between leaves
 * groups that nothing names: the next run finds and drops them.
 * The file does not become shorter: vdb_vacuum does that, as for every database file, and copies the groups packed. vac_close calls it for an archive up to 1 MiB that was changed or cleaned, when more
 * than a quarter of it is not used any more and nobody else works with it; and for a larger one when it is more than half, and not more than 64 MiB stay */
int vac_clean(Vac *a, VacCleaned *out, char *err, size_t errlen);     /* out may be NULL */
/* packs the whole archive anew, as vac_create would, beside itself; compares every file; then takes its place. Needs the space of the new one. No handle of the caller may be open on it.
 * into: as another file, and this one stays; NULL: in its place */
int vac_repack(const char *file, const char *into, const VacPack *o, char *err, size_t errlen);
/* the whole index and every group, every content put together and compared with its check. Damaged files are notes (VU_E_CORRUPT), and it returns VU_E_CORRUPT when there is one.
 * Changes nothing */
int vac_test(Vac *a, VacGo go, void *who, VacReport *report, char *err, size_t errlen);

/* ================================================================ 7. the index (parser.c). It trusts nothing: every id, offset, size and name is checked before it is used
 *
 * The tables of the database "archive". Ids rise, are stored, begin at 1 and are never given twice.
 *     archive    version, change, folder, content, group, recipe, dict           one row: VAC_VERSION, a number that rises with every commit, the next ids. Every commit changes it
 *     folders    id, parent, name, mode, mtime                                   folder 1 is the root: parent 0, name ""
 *     files      folder, name, kind, content, target, mode, mtime                key: folder and name. uid, gid, xattr: null when not kept
 *     contents   id, size, check, shape                                          sha256: null when not asked for
 *     parts      content, pos, kind, a, b, off, len                              key: content and pos
 *     groups     id, raw, packed, dict, program, crc, entries
 *     data       group, bytes                                                    a partition for each group, so that one can go alone
 *     recipes    id, kind, data
 *     dicts      id, kind, raw, data */

typedef struct { uint64_t id, parent; const char *name; uint32_t mode; int64_t mtime; } VaxFolder;
typedef struct {
    uint64_t folder; const char *name; int kind;                      /* VAC_FILE, VAC_SYMLINK, VAC_HARDLINK (content: that of the first file, target: its path) */
    uint64_t content; const char *target;
    uint32_t mode; int64_t mtime, uid, gid;
    const uint8_t *xattr; uint64_t nxattr;
} VaxFile;
typedef struct {
    uint64_t id, size;
    uint64_t check;                                                   /* the first 8 bytes of its BLAKE2b-256, little endian */
    uint32_t shape;                                                   /* VAX_S_*: which contents are likely alike. A hint, never trusted */
    uint32_t nparts; uint64_t first;                                  /* its parts in VaxIndex.part */
    const uint8_t *sha256;                                            /* 32 bytes, NULL: not kept */
} VaxContent;
enum { VAX_S_OTHER = 0, VAX_S_TEXT, VAX_S_CODE, VAX_S_LINES, VAX_S_TABLE, VAX_S_TREE, VAX_S_PROGRAM, VAX_S_PIXELS, VAX_S_SOUND, VAX_S_ARRAYS, VAX_S_PACKED, VAX_S_COLUMN };

enum {                                                                /* what a part is, and what a and b are for it */
    VAX_P_GROUP = 0,                                                  /* a stretch of the group a: off, len */
    VAX_P_CONTENT = 1,                                                /* a stretch of the content a that does not lie in a group as it is: off, len */
    VAX_P_ZEROS = 2,                                                  /* len zeros */
    VAX_P_DEFLATE = 3,                                                /* the content a, deflated again with the settings in the recipe b: small, but every copy is searched for */
    VAX_P_JPEG = 4,                                                   /* the content a, a JPEG that an older Vcol packed: known, but not unpacked any more */
    VAX_P_PATCH = 5,                                                  /* the content a, changed by the patch in the content b */
    VAX_P_COLUMNS = 6,                                                /* the contents a, a + 1, .., as many as the recipe b says, written out as text */
    VAX_P_LEPTON = 8,                                                 /* the content a, a Lepton file: the JPEG file it was made of */
    VAX_P_CHOICES = 7                                                 /* the content a, deflated again with the choices in the content b: no search, and for the streams of all packers */
};
typedef struct { int kind; uint64_t a, b, off, len; } VaxPart;        /* len: always the bytes this part gives. A content names only contents with a smaller id */

typedef struct { uint32_t raw, packed, crc; } VaxEntry;               /* test A: a place where unpacking can start: in the raw and in the packed bytes; CRC-32 of the packed bytes up to the next */
typedef struct {
    uint64_t id; uint32_t raw, packed;
    uint64_t dict;                                                    /* 0: none */
    const uint8_t *program; uint32_t nprogram;                        /* SPEC 19.5 */
    uint32_t crc;                                                     /* CRC-32 of the packed bytes */
    const VaxEntry *entry; uint32_t nentry;                           /* 0: it can only be unpacked from its start */
} VaxGroup;
enum { VAX_R_ZLIB = 1, VAX_R_LINES = 2 };                             /* recipes: the settings of zlib; line patterns: the number of columns (u32), then which is what */
typedef struct { uint64_t id; int kind; const uint8_t *p; uint64_t n; } VaxRecipe;
enum { VAX_D_BYTES = 1, VAX_D_VOCAB = 2 };                            /* dictionaries: plain bytes; test C: a recursive vocabulary */
typedef struct { uint64_t id; int kind; uint32_t raw; const uint8_t *p; uint64_t n; } VaxDict;

typedef struct { uint64_t folder, content, group, recipe, dict; } VaxNext;
enum { VAX_NAMES = 1, VAX_CONTENTS = 2, VAX_GROUPS = 4, VAX_HELPERS = 8, VAX_ALL = 15 };      /* folders and files | contents and parts | groups | recipes and dicts */
/* the index in memory. Folders, contents, groups, recipes and dicts by id; files by folder, then by the bytes of the name. Everything it points to belongs to it */
typedef struct {
    int have;                                                         /* VAX_*: what was read */
    VaxFolder *folder; uint64_t nfolder;
    VaxFile *file; uint64_t nfile;
    VaxContent *content; uint64_t ncontent;
    VaxPart *part; uint64_t npart;
    VaxGroup *group; uint64_t ngroup;
    VaxRecipe *recipe; uint64_t nrecipe;
    VaxDict *dict; uint64_t ndict;
    VaxNext next;
    uint64_t change;                                                  /* of the table "archive": the state of the file it was read from */
    void *hold;                                                       /* the memory under the names and bytes */
} VaxIndex;

int vax_init(Vdb *d, char *err, size_t errlen);                       /* the empty tables and the root, in a new file */
/* reads more of it: what of `want` (VAX_*) is not there yet, then tests it (vax_check for that part). ix starts with {0}. An error leaves what was there.
 * Inside a transaction the state of that transaction is read. VU_E_CONFLICT: the file was changed since the first piece was read */
int vax_load(Vdb *d, int want, const VacLimits *limits, VaxIndex *ix, char *err, size_t errlen);
void vax_free(VaxIndex *ix);
/* what is read already: ids rise and are below next; every folder has a parent and reaches the root in VAC_DEPTH_MOST steps; names (vax_name_ok), and none twice in a folder, be it a file
 * or a folder; parts lie in their groups and contents and add up to the size; no circle, no more than VAC_STEPS_MOST steps; groups within VAC_GROUP_MOST, their entries rise; the limits */
int vax_check(const VaxIndex *ix, const VacLimits *limits, char *err, size_t errlen);

int vax_name_ok(const char *name, uint64_t len);                      /* 1: may be the name of a file. 0: empty, ".", "..", with '/' or a zero byte, longer than VAC_NAME_MOST */
int vax_name_here(const char *name, uint64_t len);                    /* 1: this system can have it on the disk. Windows: no '\\', ':', CON, .., no point or blank at the end */
/* a path -> its folder or its file. VU_E_NOTFOUND; VU_E_ARG: no path. The root: *folder 1. *file is VAC_NONE for a folder, else its place in ix->file, with *folder the one it is in */
int vax_path(const VaxIndex *ix, const char *path, uint64_t *folder, uint64_t *file, char *err, size_t errlen);
char *vax_path_of(const VaxIndex *ix, uint64_t folder, const char *name);             /* free(); name NULL: of the folder itself. NULL: no memory */
const VaxContent *vax_content(const VaxIndex *ix, uint64_t id);       /* these five: NULL: there is none */
const VaxGroup *vax_group(const VaxIndex *ix, uint64_t id);
const VaxRecipe *vax_recipe(const VaxIndex *ix, uint64_t id);
const VaxDict *vax_dict(const VaxIndex *ix, uint64_t id);
const VaxFolder *vax_folder(const VaxIndex *ix, uint64_t id);
int vax_bytes(Vdb *d, const VaxGroup *g, uint8_t *out, char *err, size_t errlen);     /* the packed bytes of a group, g->packed of them, compared with its CRC */

/* what a change adds and takes away. Names in the lists of what goes: folders by id, files by folder and name */
typedef struct {
    VaxIndex add;                                                     /* rows to add. A file or folder that is there already is replaced; so are all parts of a content that is there */
    const uint8_t *const *bytes;                                      /* of add.group[k]: its packed bytes */
    const uint64_t *no_folder; uint64_t nno_folder;
    const VaxFile *no_file; uint64_t nno_file;
    const uint64_t *no_content; uint64_t nno_content;                 /* with their parts */
    const uint64_t *no_group; uint64_t nno_group;
    const uint64_t *no_recipe; uint64_t nno_recipe;
    const uint64_t *no_dict; uint64_t nno_dict;
} VaxChange;
/* one transaction of its own; the change is tested as a whole before anything is written. now: the whole index (VAX_ALL) the change was made for. When anybody has committed since it was
 * read: VU_E_CONFLICT, nothing is written, and now is as before: read the index again, give the new rows new ids, try again; the packed bytes stay good. Afterwards now is as the file is.
 * The packed bytes are in memory until the commit is over: a very large change is better made as several. The tables of the groups that go stay until vax_drop */
int vax_commit(Vdb *d, VaxIndex *now, const VaxChange *c, char *err, size_t errlen);
int vax_drop(Vdb *d, const VaxIndex *now, char *err, size_t errlen);  /* drops the tables of all groups that are gone. After a commit, never in a transaction */

/* ================================================================ 8. the methods (algo/). Bytes in, bytes out: they know neither files nor tables. Each is undone exactly, and whoever packs
 * compares. The undoing side trusts nothing: sizes are known before, and it never writes beyond them: VU_E_CORRUPT. All memory they hand out: free() */

typedef struct { const uint8_t *p; uint64_t n; } VacBytes;

/* algo/dedup.c: equal stretches once (section 7). Contents in the order they are given; a stretch is found only in what stands before it */
typedef struct { uint32_t avg_log2, shortest; } VadOpt;               /* cuts of 2^avg_log2 bytes on average, matches from so many bytes on. 0: 12 and 256 */
typedef struct { uint64_t in, off, len; uint64_t of, at; } VadPiece;  /* bytes off .. off + len - 1 of content in. of VAC_NONE: new; else the same as those from at on in content of, which are new there */
int vad_find(const VacBytes *in, uint64_t n, const VadOpt *o, uint32_t threads, VadPiece **out, uint64_t *count, char *err, size_t errlen);     /* pieces rise and leave no gap; empty contents have none */

/* algo/lines.c: line patterns (section 8.1). recipe: which stream is what; the patterns are a stream too. VAL_TIME: numbers kept as steps from line to line, such as times and counters */
typedef struct { uint8_t *p; uint64_t n; int kind; } ValStream;       /* kind: VAL_*, so that streams of a kind from several files come into one group */
enum { VAL_PATTERN = 1, VAL_NUMBER, VAL_TIME, VAL_INDEX, VAL_WORDS, VAL_TEXT, VAL_PLAIN };
typedef struct { ValStream *s; uint32_t n; uint8_t *recipe; uint64_t nrecipe; } ValSplit;
void val_free(ValSplit *s);
/* -> VU_OK, 1: these are no lines with patterns: leave them as they are (out is empty then). At most 1 GiB at a time. What is split was joined again and compared; VU_E_OTHER: it was not the same */
int val_split(const uint8_t *p, uint64_t n, ValSplit *out, char *err, size_t errlen);
int val_join(const VacBytes *stream, uint32_t nstream, const uint8_t *recipe, uint64_t nrecipe, uint8_t *out, uint64_t n, char *err, size_t errlen);      /* gives exactly n bytes */

/* algo/deflate.c: streams inside zip, docx, pdf, gz, png (section 6) */
typedef struct { uint64_t at, packed; uint8_t *raw; uint64_t nraw; int kind; uint8_t *recipe; uint64_t nrecipe; } VazStream;
/* packed bytes from at on are raw, deflated again by the recipe. kind VAX_P_DEFLATE: settings, a few bytes for the table recipes. VAX_P_CHOICES: a content of its own, to be packed like others */
void vaz_free(VazStream *s, uint64_t n);
/* the streams of a file that can be made again exactly, rising and never overlapping. kind: VAX_P_CHOICES, or VAX_P_DEFLATE: settings where some fit, else choices. None: *n 0, VU_OK. most: raw bytes of all together; a stream above it stays packed */
int vaz_open(const uint8_t *p, uint64_t n, uint64_t most, int kind, VazStream **out, uint64_t *count, char *err, size_t errlen);
/* the packed bytes again, exactly n of them. kind: as in VazStream. Choices are cut into sections of 1 MiB, which up to `threads` threads take (0: all); settings need one thread */
int vaz_again(const uint8_t *raw, uint64_t nraw, int kind, const uint8_t *recipe, uint64_t nrecipe, int threads, uint8_t *out, uint64_t n, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
