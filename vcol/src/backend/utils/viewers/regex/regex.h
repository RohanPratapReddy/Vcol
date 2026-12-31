/* regex.h: patterns (regular expressions), and searching with them in everything that Vcol holds. Design: .dmp/.regex, what was built of it: .dmp/design/regex.md
 *
 * Two parts:
 *   1. the engine: a pattern becomes a program that never changes, any number of threads search with it. The time grows with the length of the text and never explodes, whatever the pattern is.
 *   2. vcol_search: one call with JSON for viewers, programs and pages: a text, a file, an archive, a file system, tables and databases, and versions of all these.
 *
 * What a pattern may have: characters, . [a-z] [^a-z] [a-z&&[^aeiou]] [a-z--[aeiou]] [[:alpha:]] \d \w \s \h \v \R \N and their opposites, \p{L} \p{Greek} \P{Lu}, | ( ) (?: ) (?<name> ) (?P<name> ), * + ? {n} {n,} {n,m} and
 * the short forms *? +? ?? {n,m}?, ^ $ \A \z \b \B \b{start} \b{end}, \x41 \x{1F600} \u0041 \Q..\E, (?i) (?m) (?s) (?x) (?a) (?U) (?-i) (?i: ), (?# ), looks of any length ahead and behind: (?=..) (?!..) (?<=..) (?<!..), at most 32,
 * a group again: \1 .. \999 \k<name> \g{1} \g{-1} (?P=name), and what keeps all that it took: (?> ) *+ ++ ?+ {n,m}+.
 * With looks the time still grows only with the text. With \1, (?> ) and *+ nobody can promise that, so there the steps are counted: about 16 million, and 64 more for each character. A search that needs more ends and says so
 * (VCOL_RX_LIMIT); it never hangs. What is not there: recursion, conditions (?(1) ), calls of groups, \K \G \X \Z.
 * In a text that is read piece by piece a look behind sees at least 1 MiB (or a quarter of `longest`) of what stands before.
 * Of all places where the pattern fits, the first one counts; there, the one that Perl, Python and Rust would take (the first alternative that fits, * as long as it can). */
#ifndef VCOL_REGEX_H
#define VCOL_REGEX_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================ 1. the engine */

typedef struct VcolRegex VcolRegex;                                   /* a pattern. Never changes: for any number of threads */
typedef struct VcolRegexRun VcolRegexRun;                             /* what a search needs to remember: one for each thread. Keep it: it learns the way through the pattern and gets faster */
enum {
    VCOL_RX_NOCASE = 1,                                               /* (?i) capital and small letters are the same */
    VCOL_RX_LINES = 2,                                                /* (?m) ^ and $ also at the ends of lines */
    VCOL_RX_DOTALL = 4,                                               /* (?s) . also takes the end of a line */
    VCOL_RX_SPACED = 8,                                               /* (?x) blanks and # notes in the pattern do not count */
    VCOL_RX_ASCII = 16,                                               /* (?a) \d \w \s \b and case: only ASCII */
    VCOL_RX_SHORT = 32,                                               /* (?U) * is short and *? long */
    VCOL_RX_PLAIN = 64,                                               /* no pattern: these characters */
    VCOL_RX_WORD = 128,                                               /* only whole words */
    VCOL_RX_ONE_LINE = 256,                                           /* a hit never goes over the end of a line, unless the pattern says \n itself: [^a] and \s do not take it. Much faster with threads */
    VCOL_RX_CRLF = 512,                                               /* \r\n ends a line too, for ^ $ and . */
    VCOL_RX_BYTES = 1024,                                             /* the text is any bytes: . and [^a] take one byte, \xFF is that byte. Letters above ASCII in the pattern stand for their UTF-8 */
    VCOL_RX_HEX = 2048,                                               /* bytes, and the pattern is written in hex: 4D 5A ?? 00 4? (00|FF){2,8} [30-39] .  Blanks do not count.
                                                                       * The first ? of a byte is no repeat, and * + { } take as little as they can */
    VCOL_RX_UTF16LE = 4096, VCOL_RX_UTF16BE = 8192                    /* the text is UTF-16. All places are still bytes. Without one of the last four: UTF-8; bytes that are none fit nothing */
};
typedef struct { int code; uint32_t at; char text[200]; } VcolRegexErr;      /* code 0: good. at: the byte of the pattern where it went wrong */
enum { VCOL_RX_BAD = 1 /* the pattern is wrong */, VCOL_RX_CANNOT = 2 /* not possible here */, VCOL_RX_LARGE = 3 /* too large */ };

VcolRegex *vcol_regex_new(const char *pattern, uint64_t n, uint32_t flags, VcolRegexErr *err);      /* NULL: err (may be NULL) says why */
VcolRegex *vcol_regex_many(const char *const *patterns, const uint64_t *n, uint32_t count, uint32_t flags, VcolRegexErr *err);      /* several at once: a hit says which one */
void vcol_regex_free(VcolRegex *re);
uint32_t vcol_regex_groups(const VcolRegex *re);                      /* how many groups ( ), without the whole hit */
const char *vcol_regex_name(const VcolRegex *re, uint32_t group);     /* or NULL */
int64_t vcol_regex_group(const VcolRegex *re, const char *name, size_t n);      /* its number, -1 */
int vcol_regex_in_line(const VcolRegex *re);                          /* 1: no hit can go over the end of a line: a text may be cut there, and its parts be searched at the same time */
VcolRegexRun *vcol_regex_run(const VcolRegex *re);
void vcol_regex_run_free(VcolRegexRun *r);

/* The text may be a part of a longer one. before: the character before it, -1: there is none (0 is right for any that is no letter and no end of a line). more: it goes on behind n */
typedef struct { const uint8_t *p; uint64_t n; int32_t before; int more; } VcolRegexText;
typedef struct { uint64_t from, to; uint32_t which; uint64_t again; } VcolRegexHit;      /* bytes [from, to). which: of vcol_regex_many. again: see VCOL_RX_MORE */
enum { VCOL_RX_NONE = 0, VCOL_RX_HIT = 1, VCOL_RX_MORE = 2 /* only with `more`: not decided. Ask again with a text that has the bytes from `again` on, and what follows */,
       VCOL_RX_LIMIT = -1000 /* only with \1 (?> ) *+: too many steps. Whether there is a hit at `again` or later is not known */ };
int vcol_regex_find(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, VcolRegexHit *hit);      /* the first hit that begins at `from` or later */
int vcol_regex_is(VcolRegexRun *r, const uint8_t *p, uint64_t n);     /* 1: it is in there somewhere, 0, or VCOL_RX_LIMIT. Faster than find */
/* the next hit behind `hit` (from = to = UINT64_MAX: the first one), as findall of other languages: hits do not overlap, an empty one right behind another does not count */
int vcol_regex_next(VcolRegexRun *r, const VcolRegexText *t, VcolRegexHit *hit);
/* the groups of a hit: at[2 k], at[2 k + 1] for group k, 0: the whole; UINT64_MAX: it took no part. at: room for 2 (groups + 1). 0, or -1: too much memory or too many steps. t: the text of the last find or next */
int vcol_regex_parts(VcolRegexRun *r, const VcolRegexText *t, const VcolRegexHit *hit, uint64_t *at);
/* what stands for a hit when it is replaced: $1 ${1} ${name} \1 .. \9, $0 \0 \& the whole, $$ \\ the signs themselves, \n \t. put is called for each piece. NULL, or what is wrong with `with` */
const char *vcol_regex_replace(const VcolRegex *re, const uint8_t *text, const uint64_t *at, const char *with, uint64_t n, void (*put)(void *who, const uint8_t *p, uint64_t n), void *who);

/* Many short texts: text k is p[ends[k - 1] .. ends[k]). yes[k] = 1: it is in there, 0: it is not, 2: VCOL_RX_LIMIT. valid: NULL, or 0 for texts that do not count. -> how many have it */
uint64_t vcol_regex_rows(VcolRegexRun *r, const uint8_t *p, const uint64_t *ends, uint64_t rows, const uint8_t *valid, uint8_t *yes);

/* A text of any length, piece by piece. read: up to n bytes from place `at`, *got 0 only at the end; not 0: an error, which comes back, as VCOL_RX_LIMIT does. see: a hit, with its places in the whole text; not 0 ends it, and comes back. Both are called on
 * this thread only. line: from 1, the line in which the hit begins; text .. text + n: that line, to the end of the line in which the hit ends, at most 64 KiB on both sides, at: its place; in, hit: the same hit as
 * vcol_regex_parts wants it */
typedef struct { uint64_t line, at; const uint8_t *text; uint64_t n; const VcolRegexText *in; VcolRegexHit hit; VcolRegexRun *run; } VcolRegexLine;
typedef int (*VcolRegexRead)(void *who, uint64_t at, uint8_t *p, uint64_t n, uint64_t *got);
typedef int (*VcolRegexSee)(void *who, const VcolRegexHit *hit, const VcolRegexLine *line);
typedef struct {
    uint64_t from, line;                                              /* where to begin, and in which line that is (0: 1) */
    uint64_t most;                                                    /* so many bytes, 0: to the end */
    uint64_t block;                                                   /* read at once, 0: 1 MiB; with threads 2 MiB for each of them */
    uint64_t longest;                                                 /* so long may a hit be, 0: 64 MiB. A longer one is cut there */
    int threads;                                                      /* 0: as many as useful, 1: none. More than one only for patterns that stay in a line */
    int per_line;                                                     /* 1: only the first hit of each line */
} VcolRegexEach;
typedef struct { uint64_t at, line; int end; } VcolRegexDone;         /* how far it came: `from` and `line` for the next time; when `see` said stop: that hit, which then comes again. end: that was all */
int vcol_regex_each(const VcolRegex *re, const VcolRegexEach *o, VcolRegexRead read, void *who_read, VcolRegexSee see, void *who_see, VcolRegexDone *done);

/* ================================================================ 2. searching in everything (search.c): with WJBuf, so only behind vcol.h */

#ifdef VCOL_H
/* ask: a JSON object -> out: JSON. "do":
 *   check    pattern HOW               {"good","at","why","groups":[null or a name,..],"in_line"}: while somebody types. at: the byte in the pattern, one: which of several. A wrong pattern is no error here
 *   find     pattern HOW, a place, WHAT          {"hits":[HIT,..],"files","bytes","skipped":[{"path","error"},..],"next"}
 *   count    the same                  {"hits","files","bytes","in":[{"path" or "database","table","column", "hits"},..],"skipped","next"}: how many lines or cells have it
 *   replace  pattern HOW text with     {"text","n"}: a text with every hit replaced ($1, ${name}: vcol_regex_replace). Files are changed by their editors, which know what else has to change
 *
 * pattern: a text, or a list of texts: any of them.
 * HOW: case (true: capital and small letters differ, false: they do not; without it: they do when there is a capital letter in the pattern), word, regex (false: just these characters), ascii, dotall, spaced, across (a hit may go
 *       over the ends of lines), hex (bytes, as VCOL_RX_HEX), encoding (utf-8, bytes, utf-16le, utf-16be; without it the file decides). ^ and $ are the begin and the end of a line, also of one with \r\n
 * A place, one of these:
 *   on         a text                  the text itself (for `replace`: text)
 *   path                               a file on the disk. Word, PDF and what the viewers can show as such (viewers.h) is searched by its words, unless hex, encoding or binary is given; a hit then has "page" for a PDF, and no "at"
 *                                      In an archive and a disk they are searched by their words too: such a file is copied into a private folder for that moment
 *   archive    [in name]               the files of an archive .vcol. in: a folder or file there, name: only files that fit: *.log, or with folders (** stands for any), or a list of them
 *   disk       [in name user]          the files of a file system .vcol, those that `user` (a number; none: the administrator) may read
 *   table      [database tables columns]         texts, labels, documents, numbers, dates (2026-12-30T12:00:00 as SQL shows them), true and false of a .vcol. Arrays of numbers only in columns that are named; pictures, sound and film never: a plain file with one table or several, or a database file. tables, columns: a name or names, without them all
 *   version                            to all but `on`: this version of the family of the file ("dev", "release 1", "dev~2", 7); to a table without a family: the state before this change (w5_versions)
 *   versions:true                      the file as it is and then every version, newest first. A line or cell that is the same in several versions is told once, for the newest. After `next` one may come again
 * WHAT: most (1000 hits), bytes (so many are looked at, then it comes back; 1 GB), next (from the last answer, as it is: goes on there; all else has to be the same), binary:true (also files with zero bytes; else they are left out),
 *       per_line:false (every hit, not only the first of a line or cell), groups:true, wide (200: bytes of the line on both sides), size (files above it are left out), threads (0: as many as useful),
 *       program:"none" (never through a LibreOffice of the user)
 * HIT: {"path" or "database","table","column","row" (from 0); "version" (with versions); "line" (from 1), "at","n" (bytes, in the file or cell), "text": what stands around it, "from","to": where the hit is in that, counted as pages
 *      do (UTF-16), "which" (with several patterns), "groups":[null or {"name","at","n","text"},..]}
 * Many files are looked at at the same time; hits come in the order of the files all the same. Nothing is written, but for a version that has to be laid together (a file beside the family that goes at the end).
 * A file or cell in which a pattern with \1, (?> ) or *+ needs too many steps stands in "skipped"; its hits up to there are told.
 * WHO MAY: vcol_search works for the account of this program: rights in a database (db/db.h, 7) count, also for older versions, where those of the file as it is now are asked.
 * vcol_search_as works for somebody else, whom the program has already recognised; the question itself cannot say who asks. A table without the right to select is left out ("skipped"), or not even named when `permissions` hide it;
 * one that is asked for by name is an error. The bytes and the files of a database that has rights: only with all rights on it. What stands in the text `on` is not asked about */
typedef struct {
    const char *who;                                                  /* as vdb_as: "key:.." or "account:..", NULL: this program */
    const char *name, *password;                                      /* as vdb_login, NULL: nobody logs in */
    const char *permissions;                                          /* as ucred.vcol keeps them for a user (utils/users/ucred.h): select on ".."; NULL: no such limit, "": nothing */
    uint64_t user; int all_files;                                     /* in a file system: the number of its user; all_files: the administrator. Neither: no file system */
    int (*reach)(void *ctx, const char *path, char *err, size_t errlen); void *ctx;      /* may this file be touched at all? 0 or a VU_E_ code. NULL: any */
} VcolSearchMay;
int vcol_search_as(const VcolSearchMay *may, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
int vcol_search(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#endif
#ifdef __cplusplus
}
#endif
#endif
