/* docx.h: Word files (.docx, .docm, .dotx; ECMA-376), to look at and to change. Design: .dmp/design/viewers.md, section 16
 *
 * C reads, changes and saves; windows, pages and terminals draw. A file is a ZIP archive of XML. Only the paragraphs that are changed are written anew; every other part and every other paragraph goes into the new file byte
 * for byte, also what is not understood here. Macros are never run, nothing is fetched: a picture that lies elsewhere is named, not loaded. */
#ifndef VCOL_DOCX_H
#define VCOL_DOCX_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_PAPER_ROOM (512u << 20)                                  /* the largest file, and the most that its text parts may unpack to */

typedef struct VcolPaper VcolPaper;                                   /* one file that is open. One thread at a time */
int vcol_paper_open(const char *path, int change, VcolPaper **out, char *err, size_t errlen);
int vcol_paper_new(const char *path, VcolPaper **out, char *err, size_t errlen);      /* an empty one, A4; `save` makes the file */
void vcol_paper_close(VcolPaper *v);

/* Every paragraph and every table has a number ("block"). A changed one gets a new number; the answer says which. Places in a paragraph count as a page does (UTF-16): a tab, a line break, a picture, a formula and the mark of a
 * note are one each. ask: a JSON object -> out: JSON. "do":
 *   state                              {"path","change","why","changed","undo","redo","outside","new","signed","macros","title","author","words","pages"}. why: the reason when it can only be looked at. words, pages: as the file says
 *   tree                               {"page":{"w","h","top","right","bottom","left"},"blocks":[..],"heads":[..],"feet":[..],"notes":[..],"comments":[..]}. Lengths are in points. A block:
 *                                        {"block","p":[runs],"style","level","align","list","left","right","first","before","after","line","fill","rule","break","section"}
 *                                        {"block","table":[{"cells":[{"span","down","fill","blocks":[..]}]}],"grid":[..]}: down: how many rows it covers
 *                                        a run: {"text", "b","i","u","s","up","down","caps","small","font","size","colour","mark","link","ins","del"}, {"picture","w","h","alt"}, {"tex","block"}, {"note"}, {"break":"page"|"column"}, {"box":[blocks]}, {"other"}
 *   labels                             [[block,"2.1"],..]: numbers of lists, all of them; a change may alter those behind it
 *   html     title                     {"html"}: one page without scripts, pictures inside
 *   show     width colour              {"text"} for a terminal
 *   text                               {"text"}: only the words
 *   picture  part                      {"type","data"}: as Base64, data null when a browser cannot show it (EMF, WMF, TIFF)
 *                                      a run with "del":true counts nothing: that text was deleted, and is only shown because the file keeps it
 *   find     find case                 [{"block","at","n"},..]: at most 10,000
 *   styles                             [{"id","name","kind"}]: of the file
 *   change   block at n text           other letters. They look like those before them; \t and \n are a tab and a line break
 *   look     block at n set            set: {"b","i","u","s","up","down","caps","small":true|false, "font","size","colour":"RRGGBB","mark":"yellow","style"}; null takes a property away
 *   para     block set                 set: {"style","align":"left|center|right|both","left","right","first","before","after","line","list":"bullet"|"number"|null,"depth":0..8,"break":true}
 *   split    block at                  one paragraph becomes two
 *   join     block                     with the paragraph behind it
 *   drop     block                     a paragraph or a table goes
 *   add      block where kind text style tex rows cols      where: before, after. kind: para (default), table, break (a new page), formula
 *   row      block row what            of a table: what: add (an empty one behind `row`, counted from 0), drop
 *   undo | redo
 *   save     path backup replace links anyway      as in ../md/md.h. A signature in the file is no longer valid afterwards: then only with anyway
 * What changes something answers {"gone":[numbers],"blocks":[..],"after":the block before them or 0,"now":[numbers],..the state}: in the document the gone ones make place for `blocks`. Inside of a table or a
 * box that is the whole outer block, which keeps its number; now: the numbers of what was changed itself */
int vcol_paper(VcolPaper *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
