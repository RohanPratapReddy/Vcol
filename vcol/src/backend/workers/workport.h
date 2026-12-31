/* workport.h: the workers (workers.h) for the packages of all languages and for the program vcol; the code is workport.c, a part of vcol.c.
 *
 * One function takes a number and options as a JSON object, as in porting/tools/logs/logs.h. A task is started with VCOL_WORK_START and has a number; its result is JSON, and comes once: to
 * VCOL_WORK_WAIT, or, when it was started with "next": true, to VCOL_WORK_NEXT. Large columns do not go through here: a task reads and writes files.
 *
 *     {"op":"append","path":"sales.vcol","rows":[{"id":7,"price":9.5}],"keep_days":30}   ->   {"task":1}
 *     {"task":1}                                                                         ->   {"task":1,"op":"append","over":true,"ok":true,"result":{"rows":1}}
 *     a failed one: "ok":false,"code":-2,"name":"not found","error":"..." (VU_E_; "cancelled": it never ran, or was ended) */
#ifndef VCOL_WORKPORT_H
#define VCOL_WORKPORT_H
#include "../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif

enum {
    VCOL_WORK_START = 1,    /* a task, see below. out: {"task":number}. VU_E_BUSY: what waits has all the memory it may have now, try again later */
    VCOL_WORK_WAIT = 2,     /* {"task","ms"}: ms 0 only looks, -1 or nothing: as long as it takes. out: its result, or {"task","over":false} */
    VCOL_WORK_NEXT = 3,     /* {"ms","next"}: the next one that is done of those with the same "next". out: its result, or {"open":n}: n of them are still to come */
    VCOL_WORK_CANCEL = 4,   /* {"task"}. out: {"task","cancelled"}: true: it had not begun, and will not. Its result still comes */
    VCOL_WORK_FORGET = 5,   /* {"task"}: it goes on, and nobody wants its result */
    VCOL_WORK_STATE = 6,    /* out: how many threads and tasks there are, and how many may run now */
    VCOL_WORK_LIMITS = 7,   /* {"calculate","wait","bytes","end_ms"}: wk_limits (0 or nothing: as measured), wk_end_most (-1: as long as it takes) */
    VCOL_WORK_DRAIN = 8,    /* {"ms"}: until all are done. out: {"left":n} */
    VCOL_WORK_END = 9       /* the program ends: all are done, those that nobody can wake are told to stop, and old values leave the files. For programs that do not end with exit(), such as
                               one in Go, and before the runtime of a language goes that has functions here (vcol_port_call) */
};
/* VCOL_WORK_START: {"op", its options, "order":"queue|stack", "priority":-8..7, "first":true: before all others, "next":true or a number: every part of a program that
 * calls VCOL_WORK_NEXT has one of its own}
 * path: a file. With "table" (and "database"): a table of a database file. Tasks that change one file run one after the other, in the order in which they were started.
 *   sql            path sql [database params]    result: [{"columns","rows","changed","last_id","notice"}], one for each command
 *   doc          path command [database]             command: an object as the drivers send it. result: the reply
 *   read           path [columns start count version]  {"rows": of the table, "data":[{..}]}
 *   count stat versions check verify digest            path. stat also "deep"
 *   write append upsert                                path, and rows: [{..}] or from: a file with CSV, JSON lines or a sheet of Excel (sheet). upsert: key. {"rows","version"}
 *   delete         path rows: [numbers] | start count
 *   drop_columns   path columns
 *   rename_column  path from to
 *   compact clean  path
 *   restore        path version [scope]
 *   drop_versions  path version: those below it
 *   fec_add        path percent
 *   fec_repair     path [fix]                           result: how many pieces were bad
 *   sign           path key [to password]
 *   check_sign     path key [to]                        result: {"fingerprint"}
 *   copy           path to [replace]
 *   backup         path to
 *   import         from path [kind database target tables strict]
 *   export         path to kind [database target tables strict]
 *   excel          do ..                               workbooks of Excel (.xlsx); options and result as VdbExcel in db/db.h
 *       do: sheets   from: the workbook                [{"name","hidden","cells"}]
 *       do: import   from path [sheet table database every no_names]
 *       do: export   path to [tables columns count database cut replace]
 *   tables         path do ..                          the tables of one plain file: list, add, drop, rename, pack, unpack, with the options as in db/tables.h
 *   history        path do ..                          what was done to a file (NAME.vcol.hist): state, on, off, list, with the options as in utils/history/history.h
 *   dataset        path command                        summaries, inputs, sheets and pages beside a file (NAME.dvcol): list, get, uses, save, drop, rename: "command" as in utils/dataset/dataset.h
 *   config         path command                        what lies in the Config.vcol of a folder: list, check, out, take, drop, tidy: "command" as in utils/config/config.h
 *   package        command                             NAME.pkg.vcol, data and what belongs to them as one file: pack, list, check, unpack, join: "command" as in utils/package/package.h
 *   nested         command                             a Vcol file that lies in another one: info, verify, open, close: "command" as in utils/nested/nested.h
 *   autosave       command                             when waiting changes are saved: show, on, off, set, reset: "command" as in utils/autosave/autosave.h
 *   view           command                             files that are no tables, to look at and to change: Markdown, bytes, texts, Word, PDF, tables, pictures, sounds: kind, open, ask, close, list: "command" as in utils/viewing/viewing.h.
 *                                                      What is asked of one view is done in the order of the calls
 *   link           command                             files in a .vcol, opened in other programs of this computer: apps, open, list, state, take, close: "command" as in utils/viewers/linker.h
 *   office         command                             documents, tables and slides through a LibreOffice that the user has installed and switched on: "command" as in utils/viewers/external/libreoffice/libreoffice.h
 *   ffmpeg         command                             films and sounds through an ffmpeg of the user: "command" as in utils/viewers/external/ffmpeg/ffmpeg.h
 *   partitions     path do ..                          tables cut into many files: "do" and its options as in utils/partitions/sets.h
 *   archive        path do ..                          a folder as one file: "do" and its options as in porting/tools/archive/archive.h
 *   family         path do ..                          versions and branches beside a file: "do" and its options as in porting/tools/version/version.h
 *   net            do address key server ..            another machine that runs "vcol net serve" (utils/socks/socks.h). key: a file NAME.key [password]; server: its NAME.pub or fingerprint.
 *                                                      do: ping | list [path] | stat path | get path to [replace] | put from path [replace] (both give {"bytes","moved"}: moved went over the network) | work task: a task for the files there, an object.
 *                                                      path is always the one there. Every task makes a connection of its own
 * sql and doc also take guard: 1: commands may not name files, 2: they may not change anything, 3: both; and as: "key:FINGERPRINT", for whom it is done (vdb_as in db/db.h)
 * Changes also take: level, versioned, label, keep_days, scope */
/* out: NULL, or JSON behind what is in it. 0 or a VU_E_ code with a message */
int vcol_port_work(int what, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);

/* A function of the package as a task: every call of the library that a language has, with its columns and arrays as they are, nothing of it through JSON.
 * fn runs on a thread of the workers. over: once, when nobody uses ctx any more, with what fn returned, or below VU_E_OTHER: it was cancelled and fn never ran. When this call fails,
 * neither is called. What fn uses must stay as it is until then: the packages copy it before.
 * options: {"path" or "handle","order","priority","first","bytes"}, or NULL. Tasks with the same path, or the same handle (any number that is not 0), run one after the other.
 * bytes, here or in the options: what is held for it while it waits. When that is too much of the free memory for all tasks together: VU_E_BUSY.
 * 0: nobody knows; then the free memory of the computer decides: VU_E_BUSY when it has shrunk to a quarter since the tasks came. out: {"task":number}, for VCOL_WORK_CANCEL only */
typedef int64_t (*vcol_work_fn)(uintptr_t ctx);
typedef void (*vcol_work_over)(uintptr_t ctx, int64_t rc);
int vcol_port_call(const char *options, uint64_t n, uint64_t bytes, vcol_work_fn fn, vcol_work_over over, uintptr_t ctx, WJBuf *out, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
