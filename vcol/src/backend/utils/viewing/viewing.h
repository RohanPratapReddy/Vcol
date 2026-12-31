/* viewing.h: one way to all viewers of utils/viewers, for the packages, the program vcol and vcol app: which viewer fits a file, open ones by a number, and files that lie in a .vcol.
 *
 * The viewers do the work (viewers/viewers.h, and md/md.h, hex/hex.h, text/text.h, docx/docx.h, pdf/pdf.h, data/data.h, media/media.h in it); here is only what they have in common. Kinds: "markdown", "hex", "text", "docx",
 * "pdf", "data" (tables of other programs), "media" (pictures, sound, film). Files of other kinds go through LibreOffice or ffmpeg when the user has switched that on (viewers/external).
 *
 * FILES IN OTHERS. With a place (as in utils/nested/nested.h, one step: "2026/notes.md" in an archive or a file system, "table.column[7]" for a cell) a copy is taken out into a private folder of this
 * account and opened. `save` puts it back whole, when what is there is still what was taken out. The copy goes when the view is closed. Nothing in such a file runs. */
#ifndef VCOL_VIEWING_H
#define VCOL_VIEWING_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct VcolView VcolView;
typedef struct {
    const char *kind;                                                 /* NULL: found out by what is in the file; of a new one by its name */
    const char *place, *as, *password;                                /* NULL: none. place: in the file `path`; as: the encoding, for texts and tables; password: of a PDF */
    const char *program, *more;                                       /* program: "none", "libreoffice", "ffmpeg"; NULL: when Vcol cannot show it itself. more: NULL, or a JSON object with limit_s, format, separator, header, sheet as in viewers/viewers.h */
    int change, make;                                                 /* change 0: only to look at. make: a file that is not there yet, `save` makes it (markdown, text, docx) */
} VcolViewOpt;
/* It opens whatever this account may open: whoever asks for somebody else looks at their rights before */
int vcol_view_open(const char *path, const VcolViewOpt *o, VcolView **out, char *err, size_t errlen);
void vcol_view_close(VcolView *v);                                    /* what was not saved is gone */
const char *vcol_view_kind(const VcolView *v);
int vcol_view_unsaved(VcolView *v);                                   /* 1: something was changed and not saved */
/* ask and out: as in the header of the viewer. In a file that lies in another one `save` takes no path. Several threads may ask; one after the other gets its answer */
int vcol_view_ask(VcolView *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
int vcol_view_plain(const char *kind, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);      /* what needs no file: markdown, hex, text */
/* where a place is, as vcol_link (utils/viewers/linker.h) wants to hear it: "archive":..,"entry":.. | "disk":..,"entry":.. | "file":..,"column":..,"row":n ; members without the braces */
int vcol_view_place(const char *path, const char *place, WJBuf *out, char *err, size_t errlen);

/* The same with numbers in place of pointers. ask: a JSON object -> out: JSON. "do":
 *   kind    path [place]                                      {"kind","as","sure","program","on","change"}: which viewer fits; a file of Vcol: "vcol", which "hex" shows. program, on, change: as `kind` in viewers/viewers.h
 *   open    path [place kind program as password change new limit_s format separator header sheet]
 *                                                             {"view":n,"kind","state":{..}}
 *   ask     view ask:{"do":..}  |  kind ask:{"do":..}         the answer of the viewer; with a kind: without a file
 *   close   view [drop]                                       {"view","closed":true}. VU_E_CONFLICT: something in it is not saved; drop:true throws it away
 *   list                                                      [{"view","kind","path","place","change","unsaved"},..] of this process
 *   programs                                                  LibreOffice and ffmpeg: whether they are there and switched on
 * At most 1024 are open at once */
int vcol_view(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
