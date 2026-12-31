/* parts.h: more tasks for all languages, as in connect.h: state machines, trees and graphs of other programs, what is known about a table, add-ons. Part of vcol.c */
#ifndef VCOL_CONNECT_PARTS_H
#define VCOL_CONNECT_PARTS_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* A STATE MACHINE in a cell (utils/statemachine/statemachine.h): what its definition says. Nothing is run; functions are names.
 *   next    path column row [version] [state] [event | value | waited_ms] [previous to]      state: without it the start
 *           {"state","end","fits":[{"guard","state","previous","exit","action","enter","stay"}],"else":"ignore" | "error" | "fault"}: every transition that fits, in the order of trying; the first one
 *           whose guard says yes is the one. else: what the machine does when there is none
 *   doubts  path column row [version]           {"states":[names that nothing leads to],"transitions":[numbers of those that one before them always comes first]} */
int vcol_machine(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* TREES AND GRAPHS OF OTHER PROGRAMS (utils/graphs/graph.h). format: graphml, node-link, mtx, nested, newick, nexus, dot (only out), pickle, marshal, java, v8, gob, objects (only in; nothing in
 * them is run); without it by the ending of the name. names: {"id","source","target","parent","nodes","edges","children","weight","name","length"}: what these are called there
 *   in      from path [format names directed strict append replace]                {"rows","notes":[..]}
 *   out     path to [format column first count names strict replace]               {"notes":[..]}
 *   of      edges path [nodes names directed strict append replace]                one graph from tables: edges and nodes are files .csv, .jsonl or .vcol
 *   tree    parents path [names strict append replace]                             one tree from a table with the id of each parent */
int vcol_graphs(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* ABOUT A TABLE OR A FILE
 *   schema    path                              {"columns":[{"name","type",..}]}
 *   personal  path                              {"columns":[{"name","personal": "email" | .. | null}]}: a guess from names and some values, no proof that the others are harmless
 *   compare   path with                         how the columns of two tables differ, as w5_schema_diff
 *   check     path [schema: as schema gives it] {"ok","errors","warnings","rows","bad_rows","found":[{"level","what","column","detail"}]}: every checksum, every value, then the columns
 *   advice    path                              {"rows","bytes","segments","small","notes":[..],"advice":"compact" | null}
 *   note      path [database table]             {"note": what was kept there or null,"stale"}: of a database file; beside the rules
 *   set_note  path [database table] note        note null: takes it out
 *   undo      path                              takes the last change of a plain file back, also that of a repair, while its old values are there. {"rescue": a file with what was taken back, or null}
 *   split     path to rows                      {"parts"}: files to-00000.vcol and on
 *   domain    path column name [suffix]         {"rows":[..]}: rows of a column of addresses or e-mail addresses with this domain
 *   phone     path column code                  {"rows":[..]}: numbers with this country code
 *   yaml      path column row                   {"text"}: as it was written, with its comments
 *   keygen    key pub [password]                {"fingerprint"}: a pair for the tasks sign and check_sign. (Pairs for seals: vcol_seal)
 *   crash     [to] / crash_off                  a report into this file, or to stderr, when the program crashes */
int vcol_about(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* MANY FILES at the same time, as many as the computer has room for: check (it ends as it should), verify (every checksum), digest or count: paths, or path with [pattern] for all files of a folder.
 *   {"good","bad","files":[{"path", "sha256" and "bytes" | "rows", "error"}]}, in the order of paths */
int vcol_files(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* ADD-ONS that the user has (utils/addons/addons.h): list, table [name], test [name], off name, remove name, run name operation path [from to width height show], functions [name], try name (SHOP.PRICE) values [texts], look name (what the host of a library found). Taking one in, switching it on and
 * wider conditions want the eyes of a person: only vcol addon does that */
int vcol_addon_do(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
