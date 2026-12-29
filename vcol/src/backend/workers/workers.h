/* workers.h: many tasks at the same time on a few threads, as goroutines are: start one and go on, wait for it, ask whether it is done, or be called. Part of vcol.c.
 *
 * TASK. A function and its argument. One that waits is some 400 bytes and no thread. Threads are started when tasks need them and end after ten idle seconds; a program that
 *   never starts a task has none.
 * HOW MANY. No fixed number: four times a second at most it is measured what other programs leave free of the processors, the memory and the graphics card, and so many tasks run
 *   at the same time, so that neither they nor other programs stand still. What waits may take a quarter of the free memory. Where nobody says how busy the card is, it is tried
 *   out: one task more or fewer at a time, 1 to 4, whichever finishes more of them.
 * TWO KINDS OF FUNCTION. A plain one runs from its begin to its end; while it waits in a call of this file, another thread takes its place. A function in steps gives its thread back
 *   instead: a call with WK_PARKS says WK_PARK, the function returns that, and is called again from its begin when there is something to do. Hundreds of thousands of these
 *   can wait at once. What it has to remember stands in ctx (WK_STEPS, WK_AWAIT).
 * ORDER. Tasks that wait are held in three ways, and whoever gets free takes the next one: WK_QUEUE, the one that came first; WK_STACK, the one that came last (what a user looks
 *   at now); a priority from -8 to 7: higher ones first, those below 0 when nothing else is there. Of queue and stack in turns, and every eighth time the one that waits
 *   longest, whatever it is: nobody waits for ever. Those of one line (a file, or a handle) run one after another, in that order: first come, first served, and a writer whose
 *   turn has not come holds no thread. Reads that open the file themselves have no line: they never wait for a writer, and a writer never waits for them.
 * LOOPS. A task that calculates gives its pieces to the threads of kernels/threads, which are there once in a process; it may use fewer of them the more tasks are running.
 * DONE. A write is done when the library function has returned: what that promises about the disk holds for it, and never before.
 * MEMORY of the caller: wk_call takes a copy of everything that goes in, so the caller may change or free it at once. (Versions keep what is in the file, not what is in the memory
 *   of a program.) WK_BORROW: no copy, for large columns that stay as they are until the task is done. Places for results, and the arrays of a WkLoop, are never copied.
 * THE END of the program waits for every task, begun or not. Only tasks with WK_BACK, and those that nobody can wake any more, are told to stop.
 * FORK. A child has none of the tasks. wk_wait says so. */
#ifndef VCOL_WORKERS_H
#define VCOL_WORKERS_H
#include "../vcol.h"
#include "../utils/utils.h"
#include "../db/db.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================ 1. tasks */

typedef struct WkTask WkTask;
typedef struct WkGroup WkGroup;
typedef struct WkChan WkChan;
/* -> 0 or more: a result, below 0: a VU_E_ code with a message in err */
typedef int64_t (*WkFn)(void *ctx, char *err, size_t errlen);
enum {                                                                /* beside the VU_E_ codes */
    WK_PARK = -1000,                                                  /* from a call with WK_PARKS: return it. From a function: call me again when what I asked for is there */
    WK_AGAIN = -1001,                                                 /* from a function: call me again, after the others who wait */
    WK_NOT_YET = -1002,                                               /* the time is over; the task goes on */
    WK_CLOSED = -1003,                                                /* a channel that was closed and is empty; a group without tasks */
    WK_GONE = -1004                                                   /* the task was cancelled */
};
/* how long a call waits, in milliseconds. 0 only looks: it never waits */
enum { WK_FOREVER = -1, WK_PARKS = -2 };
enum {
    WK_WAITS = 1,                                                     /* it may wait for a lock or the disk for long: such tasks cannot take the threads of those that calculate */
    WK_FIRST = 2,                                                     /* before all others */
    WK_BORROW = 4,                                                    /* wk_call: no copy */
    WK_BACK = 8,                                                      /* it goes on in the background, perhaps for ever: the end of the program tells it to stop. Not without threads */
    WK_ON_CARD = 16                                                   /* it uses a graphics card */
};
enum { WK_QUEUE, WK_STACK };
typedef struct {
    WkFn fn; void *ctx;
    uint32_t flags;
    const char *file;                                                 /* the line of this file (or of the file of this table), */
    const void *handle;                                               /* or of this handle; both NULL: none */
    WkGroup *group;                                                   /* or NULL */
    void (*done)(void *tag, int64_t rc, const char *err);             /* or NULL. Called once, on any thread, before wk_wait returns: short, and it waits for nothing. For event loops */
    void *tag;                                                        /* for done and wk_tag */
    int order, priority;                                              /* WK_QUEUE or WK_STACK; -8 .. 7 */
    uint64_t bytes;                                                   /* memory that is held for it while it waits */
} WkJob;

/* starts it and returns at once. out NULL: nobody waits for it; else wk_free. VU_E_BUSY: what waits has all the memory it may have now; nothing was started, try again later */
int wk_go(const WkJob *j, WkTask **out, char *err, size_t errlen);
/* the result of the function and its message; WK_NOT_YET, WK_GONE. A task that nobody has begun is done by the caller. In a task: VU_E_ARG for one that comes behind it in its line */
int64_t wk_wait(WkTask *t, int64_t ms, char *err, size_t errlen);
int wk_poll(WkTask *t);                                               /* 1: done, 0: not yet. Never waits */
/* 1: it had not begun, and will not. 0: too late; it goes on, wk_stopped says 1 in it, and its calls of this file return WK_GONE. A change of a file
 * that has begun is never broken off; a command on a database is ended, and then has changed nothing */
int wk_cancel(WkTask *t);
void wk_free(WkTask *t);                                              /* the handle, not the task: that goes on */
void wk_join(WkTask *t);                                              /* wk_cancel, waits until it has ended, whatever happens, and wk_free */
void wk_kick(WkTask *t);                                              /* one that waits in steps is called now */
void *wk_tag(const WkTask *t);

/* inside a task */
int wk_stopped(void);                                                 /* 1: somebody cancelled it, or the program ends */
const volatile int *wk_stop_flag(void);                               /* the same as a flag, for vdb_limits. Outside of a task NULL */
int64_t wk_pause(uint32_t ms);                                        /* in steps: WK_PARK, then 0 when the time is over */
int64_t wk_later(uint32_t ms);                                        /* in steps, for a function that looks at everything anew each time: WK_PARK, always. wk_kick ends it early */
int64_t wk_rest(uint32_t ms);                                         /* plain: sleeps, without keeping others from working */

/* A function in steps. at: an int in ctx, 0 at the begin; r: an int64_t. Variables of the function do not live from one step to the next, and it has no switch around a WK_AWAIT:
 *     WK_STEPS(c->at);
 *     for (;;) { WK_AWAIT(c->at, r, wk_recv(c->from, &c->x, WK_PARKS)); if (r) break; ... }
 *     WK_STEPS_END; return 0; */
#if defined(__GNUC__) || defined(__clang__)
#define WK_ON __attribute__((fallthrough))
#else
#define WK_ON ((void)0)
#endif
#define WK_STEPS(at) switch (at) { case 0:
#define WK_AWAIT(at, r, call) do { (at) = __LINE__; WK_ON; case __LINE__: (r) = (call); if ((r) == WK_PARK) return WK_PARK; } while (0)
#define WK_STEPS_END WK_ON; default: break; }

/* everything that was started: waits until it is done -> how many tasks are left when the time is over. WK_BACK does not count */
uint64_t wk_drain(int64_t ms);
/* the same before the end of a program, where tasks that nobody can wake any more are told to stop. It happens by itself when a program ends with exit() or the end of main;
 * programs that end in another way (Go) call it, or VCOL_WORK_END */
void wk_end(void);
void wk_end_most(int64_t ms);                                         /* how long the end of the program waits for tasks: WK_FOREVER as long as it takes, which is how it begins */
/* the most this program takes, whatever is free: threads that calculate, tasks that may wait for the disk, bytes held for tasks that wait. 0: as measured */
void wk_limits(uint32_t calculate, uint32_t wait, uint64_t bytes);
/* {"threads","idle","running","ready","tasks","lines","done","failed","held_bytes","card_use","may":{"calculate","wait","card","bytes"}} */
void wk_state(WJBuf *out);

/* ================================================================ 2. groups: many tasks, in the order in which they are done */

WkGroup *wk_group_new(void);                                          /* NULL: no memory */
/* the next one that is done: 0, with *t (wk_wait has its result at once, then wk_free). WK_CLOSED: there are no more; WK_NOT_YET */
int64_t wk_group_next(WkGroup *g, WkTask **t, int64_t ms);
/* until all are done -> how many of them failed since the group was made; WK_NOT_YET, WK_GONE */
int64_t wk_group_wait(WkGroup *g, int64_t ms);
void wk_group_cancel(WkGroup *g);                                     /* wk_cancel for every one that is not done */
void wk_group_free(WkGroup *g);                                       /* waits for those that are not done */

/* ================================================================ 3. channels: values from task to task, first in, first out */

WkChan *wk_chan_new(uint32_t size, uint32_t cap);                     /* of one value, and how many it holds (at least 1). NULL: no memory, or more than 1 GiB */
int64_t wk_send(WkChan *c, const void *value, int64_t ms);            /* 0; WK_NOT_YET: full; WK_CLOSED, WK_GONE; with WK_PARKS: WK_PARK */
int64_t wk_recv(WkChan *c, void *value, int64_t ms);                  /* the same. What is in a closed channel still comes */
void wk_chan_close(WkChan *c);                                        /* nothing more will be sent */
void wk_chan_free(WkChan *c);                                         /* when no task uses it any more */

/* ================================================================ 4. kernels: one loop over an array, in pieces on the threads of the kernels */

enum {
    WK_RANGE = 1,      /* rows first + i with lo <= x[i] <= lo + span (w 1, 2, 4, 8), rising: rows, found. rows: room for wk_loop_room(n) */
    WK_RANGE_F,        /* the same with flo <= x[i] <= fhi (w 4, 8) */
    WK_MARK,           /* the same with yes[x[i]] = 1, nyes (w 1, 2, 4) */
    WK_MINMAX,         /* whole numbers, sign: signed ones: lo, hi */
    WK_MINMAX_F,       /* w 4, 8, without NaN: flo, fhi */
    WK_TOTAL,          /* unsigned, w 1, 2, 4: found */
    WK_NONZERO,        /* found */
    WK_TURNS,          /* how many differ from the one before: found */
    WK_COUNT,          /* of every byte (w 1): added to count[256] */
    WK_UTF8,           /* found = 1: n bytes of UTF-8 */
    WK_ADD,            /* out[i] = x[i] + lo */
    WK_TIMES,          /* out[i] = x[i] * y[i], y: signed, of yw bytes */
    WK_PATCH,          /* out[i] = x[i] + lo * y[i] */
    WK_RESIZE,         /* out: yw bytes a number */
    WK_SCALE,          /* signed numbers of 8 bytes / by, as floating point numbers of w bytes */
    WK_CORRECT         /* out[i] ^= y[x[i]], y: 256 products (kernel.h, correct) */
};
typedef struct {
    int kind;
    const uint8_t *x; uint64_t n; unsigned w;                         /* numbers, and the bytes of one */
    const uint8_t *y; unsigned yw;
    uint8_t *out;                                                     /* never lies on x or y */
    uint64_t *rows, first;
    uint64_t lo, span, hi, found;
    double flo, fhi, by;
    int sign;
    const uint8_t *yes; uint64_t nyes;
    uint64_t *count;
    int threads;                                                      /* 0: as many as useful; below 1 MiB one */
} WkLoop;
enum { WK_PIECES = 256 };
static inline uint64_t wk_loop_room(uint64_t n) { return n + 8 * (WK_PIECES + 1); }
int wk_loop(WkLoop *l, char *err, size_t errlen);                     /* now, on this thread and those of the kernels. As a task: WK_LOOP */

/* ================================================================ 5. reads, writes and the rest of the library as tasks */

/* Each calls one function of the library with the fields that stand behind it. h: the handle, whose line it takes. path: its file; R: without a line, W: in the line of the file */
enum {
    WK_LOOP = 1,       /* loop: a WkLoop */
    WK_FN,             /* fn(ctx) */
    /* ---- reads of a file with a handle of their own. out: W5Many **, to be closed by the caller after the values are freed */
    WK_OPEN,           /* R version (0: as it is now) */
    WK_READ,           /* R version, cols, nc, start, count (0: to the last row), threads -> outs; result: how many rows */
    /* ---- reads with h: W5Many */
    WK_COLUMNS,        /* w5set_read_columns: cols, nc, start, count, threads -> outs */
    WK_RANGES,         /* w5set_read_ranges: cols, nc, ranges, nrows of them, threads -> outs */
    WK_TAKE,           /* w5set_take: cols, nc, rows, nrows -> outs */
    WK_FILTER,         /* w5set_filter: preds, n, all -> found, nfound */
    WK_FIND_MANY,      /* w5set_find_many: cols[0], in -> found, ends */
    WK_VERIFY,         /* w5set_verify */
    WK_CARD,           /* w5set_card_read: cols[0], start, count, out: W5Card */
    WK_SCAN_NEXT,      /* w5scan_next: h: the W5Many of the scan, sub: W5Scan -> outs, nfound; result 1: a batch, 0: the end */
    WK_BLOB_READ,      /* w5blob_read: h: the W5Many of the blob, sub: W5Blob, out, count -> bytes */
    WK_CLOSE,          /* w5set_close */
    /* ---- changes of a file */
    WK_WRITE,          /* W w5_write: in, n, w */
    WK_APPEND,         /* W w5_append: in, n, w -> nfound: generation */
    WK_APPEND_COLUMNS, /* W w5_append_columns: in, n, w -> nfound: generation */
    WK_UPDATE,         /* W w5_update: start, in, n, w */
    WK_UPDATE_ROWS,    /* W w5_update_rows: rows, nrows, in, n, w */
    WK_DELETE,         /* W w5_delete: start, count, w */
    WK_DELETE_ROWS,    /* W w5_delete_rows: rows, nrows, w */
    WK_UPSERT,         /* W w5_upsert: text: the key column, in, n, w */
    WK_APPLY,          /* W w5_apply: ops, n, w */
    WK_DROP_COLUMNS,   /* W w5_drop_columns: names, n, w */
    WK_RENAME_COLUMN,  /* W w5_rename_column: text, to */
    WK_COMPACT,        /* W w5_compact: w */
    WK_RESTORE,        /* W w5_restore: version, text: a saved scope or NULL, w */
    WK_DROP_VERSIONS,  /* W w5_versions_drop: version, w */
    WK_CLEAN,          /* W old values leave the file now */
    WK_FEC_ADD,        /* W w5_fec_add: what: percent */
    WK_FEC_REPAIR,     /* W w5_fec_repair: all: fix -> result: how many pieces were mended */
    /* ---- a stream of rows. h: W5StreamWriter */
    WK_PUSH,           /* w5sw_push: in, n */
    WK_PUSH_ROWS,      /* w5sw_push_rows: rows, nrows, in, n */
    WK_FLUSH,          /* w5sw_flush */
    WK_FINISH,         /* w5sw_finish -> nfound: rows */
    /* ---- databases. h: Vdb. One line for a handle, so its transactions stay in order */
    WK_DB_OPEN,        /* vdb_open: path, opt -> out: Vdb ** */
    WK_DB_EXEC,        /* vdb_exec: text, cells, n -> out: VdbResult ** */
    WK_DB_DOC,       /* vdb_doc: text, count bytes -> out: WJBuf */
    WK_DB_CHANGE,      /* vdb_change: text: the table, ops, n */
    WK_DB_DO,          /* vdb_do: what: VDB_DO_, text, to -> out: WJBuf or NULL */
    WK_DB_CLOSE,       /* vdb_close */
    WK_DB_BACKUP,      /* R vdb_backup: path, to */
    WK_DB_IMPORT,      /* W vdb_import: text: the dump, path: the file, conv -> out: WJBuf */
    WK_DB_EXPORT,      /* R vdb_export: path, to: the dump, conv -> out: WJBuf */
    /* ---- a table as a set of files. h: VptSet */
    WK_SET_APPEND,     /* vpt_append: table, in, n, w */
    WK_SET_UPDATE,     /* vpt_update: table, start, in, n, w */
    WK_SET_DELETE,     /* vpt_delete: table, rows, nrows, w */
    WK_SET_READ,       /* vpt_read_ids: table, names, n, start, count, threads -> out: VptRead */
    WK_SET_CLEAN,      /* vpt_clean */
    /* ---- whole files */
    WK_COPY,           /* vu_copy: path, to, what: VU_CREATE, VU_REPLACE. In the line of the new file */
    WK_CHECK,          /* R vu_check_ends */
    WK_DIGEST,         /* R vu_digest -> out: char[65], nfound: size */
    WK_SIGN,           /* W w5_sign: text: the private key, to: the signature or NULL, pass */
    WK_CHECK_SIGN,     /* R w5_check_sig: text: the public key, to: the signature or NULL -> out: char[65] */
    WK_SEAL,           /* W w5_seal: to, secret */
    WK_UNSEAL,         /* R w5_unseal: to, secret */
    WK_DB_MOVE         /* W vdb_move: path, to */
};
typedef struct {
    int op;
    void *h, *sub;
    const char *path, *to, *text, *pass;
    const W5Write *w;                                                 /* NULL: w5_write_defaults */
    const W5In *in; const W5Op *ops; const W5Pred *preds; const VdbCell *cells; const char *const *names; uint32_t n;
    const uint32_t *cols; uint32_t nc;
    const W5Range *ranges; const uint64_t *rows; uint64_t nrows;
    uint64_t start, count, version;
    uint32_t table; int what, all, threads;
    const VdbOpt *opt; const VdbConvert *conv; const uint8_t *secret;
    WkLoop *loop; WkFn fn; void *ctx;
    /* results */
    W5Val *outs; void *out; uint64_t **found, *nfound, *ends;
    /* as in WkJob */
    uint32_t flags; WkGroup *group; void (*done)(void *tag, int64_t rc, const char *err); void *tag;
    int order, priority;
} WkCall;
/* copied: all of it but the results, loop, ctx, conv->read and w->version_made */

int wk_call(const WkCall *c, WkTask **out, char *err, size_t errlen);         /* starts it and returns at once, as wk_go */
int64_t wk_do(const WkCall *c, char *err, size_t errlen);                     /* the same, and waits for the result */
/* all of them into c[k].group -> how many were started; fewer than n: err says why, and the first ones go on */
uint32_t wk_batch(const WkCall *c, uint32_t n, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
