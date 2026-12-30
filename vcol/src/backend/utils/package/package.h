/* package.h: NAME.pkg.vcol, one file to send or keep: data, what belongs to them in Config.vcol, their versions, on request logs. And its parts, NAME-1-of-n.pkg.vcol. Never changed once it is written.
 * Format: SPEC-CONFIG 6 and 7. _safe/src/package.rs looks at the frame of each before anything else is read. Nothing in a package runs: its programs arrive without approval. */
#ifndef VCOL_PACKAGE_H
#define VCOL_PACKAGE_H
#include "../config/config.h"
#ifdef __cplusplus
extern "C" {
#endif
/* ask: a JSON object. Names of files are as the caller has them, those in a package have / between folders.
 *   {"do":"pack","what":[FILE or FOLDER, ..],"to":NAME.pkg.vcol,"part":BYTES,"logs":true | "all" | [FILE, ..],"history":true,"versions":true,"repair":5}
 *        -> {"written":[..],"files":n,"bytes":n,"left_out":[..],"tells":["history", ..],"other_events":n}. tells: what it says about people and the past, besides the data. A folder: all Vcol files in it and below
 *   {"do":"list","path"}     -> {"id","files":[{"name","kind","bytes","digest"}],"parts","bytes","state":{..}}. Of a set of parts the first one is enough
 *   {"do":"check","path"}    every byte -> {"files":[{"name","ok","why"}],"wrong":n}
 *   {"do":"unpack","path","to":FOLDER,"as":NAME}   nothing is written when one of the names is there already -> {"files":[..],"programs":true when some came along: they run only when somebody approves them}
 *        check and unpack: "untrusted":true: the data are checked as files from somebody else before anything is written
 *   {"do":"join","path","to":NAME.pkg.vcol}        the parts as one file */
int vcol_package(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
int vcol_package_is(const char *path);                                /* 5: a package, 6: a part of one, 0 */
/* the package as a folder, for reading: behind *folder and a / stand its files, and those of each Config.vcol beside their data. *one: the only file of data in it, NULL: there are several. Every function of
 * the library takes these names, in this process. free both; vcol_package_unmount(folder) when nothing is to be opened there any more: what is open stays readable */
int vcol_package_mount(const char *path, char **folder, char **one, char *err, size_t errlen);
void vcol_package_unmount(const char *folder);
#ifdef __cplusplus
}
#endif
#endif
