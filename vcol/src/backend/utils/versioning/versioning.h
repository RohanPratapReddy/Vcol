/* versioning.h: external versions: branches of data (design: .dmp/.versions/02, 03, 05, 06). The versions INSIDE one file are table/versioning.c; both are independent.
 *
 * A FAMILY = all versions of one dataset. For sales.vcol:
 *     sales.vcol               the working file of the first branch (main): an ordinary complete file, for every program as before
 *     sales.ver.lku            the lookup file: versions, branches, labels (lookups/lookups.h)
 *     sales.versions/          1.vcol 2.vcol ..  one file per version; <branch>.work.vcol  the working file of another branch; <branch>.merge  a merge that waits for decisions
 *   A version is complete, or a diff laid over the file of another version. It never changes. A branch is one row in the lookup file, and making one copies nothing.
 *   A set of partition files (sales.ptn.lku) is a dataset too: its versions are kept by whole partition files, each content once (setver.c).
 *
 *   versioning.c   the family: init, open, names, commit, branches, labels, status, history            merge.c   merge, rebase, pick, revert, squash, stash, conflicts
 *   filever.c      versions of any other file
 *   diff.c         two states compared, the diff file, versions laid together for reading, export       clean.c   clean, purge, verify, rebuild
 *   setver.c       sets of partition files                                                              cli.c     the program vcol-ver, and `vcol ver`
 *
 *   ANY OTHER FILE (report.docx, film.mp4, a file without an ending) has versions too, in one folder beside it: report.docx.kept/ (filever.c). They have no branches and no tables, so the
 *   functions for those say VU_E_UNSUPPORTED; init, commit, back, export, path, log, show, status, label, keep, compare, verify, clean and rebuild work. The file itself is only read but by back.
 *
 * READING: vvr_read gives a table (W5Many) with which every reading function of the library works; nothing is unpacked. The names "sales.vcol@dev", "@7", "@dev~2" and "@release 1" are
 *   understood by w5set_open and all that stands on it, when there is no file of that very name.
 * CHANGING: vvr_work gives the path of the working file of a branch, an ordinary complete file (made at the first call). It is changed with all functions there are, and vvr_commit makes a
 *   version of it.
 * AT THE SAME TIME: versions never change, so readers never wait. One writer per branch, first come, first served; the lock of the lookup file is held for one record only.
 *
 * Every function returns VU_OK (0) or a VU_E_ code with a message in err (err may be NULL), unless it says something else. A handle is used by one thread at a time. */
#ifndef VCOL_VERSIONING_H
#define VCOL_VERSIONING_H
#include "../../vcol.h"
#include "../utils.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Vvr Vvr;
#define VVR_NONE 0xFFFFFFFFFFFFFFFFull                                /* no version */

enum { VVR_TABLE = 1, VVR_DATABASE = 2, VVR_SET = 3, VVR_FILE = 4 };                /* kind of a dataset */

/* ================================================================ a family */

typedef struct {
    const char *branch;                                               /* name of the first branch, NULL: main */
    const char *author, *note;                                        /* of version 1 */
    uint32_t most_diffs, most_percent;                                /* 0: 16 diffs in a row, 50 % of the complete file */
    uint32_t ecc;                                                     /* of the lookup file: 0, 20, 50, 80; UINT32_MAX: 50 */
} VvrInit;
/* path: a table, a database file or a lookup file of a set (*.ptn.lku). Makes version 1 and the lookup file; VU_E_EXISTS: there is a family already */
int vvr_init(const char *path, const VvrInit *o, Vvr **out, char *err, size_t errlen);
int vvr_open(const char *path, Vvr **out, char *err, size_t errlen);  /* path: the dataset, or its *.ver.lku. VU_E_NOTFOUND: it has no versions */
void vvr_close(Vvr *v);
int vvr_refresh(Vvr *v, char *err, size_t errlen);                    /* what others did since. Every function that changes something does it itself */
int vvr_is(const char *path);                                         /* 1: there is a family for this file, 0 */
int vvr_kind(const Vvr *v);                                           /* VVR_TABLE .. */

/* ================================================================ names, reading */

/* "dev", "7", "release 1", "dev~2", "~1" (from the open branch), "" (its newest). VU_E_NOTFOUND, VU_E_ARG */
int vvr_find(Vvr *v, const char *name, uint64_t *version, char *err, size_t errlen);
/* a table of a version, all diffs laid over it. database, table: NULL in a family of one table, and where a file has only one. *out NULL with VU_OK: the table has no rows. w5set_close it;
 * it may live longer than v. Not for sets */
int vvr_read(Vvr *v, uint64_t version, const char *database, const char *table, W5Many **out, char *err, size_t errlen);
/* the same as a name that w5set_open, vu_open .. take; free() it. NULL: no such table */
char *vvr_address(Vvr *v, uint64_t version, const char *database, const char *table, char *err, size_t errlen);
/* [{"id","database","table","rows","columns":[..],"rules"}] */
int vvr_tables(Vvr *v, uint64_t version, WJBuf *out, char *err, size_t errlen);
/* "sales.vcol@dev:work" and "sales.vcol@dev" taken apart: 1 and the path of the file, free(*file), and where in path the name begins (behind the @); 0: no such name, or a file is called so */
int vvr_named(const char *path, char **file, const char **name);
/* the same names as vvr_find, and "dev:work", as the path of an ordinary complete file that is only read: its own file, or (temporary 1) one that was laid together and that the caller
 * removes after use. For programs that need a whole file; tables are better read with vvr_read. free(*path). A set: always its own lookup file */
int vvr_path(Vvr *v, const char *name, char **path, int *temporary, char *err, size_t errlen);
/* an ordinary complete file of a version. mode: VU_CREATE or VU_REPLACE. A set: path is a folder that is not there yet, or empty */
int vvr_export(Vvr *v, uint64_t version, const char *path, int mode, char *err, size_t errlen);

/* ================================================================ working files, commit */

/* the path of the working file of a branch (NULL: the open one), made when it is not there; free() it */
int vvr_work(Vvr *v, const char *branch, char **path, char *err, size_t errlen);
enum { VVR_FULL = 1, VVR_CHECKPOINT = 2 };
typedef struct { const char *branch, *note, *author; int flags; } VvrCommit;
/* 1: nothing has changed, no version. VU_E_CONFLICT: a merge waits for decisions. VU_E_PERM: the branch is protected or closed */
int vvr_commit(Vvr *v, const VvrCommit *o, uint64_t *version, char *err, size_t errlen);
/* the working file of the open branch, or one table of a database in it (as: beside that, under this name), becomes what it was in this version. No version goes; commit first what should not be lost */
int vvr_back(Vvr *v, uint64_t version, const char *database, const char *table, const char *as, char *err, size_t errlen);
/* only for files that are no Vcol files (VVR_FILE): */
int vvr_drop(Vvr *v, uint64_t version, char *err, size_t errlen);     /* one old version goes. VU_E_CONFLICT: the newest. VU_E_PERM: it is marked (vvr_keep) or has a label */
int vvr_follow(const char *path, const char *was, char *err, size_t errlen);      /* the file `was` has the name `path` now: its versions come along. was: in the same folder, or a path */
void vvr_remember(const char *path);                                  /* this file has versions: it stands in the list of them in Vcol's state folder, where it is found after it was deleted or renamed */
/* after vvr_back: the damaged file that stood there, which vvr_commit could not keep, has this name now, in the same folder; NULL: there was none */
const char *vvr_aside(const Vvr *v);
int vvr_discard(Vvr *v, const char *branch, const char *database, const char *table, char *err, size_t errlen);      /* the working file (or one table in it) as the newest version */

/* ================================================================ branches, labels */

enum { VVR_B_NEW = 1, VVR_B_RENAME, VVR_B_DELETE, VVR_B_PROTECT, VVR_B_UNPROTECT, VVR_B_CLOSE, VVR_B_REOPEN, VVR_B_SWITCH, VVR_B_RESET };
/* NEW: from (NULL: the newest of the open branch); its prime is the branch of that version. RENAME: to. RESET: the branch points to `from`; VU_E_CONFLICT when that would throw away changes that
 * are not committed, without force. DELETE without force: refused while it has versions that no other branch reaches */
typedef struct { int what; const char *name, *from, *to; int force; } VvrBranch;
int vvr_branch(Vvr *v, const VvrBranch *o, char *err, size_t errlen);
int vvr_label(Vvr *v, const char *name, uint64_t version, char *err, size_t errlen);      /* VVR_NONE: the label goes */
int vvr_keep(Vvr *v, uint64_t version, int on, char *err, size_t errlen);                 /* clean never takes it */
int vvr_limits(Vvr *v, uint32_t most_diffs, uint32_t most_percent, char *err, size_t errlen);      /* 0: as it is */

/* ================================================================ what is there, as JSON */

int vvr_status(Vvr *v, const char *branch, WJBuf *out, int *changed, char *err, size_t errlen);     /* changed: 1: there are changes that are not committed, or a merge is open */
/* the versions a branch (or any name) stands on, newest first, at most `most` (0: all). all: both parents of merges. table: only versions that changed it */
int vvr_log(Vvr *v, const char *name, uint64_t most, int all, const char *table, WJBuf *out, char *err, size_t errlen);
int vvr_show(Vvr *v, uint64_t version, WJBuf *out, char *err, size_t errlen);
int vvr_branches(Vvr *v, WJBuf *out, char *err, size_t errlen);
int vvr_labels(Vvr *v, WJBuf *out, char *err, size_t errlen);
/* what is different between two versions, or a version and the working file of a branch (b VVR_NONE: work, NULL: of the open one). rows: the places too, at most `most` per table.
 * -> VU_OK the same, 1 different */
int vvr_compare(Vvr *v, uint64_t a, uint64_t b, const char *work, const char *database, const char *table, int rows, uint64_t most, WJBuf *out, char *err, size_t errlen);
/* {"version","value","before"}: the version that changed this cell last. row: its number in that version of the table */
int vvr_who(Vvr *v, uint64_t version, const char *database, const char *table, const char *column, uint64_t row, WJBuf *out, char *err, size_t errlen);

/* ================================================================ bringing together (merge.c) */

enum { VVR_ASK = 0, VVR_OURS = 1, VVR_THEIRS = 2 };                   /* what happens with a cell that both sides changed differently */
typedef struct { const char *into; uint64_t version; const char *note, *author; int prefer, dry; const char *onto; int force; } VvrMerge;
typedef struct { uint64_t version, conflicts, versions; int forward; WJBuf json; } VvrResult;       /* version: the new one, VVR_NONE: none; versions: how many were made; json: details. free(json.p) */
/* All of these: 1 when conflicts wait (vvr_conflicts, vvr_resolve, vvr_finish or vvr_stop); nothing of the branch has changed until then.
 *   merge: version into the branch `into` | rebase: the versions of `into` onto `onto` (a name; NULL: the newest of its prime) | pick: the change of one version | revert: the same taken back
 *   squash: version .. the newest of the branch become one, `version` is the first of them */
int vvr_merge(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
int vvr_rebase(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
int vvr_pick(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
int vvr_revert(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
int vvr_squash(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen);
enum { VVR_S_SAVE = 1, VVR_S_LIST, VVR_S_TAKE, VVR_S_DROP };
int vvr_stash(Vvr *v, int what, const char *branch, const char *name /* NULL: the last one */, const char *note, VvrResult *r, char *err, size_t errlen);

int vvr_conflicts(Vvr *v, const char *branch, WJBuf *out, uint64_t *open, char *err, size_t errlen);       /* [{"n","kind","database","table","row","column","before","ours","theirs","take"}] */
/* which: all, or those of a table, a column, a row, or one number n (from 1). take: VVR_OURS, VVR_THEIRS, or VVR_ASK with a value as text (cells only) */
typedef struct { const char *branch; int all; uint64_t n; const char *database, *table, *column; int64_t row; int take; const char *value; } VvrResolve;
int vvr_resolve(Vvr *v, const VvrResolve *o, uint64_t *left, char *err, size_t errlen);
int vvr_finish(Vvr *v, const char *branch, VvrResult *r, char *err, size_t errlen);        /* when everything is decided. VU_E_CONFLICT: it is not */
int vvr_stop(Vvr *v, const char *branch, char *err, size_t errlen);   /* gives up; the branch is as it was */

/* ================================================================ care (clean.c) */

typedef struct { uint32_t days; int dry, deep; } VvrClean;            /* days: UINT32_MAX: 30 */
int vvr_clean(Vvr *v, const VvrClean *o, VvrResult *r, char *err, size_t errlen);
int vvr_complete(Vvr *v, uint64_t version, char *err, size_t errlen); /* a complete file for a version that is a diff; diffs over the old file go on using that */
/* rows that pass the tests (all of them, or one with any) are taken out of EVERY version and working file; versions that had such rows are made again and get new numbers */
int vvr_purge(Vvr *v, const char *database, const char *table, const VuTest *t, uint32_t nt, int any, VvrResult *r, char *err, size_t errlen);
int vvr_verify(Vvr *v, uint64_t version /* VVR_NONE: all */, WJBuf *out, uint64_t *bad, char *err, size_t errlen);
int vvr_rebuild(const char *path, WJBuf *out, char *err, size_t errlen);                   /* the lookup file is lost: made again from the version files */

/* ================================================================ the command line (cli.c is a program that only calls the functions above) */

#ifdef __cplusplus
}
#endif
#endif
