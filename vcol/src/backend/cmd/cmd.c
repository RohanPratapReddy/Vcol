/* cmd.c: the program vcol: the list of its commands, help, completion, main. The one file to compile, see cmd.h */
#include "cmd.h"
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__)
#include <sys/sysctl.h>
#endif
#include "args.c"
#include "term.c"
#include "print.c"
#include "file.c"
static const char *c_mounted(const char *s) { for (uint32_t k = 0; k < c_nmounts; k++) if (!strcmp(c_mounts[k].real, s)) return c_mounts[k].name; return NULL; }
static const char *c_alias(const char *s) { const char *m = c_mounted(s); return m || (m = c_ver_path(s)) || (m = c_in_path(s)) ? m : c_pkg_path(s); }      /* a sealed file that is read through its seal, or a version (sales.vcol@dev) */
#include "../fs/fs.h"
#include "open.c"
#include "look.c"
#include "archive.c"
#include "change.c"
#include "convert.c"
#include "sets.c"
#include "tables.c"
#include "hist.c"
#include "autosave.c"
#include "viewers.c"
#include "../utils/viewers/external/cli.c"
#include "pages.c"
#include "beside.c"
#include "config.c"
#include "pkg.c"
#include "nested.c"
#include "more.c"
#include "dbs.c"
#include "history.c"
#include "live.c"
#include "safety.c"
#include "work.c"
#include "ver.c"
#include "net.c"
#include "../utils/cmd/addon.c"
#include "../utils/cmd/setup.c"
#include "../utils/cmd/lists.c"
#include "../utils/cmd/settings.c"
#include "../utils/cmd/pc.c"
#include "users.c"
#include "../utils/cmd/fs.c"
#include "../utils/versioning/external/cli.c"
static char c_program[4096];                                          /* where this program is */
#include "tui.c"
#include "app.c"
#include "icon.c"

#define C_VERSION "0.0.0"
#define O_END {0, NULL, 0, NULL, NULL}
#define O_LIMIT(c) {c, "rows", CO_NUM, "N", "at most N rows"}
#define O_FORCE {0, "force", CO_FLAG, NULL, "replace the file when it exists"}
#define O_PICK O_WHERE, {0, "row", CO_TEXT, "0,5,10-19", "these rows; the first one is 0"}, {0, "all", CO_FLAG, NULL, "all rows"}, {0, "dry-run", CO_FLAG, NULL, "only say how many rows it would be"}
#define O_SCOPE {0, "scope", CO_TEXT, "NAME", "only the versions of this scope"}

#define O_STRANGER {0, "untrusted", CO_FLAG, NULL, "as a file from somebody else"}
static const COpt co_archive[] = {O_STRANGER, {0, "depth", CO_NUM, "N", "list: only N folders deep"}, O_LIMIT('m'), {'i', "ignore-case", CO_FLAG, NULL, "grep: a is A (letters of ASCII)"}, {0, "binary", CO_FLAG, NULL, "grep: also in files that are no text"},
        {0, "force", CO_FLAG, NULL, "unpack: replace what is there already"}, {0, "flat", CO_FLAG, NULL, "unpack: without the folders above each PATH"}, {0, "restore", CO_FLAG, NULL, "unpack: owners and attributes too, when they were kept"},
        {0, "links-out", CO_FLAG, NULL, "unpack: links may lead out of the folder"}, {0, "setuid", CO_FLAG, NULL, "unpack: keep the bits setuid, setgid and sticky"},
        {0, "owners", CO_FLAG, NULL, "pack, put, repack: keep owner and group"}, {0, "xattr", CO_FLAG, NULL, "the same: keep extended attributes"}, {0, "sha256", CO_FLAG, NULL, "the same: a SHA-256 for every file"},
        {0, "keep-packed", CO_FLAG, NULL, "the same: do not open zip, docx, pdf, png to pack them better"}, {0, "lepton", CO_FLAG, NULL, "the same: JPEG files a fifth smaller, but slower to unpack"}, {0, "cores", CO_NUM, "N", "the same: unpacking has to be fast with N cores (8)"},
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
    co_stat[] = {O_TABLE, {0, "deep", CO_FLAG, NULL, "read the values too: nulls, the smallest and the largest"}, O_END}, co_ls[] = {O_TABLE, O_STRANGER, {'R', "recursive", CO_FLAG, NULL, "folders inside as well"}, O_END},
    co_code[] = {O_TABLE, {'c', "columns", CO_TEXT, "COLUMN", "its name; else the first one with code"}, {0, "row", CO_TEXT, "N", "only this row; the first one is 0"}, {0, "touches", CO_FLAG, NULL, "what they would reach for: modules, global names, attributes"}, O_READ, O_END},
    co_schema[] = {O_TABLE, {0, "rules", CO_FLAG, NULL, "also the rules of a database file: keys, checks, defaults"}, {0, "personal", CO_FLAG, NULL, "columns that look like personal data; a guess"}, O_END}, co_none[] = {O_END},
    co_diff[] = {O_TABLE, O_LIMIT('n'), {0, "schema", CO_FLAG, NULL, "only the columns"}, {0, "from", CO_NUM, "VERSION", "with one file: what changed since"}, {0, "to", CO_NUM, "VERSION", ".. until (now)"}, O_SCOPE, O_READ, O_END},
#define O_NAMES {0, "names", CO_TEXT, "ROLE=NAME,..", "trees and graphs: other names for id, source, target, parent, nodes, edges, children, weight, name, length"}
#define O_GRAPHS O_NAMES, {0, "nodes", CO_TEXT, "FILE", "--from edges: the table of the nodes"}, {0, "directed", CO_FLAG, NULL, "a graph, when its file does not say it"}, {0, "undirected", CO_FLAG, NULL, "the same: edges without a direction"}
    co_append[] = {O_TABLE, {0, "sheet", CO_TEXT, "NAME", "a file of Excel: this sheet, or its number (the first one)"}, {0, "no-names", CO_FLAG, NULL, "a file of Excel: the first row is data, the columns are called A, B, .."}, {0, "from", CO_TEXT, "FORMAT", "csv, jsonl, xlsx or a format of trees and graphs, when the name does not say it"}, O_GRAPHS, {0, "strict", CO_FLAG, NULL, "trees and graphs: stop at what has no place here"}, {'k', "key", CO_TEXT, "COLUMN", "rows with a value that is there already replace the old ones"}, O_CHANGE, O_END},
    co_set[] = {O_TABLE, O_PICK, O_CHANGE, O_END}, co_rm[] = {O_TABLE, O_PICK, O_COLS, {0, "drop", CO_FLAG, NULL, "the whole table of a database file"}, O_CHANGE, O_END},
    co_users[] = {{'k', "key", CO_TEXT, "FILE", "NAME.key opens the file, in place of a password"}, {0, "master-file", CO_TEXT, "FILE", "read the password of the file (or of --key) from FILE"},
        {0, "new-key", CO_TEXT, "FILE", "rekey: this key from now on"}, {0, "new-master-file", CO_TEXT, "FILE", "rekey: read the new password (or that of --new-key) from FILE"},
        {0, "name", CO_TEXT, "NAME", "set: another name"}, {0, "email", CO_TEXT, "ADDRESS", "e-mail address"}, {0, "oauth-issuer", CO_TEXT, "URL", "who signs the user in, https://.."},
        {0, "oauth-subject", CO_TEXT, "ID", "the number of the user there"}, {0, "permissions", CO_TEXT, "RIGHTS", "select, insert, update, delete, create, alter, drop, execute, grant, all; users; see below"},
        {0, "net-key", CO_TEXT, "FILE", "NAME.pub or its fingerprint: with this key the user comes over vcol net (serve --users)"}, {0, "client-id", CO_TEXT, "ID", "provider: what it calls this program"},
        {0, "client-secret-file", CO_TEXT, "FILE", "provider: read the secret that it gave to this program from FILE"},
        {0, "policies", CO_TEXT, "JSON", "max_failed, lock_minutes, password_days, expires_ms, idle_minutes, sign_in"}, {0, "password", CO_FLAG, NULL, "set: ask for a new password of the user"},
        {0, "password-file", CO_TEXT, "FILE", "read the password of the user from FILE"}, {0, "no-password", CO_FLAG, NULL, "none: only OAuth"}, {0, "must-change", CO_FLAG, NULL, "to be changed at the next sign-in"},
        {0, "on", CO_FLAG, NULL, "set: the account works"}, {0, "off", CO_FLAG, NULL, "it does not; provider: take it away"}, O_END},
    co_app[] = {{0, "of", CO_TEXT, "APP", "which app: databases (when nothing is said), hub, archive, files, versions or dataset"}, {'k', "key", CO_TEXT, "FILE", "NAME.key opens the file of users (vcol users), in place of its password"}, {0, "master-file", CO_TEXT, "FILE", "read the password of the file of users (or of --key) from FILE"},
        {0, "idle", CO_NUM, "N", "seconds without a page until it ends (30)"}, {0, "port", CO_NUM, "N", "always this port, not any free one: for a provider that has to know http://127.0.0.1:N/oauth"}, {0, "no-browser", CO_FLAG, NULL, "only show the address, do not open the browser"}, {0, "browser", CO_FLAG, NULL, "open the browser also when the output is no terminal"}, {0, "tab", CO_FLAG, NULL, "a normal tab of the browser, not a window of its own"}, O_END},
    co_mv[] = {O_TABLE, {0, "rename-table", CO_FLAG, NULL, "a table, not a column"}, {0, "rename-db", CO_FLAG, NULL, "a database"}, O_END},
#define O_MAKE {0, "optimize", CO_NUM, "N", "0 to 3: a smaller file, for more time"}, {0, "level", CO_NUM, "N", "level of zstd"}, {0, "safe", CO_FLAG, NULL, "a file that --untrusted can check"}, {0, "hashes", CO_FLAG, NULL, "with SHA-256 of its parts (safe files)"}, {0, "lepton", CO_FLAG, NULL, "JPEG files in columns of images a fifth smaller, but slower to read"}, \
    {0, "mask", CO_TEXT, "COL=HOW,..", "hide values: null, fixed (***), last4, hash"}, {0, "mask-key", CO_TEXT, "FILE", "the secret of hash: the same value and key, the same hash"}, O_FORCE
    co_cp[] = {O_TABLE, O_COLS, O_WHERE, O_READ, O_MAKE, O_END}, co_split[] = {O_TABLE, O_LIMIT('n'), O_END},
    co_import[] = {{0, "sheet", CO_TEXT, "NAME", "a file of Excel: this sheet, or its number (the first one); '*': every sheet a table"}, {0, "plain", CO_FLAG, NULL, "with -t or every sheet: a plain file with several tables, no database"}, {0, "no-names", CO_FLAG, NULL, "a file of Excel: the first row is data, the columns are called A, B, .."}, {0, "permissions", CO_TEXT, "WHAT", "of the new file: letters of rwacduvp, or all, readonly, append-only, no-delete, inbox, locked (vcol perms)"}, {0, "no-versions-inside", CO_FLAG, NULL, "the new file never keeps versions of its own"}, {'t', "table", CO_TEXT, "[DB.]TABLE", "as this table of a database file"}, {0, "db", CO_TEXT, "NAME", "into this database"}, {0, "from", CO_TEXT, "FORMAT", "csv, jsonl, the dump of postgres, mysql, sqlite, mongo, redis, saved objects: pickle, marshal, java, v8, gob, or trees and graphs: graphml, node-link, mtx, nested, newick, nexus, edges, parents"}, O_GRAPHS,
        {0, "types", CO_TEXT, "COLUMN=TYPE,..", "CSV and JSON lines: i8, f4, text, json, date, decimal:2, enum:open|paid, bytes, complex:4, fraction, tree, graph, machine, ..; else the values decide"},
        {0, "strict", CO_FLAG, NULL, "a dump, trees and graphs: stop at what cannot be taken over"}, {0, "optimize", CO_NUM, "N", "0 to 3: a smaller file, for more time"}, {0, "lepton", CO_FLAG, NULL, "JPEG files in columns of images a fifth smaller, but slower to read"}, O_END},
    co_export[] = {O_TABLE, O_COLS, O_WHERE, O_LIMIT('n'), {0, "to", CO_TEXT, "FORMAT", "csv, jsonl, xlsx, vcol, a dump for postgres, mysql, sqlite, mongo, redis, or trees and graphs: graphml, node-link, mtx, nested, newick, nexus, dot, edges, nodes, parents"},
        {0, "sheet", CO_TEXT, "NAME", "Excel: a saved view of the database file, with its steps and conditional formats"}, {0, "formats", CO_TEXT, "FILE", "Excel: conditional formats as JSON, as \"formats\" of utils/blocks (- is the standard input)"}, {0, "row", CO_NUM, "N", "trees and graphs: only this row, from 0"}, O_NAMES,
        {0, "strict", CO_FLAG, NULL, "a dump, trees and graphs: stop at what cannot be said there"},
        {0, "cut", CO_FLAG, NULL, "a file of Excel: cut texts off after 32767 characters, the most a cell holds"}, {0, "escape", CO_FLAG, NULL, "texts that a spreadsheet would run get a ' in front"}, O_READ, O_FORCE, O_END},
    co_init[] = {{0, "db", CO_TEXT, "NAME", "the name of its first database (main)"}, O_END},
    co_db[] = {{0, "db", CO_TEXT, "NAME", "attach: the database of the other file; to-plain: that of the table"}, {0, "as", CO_TEXT, "NAME", "attach: under this name"}, {0, "copy", CO_FLAG, NULL, "detach: it stays here as well"}, O_END},
    co_log[] = {O_TABLE, O_LIMIT('n'), O_END}, co_restore[] = {O_TABLE, O_SCOPE, O_CHANGE, {0, "undo", CO_FLAG, NULL, "take back the last change of a plain file, also one that kept no version, while its old values are still there"}, O_END},
    co_fold[] = {O_TABLE, {0, "if-changes", CO_NUM, "N", "only when it has N changes or more"}, {0, "storage", CO_TEXT, "JSON", "how a table of a database file is stored from now on: {\"layout\":\"chunked\",\"level\":9}"}, O_END},
    co_versions[] = {O_TABLE, O_LIMIT('n'), {0, "drop-before", CO_NUM, "VERSION", "delete the versions below it"}, {0, "pack", CO_FLAG, NULL, "store them smaller"}, {0, "scopes", CO_FLAG, NULL, "their scopes"}, O_END},
#define O_KEY(help) {'k', "key", CO_TEXT, "FILE", help}
#define O_SECRET {0, "secret-file", CO_TEXT, "FILE", "the secret: 32 bytes, or 64 hex digits"}
    co_verify[] = {O_TABLE, {0, "deep", CO_FLAG, NULL, "all Vcol files in it too, in cells, archives, file systems and packages"}, {0, "untrusted", CO_FLAG, NULL, "as a file from somebody else"}, {0, "key", CO_TEXT, "FILE", "it must be signed with this public key"}, O_SECRET, O_END},
    co_repair[] = {{0, "fix", CO_FLAG, NULL, "change the file; without it only what is wrong is said"}, {0, "backup", CO_TEXT, "FILE", "a copy before the change"}, {0, "protect", CO_NUM, "PERCENT", "add correction data, 1 to 50 percent"},
        {0, "rescue", CO_FLAG, NULL, "list what unfinished writes left, saved in FILE.rescue-N.vcol.part"}, {0, "add", CO_NUM, "N", "with --rescue: append the rows of number N of that list to FILE"}, O_END},
    co_keygen[] = {{0, "secret", CO_FLAG, NULL, "a secret for seal, not a pair of keys"}, {0, "pq", CO_FLAG, NULL, "keys for seal, check and unseal (ML-DSA and ML-KEM)"}, {0, "strong", CO_FLAG, NULL, "--pq: the larger ones, ML-DSA-87 and ML-KEM-1024"}, O_PASSWORD, O_END},
#define O_FROM_KEY {0, "from", CO_TEXT, "FILE", "an encrypted file: the public key of who must have sealed it, again for more"}
#define O_ARGON_MAX {0, "argon-max", CO_NUM, "SIZE", "memory that a password in a file may ask for, like 2G (1G)"}
#define O_SIGNED {0, "sig", CO_TEXT, "FILE", "the file of the signature (FILE.sig)"}, {0, "inside", CO_FLAG, NULL, "the signature is in the file itself (safe files)"}, {0, "name", CO_TEXT, "NAME", "--inside: the name it is signed for"}, \
    {0, "version", CO_NUM, "N", "--inside: its version, or the lowest one that is good"}
    co_sign[] = {O_KEY("the private key"), O_SIGNED, {0, "time", CO_TEXT, "TIME", "--inside: when"}, {0, "remove", CO_FLAG, NULL, "take the signature inside away"}, O_PASSWORD, O_END}, co_check[] = {O_KEY("the public key"), O_SIGNED, O_PASSWORD, O_FROM_KEY, O_ARGON_MAX,
        {0, "quick", CO_FLAG, NULL, "a seal: the proof and all tables, not the data"}, {0, "min-seal", CO_NUM, "N", "a seal: refuse one with a lower number"},
        {0, "remember", CO_FLAG, NULL, "a seal: from now on say when the file has none, another or an older one"}, {0, "forget", CO_FLAG, NULL, "end that"}, O_END},
    co_seal[] = {O_KEY("the private key, again for more; none: a password"), O_PASSWORD, {0, "note", CO_TEXT, "TEXT", "readable by all in the seal"}, {0, "name", CO_TEXT, "NAME", "the name it is sealed for"},
        {0, "hide", CO_FLAG, NULL, "encrypt it into the new file"}, {0, "hide-structure", CO_FLAG, NULL, "encrypt names, types, statistics and dictionaries in the file itself"},
        {0, "each", CO_FLAG, NULL, "a set (*.ptn.lku): every file gets a proof of its own too"}, {0, "to", CO_TEXT, "FILE", "--hide, --hide-structure: the public key of who can open it, again for more; with --key"},
        {0, "cipher", CO_TEXT, "NAME", "--hide: auto, aes or chacha"}, {0, "argon", CO_TEXT, "TYPE", "id (as recommended) or d"}, O_SECRET, O_FORCE, O_END},
    co_unseal[] = {O_KEY("the public key of who sealed it; for an encrypted file the private one that opens it"), O_PASSWORD, O_FROM_KEY, O_ARGON_MAX, O_SECRET,
        {0, "force", CO_FLAG, NULL, "one name: take the seal off without a proof. Two: replace the new file when it exists"}, O_END}, co_audit[] = {O_KEY("a public key; again for more"), O_END};
static const COpt co_paste[] = {O_TABLE, {0, "from", CO_TEXT, "FORMAT", "csv or jsonl, when the name does not say it"}, O_CHANGE, O_END}, co_get[] = {O_TABLE, {'c', "columns", CO_TEXT, "COLUMN", "its column"}, {0, "row", CO_TEXT, "N", "its row; the first one is 0"}, O_READ, O_END},
    co_sum[] = {{'c', "check", CO_FLAG, NULL, "the files are lists that this command wrote: are the sums still right?"}, O_END}, co_rules[] = {O_TABLE, {'f', "file", CO_TEXT, "FILE", "the new rules, - is standard input"}, O_END},
    co_note[] = {O_TABLE, {'f', "file", CO_TEXT, "FILE", "the new note, - is standard input"}, {0, "remove", CO_FLAG, NULL, "take the note away"}, O_END},
    co_scope[] = {O_TABLE, O_COLS, O_WHERE, {0, "row", CO_TEXT, "0,5,10-19", "these rows; the first one is 0"}, {0, "drop", CO_FLAG, NULL, "forget the scope"}, O_END},
    co_tui[] = {{0, "ask", CO_FLAG, NULL, "begin with 'ask first': changes are shown before they are done"}, {0, "look", CO_FLAG, NULL, "begin with 'look only': nothing can be changed"},
        {0, "plain", CO_FLAG, NULL, "lines of text without frames, for screen readers and pipes"}, O_END},
    co_dataset[] = {{0, "at", CO_NUM, "STATE", "list, read: an older state"}, O_COLS, O_WHERE, O_SORT, {0, "skip", CO_NUM, "N", "read: not the first N rows"}, {0, "rows", CO_NUM, "N", "read: at most N rows (1000)"}, {0, "id", CO_TEXT, "NAME", "add: a delivery that counts only once"}, {0, "digest", CO_FLAG, NULL, "add: with the SHA-256 of the files"}, {0, "size", CO_NUM, "BYTES", "compact: up to this size, like 256M"},
        {0, "states", CO_NUM, "N", "vacuum: keep the newest N (1)"}, {0, "older", CO_NUM, "HOURS", "vacuum: only what was replaced that long ago (24)"}, {0, "dry-run", CO_FLAG, NULL, "vacuum: only say what would go"}, O_END},
    co_step[] = {O_TABLE, {'c', "columns", CO_TEXT, "COLUMN", "the column of machines, when there are several"}, {0, "row", CO_TEXT, "N", "its row (0)"}, {0, "event", CO_TEXT, "NAME", "this event came"}, {0, "value", CO_TEXT, "JSON", "this value came"}, {0, "waited", CO_TEXT, "TIME", "so long in this state: 90, 1500ms, 2h"},
        {0, "previous", CO_TEXT, "STATE", "the state before, for transitions that go back"}, {0, "to", CO_TEXT, "STATE", "the state that the event names"}, {0, "doubts", CO_FLAG, NULL, "what looks like a mistake in the machine; ends with 1 if anything does"}, O_READ, O_END},
    co_addon[] = {O_ADDON, O_END}, co_lists[] = {{0, "note", CO_TEXT, "TEXT", "allow, deny: why, for whoever reads the list"}, O_END}, co_setup[] = {{0, "where", CO_FLAG, NULL, "which config/ counts, and why"}, O_END}, co_fs[] = {O_FS, O_END},
    co_dev[] = {{0, "file", CO_TEXT, "PATH", "check, build, test, run: only this file"}, {0, "input", CO_TEXT, "FILE", "run: what the program reads, - is standard input"}, {0, "limit", CO_NUM, "SECONDS", "at most so long"}, {0, "force", CO_FLAG, NULL, "keep: also over a file that is there"}, {0, "strict", CO_FLAG, NULL, "trust: every changed file asks again, not only those that decide what a build does"},
        {0, "less", CO_FLAG, NULL, "trust: also run where this system has no locks"}, {0, "user", CO_TEXT, "NAME", "as this user of the file system"}, O_END}, co_mount[] = {O_MOUNT, O_END},
    co_net[] = {{0, "key", CO_TEXT, "FILE", "your private key, NAME.key"}, {0, "server", CO_TEXT, "FILE", "whom you expect there: its NAME.pub, or its fingerprint"},
        {0, "listen", CO_TEXT, "ADDRESS", "serve: host:port; :8266 is every address of this machine (127.0.0.1:8266)"}, {0, "clients", CO_TEXT, "FILE", "serve: who is let in, and what they may do"}, {0, "users", CO_FLAG, NULL, "serve: in place of --clients the users of vcol users that have a --net-key, with their permissions"},
        {0, "users-key", CO_TEXT, "FILE", "serve --users: NAME.key opens the file of users"}, {0, "users-master-file", CO_TEXT, "FILE", "serve --users: read its password (or that of --users-key) from FILE"},
        {0, "connections", CO_NUM, "N", "serve: at most so many (256)"}, {0, "file-size", CO_NUM, "SIZE", "serve: files that are sent here are at most so large (1T)"},
        {0, "force", CO_FLAG, NULL, "get, put: replace the file when it exists"}, O_TABLE, O_COLS, O_WHERE, O_LIMIT('n'), O_PASSWORD, O_END},
    co_tidy[] = {{0, "days", CO_TEXT, "N", "older than so many days, by the time of the last change"}, {0, "remove", CO_FLAG, NULL, "delete them"}, {0, "move", CO_TEXT, "FOLDER", "move them there, with their folders"}, {0, "compact", CO_FLAG, NULL, "write their changes into the columns"}, {0, "dry-run", CO_FLAG, NULL, "only say what would happen"}, O_END},
    co_replica[] = {{0, "force", CO_FLAG, NULL, "promote: also a copy that was shut out because another one took over"}, {0, "seconds", CO_NUM, "N", "wait: at most so long (30)"}, O_END},
    co_version[] = {{0, "all", CO_FLAG, NULL, "also what this build can do"}, O_END};
static const COpt co_hist[] = {{0, "most", CO_NUM, "N", "with on: keep at most N entries, the oldest go (0: no limit; without it 65536)"}, {'t', "table", CO_TEXT, "NAME", "only what touched this table"}, {0, "kind", CO_TEXT, "WORD", "only this kind of change: append, update, delete, create, drop, backup .."}, {0, "who", CO_TEXT, "NAME", "only of this person"},
    {0, "from", CO_TEXT, "TIME", "not older than this (UTC)"}, {0, "to", CO_TEXT, "TIME", "not newer than this (UTC)"}, {0, "limit", CO_NUM, "N", "so many entries (100)"}, {0, "skip", CO_NUM, "N", "without the newest N"}, O_END};
static const COpt co_autosave[] = {{0, "after", CO_TEXT, "TIME", "so long after the last change: 5s, 2m, 1h (a second at least), or off"}, {0, "every", CO_TEXT, "TIME", "so often also while the work goes on, or off"}, O_END};
#define O_AS {0, "as", CO_TEXT, "ENCODING", "utf-8, utf-16le, windows-1252, shift-jis ..; without it: found out"}
#define O_HTML {0, "html", CO_TEXT, "FILE", "write one page of HTML there, without scripts; - is the terminal"}, {0, "plain", CO_FLAG, NULL, "only the text"}, {0, "width", CO_NUM, "N", "so many columns (those of the terminal)"}, O_FORCE
static const COpt co_md[] = {O_HTML, O_AS, O_END}, co_docx[] = {O_HTML, O_END};
static const COpt co_text[] = {{0, "line", CO_NUM, "N", "from this line on; the first one is 1"}, {'n', "rows", CO_NUM, "N", "at most N lines"}, {0, "find", CO_TEXT, "TEXT", "only lines with it; ends with 1 when there is none"}, {'i', "ignore-case", CO_FLAG, NULL, "--find: a is A"}, {0, "regex", CO_FLAG, NULL, "--find: a pattern, as in Vcol SQL"},
    {0, "width", CO_NUM, "N", "cut lines behind N signs (4000)"}, O_AS, O_END};
static const COpt co_hex[] = {{0, "at", CO_TEXT, "PLACE", "from this byte on: 4096 or 0x1000"}, {0, "length", CO_TEXT, "N", "so many bytes (all; 512 on a terminal)"}, {0, "row", CO_NUM, "N", "8, 16 or 32 bytes in a line"}, {0, "as", CO_TEXT, "ENCODING", "the text beside them, and of --find: ascii, windows-1252, shift-jis .."},
    {0, "find", CO_TEXT, "BYTES", "where they are: \"4D ?? 5?\", or a text with --as"}, {'n', "rows", CO_NUM, "N", "--find: at most N places"}, {0, "to", CO_TEXT, "NOTATION", "only the bytes: hex, c, base64, base32, ascii85, percent .."}, {0, "sum", CO_FLAG, NULL, "CRC-32, Adler-32 and SHA-256"},
    {0, "entropy", CO_FLAG, NULL, "how evenly the bytes are used: packed or encrypted?"}, {0, "set", CO_TEXT, "PLACE=BYTES", "change bytes, again for more: 0x10=4D5A. Not in files of Vcol"}, {0, "backup", CO_FLAG, NULL, "--set: the old file stays as FILE.bak"}, O_END};
static const COpt co_pdf[] = {{0, "page", CO_NUM, "N", "only this page"}, {0, "find", CO_TEXT, "TEXT", "on which pages it is"}, {'i', "ignore-case", CO_FLAG, NULL, "--find: a is A"}, {0, "outline", CO_FLAG, NULL, "the list of its chapters"}, {0, "fields", CO_FLAG, NULL, "the fields of a form"},
    {0, "svg", CO_TEXT, "FILE", "with --page: draw the page into FILE"}, O_PASSWORD, O_FORCE, O_END};
static const COpt co_data[] = {{0, "sheet", CO_TEXT, "NAME", "of an Excel file: this sheet, by its name or its number"}, {0, "at", CO_NUM, "N", "from this row on; the first one is 0"}, O_LIMIT('n'), {0, "separator", CO_TEXT, "SIGN", "what stands between the cells of a CSV file; without it: found out"},
    {0, "no-names", CO_FLAG, NULL, "the first row of a CSV file is data and no names"}, {0, "info", CO_FLAG, NULL, "only its format, columns and sheets, as JSON"}, O_AS, O_END};
static const COpt co_search[] = {{'i', "ignore-case", CO_FLAG, NULL, "a is A. Without it, letters count when the pattern has a capital one"}, {0, "case", CO_FLAG, NULL, "a is never A"}, {'F', "plain", CO_FLAG, NULL, "no pattern: just these characters"}, {'w', "word", CO_FLAG, NULL, "only whole words"},
    {0, "hex", CO_FLAG, NULL, "bytes: \"4D 5A ?? 00\""}, {0, "across", CO_FLAG, NULL, "a hit may go over the end of a line"}, {0, "in", CO_TEXT, "FOLDER", "of an archive or a file system: only there"}, {0, "name", CO_TEXT, "NAMES", "of an archive or a file system: only files that fit, such as *.log"},
    {'t', "table", CO_TEXT, "NAME", "only this table"}, {0, "version", CO_TEXT, "NAME", "in this version of the file"}, {0, "versions", CO_FLAG, NULL, "in the file and all its versions"}, {'c', "count", CO_FLAG, NULL, "only how many lines or cells there are"}, {'n', "rows", CO_NUM, "N", "at most N hits"},
    {0, "binary", CO_FLAG, NULL, "also files that are no text"}, {0, "bytes", CO_FLAG, NULL, "a file of Vcol, too, as it lies on the disk"}, O_AS, O_END};
static const COpt co_media[] = {{0, "notes", CO_FLAG, NULL, "title, camera, place and what else is written about it"}, {0, "do", CO_TEXT, "STEP", "a change as JSON, again for more: crop, resize, turn, flip, grey, light, cut, keep, fade, gain, speed, mute, tags, strip .."},
    {0, "save", CO_TEXT, "NEW", "the changed file; its ending says the format"}, {0, "quality", CO_NUM, "N", "1 to 100 for JPEG; kbit in a second for MP3"}, {0, "loss", CO_FLAG, NULL, "a film may lose its sound when the format has no place for it"}, O_FORCE, O_END};
#define O_EXT {0, "to", CO_TEXT, "ENDING", "what it becomes, when the name of the new file does not say it"}, {0, "limit", CO_NUM, "SECONDS", "at most so long"}, O_FORCE
static const COpt co_office[] = {{0, "kinds", CO_FLAG, NULL, "which endings can be read and written"}, {0, "sheet", CO_NUM, "N", "into a .csv: this sheet; the first one is 1"}, O_EXT, O_END};
static const COpt co_ffmpeg[] = {{0, "codecs", CO_FLAG, NULL, "what this ffmpeg can write"}, {0, "from", CO_TEXT, "TIME", "only from there on: 90, 1:30 or 0:01:30.5"}, {0, "length", CO_TEXT, "TIME", "only so much"}, {0, "video", CO_TEXT, "CODEC", "one of --codecs, or copy: the same bytes"}, {0, "audio", CO_TEXT, "CODEC", "one of --codecs, or copy"},
    {0, "width", CO_NUM, "N", "so wide; the height follows"}, {0, "height", CO_NUM, "N", "so high"}, {0, "fps", CO_NUM, "N", "pictures in a second"}, {0, "quality", CO_NUM, "N", "0 to 63, less is better"}, {0, "video-k", CO_NUM, "N", "kbit per second for the picture"}, {0, "audio-k", CO_NUM, "N", "kbit per second for the sound"},
    {0, "sound", CO_NUM, "N", "samples of sound in a second"}, {0, "channels", CO_NUM, "N", "1 to 8"}, {0, "silent", CO_FLAG, NULL, "without sound"}, {0, "no-tags", CO_FLAG, NULL, "without title, place and other notes"}, O_EXT, O_END};
static const COpt co_open[] = {{0, "app", CO_TEXT, "ID", "this program, one of those that are listed without it"}, {0, "edit", CO_FLAG, NULL, "a file in a .vcol: its copy may be changed"}, {0, "name", CO_TEXT, "NAME", "how the copy is called, with its ending: a cell has no name"}, {0, "list", CO_FLAG, NULL, "the copies that are open"},
    {0, "state", CO_TEXT, "ID", "one of them"}, {0, "take", CO_TEXT, "ID", "put the changed copy back into the .vcol"}, {0, "anyway", CO_FLAG, NULL, "--take: also when there is another file by now"}, {0, "close", CO_TEXT, "ID", "the copy goes"}, {0, "drop", CO_FLAG, NULL, "--close: also with changes that were not put back"}, O_END};
static const COpt co_pkg[] = {{0, "part", CO_TEXT, "SIZE", "in parts of this size: 100M, 4G. NAME-1-of-n.pkg.vcol"}, {0, "logs", CO_FLAG, NULL, "also the logs of this account, whole; they say who did what"}, {0, "log", CO_TEXT, "FILE", "this log or audit trail; may be given more than once"},
    {0, "all-logs", CO_FLAG, NULL, "logs and crash reports"}, {0, "no-history", CO_FLAG, NULL, "without the histories"}, {0, "no-versions", CO_FLAG, NULL, "without the versions"}, {0, "repair", CO_NUM, "PCT", "repair bytes, 0 to 50 percent (5)"},
    {0, "as", CO_TEXT, "NAME", "unpack: the file and all that belongs to it get this name"}, O_STRANGER, O_END};
static const COpt co_config[] = {{0, "replace", CO_FLAG, NULL, "take: also in place of a different one that is in there"}, {0, "gone", CO_FLAG, NULL, "tidy: removes what belongs to data that are not in the folder any more"}, O_END};
static const COpt co_pc[] = {{'a', "all", CO_FLAG, NULL, "ls: hidden names too"}, {'l', "long", CO_FLAG, NULL, "ls: also rights, cloud, and where links lead"}, {0, "sort", CO_TEXT, "WHAT", "ls: name, size or time"}, {0, "deep", CO_FLAG, NULL, "size: each folder directly below it as well"}, {0, "there", CO_TEXT, "WHAT", "copy: what is there already: leave, both, replace or newer"}, {0, "inside", CO_TEXT, "PATH", "copy: the folder in the archive or file system"}, {0, "from", CO_TEXT, "FILE", "copy: out of this archive or file system"}, {0, "no-compare", CO_FLAG, NULL, "copy: do not read the copies again"}, {0, "no-cloud", CO_FLAG, NULL, "copy: leave out files that lie only in a cloud"}, O_END};
static const COpt co_filelog[] = {{0, "limit", CO_NUM, "N", "at most N events (100)"}, {0, "level", CO_TEXT, "WORD", "at least this one: info, warning, error"}, O_END}, co_describe[] = {{0, "of", CO_TEXT, "WORD", "archive, versions or files; left out: what the file is"}, {0, "check", CO_FLAG, NULL, "only what is about something that is not there any more; 1 when there is some"}, O_END};
static const COpt co_pages[] = {{0, "check", CO_FLAG, NULL, "what is wrong with them: columns and tables that are gone, mistakes in formulas. 1 when something does not work"}, O_END};
static const COpt co_tables[] = {O_END}, co_unpack[] = {{'t', "table", CO_TEXT, "A,B", "only these tables"}, {0, "level", CO_NUM, "N", "level of zstd"}, {0, "force", CO_FLAG, NULL, "replace files that exist"}, O_END};
static const COpt co_pack[] = {{'t', "table", CO_TEXT, "NAME", "only this table of a FILE with several"}, {0, "db", CO_TEXT, "NAME", "this database of a database file (main)"},
        {0, "append", CO_FLAG, NULL, "the file is there: more tables for it"}, {0, "level", CO_NUM, "N", "level of zstd"}, O_FORCE, O_END};
static const COpt co_partitions[] = {{0, "by", CO_TEXT, "HOW", "add: rows (the default), sizes, shuffle, value or hash"}, {0, "rows", CO_TEXT, "N", "add: so many rows in each file; --by sizes: 100,200,.."}, {0, "files", CO_NUM, "N", "add: so many files"},
        {0, "column", CO_TEXT, "NAME", "add: a file for each value of this column; with --files: its hash decides"}, {0, "unit", CO_TEXT, "UNIT", "add: a column of dates by year, month or day"}, {0, "most", CO_NUM, "N", "add: at most so many files for values (1000)"},
        {0, "seed", CO_NUM, "N", "add: --by shuffle gives the same order again"}, {0, "column-sets", CO_TEXT, "A,B;C", "add: A and B in files of their own, C in others, what is left in others"}, {0, "database", CO_FLAG, NULL, "add: the files are database files"},
        {0, "safe", CO_FLAG, NULL, "add, append: safe files"}, {0, "level", CO_NUM, "N", "1 to 22: a smaller file, for more time"}, {0, "from-table", CO_TEXT, "TABLE", "add, append, update: a table of a database file"}, {0, "sheet", CO_TEXT, "NAME", "add, append, update: a sheet of a file of Excel"},
        O_COLS, {0, "ids", CO_TEXT, "1,2,..", "read, where, delete: these rows, by id"}, {0, "start", CO_NUM, "N", "read, where, delete: from this row number on; update: from this id on"}, {0, "count", CO_NUM, "N", "so many rows (read: 1000)"},
        {0, "limit-rows", CO_NUM, "N", "create, add, limits, rebuild: an append begins a new file after so many rows"}, {0, "limit-bytes", CO_NUM, "SIZE", "the same by size"}, {0, "ecc", CO_NUM, "PERCENT", "create, add, rebuild: error correction of the lookup file: 0, 20, 50 or 80 (50)"},
        O_WHERE, O_SORT, {0, "folders", CO_NUM, "N", "look for moved files so many folders deep"}, O_FORCE, O_END};
static const COpt co_perms[] = {{0, "allow", CO_TEXT, "LETTERS", "these too, like au"}, {0, "deny", CO_TEXT, "LETTERS", "these not any more, like d"},
    {0, "set", CO_TEXT, "WHAT", "exactly these: letters, or all, readonly, append-only, no-delete, inbox, locked"}, {0, "internal", CO_TEXT, "on|off", "may versions be kept inside the file (--keep)?"},
    {0, "drop-versions", CO_FLAG, NULL, "--internal off: the versions inside the file go"}, {0, "unsign", CO_FLAG, NULL, "a signature covers the permissions: take it off"},
    {0, "now", CO_FLAG, NULL, "take w away although deleted values still wait to leave the file"}, O_END};
static int c_help(CArgs *a);
static int c_commands(CArgs *a);
static const char c_commands_help[] =
    "commands.json lies in config/, beside addon.json (vcol setup --where). In it commands get names of your own, several become one, and some are\n"
    "frozen. --use says where a command belongs: vcol (this program, when nothing is said), sql, doc, key (the languages of databases), fs, dataset,\n"
    "ver (versions), archive.\n\n"
    "  vcol commands                                              what stands in it\n"
    "  vcol commands known [USE]                                  the names that Vcol has\n"
    "  vcol commands add show cat                                 vcol show sales.vcol is vcol cat sales.vcol\n"
    "  vcol commands add neat backup {1} {1}.bak --then vacuum {1}      two steps: vcol neat sales.vcol\n"
    "  vcol commands add --use sql today \"SELECT * FROM sales WHERE day = $1\"      vcol sql shop.vcol today 2026-12-31\n"
    "  vcol commands add --use fs drop-off put {1} /in            vcol fs docs.vcol drop-off report.pdf\n"
    "  vcol commands remove neat                                  one of your own goes\n"
    "  vcol commands freeze rm --note \"ask Ann\"                   vcol rm is refused; two words: \"db drop\"\n"
    "  vcol commands freeze --use sql \"drop table\"                also behind WITH, EXPLAIN and in new triggers\n"
    "  vcol commands unfreeze rm                                  asks first\n"
    "  vcol commands ask vacuum, unask vacuum                     a question comes before it\n"
    "  vcol commands defaultdeny [--use USE]                      only what has an entry works; vcol commands allow cat gives it one, unallow takes it\n"
    "  vcol commands defaultallow [--use USE]                     all that is not frozen works again; asks first\n"
    "  vcol commands reset                                        as Vcol came with it; the old file is kept as .old; asks first\n\n"
    "{1}, {2} are the values that are typed behind the name, {2=10} has one when none is typed, {*} is all the others. Without any of these, what is\n"
    "typed goes behind the command. In SQL values are $1, $2. Options of vcol commands add stand before the name.\n"
    "The steps run in order, and end at the first that fails (--keep-going: they all run); what is done stays done. A step is always a command of\n"
    "Vcol itself. An own command may have the name of one of Vcol, and is then run in its place; help, version, setup, lists, completion and\n"
    "commands stay as they are. What is frozen stays frozen in steps too.\n"
    "This holds what is typed in vcol, vcol-query and vcol tui, and the SQL, documents and keys of vcol app. Programs that use the library, and\n"
    "whoever may change this file, are not held: rights inside of a file are vcol users and GRANT.";
static const COpt co_settings[] = {{0, "changed", CO_FLAG, NULL, "only those that are not as Vcol came with them"}, {0, "names", CO_FLAG, NULL, "only their names"}, {0, NULL, 0, NULL, NULL}};
static const COpt co_commands[] = {{0, "use", CO_TEXT, "USE", "vcol, sql, doc, key, fs, dataset, ver or archive"}, {0, "note", CO_TEXT, "TEXT", "why, for people"}, {0, "keep-going", CO_FLAG, NULL, "add: the steps behind one that failed run too"}, {0, NULL, 0, NULL, NULL}};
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
    {"step", "Query", "FILE [STATE]", "state machines: what comes next in this state", "vcol step orders.vcol -c machine --row 3 waiting --event paid\nEvery transition that fits, in the order of trying; the first one whose guard says yes is the one.\nNothing is called: guards and actions are names. Without STATE: the start. Without a reason: transitions that need none.", co_step, 1, 2, 0, c_step},
    {"append", "Change", "FILE [SOURCE...]", "add rows from CSV, JSON lines, .vcol or standard input", NULL, co_append, 1, ANY, CF_CHANGES, c_append},
    {"paste", "Change", "FILE SOURCE", "add columns from CSV or JSON lines, row by row", NULL, co_paste, 2, 2, CF_CHANGES, c_paste},
    {"edit", "Change", "FILE::PLACE COMMAND...", "change a file that lies in another one", "Takes a copy out, runs the command on it (its file is left out, or written as {}) and puts it back whole, when nobody changed it meanwhile.\n"
        "  vcol edit 'big.vcol::files.data[7]' set total=5 -w \"id = 7\"\n  vcol edit 'backup.vcol::2026/sales.vcol' rm -w \"year < 2020\"\n"
        "Reading needs no edit: vcol cat 'big.vcol::files.data[7]::orders'", co_none, 2, ANY, CF_CHANGES | CF_RAW, c_edit},
    {"set", "Change", "FILE COLUMN=VALUE...", "change values; COLUMN:=null makes nulls", "vcol set shop.vcol -t orders state=sent -w \"id = 7\"", co_set, 2, ANY, CF_CHANGES, c_set},
    {"rm", "Change", "FILE", "delete rows, columns or a table, never the file", NULL, co_rm, 1, 1, CF_CHANGES, c_rm},
    {"mv", "Change", "FILE [OLD] NEW", "another name for the file, or for a column, a table or a database in it", "vcol mv shop.vcol store.vcol: its programs and rights (.qvcol), its history and its signatures go along.", co_mv, 2, 3, CF_CHANGES, c_mv},
    {"cp", "Change", "FILE NEW", "copy a file, or some rows and columns of it", NULL, co_cp, 2, 2, 0, c_cp},
    {"merge", "Change", "NEW FILE...", "one file with the rows of several", NULL, co_cp, 2, ANY, CF_FILES, c_merge},
    {"split", "Change", "FILE PREFIX -n ROWS", "several files with N rows each", NULL, co_split, 2, 2, 0, c_split_cmd},
    {"touch", "Change", "FILE...", "the time of a file becomes now", NULL, co_none, 1, ANY, CF_FILES, c_touch},
    {"import", "Convert", "SOURCE FILE", "CSV, JSON lines, Excel, a dump, trees or graphs -> .vcol", "Also files with saved objects of other languages: pickle and marshal of Python, serialized objects of Java, V8 and Go (gob). They are\nread as data and nothing in them is ever run. --from pickle, marshal, java, v8 or gob, when the name does not say it.", co_import, 2, 2, 0, c_import},
    {"export", "Convert", "FILE [TARGET]", ".vcol -> CSV, JSON lines, Excel, a dump, trees or graphs", "vcol export shop.vcol shop.sql --to postgres", co_export, 1, 2, 0, c_export},
    {"init", "Databases", "FILE", "a new database file, or one out of a plain file", NULL, co_init, 1, 1, 0, c_init},
    {"db", "Databases", "FILE [WHAT ...]", "the databases of a file", "list, create NAME, drop NAME, rename NAME NEW, attach OTHER.vcol, detach NAME NEW.vcol, wal on|off, to-plain TABLE NEW.vcol", co_db, 1, 4, CF_CHANGES, c_db_cmd},
    {"backup", "Databases", "FILE NEW", "a copy while others work with it", NULL, co_none, 2, 2, 0, c_backup},
    {"vacuum", "Databases", "FILE [NEW]", "give free space back", NULL, co_none, 1, 2, CF_CHANGES, c_vacuum},
    {"work", "Databases", "[FILE]", "many tasks at once, each line one as JSON", "A line: {\"op\":\"append\",\"path\":\"sales.vcol\",\"rows\":[{\"id\":7}]}. Without FILE they come from standard input. Every result is a line as soon as it is there.\nChanges of one file are done in the order of the lines. The tasks and their options stand in workers/workport.h.", co_work, 0, 1, 0, c_work},
    {"checkpoint", "Databases", "FILE", "what is in the WAL goes into the file", NULL, co_none, 1, 1, 0, c_checkpoint},
    {"rules", "Databases", "FILE [JSON]", "show or replace the rules of a table: keys, checks, defaults", NULL, co_rules, 1, 2, CF_CHANGES, c_rules},
    {"note", "Databases", "FILE [JSON]", "what is kept beside the file about a table or the database", NULL, co_note, 1, 2, CF_CHANGES, c_note_cmd},
    {"dataset", "Databases", "FOLDER [WHAT ...]", "a folder of files as one table with its states", "list, read, add FILE..., remove FILE..., compact, vacuum, files. Files are named from FOLDER on.\n\n"
        "  vcol dataset logs files -w \"day >= 2026-12-01\"      files below folders such as day=2026-12-30, by these names alone\n"
        "  vcol dataset sales read -w \"price >= 10\" --sort \"day desc, id\" --rows 20      row: its number in the whole dataset", co_dataset, 1, ANY, 0, c_dataset},
    {"tidy", "Databases", "FOLDER [PATTERN]", "remove, move or compact files by their age", "Without --remove, --move or --compact it only lists them; without --yes nothing is changed. Files of a dataset, of partitions or of versions are never touched.\n\n"
        "  vcol tidy logs \"*.vcol\" --days 30 --move old --yes", co_tidy, 1, 2, CF_CHANGES, c_tidy},
    {"log", "Versions", "FILE", "the versions that were kept (--keep)", NULL, co_log, 1, 1, 0, c_log},
    {"restore", "Versions", "FILE VERSION | FILE --undo", "back to what it was before a change", NULL, co_restore, 1, 2, CF_CHANGES, c_restore},
    {"fold", "Versions", "FILE", "write changes into the columns, for faster reading", NULL, co_fold, 1, 1, CF_CHANGES, c_fold},
    {"versions", "Versions", "FILE", "list, delete or pack versions", NULL, co_versions, 1, 1, CF_CHANGES, c_versions},
    {"scope", "Versions", "FILE [NAME]", "name some rows and columns, for versions of their own", NULL, co_scope, 1, 2, CF_CHANGES, c_scope},
    {"verify", "Safety", "FILE...", "is every byte as it was written?", NULL, co_verify, 1, ANY, CF_FILES, c_verify},
    {"repair", "Safety", "FILE", "say what is damaged, and mend it with --fix", NULL, co_repair, 1, 1, 0, c_repair},
    {"sum", "Safety", "FILE...", "SHA-256 of files, as sha256sum writes it", NULL, co_sum, 1, ANY, CF_FILES, c_sum},
    {"keygen", "Safety", "NAME", "a pair of keys, NAME.key and NAME.pub", NULL, co_keygen, 1, 1, 0, c_keygen},
    {"sign", "Safety", "FILE -k KEY", "sign a file", NULL, co_sign, 1, 1, 0, c_sign},
    {"check", "Safety", "FILE -k KEY", "is the signature or the seal right?", "It finds out what the file has. Without --key it asks for the password of a seal.\n"
        "Ends with 0: right, 6: wrong or none there, 3: sealed, but the key does not fit.", co_check, 1, 1, 0, c_check},
    {"seal", "Safety", "FILE [NEW]", "close a file so that every change is found, or encrypt it",
        "  vcol seal sales.vcol                                     asks for a password; the file stays readable by all\n"
        "  vcol seal sales.vcol --key me.key                        whoever has me.pub can check it, only me.key can seal it (vcol keygen me --pq)\n"
        "  vcol seal sales.vcol sales.vcolx --hide                  a new file, encrypted with a password\n"
        "  vcol seal sales.vcol sales.vcolx --hide --key me.key --to bob.pub\n"
        "  vcol seal sales.vcol sales.vcolx --secret-file s.secret  the older way: encrypted, with no seal inside\n"
        "  vcol seal sales.vcol --hide-structure                    names, types and statistics are encrypted, the values stay as they are\n"
        "  vcol seal sales.ptn.lku --key me.key                     a table in several files, with all of them; --hide-structure hides that of all\n\n"
        "A sealed file is not changed without the key: give it to the command that changes (vcol append sales.vcol new.csv --seal-key me.key), or take the seal off with vcol unseal.\n"
        "With --seal-key or --seal-password a command that reads compares everything with the seal before it uses it, and reads hidden and encrypted files too. sql, shell, db, archive and\n"
        "import change a sealed file with --seal-change. A change that fails, or a crash in the middle of it, leaves the file as it was, with its old seal.", co_seal, 1, 2, 0, c_seal},
    {"unseal", "Safety", "FILE [NEW]", "take a seal off, or decrypt",
        "  vcol unseal sales.vcol                                   asks for the password; --key me.pub when it was sealed with a key\n"
        "  vcol unseal sales.vcolx sales.vcol                       with a password\n"
        "  vcol unseal sales.vcolx sales.vcol --key bob.key --from me.pub\n\n"
        "The seal is checked before it goes, but not every byte of the data: vcol check does that.", co_unseal, 1, 2, 0, c_unseal},
    {"perms", "Safety", "FILE...", "what may be done with a file: read, append, delete ..",
        "  vcol perms sales.vcol                    rwacduvp: all is allowed\n"
        "  vcol perms sales.vcol --deny d           nothing can be deleted any more\n"
        "  vcol perms sales.vcol --set readonly     only reading, versions and partitions\n"
        "  vcol perms sales.ptn.lku --deny u        all files of a set\n\n"
        "r read, w write (without it a c d u count for nothing), a append rows, c create columns, tables and entries, d delete, u update, v versions, p partitions.\n"
        "They keep programs from mistakes, not people from the file: who may write it can change them. Against people: vcol seal, or the permissions of the system.", co_perms, 1, ANY, CF_FILES, c_perms},
    {"audit", "Safety", "verify FILE", "is an audit trail whole and unchanged?", NULL, co_audit, 2, 2, 0, c_audit},
    {"ver", "Versions", "FILE [WHAT ...]", "versions of any file, kept beside it; of a dataset also branches, like dev and main", "For any file (report.docx, photo.jpg, film.mp4): init, commit, log, status, show, compare, back, export, drop, follow, label, keep, verify,\nclean, rebuild. Its versions stand in the folder report.docx.kept.\nFor tables and databases all of these:\ninit, status, log, show, tables, compare, who, verify, commit, branch, switch, path, stash, discard, merge, conflicts, resolve,\n"
        "finish, stop, rebase, pick, revert, squash, reset, label, export, complete, keep, clean, limits, rebuild\n\n"
        "  vcol ver sales.vcol init                            version 1 on main\n"
        "  vcol ver sales.vcol branch dev                      copies nothing\n"
        "  vcol set sales.vcol@dev price=12.5 -w \"id = 7\"     changes the working file of dev\n"
        "  vcol ver sales.vcol commit dev -m \"new price\"       only what changed is stored\n"
        "  vcol ver sales.vcol merge dev --into main\n"
        "  vcol cat sales.vcol@dev~1                           every command that reads takes @branch, @7, @label, @dev~2, @dev:work\n\n"
        "Options stand behind FILE; vcol ver FILE WHAT --help lists them. The versions inside one file are something else: vcol log, vcol restore.", co_none, 0, ANY, CF_RAW, c_ver},
    {"archive", "Archives", "FILE [WHAT ...]", "a whole folder as one small file, read and changed while it stays packed", "pack FOLDER, unpack FOLDER [PATH...], list [PATH], find PATTERN, grep TEXT [PATH], cat PATH...,\n"
        "put FROM [PATH], rm PATH..., mv OLD NEW, info, test, clean, repack [NEW]\n\n"
        "  vcol archive docs.vcol pack docs                    every file comes back byte for byte; that is proved before the file is there\n"
        "  vcol archive old.vcol pack old.zip                  what is in a .zip, .tar, .tar.gz or .tar.zst\n"
        "  vcol archive docs.vcol cat notes/plan.md            only what it needs is unpacked\n"
        "  vcol archive docs.vcol find \"**/*.md\"              * stays in one folder, ** does not\n"
        "  vcol archive docs.vcol put plan.md notes/plan.md    adds or replaces; put - PATH reads standard input\n"
        "  vcol archive docs.vcol unpack out notes             the folder out gets notes and all in it\n\n"
        "PATH is a path inside the archive, with / between its parts. What rm and put take away has left the file when the command ends;\n"
        "copies and backups still have it. repack: no other program may have the file open.\n"
        "--untrusted: for list, find, grep, cat, unpack, info and test of an archive from somebody else. A process that can do nothing\n"
        "else unpacks it (Linux); names that lead out of the folder are refused as always.", co_archive, 1, ANY, CF_CHANGES, c_archive},
    {"tui", "Look", "[FOLDER|FILE]", "all of this on the whole terminal, with keys and the mouse", "It needs the program vcol-tui beside vcol or in a folder of PATH. F1 or ? shows its keys.", co_tui, 0, 1, 0, c_tui},
    {"app", "Databases", "[FOLDER|FILE ...]", "the files of these folders in a window, or in a browser on this computer",
        "When the desktop program (vcol-desktop) lies beside this one, that is opened, without any address. Otherwise, and with --browser, --port, --idle, --of or --key:\n"
        "it opens in a window of its own when Chrome, Edge or Chromium is there, else in a tab of the browser (--tab: always). A FILE is opened at once.\nIt also shows the address, which works once, for 30 seconds, and only here. The variable BROWSER names another program.\nNobody else on the network can reach it. It ends 30 seconds after the last\npage was closed (--idle N: N seconds).\n"
        "When there is a file of users (vcol users), it asks for the password of that file here, and everybody who opens the page has to sign in and can do only what their permissions allow.\n"
        "vcol users may change them while it runs; that counts at the next question. Who does nothing for 30 minutes is signed out (policy idle_minutes).", co_app, 0, 16, CF_CHANGES, c_app},
    {"users", "Safety", "WHAT [NAME]", "who may sign in, in one encrypted file",
        "  vcol users init                        makes ucred.vcol in the data folder of Vcol and asks for its password (12 bytes or more), or --key NAME.key\n"
        "  vcol users add ann --email ann@example.org --permissions \"select, insert\"      asks for the password of Ann; prints the number\n"
        "  vcol users add bob --oauth-issuer https://accounts.example.com --oauth-subject 1234      no password\n"
        "  vcol users set ann --off               also --password, --permissions, --policies, --name ..\n"
        "  vcol users list [NAME], remove NAME, check NAME (is the password right?), rekey, path\n"
        "  vcol users provider NAME --oauth-issuer https://.. --client-id ID      who has an account there can sign in to vcol app with it, once it is linked\n"
        "  vcol users protect shop.vcol          encrypts the database where it stands: only vcol app opens it from then on, no other program and no other command (unprotect FILE)\n\n"
        "--permissions: rights for all files, or on some, by whole paths, with ; between them:\n"
        "  \"select on \\\"/data/*\\\"; all on \\\"/data/shop.vcol\\\"; insert on \\\"/data/log.vcol#main.events\\\"\"      a folder with all in it, a file, a table (#DATABASE or #DATABASE.TABLE)\n"
        "Names of tables that a user has no rights on are not shown. A program in the database never does more than the user who calls it may do. users: may change the users, also in vcol app: that is all power.\n\n"
        "The file is decrypted only in memory. Whoever loses its password or key loses the file: there is no other way in, and no way into the databases that were protected with it. Keep a copy.", co_users, 1, 2, 0, c_users},
    {"fs", "Databases", "FILE WHAT ...", "folders and files inside one file, with rights and versions", c_fs_help, co_fs, 2, 66, 0, c_fs},
    {"mount", "Databases", "FILE FOLDER", "such a file as a folder or drive of this computer", NULL, co_mount, 2, 2, 0, c_mount},
    {"unmount", "Databases", "FOLDER", "ends that", NULL, co_none, 1, 1, 0, c_unmount},
    {"mounts", "Databases", "", "what is mounted", NULL, co_none, 0, 0, 0, c_mounts_all},
    {"lists", "Safety", "[WHAT] [NAME]", "which programs Vcol may start, and which never", c_lists_help, co_lists, 0, 2, 0, c_start_lists},
    {"addon", "Safety", "WHAT ...", "decoders, finders and functions that you bring along", c_addon_help, co_addon, 1, 67, 0, c_addon},
    {"net", "Databases", "WHAT ...", "Vcol files on another machine, encrypted",
        "Both sides have keys: vcol keygen NAME --pq. The server lists the fingerprints it lets in, a line for each: FINGERPRINT RIGHTS [FOLDER].\n"
        "RIGHTS: r read, w change, u send files, f follow a database as a copy.\n\n"
        "  vcol net serve data --key server.key --clients clients.txt --listen :8266\n"
        "  vcol net serve data --key server.key --users          those of vcol users; protected databases cannot be served\n"
        "  vcol net ls     host --key me.key --server server.pub\n"
        "  vcol net get    host sales.vcol                     the file comes here, or to -o FILE (net put host sales.vcol sends it)\n"
        "  vcol net sql    host shop.vcol \"select count(*) from orders\"      runs there\n"
        "  vcol net work   host '{\"op\":\"append\",\"path\":\"sales.vcol\",\"rows\":[{\"id\":7}]}'      any task of vcol work that touches files there only\n"
        "  vcol net follow host shop.vcol copy.vcol two        a live copy (there once: vcol replica shop.vcol init one)\n"
        "  vcol net cat    host sales.vcol -c id,price -n 20   its rows, without the file: only the parts that are needed come here\n"
        "  vcol net ping   host\n\n"
        "All but serve need --key and --server. Send files (u) only to and from people whose files you would open: they are read there as your own are.\n"
        "The way the two sides meet is our own and was not examined by others yet: keep it behind a VPN or a firewall when it matters.", co_net, 1, 5, CF_CHANGES, c_net},
    {"history", "Look", "FILE [on|off|state|list|discard]", "what was done to a file, the newest first", "A file has no history until 'vcol history FILE on'. It is kept in the Config.vcol of the folder, as FILE.hist, and never inside the file.", co_hist, 1, 2, 0, c_hist},
    {"id", "Look", "[new] FILE", "which file it is, whatever it is called", "Every file has a uid from its first day on. What belongs to a file in Config.vcol is found by it, also after the file got another name by hand.\n\n"
        "  vcol id shop.vcol\n"
        "  vcol id new copy.vcol                   one of two copies made by hand becomes a file of its own; its pages and programs are copied", co_none, 1, 2, CF_CHANGES, c_id},
    {"filelog", "Look", "FILE [on|off|state|list|discard]", "what was done with a file and how that went, the newest first", "Opened, commands that ran, saved, slow, refused, failed, with times and codes of errors; never values or texts of commands. A file has no log until 'vcol filelog FILE on'. It is kept in the Config.vcol of the folder, 16 MiB and 30 days at most.\nWho changed what: vcol history. The versions of a table: vcol log.", co_filelog, 1, 2, 0, c_filelog},
    {"describe", "Look", "FILE [list|get N|set KIND NAME JSON|drop N]", "titles, tags, views and searches of an archive, of versions, of a file system", "They lie in Config.vcol and go along with cp, mv and backup. Nothing in them runs.\n\n"
        "  vcol describe backup.vcol set entry 2026/plan.txt '{\"title\":\"The plan\",\"tags\":[\"work\"]}'\n"
        "  vcol describe sales.vcol set branch 2 '{\"title\":\"Trials\"}'    a branch, a version, a file of a file system: by its number\n"
        "  vcol describe backup.vcol --check", co_describe, 1, 5, 0, c_describe},
    {"autosave", "Look", "[FILE] [on|off|reset|show]", "when changes that wait are saved", "Changes wait in memory where a file system is mounted, and in the app until they are saved. Without FILE: the default for all files that have no times of their own.\n"
        "The times of a file go with it, into copies, backups and packages; the default is one of this account.\n\n"
        "  vcol autosave shop.vcol                 how it is\n"
        "  vcol autosave shop.vcol --after 5s --every 2m\n"
        "  vcol autosave shop.vcol off             only when somebody saves, closes or ends it\n"
        "  vcol autosave shop.vcol reset           the default again\n\n"
        "What a commit or fsync has confirmed is on the disk in any case. An open transaction is never committed by it.", co_autosave, 0, 2, 0, c_autosave},
    {"config", "Look", "[WHAT] [FOLDER|NAME] [FILE]", "what lies in the Config.vcol of a folder", "Config.vcol holds what belongs to the data beside it: programs, pages, histories, lookup files, signatures and notes. Vcol reads and writes it by itself.\n\n"
        "  vcol config                             what is in it, and which data each file belongs to\n"
        "  vcol config check data                  the checks of each kind; 1 when something is wrong\n"
        "  vcol config out  sales.qvcol copy.qvcol a copy as a file of its own\n"
        "  vcol config take sales.qvcol            what lies beside the data goes in (--replace: also over a different one)\n"
        "  vcol config rename a.dvcol b.dvcol      from now on it belongs to b.vcol\n"
        "  vcol config drop old.dvcol              removes it: a history, or what belongs to data that are not there any more\n"
        "  vcol config tidy                        closes the holes (--gone: removes all that belongs to data that are not there any more)", co_config, 0, 3, CF_CHANGES, c_config},
    {"pkg", "Convert", "[list|check|unpack|join] FILE...", "data and all that belongs to them as one file, to send or keep", "A package holds the data, from Config.vcol what belongs to them (programs, pages, history), their versions, and logs if you say so. It is never changed.\n\n"
        "  vcol pkg sales.vcol                     makes sales.pkg.vcol. Others can go on working meanwhile\n"
        "  vcol pkg data -o march.pkg.vcol         a folder: all Vcol files in it and below\n"
        "  vcol pkg big.vcol --part 2G             big-1-of-4.pkg.vcol ..; all parts in one folder are read as one\n"
        "  vcol pkg list march.pkg.vcol            what is in it, and which state of the data\n"
        "  vcol pkg check march.pkg.vcol           every byte; 1 when something is wrong\n"
        "  vcol pkg unpack march.pkg.vcol [FOLDER] checks all of it first, and writes over nothing\n"
        "  vcol pkg join big-1-of-4.pkg.vcol big.pkg.vcol\n\n"
        "A package with one file can be read like that file: vcol head sales.pkg.vcol. Nothing in a package runs; its programs have to be approved after unpacking.", co_pkg, 1, 1000, CF_FILES, c_pkg},
    {"pages", "Look", "FILE", "its summaries, inputs, sheets and pages", "They lie in Config.vcol, as NAME.dvcol, and go along with cp, mv and backup.\nvcol pages shop.vcol --check", co_pages, 1, 1, 0, c_pages},
    {"md", "Look", "FILE", "Markdown with formulas, as a page", "vcol md README.md\nvcol md notes.md --html notes.html\nFILE may lie in an archive, a file system or a cell: 'backup.vcol::2026/notes.md', 'files.vcol::data[7]'.", co_md, 1, 1, 0, c_md},
    {"lines", "Look", "FILE", "lines of a text of any size and encoding", "vcol lines server.log --line 1000000 -n 50\nvcol lines old.txt --as windows-1252\nvcol lines server.log --find timeout -i\nFILE may lie in an archive, a file system or a cell: 'backup.vcol::2026/notes.txt'.", co_text, 1, 1, 0, c_text_cmd},
    {"hex", "Look", "FILE", "the bytes of any file", "vcol hex photo.jpg --at 0x100 --length 256\nvcol hex game.bin --find \"4D 5A ?? 00\"\nvcol hex game.bin --set 0x10=4D5A --backup\nFILE may lie in an archive, a file system or a cell: 'backup.vcol::2026/photo.jpg'.", co_hex, 1, 1, 0, c_hex_cmd},
    {"docx", "Look", "FILE", "a Word file, as a page", "vcol docx letter.docx\nvcol docx letter.docx --html letter.html\nMacros are never run. FILE may lie in a .vcol: 'backup.vcol::2026/letter.docx'.", co_docx, 1, 1, 0, c_docx},
    {"pdf", "Look", "FILE", "the text of a PDF file, or a page as a picture", "vcol pdf report.pdf --page 3\nvcol pdf report.pdf --find budget -i\nvcol pdf report.pdf --page 1 --svg page.svg\nScripts in it are never run. FILE may lie in a .vcol: 'backup.vcol::2026/report.pdf'.", co_pdf, 1, 1, 0, c_pdf},
    {"data", "Look", "FILE", "a table of another program: CSV, Excel, JSON, Parquet", "vcol data sales.xlsx --sheet 2 --rows 20\nvcol data sales.parquet --info\nNothing is converted or changed; vcol import makes a .vcol of it. FILE may lie in a .vcol: 'backup.vcol::2026/sales.csv'.", co_data, 1, 1, 0, c_data},
    {"media", "Look", "FILE", "a picture, sound or film: what it is, and small changes", "vcol media photo.jpg --notes\nvcol media photo.jpg --do '{\"do\":\"turn\",\"degrees\":90}' --do '{\"do\":\"resize\",\"width\":800}' --save small.png\nvcol media song.flac --do '{\"do\":\"keep\",\"from\":0,\"to\":30}' --save start.mp3\nvcol media photo.jpg --do '{\"do\":\"strip\"}' --save clean.jpg\nFILE stays as it is. FILE may lie in a .vcol: 'backup.vcol::2026/photo.jpg'.", co_media, 1, 1, 0, c_media},
    {"search", "Search", "PATTERN FILE...", "a pattern in files of any kind, archives, file systems, tables and versions", "vcol search timeout server.log\nvcol search \"user=\\d+ .*(fail|refus)\" backup.vcol --name \"*.log\"\nvcol search needle shop.vcol -t orders\nvcol search \"4D 5A ?? 00\" game.bin --hex\nvcol search budget report.pdf notes.docx\nvcol search secret files.vcol --versions\n"
        "What a file is stands in its first bytes. (a|b) [a-z] \\d \\w \\p{L} ^ $ \\b * + ? {2,5} (?i) (?=..) (?<=..) \\1 (?>..) *+. No pattern hangs: one with \\1, (?>) or *+ that needs too many steps ends and says so.\nWord and PDF files are searched by their words, also inside. Ends with 1 when there is none.", co_search, 2, ANY, 0, c_search},
    {"open", "Look", "FILE", "a file in another program of this computer", "vcol open 'backup.vcol::2026/plan.psd'                    which programs there are\nvcol open 'backup.vcol::2026/plan.psd' --app ID --edit      a copy is opened there; its number is printed\nvcol open --take NUMBER                                    what was saved goes back into the .vcol\nvcol open --close NUMBER\n\n"
        "A program is only started when --app names it. Files that would run themselves are never opened.", co_open, 0, 1, 0, c_open_cmd},
    {"tables", "Look", "FILE", "the tables of a file and how many rows they have", "A plain .vcol file can hold several tables, a database file as well. -t NAME says which one a command means.", co_tables, 1, 1, CF_FILES, c_tables_of},
    {"external", "Convert", "[list | link NAME [PATH] | unlink NAME]", "use the LibreOffice, ffmpeg or git of this computer", "vcol external                                   which ones are there, and which may be used\nvcol external link libreoffice\nvcol external link ffmpeg /opt/ffmpeg/bin/ffmpeg\nvcol external unlink ffmpeg\n\n"
        "NAME: libreoffice, ffmpeg or git (2.40 or newer; for code in a file system). Vcol does not come with them and does not fetch them: https://www.libreoffice.org, https://ffmpeg.org, https://git-scm.com. Until one is linked it is never used. Their licences, and patents on formats, are between you and them.", co_none, 0, 3, 0, c_external},
    {"dev", "Convert", "FILE WHAT FOLDER [WORDS] | tools | on NAME [PATH] | off NAME", "check, build, test and run code in a file system, with your compilers", "Vcol comes with no compiler and no language. It uses those that you have installed and switched on:\n"
        "  vcol dev                               which ones are there\n  vcol dev on all                        or: on rust, on gcc /opt/gcc/bin/gcc\n\n"
        "  vcol dev my.vcol languages /code       what is in the folder, and a proposal for its code.yaml\n"
        "  vcol dev my.vcol trust /code           building is running: look at the files first\n"
        "  vcol dev my.vcol build /code\n  vcol dev my.vcol test /code\n  vcol dev my.vcol run /code --file hello.c -- first second\n  vcol dev my.vcol task /code NAME       a task of code.yaml\n"
        "  vcol dev my.vcol keep /code app bin/app     from the copy into the file; nothing else comes back\n\n"
        "code.yaml names languages, versions, libraries and tasks in one place:\n"
        "  vcol dev my.vcol lock /code python     the versions and hashes of the libraries\n  vcol dev my.vcol plan /code            what is there and what would be fetched\n  vcol dev my.vcol install /code         shows the same, asks, and fetches it\n\n"
        "Everything runs in a copy, without the network and without seeing your other files. Ends with 1 when the build or a test failed.\n"
        "  vcol dev clean                         all copies and all that was installed\n  vcol dev allow USER | forbid USER | builders     who may build here over vcol app", co_dev, 0, ANY, 0, c_dev},
    {"office", "Convert", "FILE NEW", "documents, sheets and slides into other formats, with your LibreOffice", "vcol office letter.odt letter.pdf\nvcol office old.xls new.xlsx\nvcol office slides.pptx slides.pdf --force\nvcol office --kinds\nFirst: vcol external link libreoffice. Macros are switched off; files with a password cannot be read.", co_office, 0, 2, 0, c_office},
    {"ffmpeg", "Convert", "FILE [NEW]", "sound, films and pictures, with your ffmpeg", "vcol ffmpeg film.mkv                             what is in it\nvcol ffmpeg film.mkv film.webm --width 1280\nvcol ffmpeg film.mp4 part.mp4 --from 1:30 --length 20 --video copy --audio copy\nvcol ffmpeg film.mp4 picture.png --from 12.5\nvcol ffmpeg --codecs\nFirst: vcol external link ffmpeg.", co_ffmpeg, 0, 2, 0, c_ffmpeg},
    {"pack", "Convert", "NEW.vcol [NAME=]FILE...", "several files as one plain file with a table for each", "FILE: a .vcol file. It gives all its tables; a table is called like its file, or NAME.\nvcol import data.csv all.vcol -t NAME adds a table from another kind of file, vcol rm all.vcol --drop -t NAME takes one out.", co_pack, 2, ANY, CF_CHANGES, c_pack},
    {"unpack", "Convert", "FILE FOLDER", "every table of a plain file as a file of its own", NULL, co_unpack, 2, 2, CF_CHANGES, c_unpack},
    {"partitions", "Convert", "WHAT SET.ptn.lku [TABLE [FILE]]", "tables cut into many files", "WHAT: list, create, add, pack, append, update, delete, read, export, where, limits, clean, rebuild\n\n"
        "  vcol partitions add    sales.ptn.lku orders orders.csv --rows 1M              files of a million rows; makes the set when it is not there\n"
        "  vcol partitions add    sales.ptn.lku visits visits.vcol --column day --unit month\n"
        "  vcol partitions add    sales.ptn.lku photos photos.vcol --column-sets \"id,name;photo\"\n"
        "  vcol partitions pack   sales.ptn.lku shops.vcol towns=t.vcol                    all their tables into one file of the set\n"
        "  vcol partitions append sales.ptn.lku orders more.jsonl\n"
        "  vcol partitions update sales.ptn.lku orders prices.csv --start 500             rows 500, 501, .. by id; only the columns of the file\n"
        "  vcol partitions read   sales.ptn.lku orders --start 2000000 --count 20 -c id,price\n"
        "  vcol partitions read   sales.ptn.lku orders -w \"price >= 10\" --sort \"price desc\" --count 20\n"
        "  vcol partitions where  sales.ptn.lku orders --ids 7,2000001                    which files have them\n"
        "  vcol partitions export sales.ptn.lku orders all.vcol\n"
        "  vcol partitions list   sales.ptn.lku\n\n"
        "FILE: .vcol, .csv, .jsonl or .xlsx. Every file of a set is a whole .vcol file. A row keeps its id for good; its number is what a person counts. 1M here is 1,048,576.", co_partitions, 2, ANY, CF_CHANGES, c_partitions},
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
    {"icon", "Program", "[on|app|off|state]", "the logo of Vcol as the icon of .vcol files, and opening them with Vcol", "on      files that end with .vcol get the logo as their icon: for this user, on this computer\napp     the same, and: .vcol and .qvcol files open with vcol app, which also stands in the start menu\noff     takes away what \"on\" and \"app\" wrote\nstate   on, app or off\n\nNot on macOS: there only an app can do it.", co_none, 0, 1, 0, c_icon},
    {"version", "Program", "", "the version of this program", NULL, co_version, 0, 0, 0, c_version},
    {"commands", "Program", "[WHAT [NAME] ...]", "names of your own for commands, several as one, and commands that are frozen", c_commands_help, co_commands, 0, ANY, 0, c_commands},
    {"pc", "Look", "drives|ls|info|size|copy [PATH]...", "the drives and folders of this computer, and copies between them and Vcol", c_pc_help, co_pc, 1, ANY, 0, c_pc},
    {"settings", "Program", "[WHAT] [NAME [VALUE]] ...", "how it looks, what it logs and keeps, what it may do", c_settings_help, co_settings, 0, ANY, 0, c_settings},
    {"setup", "Program", "[FOLDER]", "the folder config/ with the files that you can change", c_setup_help, co_setup, 0, 1, 0, c_setup},
};
/* the commands in the order of vcol help. Those of the query program (db/cli) stand before "step" */
static const CCmd *c_nth(size_t k) {
    static size_t at;
    uint32_t n;
    const CCmd *q = vq_commands(&n);
    while (strcmp(c_cmds[at].name, "step")) at++;
    if (k < at) return &c_cmds[k];
    if (k < at + n) return &q[k - at];
    k -= n;
    return k < sizeof c_cmds / sizeof *c_cmds ? &c_cmds[k] : NULL;
}
static const CCmd *c_cmd(const char *name) { const CCmd *c; for (size_t k = 0; (c = c_nth(k)); k++) if (!strcmp(c->name, name)) return c; return NULL; }
static int c_cmd_changes(void) {
    if (c_name && !strcmp(c_name, "query")) return 0;                  /* what it changes is refused where the file is written */
    const CCmd *c = c_name ? c_cmd(c_name) : NULL; return !c || c->flags & CF_CHANGES;
}

/* ================================================================ help */

static int c_unknown(const char *name) {                               /* the nearest name: letters that differ, at most 2 */
    const char *best = NULL;
    size_t least = 3, n = strlen(name);
    const CCmd *c;
    for (size_t k = 0; n < 30 && (c = c_nth(k)); k++) {
        size_t m = strlen(c->name), row[32];
        for (size_t j = 0; j <= m; j++) row[j] = j;
        for (size_t i = 1; i <= n; i++) { size_t was = row[0]; row[0] = i; for (size_t j = 1; j <= m; j++) { size_t t = row[j], x = was + (name[i - 1] != c->name[j - 1]); if (row[j - 1] + 1 < x) x = row[j - 1] + 1; if (t + 1 < x) x = t + 1; row[j] = x; was = t; } }
        if (row[m] < least && row[m] < m) { least = row[m]; best = c->name; }
    }
    return best ? c_usage("there is no command '%s'. Is it '%s'?", name, best) : c_usage("there is no command '%s'", name);
}
static int c_own_help(const char *name);                               /* utils/cmd/commands.c, below */
static void c_own_list(FILE *f, const char *cur);
static int c_help(CArgs *a) {
    if (a && a->n) { const CCmd *c = c_cmd(a->pos[0]); if (c_own_help(a->pos[0])) return CX_OK; if (c) return c_help_of(c); c_name = NULL; return c_unknown(a->pos[0]); }
    FILE *f = c_file ? c_file : stdout;
    const char *group = "";
    fputs("vcol COMMAND [OPTIONS] FILE ...    works on .vcol files, and on nothing else\n", f);
    const CCmd *c;
    for (size_t k = 0; (c = c_nth(k)); k++) {
        if (strcmp(group, c->group)) fprintf(f, "\n%s\n", group = c->group);
        fprintf(f, "  %-12s%s\n", c->name, c->what);
    }
    c_own_list(f, NULL);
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
    for (const char *p = s; *p; p++) if ((uint8_t)*p < 128 && !(*p >= '0' && *p <= '9') && !((*p | 32) >= 'a' && (*p | 32) <= 'z') && !strchr("_$.#-", *p)) return;      /* what a shell would take apart is not offered */
    int n = snprintf(t, sizeof t, "%s%s", before, s);
    if (n > 0 && (size_t)n < sizeof t && !strncmp(t, cur, strlen(cur))) puts(t);
}
static int c_complete(int argc, char **argv) {
    const char *cur = argc && argv[0][0] == '=' ? argv[0] + 1 : "";
    if (argc < 2) { for (size_t k = 0; c_nth(k); k++) c_offer("", c_nth(k)->name, cur); c_own_list(NULL, cur); return CX_OK; }
    const CCmd *c = c_cmd(argv[1]);
    const char *last = argv[argc - 1];
    if (!c) return CX_OK;
    if (!strcmp(c->name, "help") && argc == 2) { for (size_t k = 0; c_nth(k); k++) c_offer("", c_nth(k)->name, cur); return CX_OK; }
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

static int c_run(CArgs *a);
#include "../utils/cmd/commands.c"
static int c_run(CArgs *a) {
    char err[512] = "";
    CDest d;
    if (a->cmd->run == c_net && a->n == 3 && !strcmp(a->pos[0], "get")) for (uint32_t k = 0; k < a->nv; k++) if (!strcmp(a->v[k].o->name, "output")) {      /* the file itself is what comes */
        a->pos = (const char **)c_more(a->pos, (a->n + 1) * sizeof *a->pos);
        a->pos[a->n++] = a->v[k].val;
        memmove(a->v + k, a->v + k + 1, (--a->nv - k) * sizeof *a->v);
        break;
    }
    static const char *const kept[] = {"list", "check", "unpack", "join"}; int packs = a->cmd->run == c_pkg && a->n; for (int k = 0; k < 4 && packs; k++) packs = strcmp(kept[k], a->pos[0]) || (a->n < 2 && vu_exists(a->pos[0]) == 1);
    if (packs) for (uint32_t k = 0; k < a->nv; k++) if (!strcmp(a->v[k].o->name, "output")) { c_pkg_to = a->v[k].val; memmove(a->v + k, a->v + k + 1, (--a->nv - k) * sizeof *a->v); break; }      /* the package itself */
    int rc, r = c_dest_open(a, &d);
    if (r) return r;
    if (c_has(a, "metrics")) {                                         /* the library counts while its log runs; VCOL_LOG may have started it */
        vcol_log_config l;
        memset(&l, 0, sizeof l);
        l.size = sizeof l; l.no_output = 1; l.sync = 1;
        if ((r = vcol_log_init(&l, err, sizeof err)) && r != VU_E_EXISTS) c_note("--metrics: %s", err);
    }
    const int help = c_has(a, "help"), strange = c_in_strange; for (uint32_t k = 0; k < a->nv; k++) if (!strcmp(a->v[k].o->name, "untrusted")) c_in_strange = 1;
    int seals = 0;
    for (uint32_t k = 0; k < a->nv; k++) seals |= !strncmp(a->v[k].o->name, "seal-", 5);
    const int change = c_has(a, "seal-change"), around = seals && (change || ((a->cmd->flags & CF_CHANGES) && !c_has(a, "untrusted")));
    c_seal_args = seals && !around ? a : NULL;
    rc = help ? CX_OK : c_held(a);
    if (!rc && !help) rc = c_ver_names(a);
    if (!rc) rc = help ? c_help_of(a->cmd) : around ? c_seal_run(a) : !seals || c_has(a, "untrusted") ? c_go(a) : c_seal_mounts(a);
    if (!help && !rc && seals && !around && !c_has(a, "untrusted")) rc = c_go(a);
    c_seal_args = NULL;
    c_forget(c_pw_once); c_pw_once = NULL;
    c_seal_done();
    c_ver_done();
    if (rc && c_in_refused) rc = c_in_refused;
    c_in_refused = 0;
    if (!c_name || strcmp(c_name, "edit")) c_in_done();
    c_pkg_done();
    c_keys_free(&c_sealers);
    if (!help && rc == CX_OK) for (uint32_t k = 0; k < a->nv; k++) {       /* what was asked for and not done is said, also with --quiet */
        const char *n = a->v[k].o->name;
        if (!a->v[k].seen && !strncmp(n, "seal-", 5)) { fprintf(stderr, "vcol %s: --%s was not used: no seal was checked (vcol check does that)\n", a->cmd->name, n); if (rc < CX_USAGE) rc = CX_USAGE; }
        else if (!a->v[k].seen && strcmp(n, "table") && strcmp(n, "db")) fprintf(stderr, "vcol %s: --%s did nothing here\n", a->cmd->name, n);
        else if (!a->v[k].seen) { fprintf(stderr, "vcol %s: --%s was not used: this is the answer for the whole file\n", a->cmd->name, n); if (rc < CX_USAGE) rc = CX_USAGE; }
    }
    if (c_has(a, "metrics")) { WJBuf b = {NULL, 0, 0}; vcol_log_metrics(1, &b); fflush(stdout); fwrite(b.p, 1, (size_t)b.n, stderr); free(b.p); }
    c_in_strange = strange;
    return c_dest_close(&d, rc);
}
/* where this program is, for the locked process: --untrusted starts it again. Not known: files that are not in the safe class are refused then */
static void c_self(const char *said) {
    char p[4096] = "";
#if defined(__linux__)
    (void)said;
    snprintf(p, sizeof p, "%s", "/proc/self/exe");
#elif defined(__APPLE__)
    uint32_t n = sizeof p;
    (void)said;
    if (_NSGetExecutablePath(p, &n)) p[0] = 0;
#elif defined(__FreeBSD__)
    const int what[] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    size_t n = sizeof p;
    (void)said;
    if (sysctl(what, 4, p, &n, NULL, 0)) p[0] = 0;
#elif defined(__OpenBSD__)                                            /* the system does not tell: only when it was started by its path */
    char full[PATH_MAX];
    if (strchr(said, '/') && realpath(said, full)) snprintf(p, sizeof p, "%s", full);
#else
    (void)said;
#endif
    snprintf(c_program, sizeof c_program, "%s", p);
    if (p[0]) vcol_box_program(p);
}
int main(int argc, char **argv) {
    int rc;
    c_own.path = c_alias;
    vq_join(&c_own);
    c_start(&argc, &argv);
    c_self(argc ? argv[0] : "");
    c_addon_start();
    if (argc < 2) { c_help(NULL); rc = CX_USAGE; }
    else if (!strcmp(argv[1], "__box")) return vcol_box_serve();      /* safe/box.c: nothing else is done in this process */
    else if (!strcmp(argv[1], "__addon")) return vcol_addon_launch(argc - 2, argv + 2);      /* utils/addons/launch.c: the same */
    else if (!strcmp(argv[1], "__work")) return vcol_work_launch(argc - 2, argv + 2);      /* utils/addons/work.c: the same for compilers */
    else if (!strcmp(argv[1], "__complete")) { c_commands_start(); rc = c_complete(argc - 2, argv + 2); }
    else if (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) { c_commands_start(); rc = c_help(NULL); }
    else if (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-V")) rc = c_version(NULL);
    else {
        c_commands_start();                                          /* commands.json: names of somebody's own, and what is frozen */
        rc = c_command_line(argc - 1, argv + 1);
    }
    wk_end();                                                        /* tasks that go on */
    cln_end();                                                       /* old values leave the files this command changed */
    if (fflush(stdout) || ferror(stdout)) { if (errno != EPIPE) fprintf(stderr, "vcol: the output cannot be written: %s\n", strerror(errno)); if (rc <= CX_NONE) rc = CX_FAIL; }
    char err[256] = "";
    if (vcol_audit_stop(err, sizeof err)) { fprintf(stderr, "vcol: the audit trail: %s\n", err); if (rc <= CX_NONE) rc = CX_FAIL; }
    vcol_log_shutdown();
    return rc;
}
