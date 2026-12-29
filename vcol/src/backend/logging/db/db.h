/* db.h (logging): records in a database file of Vcol that is there for logs alone, so there is no server, no password and no client library. Table or collection "logs".
 * They are collected and written 256 at a time, or after 2 seconds. When another process has the file for more than 100 ms they are dropped and counted. */
#ifndef VCOL_LOG_DB_H
#define VCOL_LOG_DB_H
#include "../logging.h"
#include "../../db/db.h"
#include "../../db/nosql/nosql.h"
#define VLOG_DB_BATCH 256
#define VLOG_FIELDS_MOST (6 * VCOL_LOG_TEXT + 64)                      /* the fields of a record as JSON */
/* sql.c */
int vlog_sql_make(Vdb *d, char *err, size_t errlen);
int vlog_sql_store(Vdb *d, const vcol_log_record *r, uint32_t n, char *err, size_t errlen);
int vlog_sql_clean(Vdb *d, uint64_t before_us, char *err, size_t errlen);
/* nosql.c */
int vlog_docs_store(Vdb *d, const vcol_log_record *r, uint32_t n, char *err, size_t errlen);
int vlog_docs_clean(Vdb *d, uint64_t before_us, char *err, size_t errlen);
#endif
