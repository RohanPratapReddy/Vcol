/* history.h: what was done to a file, beside it in NAME.vcol.hist (SPEC.md 20.14). Internal; db/db.h and the program vcol offer it.
 * The history is a database file with a header of its own. Nobody but these functions writes to it; everybody may read it, with SQL too: the tables files and changes.
 * Nothing is asked of who changes the file: when the lock is given back, the file is compared with the newest entry, and what is new becomes the next one. So an entry that a crash or another
 * program left out is made up for by the next change. A history that cannot be written is a line in the log, never an error of the change. */
#ifndef VCOL_HISTORY_H
#define VCOL_HISTORY_H
enum { VHS_WRITE = 1, VHS_APPEND = 2, VHS_UPDATE = 4, VHS_DELETE = 8, VHS_MOVE = 16, VHS_CREATE = 32, VHS_DROP = 64, VHS_RENAME = 128, VHS_COLUMNS = 256, VHS_RULES = 512, VHS_REWRITE = 1024,
       VHS_VERSION = 2048, VHS_IMPORT = 4096, VHS_BACKUP = 8192, VHS_UNKNOWN = 16384 };
/* A file has no history until it is switched on. on: the history is made, goes on after it was off, or gets another most (0: 2^64 entries; the index takes 1, 2, 4 or 8 bytes by that): the entries stay
 * then, but for the oldest when they are too many. off: the entries stay, nothing new is written down */
#define VHS_SAME UINT64_MAX                                           /* most: as it is, or for a new history 65536 */
int vhs_on(const char *path, uint64_t most, char *err, size_t errlen);
int vhs_off(const char *path, char *err, size_t errlen);
int vhs_is(const char *path);                                         /* 1: the file has a history */
/* {"path","index_bytes","most","held","ever","first","last","backup","changed_since_backup","of"}; times in ms since 1970 or null */
int vhs_state(const char *path, WJBuf *out, char *err, size_t errlen);
/* one command as JSON, one answer as JSON, for the program ("vcol history"), the task "history" and all packages
 * do       options besides path                             answer
 *   state                                                   {"on": false, "exists": false}, or {"on", "exists", ..} with what vhs_state says
 *   on     [most]                                           the state
 *   off                                                     the state
 *   list   [table kind who from to skip limit without_cleanup]  {"entries": [{"idx","at","before","after","ops":[..],"who","host","how","version","changes":[{"ops","database","table","part","rows","columns","version",
 *                                                           "place","bits","count"}]}], "more": true when older ones follow}: the newest first. from, to: times like 2026-12-28 17:00:00, UTC. limit: 100, at most 1000. count: rows that
 *                                                           this piece touched. without_cleanup: not what only moved in the file */
int vcol_history(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* what is new in the file becomes an entry. ops: said beside what is seen (VHS_BACKUP), else 0 */
int vhs_note(const char *path, uint32_t ops, char *err, size_t errlen);
#endif
