/* text.h: every file that is a text, to look at and to change: notes, logs, code, settings, CSV .. Design: .dmp/design/viewers.md, section 15
 *
 * C reads, changes, searches and saves; windows, pages and terminals draw. The file is not read into memory: only what is shown is, so a log of 50 GB opens like a note, and can be changed. Its bytes stay as they are
 * except where something was typed: bytes that are no characters are shown as U+FFFD and survive, line ends stay what they are, also mixed ones. What is typed gets the line ends and the encoding of the file. */
#ifndef VCOL_TEXT_H
#define VCOL_TEXT_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct VcolText VcolText;                                     /* one file that is open. One thread at a time */
/* as: the encoding (names: `views` of ../hex/hex.h), NULL: the mark at the beginning says it, else it is guessed. Without `as`, a file that is no text is refused with VU_E_DATA: it is one for the hex view */
int vcol_text_open(const char *path, int change, const char *as, VcolText **out, char *err, size_t errlen);
int vcol_text_new(const char *path, const char *as, VcolText **out, char *err, size_t errlen);      /* a file that is not there yet: `save` makes it. as NULL: utf-8 */
void vcol_text_close(VcolText *v);                                    /* what was not saved is gone: `state` tells before */

/* Places are [line, column]: lines count from 1, as they are shown; columns from 0, in units of UTF-16, as texts in a page count. ask: a JSON object -> out: JSON. "do":
 *
 * without a file (v may be NULL):
 *   kind     path                      {"kind","as","sure"}: which viewer fits. kind: text, markdown, pdf, docx, vcol, binary, by what is in the file and not by its name alone
 *
 * with a file:
 *   state                              {"path","size","as","sure","also":[..],"mark","ends","tabs","lines","all","change","own","changed","undo","redo","outside","new","since_ms","open_ms"}. sure false: `as` is a guess, `also`
 *                                      are others that fit. lines: so many were counted by now; all: these are all. ends: lf, crlf, cr: what most lines have. tabs: lines are indented with tabs. times as in ../md/md.h
 *   as       as                        the same bytes in another encoding. Nothing in the file changes, nothing typed is lost
 *   lines    line count col wide       {"line","rows":[{"text","more","wrong"}],"lines","all"}: from column `col` on at most `wide` units of each line (0 and 4000 if nothing is said); more: it goes on. At most 4 MB at once
 *   count    most                      {"lines","all"}: counts on, `most` bytes further (64 MB if nothing is said). Again until `all`: so a page can show how far it is
 *   text     from to                   {"text"}: what lies between, line ends as LF, at most 16 MB
 *   measure  from to                   {"chars","words","lines","bytes"}; without places: of the whole file, at most 256 MB
 *   show     line count wide colour    {"text"} for a terminal, with numbers of lines; control characters are written out, none reaches the terminal
 *   find     find from back case word regex most      {"from","to","next"}. case, word, regex: true or false. from: where it begins (back: before that place). from null and a next: not finished, ask again from there.
 *                                      regex: patterns as in Vcol SQL, ^ and $ are the ends of a line
 *   change   changes:[{"from","to","text"}] typed      one after the other, each on what the one before left, undone together; all of them or none. typed:true: letters typed one after the other are undone together
 *   replace  find with from to case word regex      every one between the places, or in the whole file, as one change. In `with` of a regex \1 .. \9 and \& stand for what was found
 *   undo | redo                        {"from","to"}: what is to be marked now, with the state
 *   save     path backup replace links anyway as ends mark trim last      the first five as in ../md/md.h. as: in this encoding from now on. ends: lf, crlf, cr for all lines. mark: with or without the mark at the beginning.
 *                                      trim:true: no blanks at the ends of lines. last:true: the last line gets an end. After a save with one of these five nothing can be undone any more
 * change, replace, as and save answer with the state after it; change and replace also with "at": the place behind the last one, replace with "n": how many */
int vcol_text(VcolText *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
