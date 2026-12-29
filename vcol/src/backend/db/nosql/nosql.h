/* nosql.h: what vcol knows of documents and keys: its own commands on them (doc.c, keys.c), and for conversions what mongodump,
 * mongoexport and the append-only file of Redis hold (nosql.c, SPEC 20.5). db.c includes all three. */
#ifndef VCOL_NOSQL_H
#define VCOL_NOSQL_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* one BSON document <-> canonical Extended JSON, which keeps int32, int64, double, dates, ObjectId, Decimal128 .. apart, so the way back gives the same bytes */
int vdb_bson_to_json(const void *bson, uint64_t n, WJBuf *json, char *err, size_t errlen);
int vdb_json_to_bson(const char *json, uint64_t n, WJBuf *bson, char *err, size_t errlen);
/* one document command: {"find":"orders","filter":{..}}, insert, update, aggregate .. "$db" names the database, else the one of vdb_use. Command and reply are
 * Extended JSON; the reply is canonical, ends with a zero byte that n does not count, and is there after an error too ({"ok":0,"errmsg","code"}). All results stand in firstBatch.
 * What is not supported is an error that names it. There are "keepVersion" (true or a label) of the writing commands, "atVersion" of the reading ones, and the commands versions, diffVersions,
 * restoreVersion, dropVersions, createScope, dropScope, scopes, copyDatabase, importDump, exportDatabase */
struct Vdb;
int vdb_doc(struct Vdb *d, const char *command, uint64_t n, WJBuf *reply, char *err, size_t errlen);
/* ---- keys. Those of the numbered database N are the table 'keys' (key, type, expires, value) of database dbN; the first change makes it.
 * VdbKeys: the keys, decoded in memory, for all sessions of this handle; safe for several threads. VdbKeyConn: one session (SELECT, MULTI, WATCH, SUBSCRIBE).
 * sync: VDB_R_EACH: every command that changes something is a commit of its own, and other processes may write to the same keys. The others hold the keys for this handle alone
 * (nobody else can change them meanwhile, reading goes on) and keep changes in memory: ALWAYS until vdb_key_flush, which vdb_key calls by itself, so many commands of a server
 * share one commit; EVERYSEC for a second at most, by vdb_key_tick or the next command; NO until vdb_key_flush or vdb_key_close. */
enum { VDB_R_EACH, VDB_R_ALWAYS, VDB_R_EVERYSEC, VDB_R_NO };
typedef struct { int sync; uint64_t max_memory; } VdbKeyOpt;        /* max_memory: for decoded values, 0: 256 MiB. More are read again when they are needed; changes are never thrown away */
typedef struct VdbKeys VdbKeys;
typedef struct VdbKeyConn VdbKeyConn;
int vdb_key_open(struct Vdb *d, const VdbKeyOpt *o, VdbKeys **out, char *err, size_t errlen);      /* d is used by it alone until it is closed */
int vdb_key_flush(VdbKeys *s, char *err, size_t errlen);
int vdb_key_tick(VdbKeys *s, char *err, size_t errlen);            /* some ten times a second: expired keys, changes that are due */
int vdb_key_close(VdbKeys *s, char *err, size_t errlen);           /* writes first; an error: s is still open */
void vdb_key_abandon(VdbKeys *s);                                  /* without what is not written */
VdbKeyConn *vdb_key_connect(VdbKeys *s);
/* a command for keys that came as a task from another node of a cluster: {"command":[base64..],"how":"here"|"move","late","proto"} -> {"reply":base64[,"wait":ms]}. d: opened for whoever asks */
int vdb_key_task(Vdb *d, const char *task, uint64_t n, WJBuf *out, char *err, size_t errlen);
void vdb_key_leave(VdbKeyConn *c);
/* one command; the answer in the protocol RESP2 (after HELLO 3: RESP3) is added to reply, errors of commands too. < 0: the file, it is in the answer as well.
 * run: 1 for a command that waits (BLPOP ..): nothing was answered; run it again when something has changed, and with late = 1 when vdb_key_until (ms, 0: never) has come.
 * vdb_key waits by itself. */
int vdb_key_run(VdbKeyConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply, int late, char *err, size_t errlen);
int vdb_key(VdbKeyConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply, char *err, size_t errlen);
int64_t vdb_key_until(const VdbKeyConn *c);
int vdb_key_mail(VdbKeyConn *c, WJBuf *out);                      /* 1: messages of channels that came in */

#ifdef __cplusplus
}
#endif
#endif
