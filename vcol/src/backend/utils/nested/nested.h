/* nested.h: Vcol files that lie in others: in a cell of a column of the type vcol (or of bytes), in an archive, in a file system, in a package; at most NS_LEVELS deep. Format: SPEC-NESTED.
 * They are read in place, through windows on the file around them, and never written there: vcol_change_in takes a value out, has it changed and puts it back as a whole. Nothing in them runs. */
#ifndef VCOL_NESTED_H
#define VCOL_NESTED_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_IN_LEVELS 8
enum { VCOL_IN_UNTRUSTED = 1 };                                        /* the file around and each one on the way are checked as files from somebody else before anything in them is used */
/* "big.vcol::files.data[7]" -> where the first "::" behind the name of a file stands, NULL: this names no place in a file. A file that is really called so counts first */
const char *vcol_in_place(const char *name);
/* *name: a name for what lies at `place` in the file host, for every function of the library that reads, in this process; vcol_close_in(*name) and free it. Steps have "::" between them:
 *   table.column[7]  column[7]  table.column[id=7]   a cell: the first row is 0, or a value of another column
 *   2026/sales.vcol                                  a file of an archive, a file system or a package
 *   orders                                           a table, only at the end: *name is then an address as of vdb_address
 * What is open under the name stays readable when it is closed. An empty place: host itself */
int vcol_open_in(const char *host, const char *place, int flags, char **name, char *err, size_t errlen);
void vcol_close_in(const char *name);
/* host::place names a cell of the type vcol, or a file *.vcol in an archive or a file system; files around it may be several deep. change gets a copy on the disk that is its own and changes it; 0: it is put back,
 * whole. VU_E_CONFLICT: somebody changed the value meanwhile, and nothing was done. What change left beside the file (programs, pages) has no place in a cell: VU_E_ARG */
int vcol_change_in(const char *host, const char *place, int (*change)(void *who, const char *file, char *err, size_t errlen), void *who, char *err, size_t errlen);
/* ask: a JSON object.
 *   {"do":"info","path","place"}     -> {"use","bytes","tables":[{"database","name","rows"}]}; an archive: "files", a package: "files"
 *   {"do":"verify","path","place"}   every byte of it and of all files in it, to the last level -> {"files":n,"wrong":[{"place","why"}]}
 *   {"do":"open","path","place"}     -> {"name"}; {"do":"close","name"}
 * place may be left out; "untrusted":true */
int vcol_nested(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
