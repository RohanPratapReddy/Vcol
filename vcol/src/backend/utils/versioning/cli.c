/* cli.c: the command line for external versions (design: .dmp/.versions/06). It only calls the public functions of versioning.h, reads options and prints.
 *
 *   A program of its own:        cc -std=gnu11 -O2 cli.c -lvcol -o vcol-ver              vcol-ver sales.vcol commit -m "new price"
 *   A part of the program vcol:  cmd/ver.c includes it (VCOL_VER_INSIDE)                 vcol ver sales.vcol commit -m "new price"
 *
 * Both are the same function, vv_main, so they cannot differ. It ends as all commands of vcol do (cmd/cmd.h, CX_*): 0 done, 1 nothing or something is different, 2 wrong use, 3 failed,
 * 4 not there, 5 busy or a conflict, 6 damaged, 7 not allowed, 8 the data does not fit.
 * Names, notes and values come from files: everything passes vv_clean before a terminal sees it. */
#ifndef VCOL_VER_INSIDE
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__MINGW32__) && !defined(__USE_MINGW_ANSI_STDIO)
#define __USE_MINGW_ANSI_STDIO 1
#endif
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <io.h>
#include <fcntl.h>
#else
#include <signal.h>
#include <unistd.h>
#endif
#endif
#include "versioning.h"
#include "../settings/settings.h"

/* ================================================================ options */

enum { VO_JSON, VO_QUIET, VO_YES, VO_HELP, VO_NOTE, VO_AUTHOR, VO_NAME, VO_MOST, VO_GRAPH, VO_ALL, VO_TABLE, VO_DB, VO_COLUMN, VO_ROW, VO_ROWS, VO_FULL, VO_CHECKPOINT, VO_FROM, VO_RENAME, VO_DELETE, VO_PROTECT, VO_CLOSE, VO_FORCE, VO_INTO, VO_OURS,
       VO_THEIRS, VO_DRY, VO_STOP, VO_FINISH, VO_ONTO, VO_LIST, VO_DAYS, VO_DEEP, VO_PURGE, VO_WHERE, VO_DIFFS, VO_PERCENT, VO_ECC, VO_N };
typedef struct { char c; const char *name, *arg /* NULL: a switch */, *help; } VvOpt;
static const VvOpt vv_opts[VO_N] = {
    [VO_JSON] = {0, "json", NULL, "the answer as JSON"}, [VO_QUIET] = {'q', "quiet", NULL, "no messages"}, [VO_YES] = {'y', "yes", NULL, "do not ask"}, [VO_HELP] = {'h', "help", NULL, "this text"},
    [VO_NOTE] = {'m', "message", "NOTE", "the note of the new version"}, [VO_AUTHOR] = {0, "author", "NAME", "who made it (else $VCOL_AUTHOR; nothing is taken from this computer)"},
    [VO_NAME] = {0, "name", "BRANCH", "init: name of the first branch (main)"}, [VO_MOST] = {'n', "most", "N", "log: at most N versions; compare --rows: at most N per table"},
    [VO_GRAPH] = {0, "graph", NULL, "log: with lines from version to version"}, [VO_ALL] = {'a', "all", NULL, "log: also what merges brought; resolve: all conflicts"},
    [VO_TABLE] = {'t', "table", "[DB.]TABLE", "this table"}, [VO_DB] = {0, "db", "NAME", "in this database"}, [VO_COLUMN] = {'c', "column", "COLUMN", "this column"}, [VO_ROW] = {0, "row", "N", "this row; the first one is 0"},
    [VO_ROWS] = {0, "rows", NULL, "compare: the rows and cells, not only how many"}, [VO_FULL] = {0, "full", NULL, "commit: a complete file, no diff"}, [VO_CHECKPOINT] = {0, "checkpoint", NULL, "commit: marked as a checkpoint"},
    [VO_FROM] = {0, "from", "VERSION", "branch: begins there"}, [VO_RENAME] = {0, "rename", "NEW", "branch: another name"}, [VO_DELETE] = {'d', "delete", NULL, "branch, label: it goes"},
    [VO_PROTECT] = {0, "protect", "on|off", "branch: only merges come in"}, [VO_CLOSE] = {0, "close", "on|off", "branch: nothing comes in"}, [VO_FORCE] = {'f', "force", NULL, "also when versions or changes get lost by it"},
    [VO_INTO] = {0, "into", "BRANCH", "the branch that is changed (else the open one)"}, [VO_OURS] = {0, "ours", NULL, "conflicts: the value of the branch that is changed"}, [VO_THEIRS] = {0, "theirs", NULL, "conflicts: the value that comes in"},
    [VO_DRY] = {0, "dry-run", NULL, "only say what would happen"}, [VO_STOP] = {0, "stop", NULL, "give the open merge up; everything is as before"}, [VO_FINISH] = {0, "finish", NULL, "all is decided: make the version"},
    [VO_ONTO] = {0, "onto", "VERSION", "rebase: onto this one (else the newest of its prime)"}, [VO_LIST] = {'l', "list", NULL, "label: all of them"}, [VO_DAYS] = {0, "days", "N", "clean: never what is younger (30)"},
    [VO_DEEP] = {0, "deep", NULL, "clean: also versions that others are laid over; those get complete files"}, [VO_PURGE] = {0, "purge", NULL, "clean: take rows out of EVERY version"},
    [VO_WHERE] = {'w', "where", "CONDITION", "clean --purge: which rows: \"id = 7 and state = 'old'\""}, [VO_DIFFS] = {0, "diffs", "N", "limits: at most N diffs in a row"},
    [VO_PERCENT] = {0, "percent", "P", "limits: a diff larger than P % of the complete file becomes a complete one"}, [VO_ECC] = {0, "ecc", "P", "init: repair bytes of the lookup file: 0, 20, 50, 80 percent (50)"}};
#define VVO(k) (1ull << (k))
#define VV_MANY 256

typedef struct {
    const char *pos[VV_MANY]; uint32_t n;                             /* file, what, .. */
    const char *opt[VO_N];                                            /* NULL: not given */
    Vvr *v;
    WJBuf out;                                                        /* what goes to standard output */
    FILE *f;
    const char *as;                                                   /* name of the program, for messages */
    char err[1024];
} Vv;
typedef struct VvCmd { const char *name, *use, *what; uint32_t least, most; uint64_t opts; int (*run)(Vv *a); } VvCmd;

/* ================================================================ output */

static void vv_clean(const uint8_t *s, uint64_t n, int lines, WJBuf *o) {      /* nothing that changes a terminal. lines: 1: line ends stay */
    for (uint64_t k = 0; k < n; k++) {
        const uint8_t c = s[k];
        if (c == '\n' && lines) wjb_put(o, "\n", 1);
        else if (c == '\n' || c == '\t' || c == '\r') wjb_put(o, " ", 1);
        else if (c < 32 || c == 127) wjb_put(o, "?", 1);
        else if (c == 0xC2 && k + 1 < n && s[k + 1] >= 0x80 && s[k + 1] < 0xA0) { wjb_put(o, "?", 1); k++; }                      /* C1 */
        else if (c == 0xE2 && k + 2 < n && ((s[k + 1] == 0x80 && (s[k + 2] == 0x8E || s[k + 2] == 0x8F || (s[k + 2] >= 0xA8 && s[k + 2] <= 0xAE))) || (s[k + 1] == 0x81 && s[k + 2] >= 0xA6 && s[k + 2] <= 0xA9))) { wjb_put(o, "?", 1); k += 2; }      /* direction, line ends */
        else wjb_put(o, &c, 1);
    }
}
static void vv_fmt(WJBuf *o, const char *format, va_list ap) {
    va_list again;
    va_copy(again, ap);
    const int n = vsnprintf(NULL, 0, format, ap);
    char *t = n >= 0 ? (char *)malloc((size_t)n + 1) : NULL;
    if (t) { vsnprintf(t, (size_t)n + 1, format, again); vv_clean((const uint8_t *)t, (uint64_t)n, 1, o); free(t); }
    va_end(again);
}
static void vv_p(Vv *a, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void vv_p(Vv *a, const char *format, ...) { va_list ap; va_start(ap, format); vv_fmt(&a->out, format, ap); va_end(ap); }
static void vv_note(const Vv *a, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void vv_note(const Vv *a, const char *format, ...) {
    if (a->opt[VO_QUIET]) return;
    WJBuf b = {NULL, 0, 0};
    va_list ap;
    va_start(ap, format); vv_fmt(&b, format, ap); va_end(ap);
    fprintf(stderr, "%.*s\n", (int)b.n, b.n ? (const char *)b.p : "");
    free(b.p);
}
static int vv_exit(int code) {
    switch (code) {
    case VU_OK: return 0;
    case 1: return 1;
    case VU_E_ARG: return 2;
    case VU_E_NOTFOUND: return 4;
    case VU_E_BUSY: case VU_E_CONFLICT: return 5;
    case VU_E_CORRUPT: return 6;
    case VU_E_PERM: return 7;
    case VU_E_SCHEMA: case VU_E_DATA: case VU_E_EXISTS: return 8;
    default: return 3;
    }
}
static int vv_say(const Vv *a, int code, const char *format, ...) __attribute__((format(printf, 3, 4)));
static int vv_say(const Vv *a, int code, const char *format, ...) {
    WJBuf b = {NULL, 0, 0};
    va_list ap;
    va_start(ap, format); vv_fmt(&b, format, ap); va_end(ap);
    fprintf(stderr, "%s: %.*s\n", a->as, (int)b.n, b.n ? (const char *)b.p : "");
    free(b.p);
    return vv_exit(code);
}
#define VV_BAD(a, rc) vv_say((a), (rc), "%s", (a)->err[0] ? (a)->err : "it failed")
static int vv_sure(const Vv *a, const char *text) {
    if (a->opt[VO_YES]) return 1;
    fprintf(stderr, "%s\n", text);
#ifdef _WIN32
    if (!_isatty(_fileno(stdin)) || !_isatty(_fileno(stderr)))
#else
    if (!isatty(0) || !isatty(2))
#endif
    { fputs("Nothing was done. In a script, say --yes\n", stderr); return 0; }
    fputs("Go on? [y/N] ", stderr); fflush(stderr);
    char t[16];
    if (!fgets(t, sizeof t, stdin) || (t[0] != 'y' && t[0] != 'Y')) { fputs("Nothing was done\n", stderr); return 0; }
    return 1;
}

/* ---- JSON that the library gives */
typedef struct { WJDoc d; int64_t x; } VvJ;
static void vv_load(VvJ *j, const WJBuf *b) { wj_init(&j->d); j->x = b->n ? wj_parse(&j->d, b->p, b->n) : -1; }
static int64_t vv_at(const VvJ *j, int64_t o, const char *key) {
    if (o < 0 || j->d.node[o].t != WJ_OBJ) return -1;
    uint64_t *k = NULL, *v = NULL;
    int64_t r = -1;
    const uint32_t n = wj_items(&j->d, (uint64_t)o, &k, &v);
    const size_t l = strlen(key);
    for (uint32_t q = 0; q < n; q++) { const WJNode *a = &j->d.node[k[q]]; if (a->v.s.b == l && !memcmp(j->d.text + a->v.s.a, key, l)) r = (int64_t)v[q]; }
    free(k); free(v);
    return r;
}
static int64_t vv_num(const VvJ *j, int64_t o, const char *key) { const int64_t x = vv_at(j, o, key); return x >= 0 && j->d.node[x].t == WJ_INT ? j->d.node[x].v.i : 0; }
static int vv_yes(const VvJ *j, int64_t o, const char *key) { const int64_t x = vv_at(j, o, key); return x >= 0 && j->d.node[x].t == WJ_TRUE; }
static int vv_none(const VvJ *j, int64_t o, const char *key) { const int64_t x = vv_at(j, o, key); return x < 0 || j->d.node[x].t == WJ_NULL; }
static uint64_t vv_len(const VvJ *j, int64_t x) { return x >= 0 && j->d.node[x].t == WJ_ARR ? j->d.node[x].n : 0; }
static void vv_node(Vv *a, const VvJ *j, int64_t x) {                 /* a text without quotes, everything else as JSON; in one line */
    WJBuf b = {NULL, 0, 0};
    if (x < 0) return;
    if (j->d.node[x].t == WJ_STR) vv_clean(j->d.text + j->d.node[x].v.s.a, j->d.node[x].v.s.b, 0, &a->out);
    else { wj_dump(&j->d, (uint64_t)x, 0, &b); vv_clean(b.p, b.n, 0, &a->out); free(b.p); }
}
static void vv_text(Vv *a, const VvJ *j, int64_t o, const char *key) { vv_node(a, j, vv_at(j, o, key)); }
static int vv_empty(const VvJ *j, int64_t o, const char *key) { const int64_t x = vv_at(j, o, key); return x < 0 || j->d.node[x].t != WJ_STR || !j->d.node[x].v.s.b; }
static void vv_raw(Vv *a, const WJBuf *b) { vv_clean(b->p, b->n, 0, &a->out); wjb_put(&a->out, "\n", 1); }      /* our JSON has no control characters, so nothing changes */
static void vv_time(Vv *a, int64_t ms) {
    const time_t t = (time_t)(ms / 1000);
    struct tm m;
    char s[32];
#ifdef _WIN32
    if (localtime_s(&m, &t)) return;
#else
    if (!localtime_r(&t, &m)) return;
#endif
    if (strftime(s, sizeof s, "%Y-%m-%d %H:%M", &m)) vv_p(a, "%s", s);
}
static void vv_size(Vv *a, int64_t bytes) {
    double x = (double)bytes;
    int k = 0;
    while (x >= 1024 && k < 5) { x /= 1024; k++; }
    if (k) vv_p(a, "%.1f %ciB", x, " KMGTP"[k]); else vv_p(a, "%lld B", (long long)bytes);
}
static void vv_many(Vv *a, const char *before, int64_t n, const char *one, int *put) { if (n) { vv_p(a, "%s%s%lld %s%s", *put ? ", " : "", before, (long long)n, one, n == 1 ? "" : "s"); *put = 1; } }
/* the tables of a comparison, one per line -> how many */
static uint64_t vv_changes(Vv *a, const VvJ *j, int64_t list, const char *in) {
    const uint64_t n = vv_len(j, list);
    int64_t c = list + 1;
    for (uint64_t k = 0; k < n; k++, c = (int64_t)wj_next(&j->d, (uint64_t)c)) {
        int put = 0;
        vv_p(a, "%s", in);
        if (!vv_empty(j, c, "database")) { vv_text(a, j, c, "database"); vv_p(a, "."); }
        if (vv_empty(j, c, "table")) vv_p(a, "the table"); else vv_text(a, j, c, "table");
        vv_p(a, ": ");
        if (vv_yes(j, c, "gone")) { vv_p(a, "gone, "); vv_many(a, "", vv_num(j, c, "rows_out"), "row", &put); if (!put) vv_p(a, "it had no rows"); vv_p(a, "\n"); continue; }
        if (vv_yes(j, c, "new")) { vv_p(a, "new"); put = 1; }
        if (!vv_empty(j, c, "was")) { vv_p(a, "%swas called ", put ? ", " : ""); vv_text(a, j, c, "was"); put = 1; }
        else if (vv_yes(j, c, "renamed")) { vv_p(a, "%shas another name", put ? ", " : ""); put = 1; }
        vv_many(a, "+", vv_num(j, c, "rows_in"), "row", &put); vv_many(a, "-", vv_num(j, c, "rows_out"), "row", &put); vv_many(a, "", vv_num(j, c, "cells"), "cell", &put);
        vv_many(a, "+", vv_num(j, c, "columns_in"), "column", &put); vv_many(a, "-", vv_num(j, c, "columns_out"), "column", &put);
        if (vv_yes(j, c, "rules")) { vv_p(a, "%sother rules", put ? ", " : ""); put = 1; }
        if (!put) vv_p(a, "changed");
        vv_p(a, "\n");
    }
    return n;
}

/* ================================================================ arguments */

static int vv_u64(const char *s, uint64_t *x) {
    uint64_t r = 0;
    if (!s || !*s) return -1;
    for (; *s; s++) { if (*s < '0' || *s > '9' || r > (UINT64_MAX - 9) / 10) return -1; r = r * 10 + (uint64_t)(*s - '0'); }
    *x = r;
    return 0;
}
static int vv_count(const Vv *a, int o, uint64_t most, uint64_t none, uint64_t *x) {
    *x = none;
    if (!a->opt[o]) return 0;
    if (!vv_u64(a->opt[o], x) && *x <= most) return 0;
    return vv_say(a, VU_E_ARG, "--%s: '%s' is no number that fits", vv_opts[o].name, a->opt[o]);
}
static int vv_onoff(const Vv *a, int o, int *on) {
    if (!strcmp(a->opt[o], "on")) { *on = 1; return 0; }
    if (!strcmp(a->opt[o], "off")) { *on = 0; return 0; }
    return vv_say(a, VU_E_ARG, "--%s on or off", vv_opts[o].name);
}
static const char *vv_name(const char *s) { return s && *s == '@' ? s + 1 : s; }      /* @dev is dev */
static const char *vv_pos(const Vv *a, uint32_t k) { return k + 2 < a->n ? vv_name(a->pos[k + 2]) : NULL; }      /* argument k behind WHAT */
static const char *vv_author(const Vv *a) { return a->opt[VO_AUTHOR] ? a->opt[VO_AUTHOR] : vcol_setting_var("VCOL_AUTHOR"); }
/* -t db.table and --db: free *own */
static void vv_table(const Vv *a, const char **db, const char **table, char **own) {
    *db = a->opt[VO_DB]; *table = a->opt[VO_TABLE]; *own = NULL;
    const char *dot = *table && !*db ? strchr(*table, '.') : NULL;
    if (!dot || !(*own = (char *)malloc((size_t)(dot - *table) + 1))) return;
    memcpy(*own, *table, (size_t)(dot - *table)); (*own)[dot - *table] = 0;
    *db = *own; *table = dot + 1;
}

/* a condition: column = value and column >= value .. ; the words and texts of it live in w->text */
typedef struct { VuTest t[32]; uint32_t n; int any; char *text; } VvWhere;
static char *vv_piece(char **s, char **to, const char *until) {       /* a name or a value; 'it''s' and "a b" may hold everything */
    char *p = *s, *r = *to;
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    if (!*p) return NULL;
    if (*p == '\'' || *p == '"') {
        const char q = *p++;
        for (;; p++) { if (!*p) return NULL; if (*p == q) { if (p[1] != q) break; p++; } *(*to)++ = *p; }
        p++;
    } else { const char *b = p; while (*p && *p != ' ' && *p != '\t' && *p != '\n' && !strchr(until, *p)) *(*to)++ = *p++; if (p == b) return NULL; }
    *(*to)++ = 0;
    *s = p;
    return r;
}
static int vv_word(char **s, const char *w) {
    char *p = *s;
    const size_t n = strlen(w);
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    for (size_t k = 0; k < n; k++) if ((p[k] | 32) != w[k]) return 0;
    if (p[n] && p[n] != ' ' && p[n] != '\t' && p[n] != '\n') return 0;
    *s = p + n;
    return 1;
}
static int vv_where(const Vv *a, const char *text, VvWhere *w) {
    static const struct { const char *t; int op; } sign[] = {{"==", W5_OP_EQ}, {"!=", W5_OP_NE}, {"<>", W5_OP_NE}, {"<=", W5_OP_LE}, {">=", W5_OP_GE}, {"^=", W5_OP_PREFIX}, {"=", W5_OP_EQ}, {"<", W5_OP_LT}, {">", W5_OP_GT}};
    const size_t n = strlen(text);
    int joined = 0;
    memset(w, 0, sizeof *w);
    if (!(w->text = (char *)malloc(3 * n + 128))) return vv_say(a, VU_E_LIMIT, "no memory");
    memcpy(w->text, text, n + 1);
    char *s = w->text, *to = w->text + n + 1;
    for (;;) {
        VuTest t = {NULL, -1, NULL, NULL};
        if (w->n == sizeof w->t / sizeof *w->t) return vv_say(a, VU_E_ARG, "--where: at most 32 conditions");
        if (!(t.col = vv_piece(&s, &to, "=!<>^"))) return vv_say(a, VU_E_ARG, "--where: the name of a column is missing");
        while (*s == ' ' || *s == '\t') s++;
        if (vv_word(&s, "is")) { t.op = vv_word(&s, "not") ? W5_OP_IS_NOT_NULL : W5_OP_IS_NULL; if (!vv_word(&s, "null")) return vv_say(a, VU_E_ARG, "--where: 'null' is missing"); }
        else if (vv_word(&s, "between")) { t.op = W5_OP_BETWEEN; if (!(t.val = vv_piece(&s, &to, "")) || !vv_word(&s, "and") || !(t.val2 = vv_piece(&s, &to, ""))) return vv_say(a, VU_E_ARG, "--where: between needs two values"); }
        else {
            for (size_t k = 0; t.op < 0 && k < sizeof sign / sizeof *sign; k++) if (!strncmp(s, sign[k].t, strlen(sign[k].t))) { t.op = sign[k].op; s += strlen(sign[k].t); }
            if (t.op < 0) return vv_say(a, VU_E_ARG, "--where: a comparison is missing");
            if (!(t.val = vv_piece(&s, &to, ""))) return vv_say(a, VU_E_ARG, "--where: a value is missing");
        }
        w->t[w->n++] = t;
        while (*s == ' ' || *s == '\t' || *s == '\n') s++;
        if (!*s) break;
        const int now = vv_word(&s, "and") ? 1 : vv_word(&s, "or") ? 2 : 0;
        if (!now || (joined && now != joined)) return vv_say(a, VU_E_ARG, now ? "--where: 'and' and 'or' cannot be mixed" : "--where: 'and' or 'or' is missing");
        joined = now;
    }
    w->any = joined == 2;
    return 0;
}

/* ================================================================ begin and look */

static int vv_init(Vv *a) {
    uint64_t ecc;
    int rc = vv_count(a, VO_ECC, 80, 50, &ecc);
    if (rc) return rc;
    const VvrInit o = {.branch = a->opt[VO_NAME], .author = vv_author(a), .note = a->opt[VO_NOTE], .ecc = (uint32_t)ecc};
    if ((rc = vvr_init(a->pos[0], &o, &a->v, a->err, sizeof a->err))) return VV_BAD(a, rc);
    WJBuf b = {NULL, 0, 0};
    if ((rc = vvr_show(a->v, 1, &b, a->err, sizeof a->err))) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        if (vvr_kind(a->v) == VVR_FILE) { vv_p(a, "version 1, "); vv_size(a, vv_num(&j, j.x, "size")); vv_p(a, "\n"); vv_note(a, "kept in the folder %s.kept. The file itself stays as it is", a->pos[0]); }
        else { vv_p(a, "version 1 on "); vv_text(a, &j, j.x, "branch"); vv_p(a, ", %lld rows\n", (long long)vv_num(&j, j.x, "rows")); }
        wj_free(&j.d);
    }
    free(b.p);
    return 0;
}
static int vv_status(Vv *a) {
    WJBuf b = {NULL, 0, 0}, c = {NULL, 0, 0};
    int changed = 0, rc = vvr_status(a->v, vv_pos(a, 0), &b, &changed, a->err, sizeof a->err);
    if (rc) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        uint64_t open = 0;
        vv_load(&j, &b);
        const int64_t t = vv_at(&j, j.x, "tables"), u = vv_at(&j, j.x, "unnamed");
        if (vvr_kind(a->v) == VVR_FILE) { vv_p(a, vv_yes(&j, j.x, "changed") ? "version %lld, changed since: " : "version %lld, unchanged: ", (long long)vv_num(&j, j.x, "version")); vv_size(a, vv_num(&j, j.x, "size")); vv_p(a, ", "); vv_time(a, vv_num(&j, j.x, "mtime")); if (vv_yes(&j, j.x, "by_time")) vv_p(a, " (its size and time say so; it was not read)"); vv_p(a, "\n"); wj_free(&j.d); free(b.p); return changed ? 1 : 0; }
        vv_p(a, "on "); vv_text(a, &j, j.x, "branch"); vv_p(a, ", version %lld\n", (long long)vv_num(&j, j.x, "version"));
        if (!vv_none(&j, j.x, "prime")) { vv_p(a, "%lld forward, %lld backward of ", (long long)vv_num(&j, j.x, "forward"), (long long)vv_num(&j, j.x, "backward")); vv_text(a, &j, j.x, "prime"); vv_p(a, "\n"); }
        if (vv_yes(&j, j.x, "merge") && !vvr_conflicts(a->v, vv_pos(a, 0), &c, &open, a->err, sizeof a->err)) vv_p(a, "a merge is open, %llu to decide (conflicts, resolve, finish, or stop)\n", (unsigned long long)open);
        if (vv_yes(&j, j.x, "changed")) { vv_p(a, "not committed:\n"); if (!vv_changes(a, &j, t, "  ")) vv_p(a, "  partition files\n"); } else vv_p(a, "nothing to commit\n");
        const uint64_t n = vv_len(&j, u);
        if (n) { vv_p(a, "files that no version names:\n"); int64_t q = u + 1; for (uint64_t k = 0; k < n; k++, q = (int64_t)wj_next(&j.d, (uint64_t)q)) { vv_p(a, "  "); vv_node(a, &j, q); vv_p(a, "\n"); } }
        wj_free(&j.d);
    }
    free(b.p); free(c.p);
    return changed ? 1 : 0;
}
static void vv_version(Vv *a, const VvJ *j, int64_t x) {              /* one line */
    vv_p(a, "%lld  ", (long long)vv_num(j, x, "version")); vv_time(a, vv_num(j, x, "time")); vv_p(a, "  ");
    const int file = vvr_kind(a->v) == VVR_FILE;
    if (file && vv_yes(j, x, "removed")) { vv_p(a, "(was dropped)\n"); return; }
    if (file) vv_size(a, vv_num(j, x, "size")); else vv_text(a, j, x, "branch");
    static const char *const lists[2] = {"branches", "labels"};
    int put = 0;
    for (int w = file; w < 2; w++) {
        const int64_t l = vv_at(j, x, lists[w]);
        int64_t c = l + 1;
        for (uint64_t k = 0; k < vv_len(j, l); k++, c = (int64_t)wj_next(&j->d, (uint64_t)c)) { vv_p(a, put ? ", " : "  ["); if (w) vv_p(a, "label "); vv_node(a, j, c); put = 1; }
    }
    if (put) vv_p(a, "]");
    if (!vv_empty(j, x, "author")) { vv_p(a, "  "); vv_text(a, j, x, "author"); }
    if (vv_yes(j, x, "checkpoint")) vv_p(a, "  checkpoint");
    if (!vv_empty(j, x, "note")) { vv_p(a, "  "); vv_text(a, j, x, "note"); }
    vv_p(a, "\n");
}
/* one column per line that is still open; the first one that waits for a version gets its star */
static void vv_graph(Vv *a, const VvJ *j) {
    enum { MOST = 32 };
    int64_t lane[MOST];
    uint32_t n = 0;
    const uint64_t all = vv_len(j, j->x);
    int64_t c = j->x + 1;
    for (uint64_t k = 0; k < all; k++, c = (int64_t)wj_next(&j->d, (uint64_t)c)) {
        const int64_t num = vv_num(j, c, "version");
        uint32_t at = n;
        for (uint32_t q = 0; q < n && at == n; q++) if (lane[q] == num) at = q;
        if (at == n) { if (n < MOST) lane[n++] = num; else at = n - 1; }
        for (uint32_t q = n; q-- > at + 1;) if (lane[q] == num) {     /* two lines come together here */
            for (uint32_t z = 0; z < q; z++) vv_p(a, "| ");
            vv_p(a, "/\n");
            memmove(&lane[q], &lane[q + 1], (size_t)(n - q - 1) * sizeof *lane);
            n--;
        }
        for (uint32_t q = 0; q < n; q++) vv_p(a, q == at ? "* " : "| ");
        vv_version(a, j, c);
        const int64_t second = vv_none(j, c, "second") ? -1 : vv_num(j, c, "second");
        if (vv_none(j, c, "parent")) { memmove(&lane[at], &lane[at + 1], (size_t)(n - at - 1) * sizeof *lane); n--; continue; }
        lane[at] = vv_num(j, c, "parent");
        if (second >= 0 && n < MOST) {
            int there = 0;
            for (uint32_t q = 0; q < n; q++) there |= lane[q] == second;
            if (!there) { for (uint32_t q = 0; q < n; q++) vv_p(a, "| "); vv_p(a, "\\\n"); lane[n++] = second; }
        }
    }
}
static int vv_log(Vv *a) {
    uint64_t most;
    int rc = vv_count(a, VO_MOST, UINT64_MAX, 0, &most);
    if (rc) return rc;
    WJBuf b = {NULL, 0, 0};
    if ((rc = vvr_log(a->v, vv_pos(a, 0) ? vv_pos(a, 0) : "", most, a->opt[VO_GRAPH] || a->opt[VO_ALL], a->opt[VO_TABLE], &b, a->err, sizeof a->err))) { free(b.p); return VV_BAD(a, rc); }
    VvJ j;
    vv_load(&j, &b);
    const uint64_t n = vv_len(&j, j.x);
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else if (a->opt[VO_GRAPH]) vv_graph(a, &j);
    else { int64_t c = j.x + 1; for (uint64_t k = 0; k < n; k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) vv_version(a, &j, c); }
    wj_free(&j.d); free(b.p);
    return n ? 0 : 1;
}
static int vv_find(Vv *a, uint32_t k, uint64_t *version) {
    const char *s = vv_pos(a, k);
    const int rc = vvr_find(a->v, s ? s : "", version, a->err, sizeof a->err);
    return rc ? VV_BAD(a, rc) : 0;
}
static int vv_show(Vv *a) {
    uint64_t x;
    int rc = vv_find(a, 0, &x);
    if (rc) return rc;
    WJBuf b = {NULL, 0, 0};
    if ((rc = vvr_show(a->v, x, &b, a->err, sizeof a->err))) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        vv_p(a, "version %llu on ", (unsigned long long)x); vv_text(a, &j, j.x, "branch"); vv_p(a, ", "); vv_time(a, vv_num(&j, j.x, "time"));
        if (!vv_empty(&j, j.x, "author")) { vv_p(a, ", by "); vv_text(a, &j, j.x, "author"); }
        vv_p(a, "\n");
        if (!vv_empty(&j, j.x, "note")) { vv_text(a, &j, j.x, "note"); vv_p(a, "\n"); }
        if (vv_none(&j, j.x, "parent")) vv_p(a, "the first one"); else vv_p(a, "after %lld", (long long)vv_num(&j, j.x, "parent"));
        if (!vv_none(&j, j.x, "second")) vv_p(a, ", merged with %lld", (long long)vv_num(&j, j.x, "second"));
        if (vvr_kind(a->v) == VVR_FILE) { vv_p(a, "; "); vv_size(a, vv_num(&j, j.x, "size")); vv_p(a, ", last saved "); vv_time(a, vv_num(&j, j.x, "mtime")); vv_p(a, "\nSHA-256 "); vv_text(a, &j, j.x, "sha256"); vv_p(a, "\n"); wj_free(&j.d); free(b.p); return 0; }
        vv_p(a, "; %lld rows in %lld table%s, ", (long long)vv_num(&j, j.x, "rows"), (long long)vv_num(&j, j.x, "tables"), vv_num(&j, j.x, "tables") == 1 ? "" : "s");
        vv_text(a, &j, j.x, "file"); vv_p(a, " has "); vv_size(a, vv_num(&j, j.x, "file_bytes"));
        if (vv_yes(&j, j.x, "complete")) vv_p(a, ", complete\n"); else vv_p(a, ", %lld diff%s over a complete one\n", (long long)vv_num(&j, j.x, "steps"), vv_num(&j, j.x, "steps") == 1 ? "" : "s");
        vv_changes(a, &j, vv_at(&j, j.x, "changes"), "  ");
        wj_free(&j.d);
    }
    free(b.p);
    return 0;
}
static int vv_tables(Vv *a) {
    uint64_t x;
    int rc = vv_find(a, 0, &x);
    if (rc) return rc;
    WJBuf b = {NULL, 0, 0};
    if ((rc = vvr_tables(a->v, x, &b, a->err, sizeof a->err))) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        int64_t c = j.x + 1;
        for (uint64_t k = 0; k < vv_len(&j, j.x); k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) {
            if (!vv_empty(&j, c, "database")) { vv_text(a, &j, c, "database"); vv_p(a, "."); }
            if (vv_empty(&j, c, "table")) vv_p(a, "the table"); else vv_text(a, &j, c, "table");
            vv_p(a, "  %lld rows, %llu columns\n", (long long)vv_num(&j, c, "rows"), (unsigned long long)vv_len(&j, vv_at(&j, c, "columns")));
        }
        wj_free(&j.d);
    }
    free(b.p);
    return 0;
}
/* A and B; one alone: against the working file of the open branch; none: the newest version against it. NAME:work is a working file too, as B */
static int vv_compare(Vv *a) {
    uint64_t x, y = VVR_NONE, most;
    int rc = vv_count(a, VO_MOST, UINT64_MAX, 1000, &most);
    if (rc || (rc = vv_find(a, 0, &x))) return rc;
    const char *second = vv_pos(a, 1);
    char *work = NULL;
    if (second) {
        const size_t l = strlen(second);
        if (l >= 5 && !strcmp(second + l - 5, ":work")) { if (l > 5 && (work = (char *)malloc(l - 4))) { memcpy(work, second, l - 5); work[l - 5] = 0; } }
        else if ((rc = vv_find(a, 1, &y))) return rc;
    }
    const char *db, *table;
    char *own;
    WJBuf b = {NULL, 0, 0};
    vv_table(a, &db, &table, &own);
    rc = vvr_compare(a->v, x, y, work, db, table, a->opt[VO_ROWS] != NULL, most, &b, a->err, sizeof a->err);
    if (rc < 0) VV_BAD(a, rc);
    else if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        const int64_t r = vv_at(&j, j.x, "rows");
        if (rc && vvr_kind(a->v) == VVR_FILE) {
            static const char *const side[2] = {"before", "after"};
            for (int k = 0; k < 2; k++) { const int64_t z = vv_at(&j, j.x, side[k]); vv_p(a, "%-8s", side[k]); vv_size(a, vv_num(&j, z, "size")); vv_p(a, ", last saved "); vv_time(a, vv_num(&j, z, "mtime")); vv_p(a, "\n"); }
            const int64_t l = vv_at(&j, j.x, "lines");
            int64_t h = l + 1;
            if (l < 0) vv_p(a, "different\n");
            for (uint64_t k = 0; l >= 0 && k < vv_len(&j, l); k++, h = (int64_t)wj_next(&j.d, (uint64_t)h)) {
                static const char *const list[2] = {"out", "in"}, *const many[2] = {"out_lines", "in_lines"};
                vv_p(a, "\nline %lld\n", (long long)vv_num(&j, h, "after"));
                for (int w = 0; w < 2; w++) {
                    const int64_t g = vv_at(&j, h, list[w]), all = vv_num(&j, h, many[w]);
                    int64_t e = g + 1;
                    for (uint64_t q = 0; q < vv_len(&j, g); q++, e = (int64_t)wj_next(&j.d, (uint64_t)e)) { vv_p(a, w ? "+ " : "- "); vv_node(a, &j, e); vv_p(a, "\n"); }
                    if (all > (int64_t)vv_len(&j, g)) vv_p(a, "%s and %lld more lines\n", w ? "+" : "-", (long long)(all - (int64_t)vv_len(&j, g)));
                }
            }
        } else if (!rc) vv_p(a, "nothing is different\n"); else vv_changes(a, &j, vv_at(&j, j.x, "tables"), "");
        int64_t t = r + 1;
        for (uint64_t k = 0; k < vv_len(&j, r); k++, t = (int64_t)wj_next(&j.d, (uint64_t)t)) {
            const int64_t p = vv_at(&j, t, "places");
            int64_t c = p + 1;
            if (vv_len(&j, p) && !vv_empty(&j, t, "table")) { vv_p(a, "\n"); if (!vv_empty(&j, t, "database")) { vv_text(a, &j, t, "database"); vv_p(a, "."); } vv_text(a, &j, t, "table"); vv_p(a, "\n"); }
            for (uint64_t q = 0; q < vv_len(&j, p); q++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) {
                vv_text(a, &j, c, "sign"); vv_p(a, " row %lld ", (long long)vv_num(&j, c, "row"));
                const int64_t e = vv_at(&j, c, "edits");
                if (vv_at(&j, c, "values") >= 0) vv_text(a, &j, c, "values");
                else if (e >= 0) {                                   /* a long text: only where it changed, byte by byte */
                    vv_text(a, &j, c, "column"); vv_p(a, ":");
                    int64_t z = e + 1;
                    for (uint64_t i = 0; i < vv_len(&j, e); i++, z = (int64_t)wj_next(&j.d, (uint64_t)z)) { vv_p(a, i ? ", " : " "); vv_text(a, &j, z, "kind"); vv_p(a, " at byte %lld", (long long)vv_num(&j, z, "at")); if (vv_num(&j, z, "removed")) vv_p(a, " -%lld", (long long)vv_num(&j, z, "removed")); if (vv_num(&j, z, "added")) vv_p(a, " +%lld", (long long)vv_num(&j, z, "added")); }
                } else { vv_text(a, &j, c, "column"); vv_p(a, ": "); vv_text(a, &j, c, "before"); vv_p(a, " -> "); vv_text(a, &j, c, "after"); }
                vv_p(a, "\n");
            }
            if (vv_len(&j, p) == most) vv_note(a, "only the first %llu places of this table are shown: -n takes another number, 0 all", (unsigned long long)most);
        }
        wj_free(&j.d);
    }
    free(own); free(work); free(b.p);
    return rc < 0 ? vv_exit(rc) : rc;
}
static int vv_who(Vv *a) {
    uint64_t x, row;
    int rc = vv_find(a, 0, &x);
    if (rc) return rc;
    if (!a->opt[VO_COLUMN] || !a->opt[VO_ROW]) return vv_say(a, VU_E_ARG, "--column and --row say which cell");
    if ((rc = vv_count(a, VO_ROW, UINT64_MAX, 0, &row))) return rc;
    const char *db, *table;
    char *own;
    WJBuf b = {NULL, 0, 0};
    vv_table(a, &db, &table, &own);
    rc = vvr_who(a->v, x, db, table, a->opt[VO_COLUMN], row, &b, a->err, sizeof a->err);
    free(own);
    if (rc) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        vv_text(a, &j, j.x, "before"); vv_p(a, " -> "); vv_text(a, &j, j.x, "value"); vv_p(a, "\n"); vv_version(a, &j, vv_at(&j, j.x, "by"));
        wj_free(&j.d);
    }
    free(b.p);
    return 0;
}
static int vv_verify(Vv *a) {
    uint64_t x = VVR_NONE, bad = 0;
    int rc = vv_pos(a, 0) ? vv_find(a, 0, &x) : 0;
    if (rc) return rc;
    WJBuf b = {NULL, 0, 0};
    if ((rc = vvr_verify(a->v, x, &b, &bad, a->err, sizeof a->err))) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        int64_t c = j.x + 1;
        for (uint64_t k = 0; k < vv_len(&j, j.x); k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) { vv_p(a, "version %lld: ", (long long)vv_num(&j, c, "version")); vv_text(a, &j, c, "text"); vv_p(a, "\n"); }
        if (!bad) vv_note(a, "%s: good", a->pos[0]);
        wj_free(&j.d);
    }
    free(b.p);
    return bad ? 6 : 0;
}

/* ================================================================ work */

static int vv_commit(Vv *a) {
    const VvrCommit o = {.branch = vv_pos(a, 0), .note = a->opt[VO_NOTE], .author = vv_author(a), .flags = (a->opt[VO_FULL] ? VVR_FULL : 0) | (a->opt[VO_CHECKPOINT] ? VVR_CHECKPOINT : 0)};
    uint64_t x = VVR_NONE;
    int rc = vvr_commit(a->v, &o, &x, a->err, sizeof a->err);
    if (rc < 0) return VV_BAD(a, rc);
    vvr_remember(a->pos[0]);
    if (rc == 1) { if (a->opt[VO_JSON]) vv_p(a, "{\"version\":null}\n"); else vv_note(a, "nothing to commit"); return 1; }
    WJBuf b = {NULL, 0, 0};
    if ((rc = vvr_show(a->v, x, &b, a->err, sizeof a->err))) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        if (vvr_kind(a->v) == VVR_FILE) { vv_p(a, "version %llu, ", (unsigned long long)x); vv_size(a, vv_num(&j, j.x, "size")); vv_p(a, "\n"); wj_free(&j.d); free(b.p); return 0; }
        vv_p(a, "version %llu on ", (unsigned long long)x); vv_text(a, &j, j.x, "branch"); vv_p(a, ", %s, ", vv_yes(&j, j.x, "complete") ? "complete" : "diff"); vv_size(a, vv_num(&j, j.x, "file_bytes")); vv_p(a, "\n");
        vv_changes(a, &j, vv_at(&j, j.x, "changes"), "  ");
        wj_free(&j.d);
    }
    free(b.p);
    return 0;
}
static int vv_branch(Vv *a) {
    const char *name = vv_pos(a, 0);
    int on = 0, rc = 0;
    if (!name) {
        WJBuf b = {NULL, 0, 0};
        if ((rc = vvr_branches(a->v, &b, a->err, sizeof a->err))) { free(b.p); return VV_BAD(a, rc); }
        if (a->opt[VO_JSON]) vv_raw(a, &b);
        else {
            VvJ j;
            vv_load(&j, &b);
            int64_t c = j.x + 1;
            for (uint64_t k = 0; k < vv_len(&j, j.x); k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) {
                vv_p(a, "%s%lld  ", vv_yes(&j, c, "open") ? "* " : "  ", (long long)vv_num(&j, c, "index")); vv_text(a, &j, c, "name"); vv_p(a, "  version %lld  ", (long long)vv_num(&j, c, "newest")); vv_time(a, vv_num(&j, c, "time"));
                if (!vv_none(&j, c, "prime")) {
                    vv_p(a, "  %lld forward, %lld backward  prime: ", (long long)vv_num(&j, c, "forward"), (long long)vv_num(&j, c, "backward")); vv_text(a, &j, c, "prime");
                    vv_p(a, ", stands on %lld", (long long)vv_num(&j, c, "stands"));
                }
                if (vv_yes(&j, c, "protected")) vv_p(a, "  protected");
                if (vv_yes(&j, c, "closed")) vv_p(a, "  closed");
                vv_p(a, "\n");
            }
            wj_free(&j.d);
        }
        free(b.p);
        return 0;
    }
    VvrBranch o = {.name = name, .force = a->opt[VO_FORCE] != NULL};
    const int given = (a->opt[VO_RENAME] != NULL) + (a->opt[VO_DELETE] != NULL) + (a->opt[VO_PROTECT] != NULL) + (a->opt[VO_CLOSE] != NULL) + (a->opt[VO_FROM] != NULL);
    if (given > 1) return vv_say(a, VU_E_ARG, "one of --from, --rename, --delete, --protect, --close at a time");
    if (a->opt[VO_RENAME]) { o.what = VVR_B_RENAME; o.to = a->opt[VO_RENAME]; }
    else if (a->opt[VO_DELETE]) {
        if (o.force && !vv_sure(a, "The branch goes, and the next clean takes the versions that only it has")) return 2;
        o.what = VVR_B_DELETE;
    } else if (a->opt[VO_PROTECT]) { if ((rc = vv_onoff(a, VO_PROTECT, &on))) return rc; o.what = on ? VVR_B_PROTECT : VVR_B_UNPROTECT; }
    else if (a->opt[VO_CLOSE]) { if ((rc = vv_onoff(a, VO_CLOSE, &on))) return rc; o.what = on ? VVR_B_CLOSE : VVR_B_REOPEN; }
    else { o.what = VVR_B_NEW; o.from = vv_name(a->opt[VO_FROM]); }
    if ((rc = vvr_branch(a->v, &o, a->err, sizeof a->err))) return VV_BAD(a, rc);
    if (o.what == VVR_B_NEW) { uint64_t x = 0; if (!vvr_find(a->v, name, &x, a->err, sizeof a->err)) vv_note(a, "%s, stands on %llu", name, (unsigned long long)x); }
    return 0;
}
static int vv_switch(Vv *a) {
    const VvrBranch o = {.what = VVR_B_SWITCH, .name = vv_pos(a, 0)};
    const int rc = vvr_branch(a->v, &o, a->err, sizeof a->err);
    if (rc) return VV_BAD(a, rc);
    vv_note(a, "%s is the branch that is meant when none is named", o.name);
    return 0;
}
static int vv_reset(Vv *a) {
    if (a->opt[VO_FORCE] && !vv_sure(a, "What is not committed on this branch is gone for good")) return 2;
    const VvrBranch o = {.what = VVR_B_RESET, .name = vv_name(a->opt[VO_INTO]), .from = vv_pos(a, 0), .force = a->opt[VO_FORCE] != NULL};
    const int rc = vvr_branch(a->v, &o, a->err, sizeof a->err);
    return rc ? VV_BAD(a, rc) : 0;
}
static int vv_discard(Vv *a) {
    const char *db, *table;
    char *own;
    if (!vv_sure(a, "What is not committed is gone for good")) return 2;
    vv_table(a, &db, &table, &own);
    const int rc = vvr_discard(a->v, vv_pos(a, 0), db, table, a->err, sizeof a->err);
    free(own);
    return rc ? VV_BAD(a, rc) : 0;
}
static int vv_path(Vv *a) {                                           /* the working file, for other programs */
    char *p = NULL;
    const int rc = vvr_work(a->v, vv_pos(a, 0), &p, a->err, sizeof a->err);
    if (rc) return VV_BAD(a, rc);
    if (a->opt[VO_JSON]) { WJBuf b = {NULL, 0, 0}; wj_quote((const uint8_t *)p, strlen(p), 0, &b); vv_raw(a, &b); free(b.p); } else vv_p(a, "%s\n", p);
    free(p);
    return 0;
}

/* ================================================================ bring together */

static void vv_conflict(Vv *a, const VvJ *j, int64_t c) {
    vv_p(a, "%lld  ", (long long)vv_num(j, c, "n")); vv_text(a, j, c, "kind"); vv_p(a, "  ");
    if (!vv_empty(j, c, "database")) { vv_text(a, j, c, "database"); vv_p(a, "."); }
    vv_text(a, j, c, "table");
    if (!vv_none(j, c, "row")) vv_p(a, "  row %lld", (long long)vv_num(j, c, "row"));
    if (!vv_none(j, c, "column")) { vv_p(a, "  "); vv_text(a, j, c, "column"); }
    vv_p(a, "\n   before: "); vv_text(a, j, c, "before"); vv_p(a, "\n   ours:   "); vv_text(a, j, c, "ours"); vv_p(a, "\n   theirs: "); vv_text(a, j, c, "theirs");
    if (!vv_none(j, c, "take")) { vv_p(a, "\n   taken:  "); vv_text(a, j, c, "take"); }
    vv_p(a, "\n");
}
/* what merge, rebase .. did. rc: their answer. r->json is freed */
static int vv_done(Vv *a, int rc, VvrResult *r, const char *what) {
    if (rc < 0) { free(r->json.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) {
        vv_p(a, "{\"version\":"); if (r->version == VVR_NONE) vv_p(a, "null"); else vv_p(a, "%llu", (unsigned long long)r->version);
        vv_p(a, ",\"versions\":%llu,\"forward\":%s,\"conflicts\":%llu,\"details\":", (unsigned long long)r->versions, r->forward ? "true" : "false", (unsigned long long)r->conflicts);
        if (r->json.n) vv_clean(r->json.p, r->json.n, 0, &a->out); else vv_p(a, "null");
        vv_p(a, "}\n");
    } else if (rc == 1 || r->conflicts) {
        VvJ j;
        vv_load(&j, &r->json);
        const int64_t l = vv_at(&j, j.x, "conflicts");
        int64_t c = l + 1;
        const uint64_t n = vv_len(&j, l);
        for (uint64_t k = 0; k < n && k < 100; k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) vv_conflict(a, &j, c);
        wj_free(&j.d);
        vv_note(a, a->opt[VO_DRY] ? "%llu conflicts would wait" : "%llu conflicts wait: resolve them, then finish; or stop", (unsigned long long)r->conflicts);
    } else if (r->version == VVR_NONE) vv_note(a, "%s: %s", what, a->opt[VO_DRY] ? "it would go without conflicts" : "there was nothing to do");
    else if (r->forward) vv_p(a, "nothing new on this side: the branch now points to %llu\n", (unsigned long long)r->version);
    else vv_p(a, "%s: version %llu%s\n", what, (unsigned long long)r->version, r->versions > 1 ? " is the newest of several" : "");
    free(r->json.p);
    return rc == 1 || r->conflicts ? 1 : 0;
}
static int vv_finish_(Vv *a, const char *branch) { VvrResult r; memset(&r, 0, sizeof r); r.version = VVR_NONE; const int rc = vvr_finish(a->v, branch, &r, a->err, sizeof a->err); return vv_done(a, rc, &r, "finished"); }
static int vv_stop_(Vv *a, const char *branch) { const int rc = vvr_stop(a->v, branch, a->err, sizeof a->err); if (rc) return VV_BAD(a, rc); vv_note(a, "given up; the branch is as it was"); return 0; }
static int vv_finish(Vv *a) { return vv_finish_(a, vv_pos(a, 0)); }
static int vv_stop(Vv *a) { return vv_stop_(a, vv_pos(a, 0)); }
static int vv_together(Vv *a, int (*go)(Vvr *, const VvrMerge *, VvrResult *, char *, size_t), VvrMerge *o, const char *what) {
    if (a->opt[VO_OURS] && a->opt[VO_THEIRS]) return vv_say(a, VU_E_ARG, "--ours or --theirs, not both");
    o->prefer = a->opt[VO_OURS] ? VVR_OURS : a->opt[VO_THEIRS] ? VVR_THEIRS : VVR_ASK;
    o->note = a->opt[VO_NOTE]; o->author = vv_author(a); o->dry = a->opt[VO_DRY] != NULL; o->force = a->opt[VO_FORCE] != NULL;
    if (!o->into) o->into = vv_name(a->opt[VO_INTO]);
    VvrResult r;
    memset(&r, 0, sizeof r);
    r.version = VVR_NONE;
    const int rc = go(a->v, o, &r, a->err, sizeof a->err);
    return vv_done(a, rc, &r, what);
}
static int vv_merge(Vv *a) {
    if (a->opt[VO_STOP]) return vv_stop_(a, vv_name(a->opt[VO_INTO]));
    if (a->opt[VO_FINISH]) return vv_finish_(a, vv_name(a->opt[VO_INTO]));
    if (!vv_pos(a, 0)) return vv_say(a, VU_E_ARG, "which branch or version is to come in?");
    VvrMerge o;
    memset(&o, 0, sizeof o);
    const int rc = vv_find(a, 0, &o.version);
    return rc ? rc : vv_together(a, vvr_merge, &o, "merged");
}
static int vv_rebase(Vv *a) {
    VvrMerge o;
    memset(&o, 0, sizeof o);
    o.into = vv_pos(a, 0); o.onto = vv_name(a->opt[VO_ONTO]); o.version = VVR_NONE;
    return vv_together(a, vvr_rebase, &o, "rebased");
}
static int vv_pick(Vv *a) { VvrMerge o; memset(&o, 0, sizeof o); const int rc = vv_find(a, 0, &o.version); return rc ? rc : vv_together(a, vvr_pick, &o, "picked"); }
static int vv_revert(Vv *a) { VvrMerge o; memset(&o, 0, sizeof o); const int rc = vv_find(a, 0, &o.version); return rc ? rc : vv_together(a, vvr_revert, &o, "taken back"); }
static int vv_squash(Vv *a) {                                         /* A..B, or only A: up to the newest */
    const char *s = vv_pos(a, 0), *dots = strstr(s, "..");
    char t[512];
    VvrMerge o;
    memset(&o, 0, sizeof o);
    const size_t n = dots ? (size_t)(dots - s) : strlen(s);
    if (n >= sizeof t) return vv_say(a, VU_E_ARG, "'%s': too long", s);
    memcpy(t, s, n); t[n] = 0;
    int rc = vvr_find(a->v, t, &o.version, a->err, sizeof a->err);
    if (!rc && dots && dots[2]) {                                     /* the library takes everything up to the newest */
        uint64_t b, top;
        if (!(rc = vvr_find(a->v, vv_name(dots + 2), &b, a->err, sizeof a->err)) && !(rc = vvr_find(a->v, a->opt[VO_INTO] ? vv_name(a->opt[VO_INTO]) : "", &top, a->err, sizeof a->err)) && b != top)
            return vv_say(a, VU_E_UNSUPPORTED, "%s is not the newest version of the branch (%llu): only the last ones can become one. Make a branch at %s, squash there, and rebase the rest", dots + 2, (unsigned long long)top, dots + 2);
    }
    return rc ? VV_BAD(a, rc) : vv_together(a, vvr_squash, &o, "together");
}
static int vv_stash(Vv *a) {
    static const struct { const char *name; int what; } sub[] = {{"save", VVR_S_SAVE}, {"list", VVR_S_LIST}, {"take", VVR_S_TAKE}, {"drop", VVR_S_DROP}};
    const char *s = a->n > 2 ? a->pos[2] : "save", *name = a->n > 3 ? a->pos[3] : NULL;
    int what = 0;
    for (int k = 0; k < 4; k++) if (!strcmp(sub[k].name, s)) what = sub[k].what;
    if (!what) return vv_say(a, VU_E_ARG, "stash save, list, take or drop");
    if (what == VVR_S_DROP && !vv_sure(a, "What was put aside is gone for good")) return 2;
    VvrResult r;
    memset(&r, 0, sizeof r);
    r.version = VVR_NONE;
    const int rc = vvr_stash(a->v, what, vv_name(a->opt[VO_INTO]), name, a->opt[VO_NOTE], &r, a->err, sizeof a->err);
    if (rc < 0) { free(r.json.p); return VV_BAD(a, rc); }
    if (what == VVR_S_LIST) {
        if (a->opt[VO_JSON]) vv_raw(a, &r.json);
        else {
            VvJ j;
            vv_load(&j, &r.json);
            int64_t c = j.x + 1;
            for (uint64_t k = 0; k < vv_len(&j, j.x); k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) { vv_text(a, &j, c, "name"); vv_p(a, "  "); vv_time(a, vv_num(&j, c, "time")); vv_p(a, "  from "); vv_text(a, &j, c, "branch"); if (!vv_empty(&j, c, "note")) { vv_p(a, "  "); vv_text(a, &j, c, "note"); } vv_p(a, "\n"); }
            wj_free(&j.d);
        }
        free(r.json.p);
        return 0;
    }
    if (what == VVR_S_SAVE) { free(r.json.p); if (rc == 1) { vv_note(a, "nothing to put aside"); return 1; } vv_note(a, "put aside; the branch is as it was committed"); return 0; }
    if (what == VVR_S_DROP) { free(r.json.p); return 0; }
    if (!rc && !r.conflicts && r.version == VVR_NONE && !a->opt[VO_JSON]) { free(r.json.p); vv_note(a, "taken back into the working file"); return 0; }      /* no version is made of it */
    return vv_done(a, rc, &r, "taken back into the working file");
}
static int vv_conflicts(Vv *a) {
    WJBuf b = {NULL, 0, 0};
    uint64_t open = 0;
    const int rc = vvr_conflicts(a->v, vv_pos(a, 0), &b, &open, a->err, sizeof a->err);
    if (rc) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        int64_t c = j.x + 1;
        for (uint64_t k = 0; k < vv_len(&j, j.x); k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) vv_conflict(a, &j, c);
        vv_note(a, vv_len(&j, j.x) || open ? "%llu to decide" : "no conflicts", (unsigned long long)open);
        wj_free(&j.d);
    }
    free(b.p);
    return open ? 1 : 0;
}
/* resolve [N] ours|theirs|VALUE, with -t -c --row, or --all */
static int vv_resolve(Vv *a) {
    VvrResolve o;
    uint64_t row = 0, left = 0;
    char *own;
    memset(&o, 0, sizeof o);
    o.row = -1; o.branch = vv_name(a->opt[VO_INTO]); o.all = a->opt[VO_ALL] != NULL; o.column = a->opt[VO_COLUMN];
    int rc = vv_count(a, VO_ROW, INT64_MAX, 0, &row);
    if (rc) return rc;
    if (a->opt[VO_ROW]) o.row = (int64_t)row;
    const char *what = a->opt[VO_OURS] ? "ours" : a->opt[VO_THEIRS] ? "theirs" : a->n > 2 ? a->pos[a->n - 1] : NULL;
    const uint32_t numbers = a->opt[VO_OURS] || a->opt[VO_THEIRS] ? 1 : 2;
    if (!what) return vv_say(a, VU_E_ARG, "ours, theirs or a value");
    if (a->n - 2 >= numbers && (vv_u64(a->pos[2], &o.n) || !o.n)) return vv_say(a, VU_E_ARG, "'%s' is no number of a conflict", a->pos[2]);
    vv_table(a, &o.database, &o.table, &own);
    if (!o.n && !o.all && !o.table && !o.column && o.row < 0) { free(own); return vv_say(a, VU_E_ARG, "which conflicts? A number, --table, --column, --row or --all"); }
    if (!strcmp(what, "ours")) o.take = VVR_OURS; else if (!strcmp(what, "theirs")) o.take = VVR_THEIRS; else { o.take = VVR_ASK; o.value = what; }
    rc = vvr_resolve(a->v, &o, &left, a->err, sizeof a->err);
    free(own);
    if (rc) return VV_BAD(a, rc);
    if (a->opt[VO_JSON]) vv_p(a, "{\"left\":%llu}\n", (unsigned long long)left);
    else if (left) vv_note(a, "%llu still to decide", (unsigned long long)left); else vv_note(a, "all is decided: finish makes the version");
    return left ? 1 : 0;
}

/* ================================================================ keep and clean */

static int vv_label(Vv *a) {
    const char *name = vv_pos(a, 0);
    int rc;
    if (!name || a->opt[VO_LIST]) {
        WJBuf b = {NULL, 0, 0};
        if ((rc = vvr_labels(a->v, &b, a->err, sizeof a->err))) { free(b.p); return VV_BAD(a, rc); }
        if (a->opt[VO_JSON]) vv_raw(a, &b);
        else {
            VvJ j;
            vv_load(&j, &b);
            int64_t c = j.x + 1;
            for (uint64_t k = 0; k < vv_len(&j, j.x); k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) { vv_text(a, &j, c, "name"); vv_p(a, "  %lld  ", (long long)vv_num(&j, c, "version")); vv_time(a, vv_num(&j, c, "time")); vv_p(a, "\n"); }
            wj_free(&j.d);
        }
        free(b.p);
        return 0;
    }
    uint64_t x = VVR_NONE;
    if (!a->opt[VO_DELETE] && (rc = vv_find(a, 1, &x))) return rc;
    if ((rc = vvr_label(a->v, name, x, a->err, sizeof a->err))) return VV_BAD(a, rc);
    if (x != VVR_NONE) vv_note(a, "%s is version %llu", name, (unsigned long long)x);
    return 0;
}
static int vv_export(Vv *a) {
    uint64_t x;
    int rc = vv_find(a, 0, &x);
    if (rc) return rc;
    if ((rc = vvr_export(a->v, x, a->pos[3], a->opt[VO_FORCE] ? VU_REPLACE : VU_CREATE, a->err, sizeof a->err))) return VV_BAD(a, rc);
    vv_note(a, "version %llu -> %s", (unsigned long long)x, a->pos[3]);
    return 0;
}
static int vv_complete(Vv *a) { uint64_t x; int rc = vv_find(a, 0, &x); if (rc) return rc; return (rc = vvr_complete(a->v, x, a->err, sizeof a->err)) ? VV_BAD(a, rc) : 0; }
static int vv_keep(Vv *a) {
    uint64_t x;
    int rc = vv_find(a, 0, &x);
    if (rc) return rc;
    const char *s = a->n > 3 ? a->pos[3] : "on";
    if (strcmp(s, "on") && strcmp(s, "off")) return vv_say(a, VU_E_ARG, "on or off");
    return (rc = vvr_keep(a->v, x, !strcmp(s, "on"), a->err, sizeof a->err)) ? VV_BAD(a, rc) : 0;
}
/* the file as it was then. What it is now is kept first, and the result is a version too: nothing gets lost by it */
static int vv_back(Vv *a) {
    uint64_t x, n = VVR_NONE;
    char note[80];
    const char *author = vv_author(a);
    int rc = vv_find(a, 0, &x);
    if (rc) return rc;
    V9Stat st;
    snprintf(note, sizeof note, "before going back to version %llu", (unsigned long long)x);
    const int gone = v9_stat(a->pos[0], &st) != 0;      /* it was deleted: there is nothing to keep, and it comes back */
    const VvrCommit was = {.note = note, .author = author};
    if (!gone && (rc = vvr_commit(a->v, &was, &n, a->err, sizeof a->err)) < 0) {
        if (rc != VU_E_CORRUPT || vvr_kind(a->v) == VVR_FILE) return VV_BAD(a, rc);
        a->err[0] = 0;                                                /* it is damaged: it stays beside the whole one */
    }
    if (!gone && !rc) vv_note(a, "what it was until now is version %llu", (unsigned long long)n);
    if ((rc = vvr_back(a->v, x, NULL, NULL, NULL, a->err, sizeof a->err))) return VV_BAD(a, rc);
    if (vvr_aside(a->v)) vv_note(a, "the damaged file is %s now", vvr_aside(a->v));
    char again[80];
    snprintf(again, sizeof again, "version %llu again", (unsigned long long)x);
    const VvrCommit now = {.note = a->opt[VO_NOTE] ? a->opt[VO_NOTE] : again, .author = author};
    if ((rc = vvr_commit(a->v, &now, &n, a->err, sizeof a->err)) < 0) return VV_BAD(a, rc);
    if (rc == 1 && (rc = vvr_find(a->v, "", &n, a->err, sizeof a->err))) return VV_BAD(a, rc);
    if (a->opt[VO_JSON]) vv_p(a, "{\"version\":%llu}\n", (unsigned long long)n); else vv_p(a, "as in version %llu, and that is version %llu now\n", (unsigned long long)x, (unsigned long long)n);
    return 0;
}
static int vv_drop(Vv *a) {
    uint64_t x;
    int rc = vv_find(a, 0, &x);
    if (rc) return rc;
    if (!vv_sure(a, "This version goes for good")) return 2;
    return (rc = vvr_drop(a->v, x, a->err, sizeof a->err)) ? VV_BAD(a, rc) : 0;
}
static int vv_follow(Vv *a) {
    const int rc = vvr_follow(a->pos[0], vv_pos(a, 0), a->err, sizeof a->err);
    return rc ? VV_BAD(a, rc) : 0;
}
static int vv_care(Vv *a) {
    VvrResult r;
    memset(&r, 0, sizeof r);
    r.version = VVR_NONE;
    int rc;
    if (a->opt[VO_PURGE]) {
        VvWhere w;
        const char *db, *table;
        char *own;
        if (!a->opt[VO_WHERE]) return vv_say(a, VU_E_ARG, "--where says which rows");
        if ((rc = vv_where(a, a->opt[VO_WHERE], &w))) { free(w.text); return rc; }
        if (!vv_sure(a, "These rows go out of every version, every label and every working file, for good. The versions that had them get new numbers")) { free(w.text); return 2; }
        vv_table(a, &db, &table, &own);
        rc = vvr_purge(a->v, db, table, w.t, w.n, w.any, &r, a->err, sizeof a->err);
        free(own); free(w.text);
        if (rc) { free(r.json.p); return VV_BAD(a, rc); }
        if (a->opt[VO_JSON]) vv_raw(a, &r.json);
        else { VvJ j; vv_load(&j, &r.json); vv_p(a, "%lld rows taken out, %llu versions made again\n", (long long)vv_num(&j, j.x, "rows"), (unsigned long long)r.versions); wj_free(&j.d); vv_note(a, "copies, exports and backups made before still have them"); }
        free(r.json.p);
        return 0;
    }
    uint64_t days;
    if ((rc = vv_count(a, VO_DAYS, 100000, (uint64_t)vcol_setting_num("versions.cleanDays", UINT32_MAX), &days))) return rc;
    const VvrClean o = {.days = (uint32_t)days, .dry = a->opt[VO_DRY] != NULL, .deep = a->opt[VO_DEEP] != NULL};
    if ((rc = vvr_clean(a->v, &o, &r, a->err, sizeof a->err))) { free(r.json.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &r.json);
    else {
        VvJ j;
        vv_load(&j, &r.json);
        const int64_t f = vv_at(&j, j.x, "files");
        int64_t c = f + 1;
        for (uint64_t k = 0; k < vv_len(&j, f); k++, c = (int64_t)wj_next(&j.d, (uint64_t)c)) { vv_node(a, &j, c); vv_p(a, "\n"); }
        vv_p(a, "%llu version%s, %llu file%s, ", (unsigned long long)r.versions, r.versions == 1 ? "" : "s", (unsigned long long)vv_len(&j, f), vv_len(&j, f) == 1 ? "" : "s"); vv_size(a, vv_num(&j, j.x, "bytes")); vv_p(a, o.dry ? " would go\n" : " are gone\n");
        wj_free(&j.d);
    }
    free(r.json.p);
    return 0;
}
static int vv_limits(Vv *a) {
    uint64_t d, p;
    int rc;
    if (!a->opt[VO_DIFFS] && !a->opt[VO_PERCENT]) return vv_say(a, VU_E_ARG, "--diffs or --percent");
    if ((rc = vv_count(a, VO_DIFFS, 1024, 0, &d)) || (rc = vv_count(a, VO_PERCENT, 100, 0, &p))) return rc;
    return (rc = vvr_limits(a->v, (uint32_t)d, (uint32_t)p, a->err, sizeof a->err)) ? VV_BAD(a, rc) : 0;
}
static int vv_rebuild(Vv *a) {
    WJBuf b = {NULL, 0, 0};
    const int rc = vvr_rebuild(a->pos[0], &b, a->err, sizeof a->err);
    if (rc) { free(b.p); return VV_BAD(a, rc); }
    if (a->opt[VO_JSON]) vv_raw(a, &b);
    else {
        VvJ j;
        vv_load(&j, &b);
        vv_p(a, "%lld versions, %lld branches\n", (long long)vv_num(&j, j.x, "versions"), (long long)vv_num(&j, j.x, "branches"));
        if (!vv_empty(&j, j.x, "skipped")) { const WJNode *n = &j.d.node[vv_at(&j, j.x, "skipped")]; WJBuf t = {NULL, 0, 0}; vv_clean(j.d.text + n->v.s.a, n->v.s.b, 1, &t); vv_p(a, "left out:\n%.*s\n", (int)t.n, (const char *)t.p); free(t.p); }
        vv_p(a, "not in the files, so lost: "); vv_text(a, &j, j.x, "lost"); vv_p(a, "\n");
        wj_free(&j.d);
    }
    free(b.p);
    return 0;
}

/* ================================================================ the list, help, main */

#define VV_ALL (VVO(VO_JSON) | VVO(VO_QUIET) | VVO(VO_YES) | VVO(VO_HELP))
#define VV_T (VVO(VO_TABLE) | VVO(VO_DB))
#define VV_M (VVO(VO_NOTE) | VVO(VO_AUTHOR) | VVO(VO_INTO) | VVO(VO_OURS) | VVO(VO_THEIRS) | VVO(VO_DRY))
static const VvCmd vv_cmds[] = {
    {"init", "[--name main]", "begins: version 1 and the lookup file", 0, 0, VVO(VO_NAME) | VVO(VO_NOTE) | VVO(VO_AUTHOR) | VVO(VO_ECC), vv_init},
    {"status", "[BRANCH]", "what is not committed, open conflicts", 0, 1, 0, vv_status},
    {"log", "[NAME] [-n N] [--graph] [--table T]", "the history, newest first", 0, 1, VVO(VO_MOST) | VVO(VO_GRAPH) | VVO(VO_ALL) | VVO(VO_TABLE), vv_log},
    {"show", "[VERSION]", "one version and what it changed", 0, 1, 0, vv_show},
    {"tables", "[VERSION]", "the tables of a version", 0, 1, 0, vv_tables},
    {"compare", "[A [B]] [-t TABLE] [--rows]", "what is different; without B: with the changes not committed", 0, 2, VV_T | VVO(VO_ROWS) | VVO(VO_MOST), vv_compare},
    {"who", "[VERSION] -t TABLE -c COLUMN --row N", "the version that changed this cell last", 0, 1, VV_T | VVO(VO_COLUMN) | VVO(VO_ROW), vv_who},
    {"verify", "[VERSION]", "keys, checksums and chains of all version files", 0, 1, 0, vv_verify},
    {"commit", "[BRANCH] -m NOTE [--author NAME] [--full] [--checkpoint]", "makes a version of the working file", 0, 1, VVO(VO_NOTE) | VVO(VO_AUTHOR) | VVO(VO_FULL) | VVO(VO_CHECKPOINT), vv_commit},
    {"branch", "[NAME [--from VERSION] [--rename NEW] [--delete] [--protect on|off] [--close on|off]]", "lists, makes and changes branches", 0, 1, VVO(VO_FROM) | VVO(VO_RENAME) | VVO(VO_DELETE) | VVO(VO_PROTECT) | VVO(VO_CLOSE) | VVO(VO_FORCE), vv_branch},
    {"switch", "BRANCH", "the branch that is meant when none is named", 1, 1, 0, vv_switch},
    {"path", "[BRANCH]", "the working file of a branch, for other programs", 0, 1, 0, vv_path},
    {"stash", "[save|list|take|drop [NAME]]", "puts changes aside and takes them back", 0, 2, VVO(VO_NOTE) | VVO(VO_INTO), vv_stash},
    {"discard", "[BRANCH] [-t TABLE]", "throws away what is not committed", 0, 1, VV_T, vv_discard},
    {"merge", "NAME [--into BRANCH] [-m NOTE] [--ours | --theirs] [--dry-run] | --finish | --stop", "brings the versions of a branch into another one", 0, 1, VV_M | VVO(VO_STOP) | VVO(VO_FINISH), vv_merge},
    {"conflicts", "[BRANCH]", "what is to be decided", 0, 1, 0, vv_conflicts},
    {"resolve", "[N] ours|theirs|VALUE [-t T] [-c C] [--row N] [--all]", "decides one conflict, a table, a column, a row or all", 0, 2, VV_T | VVO(VO_COLUMN) | VVO(VO_ROW) | VVO(VO_ALL) | VVO(VO_INTO) | VVO(VO_OURS) | VVO(VO_THEIRS), vv_resolve},
    {"finish", "[BRANCH]", "all is decided: makes the version", 0, 1, 0, vv_finish},
    {"stop", "[BRANCH]", "gives the open merge up; everything is as before", 0, 1, 0, vv_stop},
    {"rebase", "[BRANCH] [--onto VERSION] [--force]", "the versions of a branch on top of the newest of its prime", 0, 1, VV_M | VVO(VO_ONTO) | VVO(VO_FORCE), vv_rebase},
    {"pick", "VERSION", "the change of one version onto this branch", 1, 1, VV_M, vv_pick},
    {"revert", "VERSION", "takes the change of one version back, as a new version", 1, 1, VV_M, vv_revert},
    {"squash", "A..B -m NOTE", "the last versions of a branch become one", 1, 1, VV_M | VVO(VO_FORCE), vv_squash},
    {"reset", "VERSION [--into BRANCH] [--force]", "the branch points to this version", 1, 1, VVO(VO_INTO) | VVO(VO_FORCE), vv_reset},
    {"label", "[NAME [VERSION]] [--list] [--delete]", "names for versions", 0, 2, VVO(VO_LIST) | VVO(VO_DELETE), vv_label},
    {"export", "VERSION NEW.vcol", "a version as an ordinary file", 2, 2, VVO(VO_FORCE), vv_export},
    {"complete", "VERSION", "a complete file instead of a diff, read faster", 1, 1, 0, vv_complete},
    {"back", "VERSION [-m NOTE]", "the file as it was then; what it is now is kept first", 1, 1, VVO(VO_NOTE) | VVO(VO_AUTHOR), vv_back},
    {"drop", "VERSION", "one old version goes (files that are no Vcol files)", 1, 1, 0, vv_drop},
    {"follow", "OLDNAME", "the file was called so before: its versions come along", 1, 1, 0, vv_follow},
    {"keep", "VERSION [on|off]", "clean never takes it", 1, 2, 0, vv_keep},
    {"clean", "[--days 30] [--dry-run] [--deep] | --purge [-t TABLE] -w CONDITION", "removes versions that nothing reaches; or rows from every version", 0, 0, VV_T | VVO(VO_DAYS) | VVO(VO_DRY) | VVO(VO_DEEP) | VVO(VO_PURGE) | VVO(VO_WHERE), vv_care},
    {"limits", "[--diffs N] [--percent P]", "when a version becomes complete", 0, 0, VVO(VO_DIFFS) | VVO(VO_PERCENT), vv_limits},
    {"rebuild", "", "makes a lost lookup file again from the version files", 0, 0, 0, vv_rebuild},
};
#define VV_NCMD (sizeof vv_cmds / sizeof *vv_cmds)
static const VvCmd *vv_cmd(const char *s) { for (size_t k = 0; k < VV_NCMD; k++) if (!strcmp(vv_cmds[k].name, s)) return &vv_cmds[k]; return NULL; }
static void vv_help(FILE *f, const char *as, const VvCmd *c) {
    if (c) {
        fprintf(f, "%s FILE %s %s\n  %s\n", as, c->name, c->use, c->what);
        for (int k = 0; k < VO_N; k++) {
            if (!((c->opts | VV_ALL) & VVO(k))) continue;
            char t[80];
            if (vv_opts[k].c) snprintf(t, sizeof t, "-%c, --%s %s", vv_opts[k].c, vv_opts[k].name, vv_opts[k].arg ? vv_opts[k].arg : ""); else snprintf(t, sizeof t, "    --%s %s", vv_opts[k].name, vv_opts[k].arg ? vv_opts[k].arg : "");
            fprintf(f, "  %-28s %s\n", t, vv_opts[k].help);
        }
        return;
    }
    fprintf(f, "%s FILE WHAT ...      versions of a file. FILE: any file (report.docx, photo.jpg); with branches too: sales.vcol, a database file, or a set (*.ptn.lku)\n\n", as);
    for (size_t k = 0; k < VV_NCMD; k++) fprintf(f, "  %-10s %s\n", vv_cmds[k].name, vv_cmds[k].what);
    fprintf(f, "\nA version is called by its number (7), its branch (dev), its label (\"release 1\"), or dev~2: two before the newest.\nReading commands of vcol take it behind the file: vcol cat sales.vcol@dev\n%s FILE WHAT --help says more\n", as);
}
/* argv: FILE WHAT .. with options anywhere. as: how the program is called. out: where answers go. preset: options given before, a bit each (VVO). -> how the program ends */
static int vv_main(int argc, const char *const *argv, const char *as, FILE *out, uint64_t preset) {
    Vv a;
    int plain = 0, rc;
    uint64_t seen = 0;
    memset(&a, 0, sizeof a);
    a.as = as; a.f = out;
    for (int k = 0; k < VO_N; k++) if (preset & VVO(k)) a.opt[k] = "";
    for (int k = 0; k < argc; k++) {
        const char *s = argv[k];
        if (plain || s[0] != '-' || !s[1]) { if (a.n == VV_MANY) return vv_say(&a, VU_E_ARG, "too many arguments"); a.pos[a.n++] = s; continue; }
        if (!strcmp(s, "--")) { plain = 1; continue; }
        const char *eq = s[1] == '-' ? strchr(s, '=') : NULL, *val = NULL;
        int o = -1;
        if (s[1] == '-') { const size_t l = eq ? (size_t)(eq - s - 2) : strlen(s + 2); for (int q = 0; q < VO_N; q++) if (strlen(vv_opts[q].name) == l && !memcmp(vv_opts[q].name, s + 2, l)) o = q; if (eq) val = eq + 1; }
        else { for (int q = 0; q < VO_N; q++) if (vv_opts[q].c == s[1]) o = q; if (s[2]) val = s + 2; }
        if (o < 0 || (!vv_opts[o].arg && val)) return vv_say(&a, VU_E_ARG, "there is no option %s", s);      /* -qy is not taken apart */
        if (vv_opts[o].arg && !val) { if (++k >= argc) return vv_say(&a, VU_E_ARG, "--%s needs %s", vv_opts[o].name, vv_opts[o].arg); val = argv[k]; }
        a.opt[o] = val ? val : "";
        seen |= VVO(o);
    }
    const VvCmd *c = a.n > 1 ? vv_cmd(a.pos[1]) : a.n == 1 ? vv_cmd("status") : NULL;
    if (a.opt[VO_HELP] || !a.n) { vv_help(a.opt[VO_HELP] ? out : stderr, as, a.n > 1 ? c : a.n == 1 ? vv_cmd(a.pos[0]) : NULL); return a.opt[VO_HELP] ? 0 : 2; }
    if (!c) { vv_say(&a, VU_E_ARG, "there is no '%s'. %s --help lists what there is", a.pos[1], as); return 2; }
    const uint32_t given = a.n > 2 ? a.n - 2 : 0;
    if (given < c->least || given > c->most) return vv_say(&a, VU_E_ARG, "%s FILE %s %s", as, c->name, c->use);
    for (int k = 0; k < VO_N; k++) if ((seen & VVO(k)) && !((c->opts | VV_ALL) & VVO(k))) return vv_say(&a, VU_E_ARG, "%s has no option --%s", c->name, vv_opts[k].name);
    if (c->run != vv_init && c->run != vv_rebuild && c->run != vv_follow && (rc = vvr_open(a.pos[0], &a.v, a.err, sizeof a.err))) { rc = VV_BAD(&a, rc); if (rc == 4 && vu_exists(a.pos[0]) == 1) vv_note(&a, "%s %s init begins them", as, a.pos[0]); return rc; }
    static const char *const both = " init status log show commit export path label keep compare discard back drop follow verify clean rebuild complete ";      /* what there is for any file */
    char name[40];
    snprintf(name, sizeof name, " %s ", c->name);
    if (a.v && vvr_kind(a.v) == VVR_FILE && !strstr(both, name)) rc = vv_say(&a, VU_E_ARG, "%s: this is a file without tables. It has one row of versions, no branches, and nothing that could be merged", c->name); else rc = c->run(&a);
    vvr_close(a.v);
    if (a.out.n && fwrite(a.out.p, 1, (size_t)a.out.n, out) != (size_t)a.out.n && !rc) rc = 3;
    free(a.out.p);
    return rc;
}

#ifndef VCOL_VER_INSIDE
int main(int argc, char **argv) {
#ifdef _WIN32
    int n = 0;
    LPWSTR *w = CommandLineToArgvW(GetCommandLineW(), &n);
    char **v = w && n ? (char **)calloc((size_t)n + 1, sizeof *v) : NULL;
    if (v) {                                                          /* UTF-8, whatever the code page is */
        for (int k = 0; k < n; k++) { const int m = WideCharToMultiByte(CP_UTF8, 0, w[k], -1, NULL, 0, NULL, NULL); if (!(v[k] = (char *)calloc((size_t)m + 1, 1))) return 3; WideCharToMultiByte(CP_UTF8, 0, w[k], -1, v[k], m, NULL, NULL); }
        argc = n; argv = v;
    }
    if (w) LocalFree(w);
    _setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY);
    if (_isatty(_fileno(stdout)) || _isatty(_fileno(stderr))) SetConsoleOutputCP(CP_UTF8);
#else
    signal(SIGPIPE, SIG_DFL);
#endif
    { char e[1200] = ""; if (vcol_settings_start(e, sizeof e)) { fprintf(stderr, "vcol-ver: %s. Repair it, or vcol settings reset\n", e); return 7; } }
    int rc = vv_main(argc - 1, (const char *const *)(argv + 1), "vcol-ver", stdout, 0);
    if (fflush(stdout) || ferror(stdout)) { fputs("vcol-ver: the output cannot be written\n", stderr); if (rc <= 1) rc = 3; }
    return rc;
}
#endif
