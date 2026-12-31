/* base.h: what the program vcol and the query program (db/cli) have in common: options, messages, tables of rows, opening a database file.
 *
 *   args.c   options, conditions, lists of names        print.c   a table, tab-separated text, CSV, JSON lines
 *   term.c   terminal, messages, Ctrl+C                 file.c    JSON of the library, opening a database file, the columns of a table */
#ifndef VCOL_CMD_BASE_H
#define VCOL_CMD_BASE_H
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__MINGW32__) && !defined(__USE_MINGW_ANSI_STDIO)
#define __USE_MINGW_ANSI_STDIO 1
#endif
#include "../utils/settings/settings.h"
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
#include "../utils/os/vfile.h"
#undef v9_stat
#define v9_stat(path, st) vfi_stat((path), (st))                                      /* a sealed file that is read through its seal has a name that only the library knows */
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
enum { CF_FILES = 1 /* every argument is a file: * is expanded on Windows */, CF_RAW = 2 /* the second argument is a word of a command: nothing behind it is an option */, CF_NUMBER = 4 /* -20 means -n 20 */, CF_CHANGES = 8 /* may change the first argument */ };
typedef struct CCmd { const char *name, *group, *use, *what, *more; const COpt *opt; uint32_t min, max; int flags; int (*run)(CArgs *a); } CCmd;

#define O_CHANGE {0, "keep", CO_FLAG, NULL, "keep the old values as a version (vcol log, vcol restore)"}, {0, "keep-days", CO_NUM, "N", "the same, but only for N days"}, {0, "label", CO_TEXT, "TEXT", "a text for the version"}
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
/* one for the whole program, also when db/cli is linked into it: that part is told where it is */
typedef struct {
    const char *program, *name;                                                    /* the command that runs, for messages */
    int colour, quiet, yes, wide, no_header, vt;                                   /* vt: the terminal of Windows knows colours */
    volatile int stop;                                                             /* 1 after Ctrl+C, for vdb_limits */
    volatile sig_atomic_t stoppable;                                               /* somebody looks at stop; else Ctrl+C ends the program */
    FILE *file;                                                                    /* --output, else NULL: stdout */
    const char *(*path)(const char *utf8);                                         /* the file that a name stands for (a sealed file, a version), NULL: only itself */
    struct { const char *plan; double lo, hi, best; int first, now; } all;         /* how far the whole command is (c_whole) */
    int yes_all;                                                                      /* --yes for every step of a command of somebody's own */
} CState;
static CState c_own = {"vcol", NULL, 0, 0, 0, 0, 0, 0, 0, 0, NULL, NULL, {NULL, 0, 1, 0, -1, -1}}, *c_st = &c_own;
#define c_colour (c_st->colour)
#define c_quiet (c_st->quiet)
#define c_yes (c_st->yes)
#define c_wide (c_st->wide)
#define c_no_header (c_st->no_header)
#define c_vt (c_st->vt)
#define c_name (c_st->name)
#define c_stop (c_st->stop)
#define c_stoppable (c_st->stoppable)
#define c_file (c_st->file)
static int c_tty(FILE *f);
static uint32_t c_clean(const uint8_t *s, uint64_t n, uint32_t most, WJBuf *out);   /* without bytes that change a terminal -> columns it takes; most: cut there (0: no end) */
static int c_say(int code, const char *format, ...);                               /* an error on stderr. code: VU_E_ -> CX_ */
static int c_w5(const char *err);                                                  /* the same for functions that only return -1 */
static int c_usage(const char *format, ...);
static void c_note(const char *format, ...);                                       /* for people, on stderr; not with --quiet */
static int c_sure_own(const char *format, ...);                                    /* the same, and permissions.confirm of settings.json does not answer it: what lets more start or run */
static int c_sure(const char *format, ...);                                        /* 1: yes. Without a terminal only --yes says so */
static char *c_password(const CArgs *a, int again, int *rc);                        /* from --password-file or a question; NULL with *rc CX_OK: none */
static char *c_password_as(const CArgs *a, const char *asks, const char *from, int again, int *rc);      /* the same for two other options */
static char *c_ask_password(int again, int *rc);                                    /* the question alone */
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
static int c_form(const CArgs *a);
static void c_out_open(COut *o, int form, uint32_t nc, const char *const *names);
static void c_out(COut *o, int type, const void *p, uint64_t n);
static void c_outf(COut *o, int type, const char *format, ...);
static void c_out_json(COut *o, const char *json, uint64_t n);                      /* a JSON value as a cell of its kind */
static void c_out_close(COut *o);
typedef struct { const char *name; int staged; VuStage g; } CDest;
static int c_dest_open(const CArgs *a, CDest *d);                                   /* what the options for every command say: --output, --quiet, --color .. -> CX_ */
static int c_dest_close(CDest *d, int rc);                                          /* --output appears when it is whole */
static void c_out_drop(COut *o);                                                    /* the same when there was nothing to say: not even the names */
static const char *c_size(uint64_t bytes, char out[24]);

/* ---- JSON of the library, and database files (file.c) */
static int64_t c_member(const WJDoc *d, int64_t o, const char *key);
static char *c_member_text(const WJDoc *d, int64_t o, const char *key);
static uint64_t c_list(int form, const WJBuf *j, const char *inside, const char *const *keys);
static Vdb *c_db(const char *file, int read_only, int *rc);
static int c_db_close(Vdb *d, int rc);
#endif
