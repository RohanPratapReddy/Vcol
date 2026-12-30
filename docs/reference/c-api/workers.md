# Workers: `workers/workers.h`

Tasks.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Header: `workers/workport.h`. A task is started with a question in JSON and has a number.

```c
enum {
    /* a task, see below. out: {"task":number}. VU_E_BUSY: what waits has all the memory it may have now,
     * try again later */
    VCOL_WORK_START = 1,
    /* {"task","ms"}: ms 0 only looks, -1 or nothing: as long as it takes. out: its result, or
     * {"task","over":false} */
    VCOL_WORK_WAIT = 2,
    /* {"ms","next"}: the next one that is done of those with the same "next". out: its result, or
     * {"open":n}: n of them are still to come */
    VCOL_WORK_NEXT = 3,
    /* {"task"}. out: {"task","cancelled"}: true: it had not begun, and will not. Its result still comes */
    VCOL_WORK_CANCEL = 4,
    VCOL_WORK_FORGET = 5,   /* {"task"}: it goes on, and nobody wants its result */
    VCOL_WORK_STATE = 6,    /* out: how many threads and tasks there are, and how many may run now */
    /* {"calculate","wait","bytes","end_ms"}: wk_limits (0 or nothing: as measured), wk_end_most (-1: as
     * long as it takes) */
    VCOL_WORK_LIMITS = 7,
    VCOL_WORK_DRAIN = 8,    /* {"ms"}: until all are done. out: {"left":n} */
    /* the program ends: all are done, those that nobody can wake are told to stop, and old values leave
     * the files. For programs that do not end with exit(), such as one in Go, and before the runtime of a
     * language goes that has functions here (vcol_port_call) */
    VCOL_WORK_END = 9
};

/* VCOL_WORK_START: {"op", its options, "order":"queue|stack", "priority":-8..7, "first":true: before all
 * others, "next":true or a number: every part of a program that calls VCOL_WORK_NEXT has one of its own}
 * path: a file. With "table" (and "database"): a table of a database file. Tasks that change one file run
 * one after the other, in the order in which they were started. sql path sql [database params] result:
 * [{"columns","rows","changed","last_id","notice"}], one for each command doc path command [database]
 * command: an object as the drivers send it. result: the reply read path [columns start count version]
 * {"rows": of the table, "data":[{..}]} count stat versions check verify digest path. stat also "deep"
 * write append upsert path, and rows: [{..}] or from: a file with CSV, JSON lines or a sheet of Excel
 * (sheet). upsert: key. {"rows","version"} delete path rows: [numbers] | start count drop_columns path
 * columns rename_column path from to compact clean path restore path version [scope] drop_versions path
 * version: those below it fec_add path percent fec_repair path [fix] result: how many pieces were bad sign
 * path key [to password] check_sign path key [to] result: {"fingerprint"} copy path to [replace] backup
 * path to import from path [kind database target tables strict] export path to kind [database target
 * tables strict] excel do .. workbooks of Excel (.xlsx); options and result as VdbExcel in db/db.h do:
 * sheets from: the workbook [{"name","hidden","cells"}] do: import from path [sheet table database every
 * no_names] do: export path to [tables columns count database cut replace] tables path do .. the tables of
 * one plain file: list, add, drop, rename, pack, unpack, with the options as in db/tables.h history path
 * do .. what was done to a file (NAME.vcol.hist): state, on, off, list, with the options as in
 * utils/history/history.h dataset path command summaries, inputs, sheets and pages beside a file
 * (NAME.dvcol): list, get, uses, save, drop, rename: "command" as in utils/dataset/dataset.h config path
 * command what lies in the Config.vcol of a folder: list, check, out, take, drop, tidy: "command" as in
 * utils/config/config.h package command NAME.pkg.vcol, data and what belongs to them as one file: pack,
 * list, check, unpack, join: "command" as in utils/package/package.h nested command a Vcol file that lies
 * in another one: info, verify, open, close: "command" as in utils/nested/nested.h autosave command when
 * waiting changes are saved: show, on, off, set, reset: "command" as in utils/autosave/autosave.h
 * partitions path do .. tables cut into many files: "do" and its options as in utils/partitions/sets.h
 * archive path do .. a folder as one file: "do" and its options as in porting/tools/archive/archive.h
 * family path do .. versions and branches beside a file: "do" and its options as in
 * porting/tools/version/version.h net do address key server .. another machine that runs "vcol net serve"
 * (utils/socks/socks.h). key: a file NAME.key [password]; server: its NAME.pub or fingerprint. do: ping |
 * list [path] | stat path | get path to [replace] | put from path [replace] (both give {"bytes","moved"}:
 * moved went over the network) | work task: a task for the files there, an object. path is always the one
 * there. Every task makes a connection of its own sql and doc also take guard: 1: commands may not name
 * files, 2: they may not change anything, 3: both; and as: "key:FINGERPRINT", for whom it is done (vdb_as
 * in db/db.h) Changes also take: level, versioned, label, keep_days, scope out: NULL, or JSON behind what
 * is in it. 0 or a VU_E_ code with a message */
int vcol_port_work(int what, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

```json
{"op":"append","path":"sales.vcol","rows":[{"id":7,"price":9.5}],"keep_days":30}
```

The answer is `{"task":1}`. Its result comes once: `{"task":1,"op":"append","over":true,"ok":true,"result":{"rows":1}}`, or with `"ok":false,"code":-2,"name":"not found","error":"..."`.

### Inside the library: `workers/workers.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
typedef struct WkTask WkTask;
typedef struct WkGroup WkGroup;
typedef struct WkChan WkChan;

/* -> 0 or more: a result, below 0: a VU_E_ code with a message in err */
typedef int64_t (*WkFn)(void *ctx, char *err, size_t errlen);

enum {                                                                /* beside the VU_E_ codes */
    /* from a call with WK_PARKS: return it. From a function: call me again when what I asked for is there */
    WK_PARK = -1000,
    /* from a function: call me again, after the others who wait */
    WK_AGAIN = -1001,
    WK_NOT_YET = -1002,                                               /* the time is over; the task goes on */
    /* a channel that was closed and is empty; a group without tasks */
    WK_CLOSED = -1003,
    WK_GONE = -1004                                                   /* the task was cancelled */
};

/* how long a call waits, in milliseconds. 0 only looks: it never waits */
enum { WK_FOREVER = -1, WK_PARKS = -2 };

enum {
    /* it may wait for a lock or the disk for long: such tasks cannot take the threads of those that
     * calculate */
    WK_WAITS = 1,
    WK_FIRST = 2,                                                     /* before all others */
    WK_BORROW = 4,                                                    /* wk_call: no copy */
    /* it goes on in the background, perhaps for ever: the end of the program tells it to stop. Not without
     * threads */
    WK_BACK = 8,
    WK_ON_CARD = 16                                                   /* it uses a graphics card */
};

enum { WK_QUEUE, WK_STACK };

typedef struct {
    WkFn fn; void *ctx;
    uint32_t flags;
    /* the line of this file (or of the file of this table), */
    const char *file;
    const void *handle;                                               /* or of this handle; both NULL: none */
    WkGroup *group;                                                   /* or NULL */
    /* or NULL. Called once, on any thread, before wk_wait returns: short, and it waits for nothing. For
     * event loops */
    void (*done)(void *tag, int64_t rc, const char *err);
    void *tag;                                                        /* for done and wk_tag */
    int order, priority;                                              /* WK_QUEUE or WK_STACK; -8 .. 7 */
    /* memory that is held for it while it waits */
    uint64_t bytes;
} WkJob;
```

## Starting

With `VCOL_WORK_START`. All tasks take `order` (`queue` or `stack`), `priority` (-8 to 7), `first` and `next`. Tasks that change one file run one after the other, in the order in which they were started.

| `op` | Options | Result |
|---|---|---|
| `sql` | `path sql [database params]` | `[{"columns","rows","changed","last_id","notice"}]`, one for each command |
| `doc` | `path command [database]` | The reply |
| `read` | `path [columns start count version]` | `{"rows","data":[{..}]}` |
| `count`, `stat`, `versions`, `check`, `verify`, `digest` | `path`; `stat` also `deep` | What the command of that name says |
| `write`, `append`, `upsert` | `path`, and `rows` or `from`; `upsert` also `key` | `{"rows","version"}` |
| `delete` | `path rows` or `path start count` | |
| `drop_columns`, `rename_column` | `path columns`, `path from to` | |
| `compact`, `clean` | `path` | |
| `restore`, `drop_versions` | `path version` | |
| `fec_add`, `fec_repair` | `path percent`, `path [fix]` | How many pieces were bad |
| `sign`, `check_sign` | `path key [to password]` | `check_sign`: `{"fingerprint"}` |
| `copy`, `backup` | `path to` | |
| `import`, `export` | `from path [kind database target tables strict]`, `path to kind [..]` | A report |
| `excel` | `do ..` | Workbooks: `sheets`, `import`, `export` |
| `tables`, `partitions`, `history` | `path do ..` | As on the pages of these parts |
| `dataset`, `config` | `path command` | The same |
| `package`, `nested`, `autosave` | `command` | The same |
| `archive`, `family` | `path do ..` | [Archives](archives.md), [Versions](versions.md) |
| `net` | `do address key server ..` | [Network](network.md) |

`sql` and `doc` also take `guard`: 1: commands may not name files, 2: they may not change anything, 3: both. Changes also take `level`, `versioned`, `label`, `keep_days` and `scope`.

A function of your own as a task:

```c
/* A function of the package as a task: every call of the library that a language has, with its columns and
 * arrays as they are, nothing of it through JSON. fn runs on a thread of the workers. over: once, when
 * nobody uses ctx any more, with what fn returned, or below VU_E_OTHER: it was cancelled and fn never ran.
 * When this call fails, neither is called. What fn uses must stay as it is until then: the packages copy
 * it before. options: {"path" or "handle","order","priority","first","bytes"}, or NULL. Tasks with the
 * same path, or the same handle (any number that is not 0), run one after the other. bytes, here or in the
 * options: what is held for it while it waits. When that is too much of the free memory for all tasks
 * together: VU_E_BUSY. 0: nobody knows; then the free memory of the computer decides: VU_E_BUSY when it
 * has shrunk to a quarter since the tasks came. out: {"task":number}, for VCOL_WORK_CANCEL only */
typedef int64_t (*vcol_work_fn)(uintptr_t ctx);

typedef void (*vcol_work_over)(uintptr_t ctx, int64_t rc);
int vcol_port_call(const char *options, uint64_t n, uint64_t bytes, vcol_work_fn fn, vcol_work_over over,
    uintptr_t ctx, WJBuf *out, char *err, size_t errlen);
```

### Inside the library: `workers/workers.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* starts it and returns at once. out NULL: nobody waits for it; else wk_free. VU_E_BUSY: what waits has
 * all the memory it may have now; nothing was started, try again later */
int wk_go(const WkJob *j, WkTask **out, char *err, size_t errlen);

void *wk_tag(const WkTask *t);

/* NULL: no memory */
WkGroup *wk_group_new(void);

/* of one value, and how many it holds (at least 1). NULL: no memory, or more than 1 GiB */
WkChan *wk_chan_new(uint32_t size, uint32_t cap);

/* 0; WK_NOT_YET: full; WK_CLOSED, WK_GONE; with WK_PARKS: WK_PARK */
int64_t wk_send(WkChan *c, const void *value, int64_t ms);

/* the same. What is in a closed channel still comes */
int64_t wk_recv(WkChan *c, void *value, int64_t ms);

/* nothing more will be sent */
void wk_chan_close(WkChan *c);

/* when no task uses it any more */
void wk_chan_free(WkChan *c);
```

## Waiting

With `VCOL_WORK_WAIT` for one task, `VCOL_WORK_NEXT` for the next one that is done, and `VCOL_WORK_DRAIN` for all.

### Inside the library: `workers/workers.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* the result of the function and its message; WK_NOT_YET, WK_GONE. A task that nobody has begun is done by
 * the caller. In a task: VU_E_ARG for one that comes behind it in its line */
int64_t wk_wait(WkTask *t, int64_t ms, char *err, size_t errlen);

/* 1: done, 0: not yet. Never waits */
int wk_poll(WkTask *t);

/* the handle, not the task: that goes on */
void wk_free(WkTask *t);

/* wk_cancel, waits until it has ended, whatever happens, and wk_free */
void wk_join(WkTask *t);

/* the next one that is done: 0, with *t (wk_wait has its result at once, then wk_free). WK_CLOSED: there
 * are no more; WK_NOT_YET */
int64_t wk_group_next(WkGroup *g, WkTask **t, int64_t ms);

/* until all are done -> how many of them failed since the group was made; WK_NOT_YET, WK_GONE */
int64_t wk_group_wait(WkGroup *g, int64_t ms);

/* waits for those that are not done */
void wk_group_free(WkGroup *g);

/* everything that was started: waits until it is done -> how many tasks are left when the time is over.
 * WK_BACK does not count */
uint64_t wk_drain(int64_t ms);

/* the same before the end of a program, where tasks that nobody can wake any more are told to stop. It
 * happens by itself when a program ends with exit() or the end of main; programs that end in another way
 * (Go) call it, or VCOL_WORK_END */
void wk_end(void);
```

## Stopping

With `VCOL_WORK_CANCEL`. A task that has not begun never runs. A change of a file that has begun is never broken off; a command on a database is ended and then has changed nothing.

### Inside the library: `workers/workers.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* 1: it had not begun, and will not. 0: too late; it goes on, wk_stopped says 1 in it, and its calls of
 * this file return WK_GONE. A change of a file that has begun is never broken off; a command on a database
 * is ended, and then has changed nothing */
int wk_cancel(WkTask *t);

/* wk_cancel for every one that is not done */
void wk_group_cancel(WkGroup *g);

/* inside a task - 1: somebody cancelled it, or the program ends */
int wk_stopped(void);

/* the same as a flag, for vdb_limits. Outside of a task NULL */
const volatile int *wk_stop_flag(void);

/* in steps: WK_PARK, then 0 when the time is over */
int64_t wk_pause(uint32_t ms);

/* in steps, for a function that looks at everything anew each time: WK_PARK, always. wk_kick ends it early */
int64_t wk_later(uint32_t ms);

/* plain: sleeps, without keeping others from working */
int64_t wk_rest(uint32_t ms);
```

## Limits

Four times a second at most the library measures what other programs leave free of processors, memory and graphics card, and lets so many tasks run. `VCOL_WORK_LIMITS` sets a limit of your own, `VCOL_WORK_STATE` says how things are.

### Inside the library: `workers/workers.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* how long the end of the program waits for tasks: WK_FOREVER as long as it takes, which is how it begins */
void wk_end_most(int64_t ms);

/* the most this program takes, whatever is free: threads that calculate, tasks that may wait for the disk,
 * bytes held for tasks that wait. 0: as measured */
void wk_limits(uint32_t calculate, uint32_t wait, uint64_t bytes);

/* {"threads","idle","running","ready","tasks","lines","done","failed","held_bytes","card_use","may":{"calculate","wait","card","bytes"}} */
void wk_state(WJBuf *out);
```

---

[Back to the overview](README.md)
