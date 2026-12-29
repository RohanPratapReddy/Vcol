/* archive.h: a whole folder as one file (utils/archive/archive.h) for the packages of all languages and for the workers; the code is archive.c, a part of vcol.c.
 *
 * One function takes options as a JSON object, as in workers/workport.h, and gives JSON back. "do" says what:
 *
 *     {"do":"pack","path":"docs.vcol","from":"docs"}                    ->   {"files":120,"bytes":9000000,"packed":800000,"notes":[]}
 *     {"do":"list","path":"docs.vcol","name":"img","depth":1}           ->   [{"path":"img/a.png","kind":"file","size":812,...}]
 *
 * path: the archive. In its place handle: a number from "open", for programs that read or change much: the index is read once. A call with "path" opens and closes the archive, and
 * shows its newest state; one with a handle shows the state it opened, until "refresh" or a change of its own. Calls with one handle wait for each other.
 *
 *   pack      path from [PACK]                          a folder into a new file. result: REPORT
 *   unpack    path|handle to [names OUT]                names: files and folders; none: everything. result: REPORT
 *   list      [name depth most]                         what is in the folder name; depth 0: all below it. result: [ENTRY]
 *   stat      name                                      result: ENTRY
 *   find      pattern [most]                            * ? and ** as in archive.h. result: [ENTRY]
 *   grep      text [name nocase binary most]            result: [{"path","line","at","text"}]
 *   read      name [start count]                        result: the bytes themselves. As a task: {"bytes":n,"text":".."}, and "data64" when it is no UTF-8
 *   put       name, and from: a file or folder on the disk, or text, or data64, or the bytes that the call was given; or items: a list of these. [PACK].
 *             kind: "file", "folder", "symlink" (text: where it leads to), mode, mtime_ms: when it does not come from the disk. only_if: the "content" it must have now, 0: it must
 *             not be there; else the error "conflict", and nothing is changed. result: REPORT
 *   remove    names                                     result: REPORT
 *   move      from to
 *   info      result: {"files","folders","contents","groups","bytes","size","index","dead","above","encrypted"}
 *   test      every byte. result: REPORT, whose notes are the damaged files
 *   clean     what was removed leaves the file now. result: {"groups_gone","groups_new","bytes_gone"}
 *   repack    path [to PACK]                            as small as a new one; to: into another file
 *   is        path                                      result: true or false
 *   open      path [write]                              result: {"handle":n}
 *   refresh   handle                                    result: true: there is a newer state
 *   begin commit rollback   handle                      the changes in between are one: all or nothing
 *   close     handle                                    those left open are closed when the program ends
 *
 * ARCHIVES FROM SOMEBODY ELSE. {"untrusted":true} with a path, or with open and then its handle: the archive is read by a process of its own that can do nothing else (vac_boxed in
 * utils/archive/archive.h), started for every call. vcol_box_program (utils/utils.h) or VCOL_BOX has to name one, or the answer is an error; nothing is ever read without it. For unpack list stat
 * find grep read info test; what changes an archive is refused. seal_keys: files NAME.pub, one of which must have sealed it, or seal_password; need_seal: a seal has to be there; min_seal: the
 * lowest number that is taken. The seal is looked at in every call. "open" and "info" also give sealed_by: the fingerprint of the key, "password", or "".
 *
 * PACK: owners, xattr, sha256, keep_packed (packed files inside are not opened), lepton (JPEG files a fifth smaller, slower to unpack), cores, group. OUT: replace, links_out, restore (owners and attributes), setuid, flat.
 * All: threads, max_total, max_file, max_files, max_memory (0 or nothing: the limits of archive.h, -1: none). Changes and open: purge_now, idle_ms (-1: never), wait_ms. open: cache.
 * REPORT: {"files","bytes","packed","notes":[{"path","code","name","error"}]}. Notes are single files with which something went wrong while the rest was done: look at them.
 * ENTRY: {"path","kind","size","mode","mtime_ms","content","target","uid","gid"}. A path that is no UTF-8 is null, and its bytes are in "path64"; the same for text and target. */
#ifndef VCOL_TOOLS_ARCHIVE_H
#define VCOL_TOOLS_ARCHIVE_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif

/* data: for "put" alone, else NULL. out: NULL, or the result behind what is in it. 0 or a VU_E_ code with a message */
int vcol_port_archive(const char *options, uint64_t n, const void *data, uint64_t ndata, WJBuf *out, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
