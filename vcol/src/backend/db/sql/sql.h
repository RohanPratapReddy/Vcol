/* sql.h: what vcol knows of SQL: enough to read and write dumps of PostgreSQL, MySQL / MariaDB and SQLite, and to turn simple conditions into the tests of a vcol.db block and
 * back (SPEC 20.5). No statement of a dump is ever run. The code is in sql.c; the commands (in work) are in query.c. db.c includes both. */
#ifndef VCOL_SQL_H
#define VCOL_SQL_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* a condition as in CHECK (...) -> a test as JSON: price >= 0 AND state IN ('new', 'done'). kind: VDB_POSTGRES, VDB_MYSQL or VDB_SQLITE, for quotes and escapes.
 * VU_E_UNSUPPORTED: more than a test can say (arithmetic, functions other than length) */
#define SQ_VCOL 100                              /* the SQL of Vcol itself, beside the VDB_ kinds of dumps; for the tokenizer only */
int vdb_sql_to_test(const char *sql, int kind, WJBuf *json, char *err, size_t errlen);
int vdb_test_to_sql(const char *json, int kind, WJBuf *sql, char *err, size_t errlen);
/* can this one reading command (SELECT, VALUES, WITH) be read? params: how many parameters it has. vdb_query (db.h) runs it */
int vdb_sql_check(const char *sql, uint32_t *params, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
