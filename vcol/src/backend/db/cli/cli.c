/* cli.c: the query program: its commands, their options, help. The one file to compile, see cli.h */
#include "cli.h"
#include "../../utils/blocks/blocks.h"
#include "../../utils/settings/settings.h"
#include "../../utils/addons/addons.h"
#include "../../utils/cleanup/cleanup.h"
#include "../../workers/workers.h"
#include "../../logging/logging.h"
#include "../../logging/audit/audit.h"
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"                     /* the shared files hold more than this program needs */
#endif
#define C_QUERY_ALONE                                                  /* args.c: without the options that only the program vcol carries out */
#include "../../cmd/args.c"
#include "../../cmd/term.c"
#include "../../cmd/print.c"
#include "../../cmd/file.c"
#include "text.c"
#include "query.c"
#include "view.c"
#include "shell.c"

#define O_END {0, NULL, 0, NULL, NULL}
#define O_DAYS {0, "keep-days", CO_NUM, "N", "what the commands delete or replace can be got back for N days (vcol log, vcol restore)"}
#define O_STEPS {0, "from", CO_NUM, "N", "begin with command number N of the text"}, {0, "for-good", CO_NUM, "N", "with --keep-days: command number N keeps nothing"}
#define O_LANGUAGE {0, "db", CO_TEXT, "NAME", "the database to begin with"}, {0, "keep-going", CO_FLAG, NULL, "go on with the next command behind an error"}, {0, "time", CO_FLAG, NULL, "how long each command took"}, \
    {0, "read-only", CO_FLAG, NULL, "nothing can be changed"}, {0, "user", CO_TEXT, "NAME", "log in as NAME (SET RIGHTS passwords); the password is asked for"}, {0, "password-file", CO_TEXT, "FILE", "or read from FILE"}, {0, "memory", CO_NUM, "SIZE", "what a command may take, like 1G (256M)"}
#define O_FROM_FILE {'f', "file", CO_TEXT, "FILE", "the commands are in FILE, - is standard input"}, {0, "tx", CO_FLAG, NULL, "all of the commands, or none of them"}
#define O_PARAM {'p', "param", CO_TEXT, "VALUE", "a value for $1 or ?; again for the next one. text:42 is a text, null: is null"}
#define O_DOCS {0, "types", CO_FLAG, NULL, "documents with the types of their numbers"}, {0, "pretty", CO_FLAG, NULL, "documents over several lines"}
static const COpt vo_query[] = {O_FROM_FILE, O_PARAM, O_DOCS, O_DAYS, O_STEPS, O_LANGUAGE, O_END}, vo_sql[] = {O_FROM_FILE, O_PARAM, O_DAYS, O_STEPS, O_LANGUAGE, O_END}, vo_doc[] = {O_FROM_FILE, O_DOCS, O_DAYS, O_STEPS, O_LANGUAGE, O_END},
    vo_key[] = {{'f', "file", CO_TEXT, "FILE", "the commands are in FILE, one in a line"}, {'x', "stdin", CO_FLAG, NULL, "the last argument comes from standard input"}, O_CHANGE, O_STEPS, O_LANGUAGE, O_END},
    vo_shell[] = {{0, "doc", CO_FLAG, NULL, "begin with documents"}, {0, "key", CO_FLAG, NULL, "begin with keys"}, O_PARAM, O_DOCS, O_LANGUAGE, {0, "history", CO_TEXT, "FILE", "keep what is typed in FILE"}, O_END};
static const COpt vo_programs[] = {{0, "text", CO_FLAG, NULL, "with their texts"}, {0, "changes", CO_FLAG, NULL, "only what is new, changed or gone since they were approved here"}, {0, "approve", CO_FLAG, NULL, "show them, ask, and let them run on this computer"}, O_END};
#define O_NAME {0, "name", CO_TEXT, "NAME", "which text of the file (main)"}
#define O_ROWS {0, "rows", CO_NUM, "N", "how many rows of each answer are shown (1000)"}
static const COpt vo_write[] = {{'f', "file", CO_TEXT, "FILE", "the commands are in FILE, - is standard input"}, {0, "add", CO_FLAG, NULL, "behind what is there, not in its place"}, {0, "run", CO_FLAG, NULL, "and run it"}, O_NAME, O_ROWS, O_END},
    vo_run[] = {O_NAME, O_ROWS, {0, "again", CO_NUM, "N", "only command number N, which was done before, once more"}, O_END}, vo_text[] = {{0, "state", CO_FLAG, NULL, "each command: done, waiting, or always (it only looks and runs every time)"}, {0, "list", CO_FLAG, NULL, "the names of the texts, and how much of them is done"}, {0, "clear", CO_FLAG, NULL, "takes the done commands out"}, {0, "drop", CO_FLAG, NULL, "takes the whole text out"}, O_NAME, O_END};
static const COpt vo_blocks[] = {{'f', "file", CO_TEXT, "FILE", "the command is in FILE, - is standard input"}, O_END};
static const CCmd vq_cmds[] = {
    {"query", "Query", "FILE [COMMAND]", "SQL or a document command, whichever it is", "\1 query shop.vcol \"SELECT * FROM orders\"\n\1 query shop.vcol \"db.orders.find({price: {$gt: 10}})\"\nCommands work on .vcol database files only.", vo_query, 1, UINT32_MAX, CF_CHANGES, c_query},
    {"sql", "Query", "FILE [COMMAND]", "SQL", "\1 sql shop.vcol \"SELECT * FROM orders WHERE id = $1\" -p 7\n\1 sql shop.vcol --tx -f changes.sql", vo_sql, 1, UINT32_MAX, CF_CHANGES, c_sql},
    {"doc", "Query", "FILE [COMMAND]", "commands for documents", "\1 doc shop.vcol \"db.orders.find({price: {$gt: 10}}).sort({price: -1}).limit(5)\"\n\1 doc shop.vcol \"{count: 'orders'}\"", vo_doc, 1, UINT32_MAX, CF_CHANGES, c_doc},
    {"key", "Query", "FILE [COMMAND ARGUMENT...]", "commands for keys and values", "\1 key shop.vcol SET name Ann\n\1 key shop.vcol GET name\n\1 key shop.vcol \"SET name 'Ann B.'\" --keep\nOptions stand before the command, or behind one that is a single argument.", vo_key, 1, UINT32_MAX, CF_RAW | CF_CHANGES, c_key},
    {"programs", "Query", "FILE", "the triggers, functions, procedures and scripts of a file", "\1 programs shop.vcol --text\n\1 programs shop.vcol --changes\n\1 programs shop.vcol --approve\nPrograms that came with a file from elsewhere run only after this", vo_programs, 1, 1, 0, c_programs},
    {"write", "Query", "FILE [COMMANDS]", "commands into the .qvcol file itself, to be run later", "\1 write shop.qvcol \"CREATE TABLE t (a int); INSERT INTO t VALUES (1)\"\n\1 write shop.qvcol -f setup.sql --run\nSQL, document, key and cluster commands in one text. Without a shop.vcol beside it one is made.", vo_write, 1, 2, CF_CHANGES, c_write},
    {"run", "Query", "FILE", "runs what is written in the .qvcol file", "\1 run shop.qvcol\nRows, documents and keys go into shop.vcol; triggers, procedures, rights and sheets stay in shop.qvcol as objects. What was carried out stays in the text, marked as done, and is not run again;\ncommands that only look run every time. At a mistake it ends there, and the rest can be put right and run again. A done command that is changed counts as a new one.\n\1 run shop.qvcol --again 3", vo_run, 1, 1, CF_CHANGES, c_run},
    {"text", "Query", "FILE", "the commands that are written in the .qvcol file", "\1 text shop.qvcol\n\1 text shop.qvcol --state\n\1 text shop.qvcol --clear", vo_text, 1, 1, CF_CHANGES, c_text},
    {"blocks", "Query", "[FILE] [COMMAND]", "formulas, filters, lookups, pivots, charts and goals, as in a spreadsheet",
     "\1 blocks\n\1 blocks sales.vcol '{\"do\": \"run\", \"steps\": [{\"do\": \"formula\", \"name\": \"Tax\", \"formula\": \"=ROUND([Amount]*0.2, 2)\"}]}'\n\1 blocks sales.vcol -f chart.json\nWithout a file: all functions. The answer is JSON. {\"do\": \"catalog\"} names all steps, conditions and charts.", vo_blocks, 0, 2, 0, c_blocks},
    {"shell", "Query", "FILE", "all of these, line by line", NULL, vo_shell, 1, 1, 0, c_shell},
};
#define VQ_N (sizeof vq_cmds / sizeof *vq_cmds)
const CCmd *vq_commands(uint32_t *n) { *n = VQ_N; return vq_cmds; }
void vq_join(CState *state) { c_st = state; }

/* ================================================================ the program alone */

static const CCmd *vq_cmd(const char *name) { for (size_t k = 0; k < VQ_N; k++) if (!strcmp(vq_cmds[k].name, name)) return &vq_cmds[k]; return NULL; }
static int vq_help(const char *of) {
    const CCmd *c = of ? vq_cmd(of) : NULL;
    if (c) return c_help_of(c);
    if (of) return c_usage("there is no command '%s'", of);
    puts("vcol-query [COMMAND] [OPTIONS] FILE ...    commands for .vcol database files\n");
    for (size_t k = 0; k < VQ_N; k++) printf("  %-12s%s\n", vq_cmds[k].name, vq_cmds[k].what);
    puts("\nWithout COMMAND: query, or shell when there is nothing but FILE. vcol-query help COMMAND says more\n"
         "Ends with 0: done, 2: wrong use, 3: failed, 4: not there, 5: busy, try again, 6: damaged, 7: not allowed, 8: the data does not fit");
    return CX_OK;
}
static int vq_run(const CCmd *c, int argc, char **argv) {
    CArgs a;
    CDest d;
    c_name = c->name;
    char no[1400] = ""; int ask = 0; const char *const w[1] = {c->name};
    int rc = c_parse(&a, c, argc, argv);
    if (!rc && !c_has(&a, "help") && (rc = vcol_settings_start(no, sizeof no))) rc = c_say(VU_E_PERM, "%s. Until that is repaired nobody knows what is switched off (vcol settings)", no);
    else if (!rc && !c_has(&a, "help") && (rc = vcol_commands_start(no, sizeof no))) rc = c_say(VU_E_PERM, "%s. Until that is repaired nobody knows what is frozen (vcol commands)", no);
    else if (!rc && !c_has(&a, "help") && (rc = vcol_command_may(VCMD_VCOL, 1, w, &ask, no, sizeof no))) rc = c_say(rc, "%s", no);
    if (!rc && c_has(&a, "help")) rc = c_help_of(c);
    else if (!rc && !(rc = c_dest_open(&a, &d))) {
        rc = ask && !c_sure_own("vcol %s", c->name) ? CX_NONE : c->run(&a);
        for (uint32_t k = 0; !rc && k < a.nv; k++) if (!a.v[k].seen) c_note("--%s did nothing here", a.v[k].o->name);
        rc = c_dest_close(&d, rc);
    }
    free(a.v); free((void *)a.pos);
    return rc;
}
int vq_main(int argc, char **argv) {
    char err[256] = "";
    int rc;
    c_own.program = "vcol-query";
    c_start(&argc, &argv);
    const char *w = argc > 1 ? argv[1] : "";
    const CCmd *c = vq_cmd(w);
    if (argc < 2) { vq_help(NULL); rc = CX_USAGE; }
    else if (!strcmp(w, "help") || !strcmp(w, "--help") || !strcmp(w, "-h")) rc = vq_help(argc > 2 ? argv[2] : NULL);
    else if (!strcmp(w, "--version") || !strcmp(w, "-V")) { printf("vcol-query %s\n", w5_version()); rc = CX_OK; }
    else if (c) rc = vq_run(c, argc - 2, argv + 2);
    else rc = vq_run(vq_cmd(argc == 2 && *w != '-' && c_tty(stdin) ? "shell" : "query"), argc - 1, argv + 1);
    wk_end();                                                        /* tasks that go on */
    cln_end();                                                       /* old values leave the files that were changed */
    if (fflush(stdout) || ferror(stdout)) { if (errno != EPIPE) fprintf(stderr, "vcol-query: the output cannot be written: %s\n", strerror(errno)); if (rc <= CX_NONE) rc = CX_FAIL; }
    if (vcol_audit_stop(err, sizeof err)) { fprintf(stderr, "vcol-query: the audit trail: %s\n", err); if (rc <= CX_NONE) rc = CX_FAIL; }
    vcol_log_shutdown();
    return rc;
}
