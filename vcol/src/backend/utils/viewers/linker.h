/* linker.h: files inside a .vcol, opened in other programs of this computer. Design: .dmp/design/viewers.md, section 20
 *
 * What Vcol cannot show or edit itself (formats that belong to somebody or are held by patents, larger changes of Word and PDF files) is done by a program that the user has and picks from a list. A file that lies in a
 * .vcol is copied into a private folder, opened there, and what the program saved is brought back, when the file in the .vcol is still the one that was taken out. Nothing is unpacked or shown here, no shell is started, and
 * files that would run themselves are never opened. */
#ifndef VCOL_LINKER_H
#define VCOL_LINKER_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_LINK_MOST (4ull << 30)                                   /* the largest file that is taken out */

/* ask: a JSON object -> out: JSON. "do":
 *   apps   name                        {"type","apps":[{"id","name","usual"},..]}: programs for a file with this name (or of this type: ".psd"). usual: the one that the computer takes by itself.
 *                                      Windows, and Linux inside Windows: "system:choose" is the window of Windows in which one is picked, "system:usual" the program that Windows takes
 *   open   app edit name, and where the file is        {"id","path","copy"}. id null: a file on the disk is opened where it is, no copy is made. name: another name for the copy, with its ending
 *          path                        a file on the disk
 *          file column row             a cell of a table in a .vcol: files, bytes or texts
 *          archive entry               a file of an archive .vcol
 *          disk entry                  a file of a file system .vcol
 *   list                               [{"id","name","from","edit","changed","busy","since"},..]: all copies, also those of a program that was ended: nothing that was saved is lost
 *   state  id                          one of them. changed: saved since it was taken out or brought back. busy: the program seems to have it open still
 *   take   id anyway                   brings the changed copy back. {"id","taken"}. anyway:true: also when the file in the .vcol is another one by now
 *   close  id drop                     the copy goes. drop:true: also when it has changes that were not brought back */
int vcol_link(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
