/* nosql.h: what vcol knows of document and key-value databases: enough to read and write what mongodump, mongoexport and Redis (append-only file) write (SPEC 20.5).
 * and the commands of MongoDB on collections (vcol-commands.md, A5). The code is in nosql.c and mongo.c, which db.c includes. */
#ifndef VCOL_NOSQL_H
#define VCOL_NOSQL_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* one BSON document <-> canonical Extended JSON, which keeps int32, int64, double, dates, ObjectId, Decimal128 .. apart, so the way back gives the same bytes */
int vdb_bson_to_json(const void *bson, uint64_t n, WJBuf *json, char *err, size_t errlen);
int vdb_json_to_bson(const char *json, uint64_t n, WJBuf *bson, char *err, size_t errlen);
/* one command of MongoDB as its drivers send it: {"find":"orders","filter":{..}}, insert, update, aggregate .. "$db" names the database, else the one of vdb_use. Command and reply are
 * Extended JSON; the reply is canonical, ends with a zero byte that n does not count, and is there after an error too ({"ok":0,"errmsg","code"}). All results stand in firstBatch.
 * What is not supported is an error that names it. New are "keepVersion" (true or a label) of the writing commands, "atVersion" of the reading ones, and the commands versions, diffVersions,
 * restoreVersion, dropVersions, createScope, dropScope, scopes, copyDatabase, importDump, exportDatabase */
struct Vdb;
int vdb_mongo(struct Vdb *d, const char *command, uint64_t n, WJBuf *reply, char *err, size_t errlen);
/* ---- Redis. The keys of the numbered database N are the table 'keys' (key, type, expires, value) of database dbN; the first change makes it.
 * VdbRedis: the keys, decoded in memory, for all sessions of this handle; safe for several threads. VdbRedisConn: one session (SELECT, MULTI, WATCH, SUBSCRIBE).
 * sync: VDB_R_EACH: every command that changes something is a commit of its own, and other processes may write to the same keys. The others hold the keys for this handle alone
 * (nobody else can change them meanwhile, reading goes on) and keep changes in memory: ALWAYS until vdb_redis_flush, which vdb_redis calls by itself, so many commands of a server
 * share one commit; EVERYSEC for a second at most, by vdb_redis_tick or the next command; NO until vdb_redis_flush or vdb_redis_close. */
enum { VDB_R_EACH, VDB_R_ALWAYS, VDB_R_EVERYSEC, VDB_R_NO };
typedef struct { int sync; uint64_t max_memory; } VdbRedisOpt;        /* max_memory: for decoded values, 0: 256 MiB. More are read again when they are needed; changes are never thrown away */
typedef struct VdbRedis VdbRedis;
typedef struct VdbRedisConn VdbRedisConn;
int vdb_redis_open(struct Vdb *d, const VdbRedisOpt *o, VdbRedis **out, char *err, size_t errlen);      /* d is used by it alone until it is closed */
int vdb_redis_flush(VdbRedis *s, char *err, size_t errlen);
int vdb_redis_tick(VdbRedis *s, char *err, size_t errlen);            /* some ten times a second: expired keys, changes that are due */
int vdb_redis_close(VdbRedis *s, char *err, size_t errlen);           /* writes first; an error: s is still open */
void vdb_redis_abandon(VdbRedis *s);                                  /* without what is not written */
VdbRedisConn *vdb_redis_connect(VdbRedis *s);
void vdb_redis_leave(VdbRedisConn *c);
/* one command; the answer in the protocol of Redis (RESP2, after HELLO 3 RESP3) is added to reply, errors of commands too. < 0: the file, it is in the answer as well.
 * run: 1 for a command that waits (BLPOP ..): nothing was answered; run it again when something has changed, and with late = 1 when vdb_redis_until (ms, 0: never) has come.
 * vdb_redis waits by itself. */
int vdb_redis_run(VdbRedisConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply, int late, char *err, size_t errlen);
int vdb_redis(VdbRedisConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply, char *err, size_t errlen);
int64_t vdb_redis_until(const VdbRedisConn *c);
int vdb_redis_mail(VdbRedisConn *c, WJBuf *out);                      /* 1: messages of channels that came in */

#ifdef __cplusplus
}
#endif
#endif
