/* libreoffice.h: documents, tables, slides and drawings that Vcol does not read itself, through a LibreOffice that the user has downloaded and switched on
 *
 * Vcol does not come with LibreOffice, does not link to it, load it or fetch it. Without {"do":"on"} by the user nothing here starts anything; `state` says where one was found. See extern.c.
 *
 * What it is for: looking at .doc, .odt, .rtf, .ppt, .pptx, .odp, .vsd, .xls, .ods, .dbf .. in the viewers that Vcol has (it makes a PDF or an .xlsx of them), and making one format out of another. Macros are switched off, links to
 * other files are not followed, and the network leads nowhere, as far as LibreOffice keeps to its settings.
 *
 * NOT possible this way: files with a password; databases of LibreOffice Base (.odb) and Access (.mdb, .accdb): ../../linker.h opens them in their program. SQL dumps are read by Vcol itself. */
#ifndef VCOL_LIBREOFFICE_H
#define VCOL_LIBREOFFICE_H
#include "../../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* ask: a JSON object -> out: JSON. "do":
 *   state                              {"name","on","path","version","site"}. on false: path is where one was found, or null. Nothing is started; version: null here
 *   on      path                       it may be used from now on, by this account; the same with its version. Without a path: the one that is found. It is started once, to see that it is LibreOffice
 *   off
 *   kinds                              {"text":{"read":[..],"write":[..]},"sheet":..,"slides":..,"drawing":..,"formula":..}: endings of names
 *   convert path out to replace sheet limit_s      path: a file, out: the new one. to: its ending, if the name `out` does not have it. replace:true: also when there is one already. sheet: which one goes into a .csv, from 1.
 *                                      {"path","to"}. docx, odt .. also out of a PDF: its lines become text, more or less. png, jpg and svg: the first page
 *   view    path to limit_s            {"id","path","to"}: a private copy for a viewer: of tables an .xlsx (../../data), of all others a .pdf (../../pdf). to: another one of `write`
 *   close   id                         that copy goes. What nobody closes goes after a week
 * It takes some seconds each time. limit_s: at most so long (300 if nothing is said, up to 86400). It can be stopped like all long work. To change such a file: `view` with to:"docx" or "xlsx", change that, then `convert` it
 * back with replace:true; what the other format cannot hold is lost then. */
int vcol_office(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
