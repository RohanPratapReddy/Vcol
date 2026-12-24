/* audit.h: who did what, in a file of its own, one JSON object in a line. It has nothing to do with the levels, the queue or the outputs of the log. vcol_audit_log returns
 * when the event is on the disk, and returns an error when it is not: the program decides whether it goes on then.
 *
 * Every line holds the hash of the line before it, so a change in the middle is found. That does not show that the last lines were cut off, or that somebody wrote the whole
 * chain again. With a key there are signed marks for that: every 100 events; when the last one is 60 seconds old, together with the next event (no thread waits here: call
 * vcol_audit_mark when the program is idle); and on closing. Keep marks on another machine: whoever can write the file can cut it back to an older mark.
 *
 * One process writes at a time (<path>.lock). A last line that a crash cut in two is moved to <path>.torn, and that is an event. Nothing ever deletes these files.
 * After a failed fsync the file takes no more events until it is opened again. Handles may be used by several threads, but not by the child of a fork.
 *
 * Two ways to use it: files of the program (vcol_audit_open, vcol_audit_log ..), or the one trail of the process (vcol_audit_start, or the variable VCOL_AUDIT), to which
 * the library writes by itself what a program did with it. */
#ifndef VCOL_LOG_AUDIT_H
#define VCOL_LOG_AUDIT_H
#include "../logging.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct vcol_audit vcol_audit;
enum { VCOL_AUDIT_OK, VCOL_AUDIT_DENIED, VCOL_AUDIT_ERROR };

/* key: a private Ed25519 key as w5_keygen writes it, NULL: no marks. A file whose chain is broken is refused with VU_E_CORRUPT; VU_E_BUSY: another process has it */
int vcol_audit_open(const char *path, const char *key, const char *password, vcol_audit **out, char *err, size_t errlen);
int vcol_audit_log(vcol_audit *a, const char *actor, const char *action, const char *resource, int outcome, const vcol_kv *meta, uint32_t n, char *err, size_t errlen);
int vcol_audit_mark(vcol_audit *a, WJBuf *out /* the newest mark, or NULL */, char *err, size_t errlen);        /* signs now if there are events behind the last mark */
int vcol_audit_close(vcol_audit *a, char *err, size_t errlen);         /* a is gone, whatever it returns */

typedef struct {
    uint64_t events;                            /* whole up to this one */
    uint64_t bad_line; char why[120];           /* the first line that is wrong, 0: none */
    uint64_t marks, unknown_marks;              /* signed by one of the keys; by another key */
    uint64_t marked;                            /* the last event that a mark proves. Those behind it are possible, not proven */
    uint64_t torn_bytes;                        /* of a last line without an end */
    char file_id[33];
} vcol_audit_report;
/* keys: files with public keys. 0: good, VU_E_CORRUPT: see bad_line. It is up to the caller to compare `marked` with a mark that was kept elsewhere */
int vcol_audit_verify(const char *path, const char *const *keys, uint32_t nkeys, vcol_audit_report *out, char *err, size_t errlen);

/* ---- the trail of the process. One event for each call of the program that changed data or rules, signed, encrypted, decrypted or exported; also for one that failed.
 * It has the action ("table.append", "db.commit"), the path as the program gave it, the number of rows, the way ("through": writer, sql ..) and the class of an error: never
 * values, commands or keys. Changes in an open transaction are written down at its commit, those of a held Redis when they are flushed. A command
 * of SQL, MongoDB or Redis that fails before its commit has changed nothing and has no event. It does not need the log to run.
 * What is not seen: reading, keys that are made, and what other programs do with the file.
 *
 * The event is written after the call and fsync'd before the call returns. If that fails the call keeps its result, because the change has happened. The event is counted as
 * missed, stderr and the log are told, and "audit.missed" stands before the next event that can be written. A program that must not go on without an audit looks at
 * vcol_audit_running.
 * VCOL_AUDIT=<file> starts it at the first call of the library, with VCOL_AUDIT_KEY (a key without a password) and VCOL_AUDIT_ACTOR. A file that cannot be opened is told on
 * stderr, and every event is then missed. After a fork the child has no trail until it calls vcol_audit_start with another file; its changes are missed until then. */
int vcol_audit_start(const char *path, const char *key, const char *password, const char *actor /* NULL: the user of the system */, char *err, size_t errlen);      /* VU_E_EXISTS: it runs */
int vcol_audit_stop(char *err, size_t errlen);                         /* signs and closes; does nothing when it does not run. VU_E_IO: events are missing */
int vcol_audit_event(const char *actor /* NULL: as for the events of the library */, const char *action, const char *resource, int outcome, const vcol_kv *meta, uint32_t n, char *err, size_t errlen);
int vcol_audit_sign(WJBuf *out /* or NULL */, char *err, size_t errlen);      /* vcol_audit_mark of the trail */
int vcol_audit_actor(const char *actor);                               /* for what this thread does from now on; NULL: the one of vcol_audit_start again */
int vcol_audit_running(uint64_t *events, uint64_t *missed);            /* 0: no, 1: yes, 2: yes, but events are missed because there is no file. The counts may be NULL */
#ifdef __cplusplus
}
#endif
#endif
