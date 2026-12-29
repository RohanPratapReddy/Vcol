/* db/tables.h: the tables of one plain file: one command as JSON, one answer as JSON, for the program ("vcol tables", "vcol pack", "vcol unpack"), the task "tables" and all packages.
 * Such a file holds data and nothing else: no rules, no keys, no transactions over several tables. Who needs these takes a database file (db.h).
 *
 * do             options                               answer
 *   list          path                                  {"tables": [{"name", "id", "rows"}, ..], "named": false for a file with one table that has no name inside}
 *   add           path table, rows or from [..]         {"rows"}. A file that is not there is made. One with a single table gets a list; that table is called like the file then
 *   drop          path table                            {}. The last one stays
 *   rename        path table to                         {}
 *   pack          path files [append replace level]     {"tables": [{"name", "rows"}, ..]}: tables of other files into one file, all of them or none
 *   unpack        path to [tables replace]              {"tables": [{"name", "file", "rows"}, ..]}: a file for each table, in the folder to (made when it is not there)
 *
 * rows: [{..}, ..]. from: a file with CSV, JSON lines (.jsonl), Excel (sheet) or .vcol (from_table, from_database).
 * files: each one a path, or {"path" [name] [table database]}. A plain file gives all its tables, or the one that table names, a database file those of database ("main").
 *   name: how the table is called, when it is one; else it has the name it has there, or that of its file.
 * append: the file exists and gets more tables. A name of a table that no system of files takes gets _ for what does not fit.
 * Rows of a table are read and changed like those of a file, with the address vdb_address(path, "main", name), or w5set_open_table */
#ifndef VCOL_TABLES_H
#define VCOL_TABLES_H
#include "../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* out: JSON behind what is in it. 0 or a VU_E_ code with a message */
int vcol_tables(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
