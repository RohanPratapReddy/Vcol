/* notes.h: what people say about an archive, about versions and branches, and about a file system: titles, remarks, tags, views, searches and settings that are suggested. They lie beside the data, for
 * sales.vcol as sales.avcol, sales.vvcol, sales.fvcol, and go along when that is copied or gets another name. Nothing in them runs, gives a right or deletes something, and no data are in them.
 * The layout is that of a .dvcol (SPEC-DVCOL 2), with these kinds (SPEC.md 20.16):
 *   archive    archive (one, called "archive"), entry (called like its path in the archive), view, adding, search
 *   versions   versions (one, "versions"), version (called like its number), branch (called like its number), compare, keep, view
 *   files      files (one, "files"), path (called like the number of the file or folder inside), view (called like the path of a folder), search, mount */
#ifndef VCOL_NOTES_H
#define VCOL_NOTES_H
#include "../../vcol.h"
/* ask, a JSON object with "path", the data file, "do" (left out: list) and "of": archive, versions or files (left out: what the file is):
 *   {"do": "list", "check": true}                          -> {"of", "revision", "next", "objects": [{"number", "kind", "name"}]}, with check also "missing": [{"number", "kind", "name"}]: about something that is not there any more
 *     "kind": "entry": only these. "texts": true: each object also with "text": {..}. Of a file system "filtered": true: the service (vcol app) tells everybody only about files and folders that they see in there;
 *     somebody who does not may not save or drop it either (VU_E_PERM), and the "path" in a text is where it is for the one who asks
 *   {"do": "get", "number": 7}                             -> {"revision", "number", "kind", "name", "text": {..}}
 *   {"do": "save", "revision": 4, "objects": [{"number", "kind", "name", "text"}]}     number 0 or left out: a new one. -> {"revision", "numbers": [..]}
 *   {"do": "drop", "revision": 4, "numbers": [8]}          -> {"revision"}
 * vac_move takes the "entry" of what gets another name along, and of all below it.
 * "revision" is that of the state that was looked at, 0 when there was none: another one is VU_E_CONFLICT, and nothing is written. "belongs": true with save and drop: also when they were made for another file.
 * -> 0 or VU_E_ */
int vcol_notes(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#endif
