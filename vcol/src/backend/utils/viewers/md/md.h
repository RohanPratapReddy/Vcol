/* md.h: Markdown with formulas, to look at and to change. Design: .dmp/design/viewers.md, sections 5 to 8
 *
 * C reads, changes and saves; windows, pages and terminals draw. Markdown is CommonMark with the tables, task lists, strikethrough, bare addresses and footnotes of GitHub; formulas are written between dollar signs
 * in the notation of LaTeX. HTML in a file is text, nothing in it is run, nothing is fetched. The text is the truth: nothing is ever written that was not typed or asked for. */
#ifndef VCOL_MD_H
#define VCOL_MD_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_NOTE_ROOM (64u << 20)                                    /* the largest file */

typedef struct VcolNote VcolNote;                                     /* one file that is open. One thread at a time */
/* change = 0: only to look at. A file with the mark of UTF-16, UTF-32 or GB18030 is read as that. Any other that is no UTF-8 is opened for looking: "wrong" in
 * `state` says where its first wrong byte stands, "guess" which encoding it may be in, and `read` reads it so */
int vcol_note_open(const char *path, int change, VcolNote **out, char *err, size_t errlen);
int vcol_note_new(const char *path, VcolNote **out, char *err, size_t errlen);      /* a file that is not there yet: `save` makes it */
void vcol_note_close(VcolNote *v);                                    /* what was not saved is gone: `state` tells before */

/* ask: a JSON object -> out: JSON. "do":
 *
 * without a file (v may be NULL), with "text":
 *   tree     text                      {"blocks":[..],"notes":[..],"lines":n}
 *   html     text title                {"html":".."}: one page without scripts
 *   show     text width colour         {"text":".."} for a terminal
 *   math     tex block                 {"ml":{element},"line":"..","why":".."}: ml as elements {"t":name,"a":{attribute:value},"c":[children or texts]}
 *   signs    find group                [{"name","sign","group"}]: names that begin with `find`, all of a group, or everything. group: greek, operators,
 *                                      relations, negated, arrows, letters, large, integrals, brackets, geometry, functions, dots
 *   kinds                              what there is to insert: [{"group","items":[{"name","tex","places":[..]}]}]: at the places something is typed
 *   linear   text                      {"tex":"..","why":".."} from the notation of Word: a/(b+c), x_(i+1)
 *
 * with a file:
 *   state                              {"path","bytes","lines","change","changed","undo","redo","mark","ends","outside","wrong","as","guess","since_ms","open_ms","new"}. as: the encoding of the file. outside: somebody else changed the file. since_ms: since the last
 *                                      change, open_ms: since the first one that is not saved. The same comes back from change, tick and save
 *   text                               {"text":".."}, line ends as LF, without the mark at the beginning
 *   tree     after                     as above. "after":true: only what the changes since the last tree altered: {"keep":a,"drop":b,"shift":l,"blocks":[..],..}: the first a blocks stay, then b old ones go and the
 *                                      new ones come in their place, all behind them stand l lines further down. {"whole":true}: everything is new
 *   html     title | show width colour
 *   change   units changes:[{"at","n","text"}]      one after the other, each on the text that the one before left, and undone together. units: "page" (default: as pages in a browser count, UTF-16 with each
 *                                      line end as one) or "bytes". typed:true: letters typed one after the other are undone together
 *   undo | redo   units                {"at","n"}: what is to be marked now
 *   tick     line                      the box of a task list in that line gets its mark, or loses it
 *   read     as                        the file once more, in this encoding (names: `views` of ../hex/hex.h). Then it can be changed, and is saved in the same one. Not while something is not saved
 *   save     path backup replace links anyway as      as: in this encoding from now on; if nothing is said, in the one it has. A character that it does not have is an error, nothing is lost. backup:true: the old file stays as NAME.bak, replace:true: also in place of an older one. links:true: although the file has other names, which then keep the
 *                                      old text. anyway:true: although somebody else changed the file. path: under another name, and that is the file from now on; if there is one already,
 *                                      only with replace:true
 *   beside   url                       {"path":".."}: the file that a link or picture means, when it lies in the folder of this one or below it */
int vcol_note(VcolNote *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
