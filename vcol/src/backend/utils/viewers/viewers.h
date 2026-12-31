/* viewers.h: any file, in the viewer that fits, and through LibreOffice or ffmpeg of the user where Vcol has none. Design: .dmp/design/viewers.md, section 21
 *
 * Vcol opens itself: Markdown, texts, bytes, .docx, PDF, tables (CSV, TSV, JSON, .xlsx, Parquet) and pictures, sound and film in open formats. For all others (.doc, .odt, .ppt, .xls, .heic, .mkv ..) a program that the
 * user has downloaded and switched on makes a private copy that one of these viewers shows: external/. Vcol does not come with them and never fetches one. Without them such a file opens as bytes or text, and `about` says what
 * would help. What is left is opened in the program that belongs to it: linker.h. */
#ifndef VCOL_VIEWERS_H
#define VCOL_VIEWERS_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct VcolShow VcolShow;                                     /* one file that is open. One thread at a time */
/* options: NULL, or a JSON object. "kind": markdown, text, hex, docx, pdf, data, media (else found out by what is in the file); "program": "none" (never one of the user), "libreoffice", "ffmpeg" (also when Vcol could do it
 * itself; else only when it cannot); "limit_s": how long that may take; "new":true: a file that is not there yet (markdown, text, docx); "as": the encoding of a text or table; "password": of a PDF; "format", "separator",
 * "header", "sheet": as in data/data.h. change 0: only to look at */
int vcol_show_open(const char *path, int change, const char *options, uint64_t n, VcolShow **out, char *err, size_t errlen);
void vcol_show_close(VcolShow *v);                                    /* what was not saved is gone, and the private copy too */
const char *vcol_show_kind(const VcolShow *v);                        /* which viewer: then ask as in its header */

/* ask: a JSON object -> out: JSON. "do":
 * without a file (v NULL):
 *   kind      path                     {"kind","program","on","change"}: what vcol_show_open would do. program: "libreoffice", "ffmpeg" or null; on false: it would help, but is not switched on. change: whether it can be saved again
 *   programs                           [{"name","on","path","version","site"},..]: both, as `state` in external/. Switching on and off is asked there: vcol_office, vcol_ffmpeg
 * with a file:
 *   about                              {"kind","path","program","on","from","to","change","why"}: from, to: the endings of the file and of the copy that is shown; null: it is the file itself
 *   all others                         the question goes to the viewer. Names and `outside` in the answers are those of the file, not of the copy
 *   save      path backup replace links anyway loss limit_s      of a file that came through a program: the copy is saved and turned back into the format of the file, or of `path`. loss:true: has to be said when the format is another one than
 *                                      that of the copy, because what it cannot hold is lost. With a path that ends like the copy (.docx, .xlsx) nothing is */
int vcol_show(VcolShow *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
