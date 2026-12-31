/* pdf.h: PDF files (ISO 32000), to look at and to change. Design: .dmp/design/viewers.md, section 17
 *
 * C reads, draws a page as SVG, and saves; windows and pages only show that. Changes are written behind the old bytes, as the format wants it, so nothing that is not understood here is lost. Scripts and actions in a file are
 * never run, nothing is fetched. Pictures packed with JPEG 2000, JBIG2 or as a fax are not unpacked: an empty frame stands there, and "missing" names them. */
#ifndef VCOL_PDF_H
#define VCOL_PDF_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_PDF_ROOM (1024ull << 20)                                 /* the largest file */

typedef struct VcolPdf VcolPdf;                                       /* one file that is open. One thread at a time */
/* password: NULL when there is none. A wrong or missing one: VU_E_PERM */
int vcol_pdf_open(const char *path, const char *password, int change, VcolPdf **out, char *err, size_t errlen);
void vcol_pdf_close(VcolPdf *v);

/* Pages are counted from 1. Places are in points from the upper left corner of the page as it is shown, turned if the file says so. ask: a JSON object -> out: JSON. "do":
 *   state                              {"path","change","why","changed","undo","redo","outside","signed","locked","repaired","form","pages","title","author","version"}. why: the reason when it can only be looked at
 *   sizes                              [[w,h],..] of all pages
 *   page     page                      {"page","w","h","svg","spans":[{"text","x","y","w","h","angle"}],"links":[{"x","y","w","h","url"|"page"}],"fields":[..],"notes":[..],"missing":[..]}: x, y of a span: where its baseline begins
 *   text     page                      {"text"}: of one page, without `page` of all
 *   find     find case page            [{"page","at","n","quads":[[x,y,x,y,x,y,x,y],..]},..]: upper left, upper right, lower left, lower right; at most 10,000
 *   outline                            [{"title","page","depth"},..]
 *   fields                             [{"id","name","kind":"text|check|radio|choice|button|sign","value","options","page","x","y","w","h","readonly","lines"},..]
 *   notes    page                      [{"id","kind","page","x","y","w","h","text","author","date","mine"},..]
 *   mark     page quads kind colour text      kind: highlight (default), underline, strike. colour: RRGGBB
 *   note     page x y text colour      a small sign that opens a text
 *   write    page x y w h text size colour    letters on the page, of the western languages
 *   ink      page lines colour width   lines: [[x,y,x,y,..],..]
 *   edit     id text                   another text for a note
 *   drop     id                        a note or a mark goes
 *   fill     id value                  a field: a text, true or false, or one of its options
 *   turn     page by                   by: 90, 180, 270
 *   remove   page | move page to | blank page        blank: an empty page behind `page` (0: in front of all)
 *   undo | redo
 *   save     path backup replace links anyway        as in ../md/md.h. A signed file only with anyway: the signature then covers only the older state */
int vcol_pdf(VcolPdf *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
