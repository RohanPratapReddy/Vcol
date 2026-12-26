/* cmd.c: the program vcol: the list of its commands, help, completion, main. The one file to compile, see cmd.h */
#include "cmd.h"
#include "args.c"
#include "term.c"
#include "print.c"
#include "open.c"
#include "look.c"
#include "archive.c"
#include "change.c"
#include "convert.c"
#include "doc.c"
#include "query.c"
#include "shell.c"
#include "more.c"
#include "dbs.c"
#include "history.c"
#include "live.c"
#include "safety.c"
#include "work.c"

#define C_VERSION "0.0.0"
#define O_END {0, NULL, 0, NULL, NULL}
#define O_LIMIT(c) {c, "rows", CO_NUM, "N", "at most N rows"}
#define O_FORCE {0, "force", CO_FLAG, NULL, "replace the file when it exists"}
#define O_PICK O_WHERE, {0, "row", CO_TEXT, "0,5,10-19", "these rows; the first one is 0"}, {0, "all", CO_FLAG, NULL, "all rows"}, {0, "dry-run", CO_FLAG, NULL, "only say how many rows it would be"}
#define O_SCOPE {0, "scope", CO_TEXT, "NAME", "only the versions of this scope"}
#define O_DAYS {0, "keep-days", CO_NUM, "N", "what the commands delete or replace can be got back for N days (vcol log, vcol restore)"}
#define O_LANGUAGE {0, "db", CO_TEXT, "NAME", "the database to begin with"}, {0, "keep-going", CO_FLAG, NULL, "go on with the next command behind an error"}, {0, "time", CO_FLAG, NULL, "how long each command took"}, \
    {0, "read-only", CO_FLAG, NULL, "nothing can be changed"}, {0, "memory", CO_NUM, "SIZE", "what a command may take, like 1G (256M)"}
#define O_FROM_FILE {'f', "file", CO_TEXT, "FILE", "the commands are in FILE, - is standard input"}, {0, "tx", CO_FLAG, NULL, "all of the commands, or none of them"}
#define O_STYLE {'s', "style", CO_TEXT, "STYLE", "how the SQL is written: postgres, mysql or sqlite"}, {'p', "param", CO_TEXT, "VALUE", "a value for $1 or ?; again for the next one. text:42 is a text, null: is null"}
#define O_DOCS {0, "types", CO_FLAG, NULL, "documents with the types of their numbers"}, {0, "pretty", CO_FLAG, NULL, "documents over several lines"}

static const COpt co_archive[] = {{0, "depth", CO_NUM, "N", "list: only N folders deep"}, O_LIMIT('m'), {'i', "ignore-case", CO_FLAG, NULL, "grep: a is A (letters of ASCII)"}, {0, "binary", CO_FLAG, NULL, "grep: also in files that are no text"},
        {0, "force", CO_FLAG, NULL, "unpack: replace what is there already"}, {0, "flat", CO_FLAG, NULL, "unpack: without the folders above each PATH"}, {0, "restore", CO_FLAG, NULL, "unpack: owners and attributes too, when they were kept"},
        {0, "links-out", CO_FLAG, NULL, "unpack: links may lead out of the folder"}, {0, "setuid", CO_FLAG, NULL, "unpack: keep the bits setuid, setgid and sticky"},
        {0, "owners", CO_FLAG, NULL, "pack, put, repack: keep owner and group"}, {0, "xattr", CO_FLAG, NULL, "the same: keep extended attributes"}, {0, "sha256", CO_FLAG, NULL, "the same: a SHA-256 for every file"},
        {0, "keep-packed", CO_FLAG, NULL, "the same: do not open zip, docx, pdf, png, jpeg to pack them better"}, {0, "cores", CO_NUM, "N", "the same: unpacking has to be fast with N cores (8)"},
        {0, "group", CO_NUM, "SIZE", "the same: at most so much together. Smaller: single files are read faster, the file is larger (16M)"},
        {'j', "threads", CO_NUM, "N", "at most N threads (all)"}, {0, "memory", CO_NUM, "SIZE", "at most so much memory, like 2G (a quarter of the RAM)"}, O_END};
static const COpt co_work[] = {{'j', "jobs", CO_NUM, "N", "at most N at once; else as many as this computer has room for now"}, {0, "state", CO_FLAG, NULL, "only how many that is, as JSON"}, O_END};
static const COpt co_cat[] = {O_TABLE, O_COLS, O_WHERE, {'n', "number", CO_FLAG, NULL, "with the number of every row"}, O_LIMIT('m'), {0, "skip", CO_NUM, "N", "not the first N rows"}, O_READ, O_END},
    co_head[] = {O_TABLE, O_COLS, O_WHERE, O_LIMIT('n'), {0, "number", CO_FLAG, NULL, "with the number of every row"}, {0, "skip", CO_NUM, "N", "not the first N rows"}, {0, "sample", CO_FLAG, NULL, "rows from all over the table"},
        {0, "seed", CO_NUM, "N", "another choice of --sample"}, O_READ, O_END},
    co_tail[] = {O_TABLE, O_COLS, O_WHERE, O_LIMIT('n'), {0, "number", CO_FLAG, NULL, "with the number of every row"}, O_READ, O_END},
    co_grep[] = {O_TABLE, O_COLS, O_WHERE, {'i', "ignore-case", CO_FLAG, NULL, "a is A (letters of ASCII)"}, {'v', "invert", CO_FLAG, NULL, "rows in which it is not"}, {'F', "fixed", CO_FLAG, NULL, "the pattern is plain text"},
        {0, "count", CO_FLAG, NULL, "only how many rows"}, {'n', "number", CO_FLAG, NULL, "with the number of every row"}, O_LIMIT('m'), O_READ, O_END},
    co_find[] = {O_TABLE, O_WHERE, O_COLS, O_LIMIT('m'), O_READ, O_END}, co_wc[] = {O_TABLE, O_WHERE, O_READ, O_END},
    co_stat[] = {O_TABLE, {0, "deep", CO_FLAG, NULL, "read the values too: nulls, the smallest and the largest"}, O_END}, co_ls[] = {O_TABLE, {'R', "recursive", CO_FLAG, NULL, "folders inside as well"}, O_END},
    co_code[] = {O_TABLE, {'c', "columns", CO_TEXT, "COLUMN", "its name; else the first one with code"}, {0, "row", CO_TEXT, "N", "only this row; the first one is 0"}, {0, "touches", CO_FLAG, NULL, "what they would reach for: modules, global names, attributes"}, O_READ, O_END},
    co_schema[] = {O_TABLE, {0, "rules", CO_FLAG, NULL, "also the rules of a database file: keys, checks, defaults"}, {0, "personal", CO_FLAG, NULL, "columns that look like personal data; a guess"}, O_END}, co_none[] = {O_END},
    co_diff[] = {O_TABLE, O_LIMIT('n'), {0, "schema", CO_FLAG, NULL, "only the columns"}, {0, "from", CO_NUM, "VERSION", "with one file: what changed since"}, {0, "to", CO_NUM, "VERSION", ".. until (now)"}, O_SCOPE, O_READ, O_END},
#define O_NAMES {0, "names", CO_TEXT, "ROLE=NAME,..", "trees and graphs: other names for id, source, target, parent, nodes, edges, children, weight, name, length"}
#define O_GRAPHS O_NAMES, {0, "nodes", CO_TEXT, "FILE", "--from edges: the table of the nodes"}, {0, "directed", CO_FLAG, NULL, "a graph, when its file does not say it"}, {0, "undirected", CO_FLAG, NULL, "the same: edges without a direction"}
    co_append[] = {O_TABLE, {0, "from", CO_TEXT, "FORMAT", "csv, jsonl or a format of trees and graphs, when the name does not say it"}, O_GRAPHS, {0, "strict", CO_FLAG, NULL, "trees and graphs: stop at what has no place here"}, {'k', "key", CO_TEXT, "COLUMN", "rows with a value that is there already replace the old ones"}, O_CHANGE, O_END},
    co_set[] = {O_TABLE, O_PICK, O_CHANGE, O_END}, co_rm[] = {O_TABLE, O_PICK, O_COLS, {0, "drop", CO_FLAG, NULL, "the whole table of a database file"}, O_CHANGE, O_END},
    co_mv[] = {O_TABLE, {0, "rename-table", CO_FLAG, NULL, "a table, not a column"}, {0, "rename-db", CO_FLAG, NULL, "a database"}, O_END},
#define O_MAKE {0, "optimize", CO_NUM, "N", "0 to 3: a smaller file, for more time"}, {0, "level", CO_NUM, "N", "level of zstd"}, {0, "safe", CO_FLAG, NULL, "a file that --untrusted can check"}, {0, "hashes", CO_FLAG, NULL, "with SHA-256 of its parts (safe files)"}, \
    {0, "mask", CO_TEXT, "COL=HOW,..", "hide values: null, fixed (***), last4, hash"}, {0, "mask-key", CO_TEXT, "FILE", "the secret of hash: the same value and key, the same hash"}, O_FORCE
    co_cp[] = {O_TABLE, O_COLS, O_WHERE, O_READ, O_MAKE, O_END}, co_split[] = {O_TABLE, O_LIMIT('n'), O_END},
    co_import[] = {{'t', "table", CO_TEXT, "[DB.]TABLE", "as this table of a database file"}, {0, "db", CO_TEXT, "NAME", "into this database"}, {0, "from", CO_TEXT, "FORMAT", "csv, jsonl, the dump of postgres, mysql, sqlite, mongo, redis, saved objects: pickle, marshal, java, v8, gob, or trees and graphs: graphml, node-link, mtx, nested, newick, nexus, edges, parents"}, O_GRAPHS,
        {0, "types", CO_TEXT, "COLUMN=TYPE,..", "CSV and JSON lines: i8, f4, text, json, date, decimal:2, tree, graph, machine, ..; else the values decide"},
        {0, "strict", CO_FLAG, NULL, "a dump, trees and graphs: stop at what cannot be taken over"}, {0, "optimize", CO_NUM, "N", "0 to 3: a smaller file, for more time"}, O_END},
    co_export[] = {O_TABLE, O_COLS, O_WHERE, O_LIMIT('n'), {0, "to", CO_TEXT, "FORMAT", "csv, jsonl, vcol, a dump for postgres, mysql, sqlite, mongo, redis, or trees and graphs: graphml, node-link, mtx, nested, newick, nexus, dot, edges, nodes, parents"}, {0, "row", CO_NUM, "N", "trees and graphs: only this row, from 0"}, O_NAMES,
        {0, "strict", CO_FLAG, NULL, "a dump, trees and graphs: stop at what cannot be said there"},
        {0, "escape", CO_FLAG, NULL, "texts that a spreadsheet would run get a ' in front"}, O_READ, O_FORCE, O_END},
    co_init[] = {{0, "db", CO_TEXT, "NAME", "the name of its first database (main)"}, O_END},
    co_db[] = {{0, "db", CO_TEXT, "NAME", "attach: the database of the other file; to-plain: that of the table"}, {0, "as", CO_TEXT, "NAME", "attach: under this name"}, {0, "copy", CO_FLAG, NULL, "detach: it stays here as well"}, O_END},
    co_log[] = {O_TABLE, O_LIMIT('n'), O_END}, co_restore[] = {O_TABLE, O_SCOPE, O_CHANGE, {0, "undo", CO_FLAG, NULL, "take back the last change of a plain file, also one that kept no version, while its old values are still there"}, O_END},
    co_fold[] = {O_TABLE, {0, "if-changes", CO_NUM, "N", "only when it has N changes or more"}, {0, "storage", CO_TEXT, "JSON", "how a table of a database file is stored from now on: {\"layout\":\"chunked\",\"level\":9}"}, O_END},
    co_versions[] = {O_TABLE, O_LIMIT('n'), {0, "drop-before", CO_NUM, "VERSION", "delete the versions below it"}, {0, "pack", CO_FLAG, NULL, "store them smaller"}, {0, "scopes", CO_FLAG, NULL, "their scopes"}, O_END},
#define O_KEY(help) {'k', "key", CO_TEXT, "FILE", help}
#define O_SECRET {0, "secret-file", CO_TEXT, "FILE", "the secret: 32 bytes, or 64 hex digits"}
    co_verify[] = {O_TABLE, {0, "untrusted", CO_FLAG, NULL, "as a file from somebody else"}, {0, "key", CO_TEXT, "FILE", "it must be signed with this public key"}, O_SECRET, O_END},
    co_repair[] = {{0, "fix", CO_FLAG, NULL, "change the file; without it only what is wrong is said"}, {0, "backup", CO_TEXT, "FILE", "a copy before the change"}, {0, "protect", CO_NUM, "PERCENT", "add correction data, 1 to 50 percent"},
        {0, "rescue", CO_FLAG, NULL, "list what unfinished writes left, saved in FILE.rescue-N.vcol.part"}, {0, "add", CO_NUM, "N", "with --rescue: append the rows of number N of that list to FILE"}, O_END},
    co_keygen[] = {{0, "secret", CO_FLAG, NULL, "a secret for seal, not a pair of keys"}, O_PASSWORD, O_END},
#define O_SIGNED {0, "sig", CO_TEXT, "FILE", "the file of the signature (FILE.sig)"}, {0, "inside", CO_FLAG, NULL, "the signature is in the file itself (safe files)"}, {0, "name", CO_TEXT, "NAME", "--inside: the name it is signed for"}, \
    {0, "version", CO_NUM, "N", "--inside: its version, or the lowest one that is good"}
    co_sign[] = {O_KEY("the private key"), O_SIGNED, {0, "time", CO_TEXT, "TIME", "--inside: when"}, {0, "remove", CO_FLAG, NULL, "take the signature inside away"}, O_PASSWORD, O_END}, co_check[] = {O_KEY("the public key"), O_SIGNED, O_END},
    co_seal[] = {O_SECRET, O_FORCE, O_END}, co_audit[] = {O_KEY("a public key; again for more"), O_END},
    co_query[] = {O_FROM_FILE, O_STYLE, O_DOCS, O_DAYS, O_LANGUAGE, O_END}, co_sql[] = {O_FROM_FILE, O_STYLE, O_DAYS, O_LANGUAGE, O_END}, co_doc[] = {O_FROM_FILE, O_DOCS, O_DAYS, O_LANGUAGE, O_END},
    co_key[] = {{'f', "file", CO_TEXT, "FILE", "the commands are in FILE, one in a line"}, {'x', "stdin", CO_FLAG, NULL, "the last argument comes from standard input"}, O_CHANGE, O_LANGUAGE, O_END},
    co_shell[] = {{0, "doc", CO_FLAG, NULL, "begin with documents"}, {0, "key", CO_FLAG, NULL, "begin with keys"}, O_STYLE, O_DOCS, O_LANGUAGE, {0, "history", CO_TEXT, "FILE", "keep what is typed in FILE"}, O_END};
static const COpt co_paste[] = {O_TABLE, {0, "from", CO_TEXT, "FORMAT", "csv or jsonl, when the name does not say it"}, O_CHANGE, O_END}, co_get[] = {O_TABLE, {'c', "columns", CO_TEXT, "COLUMN", "its column"}, {0, "row", CO_TEXT, "N", "its row; the first one is 0"}, O_READ, O_END},
    co_sum[] = {{'c', "check", CO_FLAG, NULL, "the files are lists that this command wrote: are the sums still right?"}, O_END}, co_rules[] = {O_TABLE, {'f', "file", CO_TEXT, "FILE", "the new rules, - is standard input"}, O_END},
    co_note[] = {O_TABLE, {'f', "file", CO_TEXT, "FILE", "the new note, - is standard input"}, {0, "remove", CO_FLAG, NULL, "take the note away"}, O_END},
    co_scope[] = {O_TABLE, O_COLS, O_WHERE, {0, "row", CO_TEXT, "0,5,10-19", "these rows; the first one is 0"}, {0, "drop", CO_FLAG, NULL, "forget the scope"}, O_END},
    co_dataset[] = {{0, "at", CO_NUM, "STATE", "list: an older state"}, {0, "id", CO_TEXT, "NAME", "add: a delivery that counts only once"}, {0, "digest", CO_FLAG, NULL, "add: with the SHA-256 of the files"}, {0, "size", CO_NUM, "BYTES", "compact: up to this size, like 256M"},
        {0, "states", CO_NUM, "N", "vacuum: keep the newest N (1)"}, {0, "older", CO_NUM, "HOURS", "vacuum: only what was replaced that long ago (24)"}, {0, "dry-run", CO_FLAG, NULL, "vacuum: only say what would go"}, O_END},
    co_step[] = {O_TABLE, {'c', "columns", CO_TEXT, "COLUMN", "the column of machines, when there are several"}, {0, "row", CO_TEXT, "N", "its row (0)"}, {0, "event", CO_TEXT, "NAME", "this event came"}, {0, "value", CO_TEXT, "JSON", "this value came"}, {0, "waited", CO_TEXT, "TIME", "so long in this state: 90, 1500ms, 2h"},
        {0, "previous", CO_TEXT, "STATE", "the state before, for transitions that go back"}, {0, "to", CO_TEXT, "STATE", "the state that the event names"}, {0, "doubts", CO_FLAG, NULL, "what looks like a mistake in the machine; ends with 1 if anything does"}, O_READ, O_END},
    co_replica[] = {{0, "force", CO_FLAG, NULL, "promote: also a copy that was shut out because another one took over"}, {0, "seconds", CO_NUM, "N", "wait: at most so long (30)"}, O_END},
    co_version[] = {{0, "all", CO_FLAG, NULL, "also what this build can do"}, O_END};
static int c_help(CArgs *a);
static int c_version(CArgs *a);
static int c_completion(CArgs *a);
#define ANY UINT32_MAX
static const CCmd c_cmds[] = {
    {"ls", "Look", "[FILE|FOLDER]...", "tables of a database, columns of a table, files of a folder", NULL, co_ls, 0, ANY, CF_FILES, c_ls},
    {"cat", "Look", "FILE...", "all rows", "vcol cat shop.vcol -t orders -w \"price >= 10\" --json", co_cat, 1, ANY, CF_FILES, c_cat},
    {"head", "Look", "FILE...", "the first 10 rows", "vcol head -20 shop.vcol -t orders", co_head, 1, ANY, CF_FILES | CF_NUMBER, c_head},
    {"tail", "Look", "FILE...", "the last 10 rows", NULL, co_tail, 1, ANY, CF_FILES | CF_NUMBER, c_tail},
    {"wc", "Look", "FILE...", "how many rows, columns and bytes", NULL, co_wc, 1, ANY, CF_FILES, c_wc},
    {"stat", "Look", "FILE...", "what is known about a file or a table", NULL, co_stat, 1, ANY, CF_FILES, c_stat},
    {"du", "Look", "FILE...", "where the bytes are", NULL, co_none, 1, ANY, CF_FILES, c_du},
    {"file", "Look", "FILE...", "what kind of file it is", NULL, co_none, 1, ANY, CF_FILES, c_file_cmd},
    {"schema", "Look", "FILE", "columns and their types", NULL, co_schema, 1, 1, 0, c_schema},
    {"code", "Look", "FILE [METHOD]", "stored methods, as words that nothing runs", "vcol code classes.vcol\nvcol code classes.vcol Point.move\nvcol code classes.vcol --touches", co_code, 1, 2, 0, c_code},
    {"diff", "Look", "FILE OTHER | FILE --from VERSION", "what is different; ends with 1 if anything is", NULL, co_diff, 1, 2, 0, c_diff},
    {"grep", "Search", "PATTERN FILE...", "rows in which a value fits a pattern", ". [a-z] * + ? ^ $ | \\d \\w \\s. Ends with 1 when there is none.\nvcol grep -i \"^ann\" people.vcol -c name", co_grep, 2, ANY, 0, c_grep},
    {"find", "Search", "FILE... -w CONDITION", "rows that meet a condition, with their numbers", "= != < <= > >= ^= (begins with), between A and B, is null, is not null; joined by and, or by or.\nWhere < and > mean something else: lt le gt ge eq ne.", co_find, 1, ANY, CF_FILES, c_find_cmd},
    {"cut", "Search", "FILE... -c COLUMNS", "some of the columns", NULL, co_cat, 1, ANY, CF_FILES, c_cut},
    {"get", "Search", "FILE -c COLUMN --row N", "one value as it is: a stored file, a long text", "vcol get photos.vcol -c image --row 3 -o photo.jpg", co_get, 1, 1, 0, c_get_cmd},
    {"query", "Query", "FILE [COMMAND]", "SQL or a document command, whichever it is", "vcol query shop.vcol \"SELECT * FROM orders\"\nvcol query shop.vcol \"db.orders.find({price: {$gt: 10}})\"\nCommands work on .vcol database files only.", co_query, 1, ANY, 0, c_query},
    {"sql", "Query", "FILE [COMMAND]", "SQL", "vcol sql shop.vcol \"SELECT * FROM orders WHERE id = $1\" -p 7\nvcol sql shop.vcol --tx -f changes.sql", co_sql, 1, ANY, 0, c_sql},
    {"doc", "Query", "FILE [COMMAND]", "commands for documents", "vcol doc shop.vcol \"db.orders.find({price: {$gt: 10}}).sort({price: -1}).limit(5)\"\nvcol doc shop.vcol \"{count: 'orders'}\"", co_doc, 1, ANY, 0, c_doc},
    {"key", "Query", "FILE [COMMAND ARGUMENT...]", "commands for keys and values", "vcol key shop.vcol SET name Ann\nvcol key shop.vcol GET name\nOptions stand before FILE.", co_key, 1, ANY, CF_RAW, c_key},
    {"step", "Query", "FILE [STATE]", "state machines: what comes next in this state", "vcol step orders.vcol -c machine --row 3 waiting --event paid\nEvery transition that fits, in the order of trying; the first one whose guard says yes is the one.\nNothing is called: guards and actions are names. Without STATE: the start. Without a reason: transitions that need none.", co_step, 1, 2, 0, c_step},
    {"shell", "Query", "FILE", "all of these, line by line", NULL, co_shell, 1, 1, 0, c_shell},
    {"append", "Change", "FILE [SOURCE...]", "add rows from CSV, JSON lines, .vcol or standard input", NULL, co_append, 1, ANY, 0, c_append},
    {"paste", "Change", "FILE SOURCE", "add columns from CSV or JSON lines, row by row", NULL, co_paste, 2, 2, 0, c_paste},
    {"set", "Change", "FILE COLUMN=VALUE...", "change values; COLUMN:=null makes nulls", "vcol set shop.vcol -t orders state=sent -w \"id = 7\"", co_set, 2, ANY, 0, c_set},
    {"rm", "Change", "FILE", "delete rows, columns or a table, never the file", NULL, co_rm, 1, 1, 0, c_rm},
    {"mv", "Change", "FILE OLD NEW", "another name for a column, a table or a database", NULL, co_mv, 3, 3, 0, c_mv},
    {"cp", "Change", "FILE NEW", "copy a file, or some rows and columns of it", NULL, co_cp, 2, 2, 0, c_cp},
    {"merge", "Change", "NEW FILE...", "one file with the rows of several", NULL, co_cp, 2, ANY, CF_FILES, c_merge},
    {"split", "Change", "FILE PREFIX -n ROWS", "several files with N rows each", NULL, co_split, 2, 2, 0, c_split_cmd},
    {"touch", "Change", "FILE...", "the time of a file becomes now", NULL, co_none, 1, ANY, CF_FILES, c_touch},
    {"import", "Convert", "SOURCE FILE", "CSV, JSON lines, a dump, trees or graphs -> .vcol", "Also files with saved objects of other languages: pickle and marshal of Python, serialized objects of Java, V8 and Go (gob). They are\nread as data and nothing in them is ever run. --from pickle, marshal, java, v8 or gob, when the name does not say it.", co_import, 2, 2, 0, c_import},
    {"export", "Convert", "FILE [TARGET]", ".vcol -> CSV, JSON lines, a dump, trees or graphs", "vcol export shop.vcol shop.sql --to postgres", co_export, 1, 2, 0, c_export},
    {"init", "Databases", "FILE", "a new database file, or one out of a plain file", NULL, co_init, 1, 1, 0, c_init},
    {"db", "Databases", "FILE [WHAT ...]", "the databases of a file", "list, create NAME, drop NAME, rename NAME NEW, attach OTHER.vcol, detach NAME NEW.vcol, wal on|off, to-plain TABLE NEW.vcol", co_db, 1, 4, 0, c_db_cmd},
    {"backup", "Databases", "FILE NEW", "a copy while others work with it", NULL, co_none, 2, 2, 0, c_backup},
    {"vacuum", "Databases", "FILE [NEW]", "give free space back", NULL, co_none, 1, 2, 0, c_vacuum},
    {"work", "Databases", "[FILE]", "many tasks at once, each line one as JSON", "A line: {\"op\":\"append\",\"path\":\"sales.vcol\",\"rows\":[{\"id\":7}]}. Without FILE they come from standard input. Every result is a line as soon as it is there.\nChanges of one file are done in the order of the lines. The tasks and their options stand in workers/workport.h.", co_work, 0, 1, 0, c_work},
    {"checkpoint", "Databases", "FILE", "what is in the WAL goes into the file", NULL, co_none, 1, 1, 0, c_checkpoint},
    {"rules", "Databases", "FILE [JSON]", "show or replace the rules of a table: keys, checks, defaults", NULL, co_rules, 1, 2, 0, c_rules},
    {"note", "Databases", "FILE [JSON]", "what is kept beside the file about a table or the database", NULL, co_note, 1, 2, 0, c_note_cmd},
    {"dataset", "Databases", "FOLDER [WHAT ...]", "a folder of files as one table with its states", "list, add FILE..., remove FILE..., compact, vacuum. Files are named from FOLDER on.", co_dataset, 1, ANY, 0, c_dataset},
    {"log", "Versions", "FILE", "the versions that were kept (--keep)", NULL, co_log, 1, 1, 0, c_log},
    {"restore", "Versions", "FILE VERSION | FILE --undo", "back to what it was before a change", NULL, co_restore, 1, 2, 0, c_restore},
    {"fold", "Versions", "FILE", "write changes into the columns, for faster reading", NULL, co_fold, 1, 1, 0, c_fold},
    {"versions", "Versions", "FILE", "list, delete or pack versions", NULL, co_versions, 1, 1, 0, c_versions},
    {"scope", "Versions", "FILE [NAME]", "name some rows and columns, for versions of their own", NULL, co_scope, 1, 2, 0, c_scope},
    {"verify", "Safety", "FILE...", "is every byte as it was written?", NULL, co_verify, 1, ANY, CF_FILES, c_verify},
    {"repair", "Safety", "FILE", "say what is damaged, and mend it with --fix", NULL, co_repair, 1, 1, 0, c_repair},
    {"sum", "Safety", "FILE...", "SHA-256 of files, as sha256sum writes it", NULL, co_sum, 1, ANY, CF_FILES, c_sum},
    {"keygen", "Safety", "NAME", "a pair of keys, NAME.key and NAME.pub", NULL, co_keygen, 1, 1, 0, c_keygen},
    {"sign", "Safety", "FILE -k KEY", "sign a file", NULL, co_sign, 1, 1, 0, c_sign},
    {"check", "Safety", "FILE -k KEY", "is the signature right?", NULL, co_check, 1, 1, 0, c_check},
    {"seal", "Safety", "FILE NEW --secret-file FILE", "encrypt", NULL, co_seal, 2, 2, 0, c_seal},
    {"unseal", "Safety", "FILE NEW --secret-file FILE", "decrypt", NULL, co_seal, 2, 2, 0, c_unseal},
    {"audit", "Safety", "verify FILE", "is an audit trail whole and unchanged?", NULL, co_audit, 2, 2, 0, c_audit},
    {"archive", "Archives", "FILE [WHAT ...]", "a whole folder as one small file, read and changed while it stays packed", "pack FOLDER, unpack FOLDER [PATH...], list [PATH], find PATTERN, grep TEXT [PATH], cat PATH...,\n"
        "put FROM [PATH], rm PATH..., mv OLD NEW, info, test, clean, repack [NEW]\n\n"
        "  vcol archive docs.vcol pack docs                    every file comes back byte for byte; that is proved before the file is there\n"
        "  vcol archive docs.vcol cat notes/plan.md            only what it needs is unpacked\n"
        "  vcol archive docs.vcol find \"**/*.md\"              * stays in one folder, ** does not\n"
        "  vcol archive docs.vcol put plan.md notes/plan.md    adds or replaces; put - PATH reads standard input\n"
        "  vcol archive docs.vcol unpack out notes             the folder out gets notes and all in it\n\n"
        "PATH is a path inside the archive, with / between its parts. What rm and put take away has left the file when the command ends;\n"
        "copies and backups still have it. repack: no other program may have the file open.", co_archive, 1, ANY, 0, c_archive},
    {"replica", "Databases", "FILE [WHAT ...]", "exact copies of a database file that follow it", "status, init NODE, serve SOCKET, follow NODE SOCKET, promote, leave, wait TERM.GENERATION.TRANSACTION\n\n"
        "  vcol replica shop.vcol init one                     once: this file is the one that is written to\n"
        "  vcol replica shop.vcol serve /run/me/shop.sock      sends it to every replica that comes, until Ctrl+C\n"
        "  vcol replica copy.vcol follow two /run/me/shop.sock      makes the copy and keeps it equal; it can be read, not changed\n"
        "  vcol replica copy.vcol promote                      when the first one is lost: this copy takes over\n\n"
        "The socket is one of this machine and of this user. Between two machines ssh carries it, encrypted:\n"
        "  ssh -N -L /run/me/here.sock:/run/me/shop.sock other-machine\n"
        "A change does not wait for the replicas: what the last moment before a loss brought may be missing in a copy.", co_replica, 1, 4, 0, c_replica},
    {"help", "Program", "[COMMAND]", "this list, or one command", NULL, co_none, 0, 1, 0, c_help},
    {"completion", "Program", "bash|zsh|fish|powershell", "a script that lets Tab complete commands", "bash: eval \"$(vcol completion bash)\"   zsh: the same with zsh\nfish: vcol completion fish | source\nPowerShell: vcol completion powershell | Out-String | Invoke-Expression", co_none, 1, 1, 0, c_completion},
    {"version", "Program", "", "the version of this program", NULL, co_version, 0, 0, 0, c_version},
};
#define C_NCMD (sizeof c_cmds / sizeof *c_cmds)
static const CCmd *c_cmd(const char *name) { for (size_t k = 0; k < C_NCMD; k++) if (!strcmp(c_cmds[k].name, name)) return &c_cmds[k]; return NULL; }

/* ================================================================ help */

static int c_unknown(const char *name) {                               /* the nearest name: letters that differ, at most 2 */
    const char *best = NULL;
    size_t least = 3, n = strlen(name);
    for (size_t k = 0; k < C_NCMD && n < 30; k++) {
        size_t m = strlen(c_cmds[k].name), row[32];
        for (size_t j = 0; j <= m; j++) row[j] = j;
        for (size_t i = 1; i <= n; i++) { size_t was = row[0]; row[0] = i; for (size_t j = 1; j <= m; j++) { size_t t = row[j], x = was + (name[i - 1] != c_cmds[k].name[j - 1]); if (row[j - 1] + 1 < x) x = row[j - 1] + 1; if (t + 1 < x) x = t + 1; row[j] = x; was = t; } }
        if (row[m] < least && row[m] < m) { least = row[m]; best = c_cmds[k].name; }
    }
    return best ? c_usage("there is no command '%s'. Is it '%s'?", name, best) : c_usage("there is no command '%s'", name);
}
static void c_help_opts(FILE *f, const COpt *o) {
    for (; o->name; o++) {
        char l[64];
        int n = snprintf(l, sizeof l, "--%s%s%s", o->name, o->arg ? " " : "", o->arg ? o->arg : "");
        if (o->c) fprintf(f, "  -%c, ", o->c); else fputs("      ", f);
        fprintf(f, "%s%*s%s\n", l, n < 26 ? 27 - n : 1, "", o->help);
    }
}
static int c_help_of(const CCmd *c) {
    FILE *f = c_file ? c_file : stdout;
    fprintf(f, "vcol %s%s%s\n\n%s\n", c->name, *c->use ? " " : "", c->use, c->what);
    if (c->more) fprintf(f, "\n%s\n", c->more);
    if (c->opt->name) { fputs("\nOptions\n", f); c_help_opts(f, c->opt); }
    fputs("\nFor every command\n", f);
    c_help_opts(f, c_common);
    return CX_OK;
}
static int c_help(CArgs *a) {
    if (a && a->n) { const CCmd *c = c_cmd(a->pos[0]); if (c) return c_help_of(c); c_name = NULL; return c_unknown(a->pos[0]); }
    FILE *f = c_file ? c_file : stdout;
    const char *group = "";
    fputs("vcol COMMAND [OPTIONS] FILE ...    works on .vcol files, and on nothing else\n", f);
    for (size_t k = 0; k < C_NCMD; k++) {
        if (strcmp(group, c_cmds[k].group)) fprintf(f, "\n%s\n", group = c_cmds[k].group);
        fprintf(f, "  %-12s%s\n", c_cmds[k].name, c_cmds[k].what);
    }
    fputs("\nvcol help COMMAND says more. In a database file -t names the table: vcol head shop.vcol -t orders\n"
          "Ends with 0: done, 1: nothing found, or different, 2: wrong use, 3: failed, 4: not there, 5: busy, try again, 6: damaged, 7: not allowed, 8: the data does not fit\n", f);
    return CX_OK;
}
static int c_version(CArgs *a) {
    fprintf(c_file ? c_file : stdout, "vcol %s\n", C_VERSION);
    if (a && c_has(a, "all")) { WJBuf b = {NULL, 0, 0}; fprintf(c_file ? c_file : stdout, "library %s\n", w5_version()); vu_capabilities_json(&b); c_json_line(&b); free(b.p); }
    return CX_OK;
}

/* ================================================================ Tab in a shell
 *
 * All shells ask the program itself: vcol __complete "=what is typed" words before it. An empty answer: names of files. */

static const char c_bash[] = "_vcol() {\n    local IFS=$'\\n'\n    COMPREPLY=($(vcol __complete \"=${COMP_WORDS[COMP_CWORD]}\" \"${COMP_WORDS[@]:1:COMP_CWORD-1}\" 2>/dev/null))\n}\ncomplete -o default -F _vcol vcol\n";
static const char c_zsh[] = "_vcol() {\n    local -a r\n    r=(${(f)\"$(vcol __complete \"=${words[CURRENT]}\" \"${(@)words[2,CURRENT-1]}\" 2>/dev/null)\"})\n    if (( $#r )); then compadd -- $r; else _files; fi\n}\n"
    "(( $+functions[compdef] )) || { autoload -Uz compinit && compinit }\ncompdef _vcol vcol\n";
static const char c_fish[] = "function __vcol_complete\n    set -l before (commandline -opc)\n    vcol __complete \"=\"(commandline -ct | string collect --allow-empty) $before[2..-1] 2>/dev/null\nend\ncomplete -c vcol -a '(__vcol_complete)'\n";
static const char c_power[] = "Register-ArgumentCompleter -Native -CommandName vcol -ScriptBlock {\n    param($word, $ast, $position)\n"
    "    $before = @($ast.CommandElements | Where-Object { $_.Extent.EndOffset -lt $position } | Select-Object -Skip 1 | ForEach-Object { \"$_\" })\n"
    "    vcol __complete \"=$word\" @before 2>$null | ForEach-Object { [System.Management.Automation.CompletionResult]::new($_, $_, 'ParameterValue', $_) }\n}\n";
static int c_completion(CArgs *a) {
    static const struct { const char *name, *text; } s[] = {{"bash", c_bash}, {"zsh", c_zsh}, {"fish", c_fish}, {"powershell", c_power}, {"pwsh", c_power}};
    for (size_t k = 0; k < sizeof s / sizeof *s; k++) if (!strcmp(s[k].name, a->pos[0])) { fputs(s[k].text, c_file ? c_file : stdout); return CX_OK; }
    return c_usage("bash, zsh, fish or powershell");
}
static void c_offer(const char *before, const char *s, const char *cur) {
    char t[300];
    for (const char *p = s; *p; p++) if (!js_id(*p) && !strchr(".#-", *p)) return;      /* what a shell would take apart is not offered */
    int n = snprintf(t, sizeof t, "%s%s", before, s);
    if (n > 0 && (size_t)n < sizeof t && !strncmp(t, cur, strlen(cur))) puts(t);
}
static int c_complete(int argc, char **argv) {
    const char *cur = argc && argv[0][0] == '=' ? argv[0] + 1 : "";
    if (argc < 2) { for (size_t k = 0; k < C_NCMD; k++) c_offer("", c_cmds[k].name, cur); return CX_OK; }
    const CCmd *c = c_cmd(argv[1]);
    const char *last = argv[argc - 1];
    if (!c) return CX_OK;
    if (!strcmp(c->name, "help") && argc == 2) { for (size_t k = 0; k < C_NCMD; k++) c_offer("", c_cmds[k].name, cur); return CX_OK; }
    if (!strcmp(last, "-t") || !strcmp(last, "--table")) {
        for (int k = 2; k < argc - 1; k++) {
            char err[256];
            Vdb *d = NULL;
            VdbOpt o;
            WJBuf j = {NULL, 0, 0};
            WJDoc w;
            if (argv[k][0] == '-' || vdb_is(c_path(argv[k])) != 1) continue;
            memset(&o, 0, sizeof o);
            o.read_only = 1;
            if (vdb_open(c_path(argv[k]), &o, &d, err, sizeof err)) return CX_OK;
            wj_init(&w);
            int64_t x = vdb_tables(d, &j, err, sizeof err) || !j.n ? -1 : wj_parse(&w, j.p, j.n);
            uint64_t e = (uint64_t)x + 1;
            for (uint64_t q = 0; x >= 0 && q < w.node[x].n; q++, e = wj_next(&w, e)) { char *m = c_member_text(&w, (int64_t)e, "name"); if (m) c_offer("", m, cur); free(m); }
            wj_free(&w); free(j.p);
            vdb_close(d, err, sizeof err);
            break;
        }
        return CX_OK;
    }
    if (*cur == '-') for (int k = 0; k < 2; k++) for (const COpt *o = k ? c_common : c->opt; o->name; o++) c_offer("--", o->name, cur);
    return CX_OK;
}

/* ================================================================ main */

static int c_run(CArgs *a) {
    const char *out = c_opt(a, "output"), *when = c_opt(a, "color"), *no = getenv("NO_COLOR");
    char err[512] = "";
    int rc, staged = 0, r;
    VuStage g;
    c_quiet = c_has(a, "quiet"); c_yes = c_has(a, "yes"); c_wide = c_has(a, "wide"); c_no_header = c_has(a, "no-header");
    if (when && strcmp(when, "auto") && strcmp(when, "always") && strcmp(when, "never")) return c_usage("--color auto, always or never");
    c_colour = when && *when == 'a' && when[1] == 'l' ? 1 : when && *when == 'n' ? 0 : !out && !(no && *no) && c_tty(stdout) && c_can_colour();
    if (out && strcmp(out, "-")) {                                     /* it appears when it is whole. vcol cat a -o a must not destroy a */
        V9Stat st;
        const char *p = c_path(out);
        int there = !v9_stat(p, &st);
        if (there && V9_ISDIR(st.st_mode)) return c_usage("%s is a folder", out);
        if (there && V9_ISREG(st.st_mode) && (vu_is_vcol(p) == 1 || vdb_is(p) == 1)) return c_usage("--output %s: that is a .vcol file, and this would be text", out);
        if (!there || V9_ISREG(st.st_mode)) { if ((r = vu_stage_open(p, &g, err, sizeof err))) return c_say(r, "%s", err); staged = 1; p = g.tmp; }
        if (!(c_file = v9_fopen(p, "wb"))) { r = errno; if (staged) vu_stage_abort(&g); return c_say(vu_classify(r, NULL), "%s: %s", out, strerror(r)); }
    }
    if (c_has(a, "metrics")) {                                         /* the library counts while its log runs; VCOL_LOG may have started it */
        vcol_log_config l;
        memset(&l, 0, sizeof l);
        l.size = sizeof l; l.no_output = 1; l.sync = 1;
        if ((r = vcol_log_init(&l, err, sizeof err)) && r != VU_E_EXISTS) c_note("--metrics: %s", err);
    }
    const int help = c_has(a, "help");
    rc = help ? c_help_of(a->cmd) : a->cmd->run(a);
    if (!help && rc == CX_OK) for (uint32_t k = 0; k < a->nv; k++) {       /* what was asked for and not done is said, also with --quiet */
        const char *n = a->v[k].o->name;
        if (!a->v[k].seen && strcmp(n, "table") && strcmp(n, "db")) fprintf(stderr, "vcol %s: --%s did nothing here\n", a->cmd->name, n);
        else if (!a->v[k].seen) { fprintf(stderr, "vcol %s: --%s was not used: this is the answer for the whole file\n", a->cmd->name, n); if (rc < CX_USAGE) rc = CX_USAGE; }
    }
    if (c_has(a, "metrics")) { WJBuf b = {NULL, 0, 0}; vcol_log_metrics(1, &b); fflush(stdout); fwrite(b.p, 1, (size_t)b.n, stderr); free(b.p); }
    if (c_file) {
        int bad = ferror(c_file);
        bad |= fclose(c_file) != 0;
        c_file = NULL;
        if (bad && rc <= CX_NONE) rc = c_say(VU_E_IO, "%s: it cannot be written", out ? out : "the output");
        if (staged && rc > CX_NONE) vu_stage_abort(&g);
        else if (staged && (r = vu_stage_commit(&g, VU_REPLACE, NULL, err, sizeof err))) rc = c_say(r, "%s", err);
    }
    return rc;
}
int main(int argc, char **argv) {
    CArgs a;
    int rc;
    c_start(&argc, &argv);
    memset(&a, 0, sizeof a);
    if (argc < 2) { c_help(NULL); rc = CX_USAGE; }
    else if (!strcmp(argv[1], "__complete")) rc = c_complete(argc - 2, argv + 2);
    else if (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) rc = c_help(NULL);
    else if (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-V")) rc = c_version(NULL);
    else {
        const CCmd *c = c_cmd(argv[1]);
        if (!c) rc = argv[1][0] == '-' ? c_usage("the command comes first: vcol cat %s ..", argv[1]) : c_unknown(argv[1]);
        else {
            c_name = c->name;
            if (!(rc = c_parse(&a, c, argc - 2, argv + 2))) rc = c_run(&a);
        }
    }
    free(a.v); free((void *)a.pos);
    wk_end();                                                        /* tasks that go on */
    cln_end();                                                       /* old values leave the files this command changed */
    if (fflush(stdout) || ferror(stdout)) { if (errno != EPIPE) fprintf(stderr, "vcol: the output cannot be written: %s\n", strerror(errno)); if (rc <= CX_NONE) rc = CX_FAIL; }
    char err[256] = "";
    if (vcol_audit_stop(err, sizeof err)) { fprintf(stderr, "vcol: the audit trail: %s\n", err); if (rc <= CX_NONE) rc = CX_FAIL; }
    vcol_log_shutdown();
    return rc;
}
