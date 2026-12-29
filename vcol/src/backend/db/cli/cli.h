/* cli.h: the query program, and all that the program vcol knows of it.
 *
 *     cc -std=gnu11 -O2 main.c cli.c -lvcol -o vcol-query          (Windows: also ../../cmd.rc, and -lshell32)
 *
 *     vcol-query shop.vcol "SELECT * FROM orders"        SQL, or a command for documents
 *     vcol-query key shop.vcol GET name                  keys and values
 *     vcol-query shop.vcol                               line by line
 *
 * It reads what people type, hands it to vdb_exec, vdb_doc or vdb_key of the library and prints the answer. What a command means only the library knows. It works on
 * .vcol database files and connects to nothing.
 *
 *   cli.c     its commands, their options, help, vq_main        view.c    the rows of a view, for vcol cat, head, tail and cut
 *   query.c   query sql doc key                                 shell.c   shell: the same, line by line
 *   text.c    what is typed for documents and keys, and the answers as text
 *   main.c    main of vcol-query. The program vcol links cli.c alone
 *
 * Options, messages and tables of rows come from cmd/base.h: args.c, term.c, print.c, file.c. */
#ifndef VCOL_QUERY_CLI_H
#define VCOL_QUERY_CLI_H
#include "../../cmd/base.h"

int vq_main(int argc, char **argv);                                                /* the whole program -> how it ends, CX_ */
void vq_join(CState *state);                                                       /* before all others, by a program that links this one: messages, --output and Ctrl+C are the same for both */
const CCmd *vq_commands(uint32_t *n);                                              /* query sql doc key shell */
char *vq_view(const CArgs *a, const char *file, char **db);                        /* the name when -t means a view (free it, and *db), else NULL */
int vq_view_rows(const CArgs *a, const char *file, const char *db, const char *name, const CNames *cols, const CWhere *w, uint64_t skip, uint64_t most, int tail, uint64_t *found);      /* tail: the last ones */
#endif
