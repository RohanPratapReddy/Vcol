/* cmd.h: the program vcol, for a terminal and for scripts. Not part of the library: cmd.c is the one file to compile, it includes the others and links libvcol and db/cli/cli.c.
 *
 *     cc -std=gnu11 -O2 cmd.c ../db/cli/cli.c -lvcol -o vcol          (Windows: also cmd.rc, and -lshell32)
 *
 * It reads options, calls the public functions of vcol.h and prints. It works on .vcol files only and never connects to a database of anybody else.
 *
 *   args.c     options, conditions (--where), names of files with * on Windows        look.c     ls cat head tail wc stat du file schema diff grep find cut
 *   term.c     terminal, Unicode, questions, passwords, Ctrl+C                        change.c   append set rm mv cp merge split touch
 *   print.c    a table, tab-separated text, CSV, JSON lines                           convert.c  import export
 *   open.c     which table of which file, and how it is opened                        dbs.c      init db backup vacuum checkpoint
 *   file.c     JSON of the library, database files                                    history.c  log restore fold versions
 *   more.c     paste get sum rules note scope dataset                                 safety.c   verify repair keygen sign check seal unseal audit
 *   base.h     what args.c, term.c, print.c, file.c and db/cli share                    ver.c      ver: versions and branches; names like sales.vcol@dev
 *   work.c     work: many tasks at once                                               archive.c  archive: a folder as one file
 *                                                                                     cmd.c      the list of commands, help, completion, main
 *
 *   net.c      net: files on another machine                                         sets.c     partitions: tables cut into many files
 *
 *   viewers.c  md hex text docx pdf open: files that are no tables                    autosave.c autosave: when waiting changes are saved
 *
 * addon, decoders that users bring along, is in ../utils/cmd/addon.c.
 *
 * query, sql, doc, key and shell are a program of their own, db/cli. It is linked in, and db/cli/cli.h is all that this one knows of it.
 *
 * Text from files can hold bytes that change a terminal. Everything that goes to one passes c_clean first. */
#ifndef VCOL_CMD_H
#define VCOL_CMD_H
#include "base.h"
#include "../db/cli/cli.h"
#include "../utils/archive/archive.h"
#include "../porting/tools/connect/connect.h"
#include "../utils/graphs/graph.h"
#include "../utils/graphs/code.h"
#include "../utils/statemachine/statemachine.h"
#include "../utils/replication/replication.h"
#include "../utils/sys/sys.h"
#include "../utils/os/os.h"
#include "../utils/recovery/recovery.h"
#include "../utils/cleanup/cleanup.h"
#include "../utils/versioning/versioning.h"
#include "../utils/perms/perms.h"
#include "../utils/seal/seal.h"
#include "../utils/partitions/sets.h"
#include "../utils/blocks/blocks.h"
#include "../db/tables.h"
#include "../utils/history/history.h"
#include "../utils/dataset/dataset.h"
#include "../utils/config/config.h"
#include "../utils/identity/identity.h"
#include "../utils/filelog/filelog.h"
#include "../utils/notes/notes.h"
#include "../utils/pc/pc.h"
#include "../utils/autosave/autosave.h"
#include "../utils/viewing/viewing.h"
#include "../utils/viewers/hex/hex.h"
#include "../utils/viewers/linker.h"
#include "../utils/viewers/external/external.h"
#include "../utils/versioning/external/external.h"
#include "../utils/socks/socks.h"
#include "../workers/workers.h"
#include "../workers/workport.h"
#include "../logging/logging.h"
#include "../logging/audit/audit.h"
/* ---- tables (open.c) */
typedef struct { char **p; uint32_t n; } CTabs;
static int c_table(const CArgs *a, const char *file, char **out);                  /* the address of the one table that is meant -> CX_ */
static int c_tables(const CArgs *a, const char *file, CTabs *out);                 /* the same for reading: a partitioned table is its partitions */
static void c_tabs_free(CTabs *t);
static W5Many *c_open(const CArgs *a, const char *address, int *rc);
static const CArgs *c_seal_args;                                                   /* --seal-key or --seal-password was given for reading: c_run has mounted the files. NULL: no */
typedef struct { char *real, *name; } CMount;
static CMount c_mounts[64];                                                        /* sealed files that are read through their seal: c_path gives the name of the view for the real one */
static uint32_t c_nmounts;
static W5Write c_write(const CArgs *a, uint64_t *made);

/* ---- versions and branches (ver.c) */
#include "../utils/package/package.h"
static int c_cmd_changes(void);                                                   /* 1: the command that runs may change files */
static const CCmd *c_cmd(const char *name);
static int c_run(CArgs *a);
static int c_unknown(const char *s);
#include "../utils/nested/nested.h"
static const char *c_in_path(const char *s);                                      /* what a place in a file stands for (nested.c), NULL: it is none */
static int c_in_table(const char *file, char **at);
static int c_deep(const CArgs *a, const char *file, int *bad);
static int c_pkg(CArgs *a);
static int c_pkg_is(const char *s);
static int c_pkg_list(const CArgs *a, const char *file);
static int c_pkg_check(const CArgs *a, const char *file);
static int c_in_refused;                                               /* why a place was not opened, as an exit code: that counts, and not what the command says without its file */
static int c_host_only;                                                /* the file in front of :: is asked for, not what is in it */
static const char *c_pkg_path(const char *s);                                      /* the only file of a package, NULL: it is none */
static const char *c_ver_path(const char *s);                                      /* the file that a name like sales.vcol@dev stands for, NULL: it is no such name */
static int c_ver_which(const CArgs *a, const char *file, char **out, CTabs *parts, int *rc);

/* ---- archives (archive.c) */
static int c_arc_ls(const CArgs *a, const char *file);
static int c_arc_stranger(const CArgs *a, const char *file, int op);                /* one of somebody else: VAC_DO_LIST or VAC_DO_TEST */
static int c_arc_verify(const char *file);                                         /* every byte of every file in it */
#endif
