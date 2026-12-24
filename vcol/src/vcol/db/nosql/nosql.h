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
#ifdef __cplusplus
}
#endif
#endif
