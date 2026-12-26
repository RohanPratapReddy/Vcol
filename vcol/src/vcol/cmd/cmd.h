/* cmd.h: the program vcol, for a terminal and for scripts. Not part of the library: cmd.c is the one file to compile, it includes the others and links libvcol.
 *
 *     cc -std=gnu11 -O2 cmd.c -lvcol -o vcol          (Windows: also cmd.rc, and -lshell32)
 *
 * It reads options, calls the public functions of vcol.h and prints. It works on .vcol files only and never connects to a database of anybody else.
 *
 *   args.c     options, conditions (--where), names of files with * on Windows        look.c     ls cat head tail wc stat du file schema diff grep find cut
 *   term.c     terminal, Unicode, questions, passwords, Ctrl+C                        change.c   append set rm mv cp merge split touch
 *   print.c    a table, tab-separated text, CSV, JSON lines                           convert.c  import export
 *   open.c     which table of which file, and how it is opened                        dbs.c      init db backup vacuum checkpoint
 *   doc.c      the text of document commands -> JSON, and answers                     history.c  log restore fold versions
 *   query.c    query sql doc key                                                      safety.c   verify repair keygen sign check seal unseal audit
 *   more.c     paste get sum rules note scope dataset
 *   work.c     work: many tasks at once                                               archive.c  archive: a folder as one file
 *   shell.c    shell: the same, line by line                                          cmd.c      the list of commands, help, completion, main
 *
 * Text from files can hold bytes that change a terminal. Everything that goes to one passes c_clean first. */
#ifndef VCOL_CMD_H
#define VCOL_CMD_H
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__MINGW32__) && !defined(__USE_MINGW_ANSI_STDIO)
#define __USE_MINGW_ANSI_STDIO 1
#endif
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <time.h>
#include "../vcol.h"
#include "../utils/archive/archive.h"
#include "../utils/graphs/graph.h"
#include "../utils/graphs/code.h"
#include "../utils/statemachine/statemachine.h"
#include "../utils/replication/replication.h"
#include "../utils/sys/sys.h"
#include "../utils/recovery/recovery.h"
#include "../utils/cleanup/cleanup.h"
#include "../workers/workers.h"
#include "../workers/workport.h"
#include "../logging/logging.h"
#include "../logging/audit/audit.h"
#ifdef _WIN32
#include <shellapi.h>
#include <conio.h>
#else
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

/* how the program ends. They are part of what scripts rely on: never give a number another meaning */
enum { CX_OK = 0, CX_NONE = 1 /* nothing found, or a difference */, CX_USAGE = 2, CX_FAIL = 3, CX_NOTFOUND = 4, CX_BUSY = 5 /* try again */, CX_CORRUPT = 6, CX_PERM = 7, CX_DATA = 8, CX_STOPPED = 130 };

/* ---- options (args.c) */
enum { CO_FLAG, CO_TEXT, CO_NUM };
typedef struct { char c; const char *name; int kind; const char *arg, *help; } COpt;      /* c 0: no short form. A list ends with name NULL */
typedef struct { const COpt *o; const char *val; int seen; } COptVal;                    /* seen: the command has asked for it. One that nobody asked for did nothing, and c_run says so */
struct CCmd;
typedef struct { const struct CCmd *cmd; const char **pos; uint32_t n; COptVal *v; uint32_t nv; } CArgs;
enum { CF_FILES = 1 /* every argument is a file: * is expanded on Windows */, CF_RAW = 2 /* behind the first argument nothing is an option */, CF_NUMBER = 4 /* -20 means -n 20 */ };
typedef struct CCmd { const char *name, *group, *use, *what, *more; const COpt *opt; uint32_t min, max; int flags; int (*run)(CArgs *a); } CCmd;

static int c_has(const CArgs *a, const char *name);
static const char *c_opt(const CArgs *a, const char *name);                       /* the last one given, or NULL */
static uint64_t c_num(const CArgs *a, const char *name, uint64_t none);

typedef struct { VuTest *t; uint32_t n, cap; int any; W5Keep keep; } CWhere;
static int c_where_add(CWhere *w, const char *text, char *err, size_t errlen);     /* VU_OK or VU_E_ARG */
static int c_where(const CArgs *a, CWhere *w);                                     /* all --where of a call -> CX_ */
static void c_where_free(CWhere *w);
typedef struct { char **p; uint32_t n; } CNames;
static CNames c_split(const char *s);                                              /* a,b,"c,d" */
static void c_names_free(CNames *n);

/* ---- memory: a program that cannot get any ends */
static void *c_get(size_t n);                                                      /* zeroed */
static void *c_more(void *p, size_t n);
static char *c_dup(const char *s, size_t n);
static void c_put(WJBuf *b, const char *s);
static void c_putf(WJBuf *b, const char *format, ...);

/* ---- terminal (term.c) */
static int c_colour, c_quiet, c_yes;
static const char *c_name;                                                         /* the command that runs, for messages */
static volatile int c_stop;                                                        /* 1 after Ctrl+C, for vdb_limits */
static volatile sig_atomic_t c_stoppable;                                          /* somebody looks at c_stop; else Ctrl+C ends the program */
static int c_tty(FILE *f);
static uint32_t c_width(void);
static uint32_t c_clean(const uint8_t *s, uint64_t n, uint32_t most, WJBuf *out);   /* without bytes that change a terminal -> columns it takes; most: cut there (0: no end) */
static int c_say(int code, const char *format, ...);                               /* an error on stderr. code: VU_E_ -> CX_ */
static int c_w5(const char *err);                                                  /* the same for functions that only return -1 */
static int c_usage(const char *format, ...);
static void c_note(const char *format, ...);                                       /* for people, on stderr; not with --quiet */
static int c_sure(const char *format, ...);                                        /* 1: yes. Without a terminal only --yes says so */
static char *c_password(const CArgs *a, int again, int *rc);                        /* from --password-file or a question; NULL with *rc CX_OK: none */
static const char *c_path(const char *utf8);                                       /* a path as the C library of this system wants it */

/* ---- output (print.c) */
enum { CP_AUTO, CP_TABLE, CP_TSV, CP_CSV, CP_JSON };
enum { CT_NULL, CT_NUMBER, CT_BOOL, CT_TEXT, CT_JSON, CT_BYTES };
typedef struct {
    FILE *f; int form, tty, wide, header, named, open;
    uint32_t nc; char **name; uint32_t at;
    WJBuf line, held, tmp;                                                         /* held: the cells of rows that wait for their widths */
    uint64_t *end; uint8_t *type; uint64_t ncell, cap;
    uint32_t *w; int known;
    uint64_t rows;
} COut;
static FILE *c_file;                                                               /* --output, else stdout */
static int c_form(const CArgs *a);
static void c_out_open(COut *o, int form, uint32_t nc, const char *const *names);
static void c_out(COut *o, int type, const void *p, uint64_t n);
static void c_outf(COut *o, int type, const char *format, ...);
static void c_out_json(COut *o, const char *json, uint64_t n);                      /* a JSON value as a cell of its kind */
static void c_out_close(COut *o);
static void c_out_drop(COut *o);                                                    /* the same when there was nothing to say: not even the names */
static const char *c_size(uint64_t bytes, char out[24]);

/* ---- tables (open.c) */
typedef struct { char **p; uint32_t n; } CTabs;
static int c_table(const CArgs *a, const char *file, char **out);                  /* the address of the one table that is meant -> CX_ */
static int c_tables(const CArgs *a, const char *file, CTabs *out);                 /* the same for reading: a partitioned table is its partitions */
static void c_tabs_free(CTabs *t);
static W5Many *c_open(const CArgs *a, const char *address, int *rc);
static Vdb *c_db(const char *file, int read_only, int *rc);
static int c_db_close(Vdb *d, int rc);
static W5Write c_write(const CArgs *a, uint64_t *made);

/* ---- archives (archive.c) */
static int c_arc_ls(const CArgs *a, const char *file);
static int c_arc_verify(const char *file);                                         /* every byte of every file in it */
#endif
