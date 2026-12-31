/* utils/partitions/sets.h: tables cut into many files, for programs and frontends: one command as JSON, one answer as JSON. The same is the task "partitions" of the workers,
 * partitions(..) of the packages, and "vcol partitions" in the terminal. In C with columns and arrays as they are: partitions.h.
 *
 * A set is a lookup file NAME.ptn.lku and the files beside it that it names. A table of it is cut by rows, by columns, or both; every file is a whole .vcol file that anything
 * can read. A read opens only the files that hold what is wanted. Every row has an id that never changes and is never given again; its number is what a person counts.
 *
 *   {"do": .., "path": "sales.ptn.lku", ..}
 *   list                                                 {"set","state","limit_rows","limit_bytes","ecc","tables":[{"name","id","rows","next_id","split","columns":[{"name","type","set"}],
 *                                                        "files":[{"file","set","rows","first_id"[,"inside"]}]}],"files":[{"file","state","name","bytes"}],"warnings":[..]}
 *                                                        state of a file: good, rotating, missing, ahead, conflict, copy. inside: the file holds several tables, and this is the number of
 *                                                        this one there
 *   create         [limit_rows limit_bytes ecc]          an empty set. The limits: when an append begins a new file. ecc: 0, 20, 50 (as it is), 80 percent for the lookup file
 *   write          table, and rows or from [split column_sets database level safe]      a new table; makes the set when it is not there. {"rows","id"}
 *   pack           files [level safe limit_rows limit_bytes ecc]      all tables of other files as tables of the set, together in ONE new file: many small tables without as many files. All of them or
 *                                                        none; makes the set when it is not there. files: each one a path, or {"path" [name] [table database]}, as in pack of db/tables.h.
 *                                                        {"tables":[{"name","id","rows"}]}. Afterwards they are tables like all others: append, update, delete ..
 *   append         table, and rows or from               all columns by name. {"rows","first_id"}
 *   update         table start, and rows or from         new values for the row ids start, start + 1, ..; only the columns that are given. {"rows"}
 *   delete         table, and ids or start and count     {"rows"}: how many were there
 *   read           table [columns, ids or start and count (1000)]      {"rows": of the table, "ids":[..], "data":[{..}]}. ids: in this order, without those that are deleted
 *                  [where match sort]                    only rows that fit, in the order of columns; start and count then count those rows, and "found" says how many there are
 *   export         table to [columns replace level]      all rows as one plain file, with their exact types. {"rows"}
 *   where          table, and ids or start and count [columns]      {"cells":[{"id","column","file","row"}]}: which file has them, without reading them; null: the row is deleted
 *   limits         limit_rows, limit_bytes               for what is appended from now on; 0: none
 *   clean                                                what a crash left behind; deleted values out of files that are open elsewhere
 *   rotate         [file]                                new keys for the header of one file, or of all
 *   rebuild        [folders limit_rows limit_bytes ecc]  the lookup file again, from the files, when it is lost
 *
 * rows: [{..}, ..]. from: a file with CSV, JSON lines (.jsonl), Excel (sheet) or .vcol; from_table (from_database): a table of a database file. start and count: numbers of rows,
 *   but for update, where start is an id.
 * split: {"by": "rows", "rows": in each file, or "files": how many} | {"by": "sizes", "sizes": [..]} | {"by": "shuffle", "files", "seed"} |
 *   {"by": "value", "column" [unit: year, month, day] [most: 1000]}: a file for each value | {"by": "hash", "column", "files"}. Without: the limits of the set, else one file.
 *   Rows that come later go to the end, whatever the split was.
 * where: [{"column", "op", "value"[, "to"]}]: op is = != < <= > >= ^= (begins with) between null not-null, value a text or a number; match: "all" (as it is) or "any" of them.
 * sort: "name, price desc": the columns that decide; nulls last, with desc first.
 * column_sets: [["id", "name"], ["photo"]]: these columns together in files of their own; the others in one more. database: the files are database files.
 * folders: how deep files that were moved are looked for (0: only beside the lookup file) */
#ifndef VCOL_SETS_H
#define VCOL_SETS_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* out: JSON behind what is in it. 0 or a VU_E_ code with a message */
int vcol_partitions(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
