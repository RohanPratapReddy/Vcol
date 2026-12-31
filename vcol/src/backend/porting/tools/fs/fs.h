/* fs.h: a file system inside a file (fs/fs.h) for the packages of all languages; the code is fs.c, a part of vcol.c.
 *
 * One function takes options as a JSON object and gives JSON back, or bytes. "do" says what:
 *
 *     {"do":"make","file":"docs.vcol"}
 *     {"do":"open","file":"docs.vcol","user":"anna"}                    ->   {"handle":1}
 *     {"do":"put","handle":1,"path":"/notes/a.txt","text":"hello"}
 *     {"do":"list","handle":1,"path":"/notes"}                          ->   [{"name":"a.txt","kind":"file","size":5,...}]
 *
 * file: the .vcol file. In its place handle: a number from "open". A call with "file" opens and closes it, which takes longer. Calls with one handle wait for each other. path: inside, from "/".
 * user: a name or a number, who asks: with "open", or with every call that has "file"; none: the administrator. WHO CALLS THIS MUST HAVE CHECKED WHO IT IS. No password is asked for here.
 *
 *   make       file [mode perm]                         a new one. mode: "linux", "mask8", "mask16"
 *   open       file [read_only user wait_ms idle_ms level]            result: {"handle"}
 *   close      handle                                   those left open are closed when the program ends
 *   stat       path                                     result: ENTRY
 *   list       path [after most]                        by name, those behind "after". result: [ENTRY]
 *   folder     path [mode perm]                         a new folder
 *   put        path, and text, data64 or the bytes that the call was given                a whole file
 *   many       entries, and the bytes of all its files one after the other      many in few steps, up to 1,000 or 16 MiB in one commit. entries: [{"path","kind","size","target","letters"}], kind: "file" (as it
 *                                                       is without), "folder", "link", "" (only the letters of what is there); letters: rwx of Linux as a number. result: {"done"}; an error says how many are in
 *   write      path start, and the same                 a part of a file that is there
 *   read       path [start count]                       result: the bytes themselves
 *   cut        path size
 *   remove     path [all]                               all: a folder with all that is in it, entry by entry
 *   move       path to [replace]
 *   link       path target                              a symbolic link
 *   name       path to                                  another name for the same file
 *   time       path mtime_ms
 *   attrs      path                                     result: [{"name","text"}]
 *   attr       path name                                result: the bytes. An error when it is not there
 *   attr_set   path name, and text, data64 or bytes
 *   attr_remove   path name
 *   versions   path                                     result: [{"no","size","by","mtime_ms","saved_ms"}]
 *   version_save  path                                  result: {"no"}; 0: the file is empty, which is not kept
 *   version_read  path no [start count]                 result: the bytes
 *   version_restore  path no        version_drop  path [no]           no "no": all
 *   versions_keep    most [gap_ms]                      of each file; 0: none
 *   perm       path mode perm                           perm: a number, as in fs/fs.h
 *   owner      path owner [group]                       names or numbers
 *   policy     path policy [own_grants]                 0: none
 *   rules      path                                     result: [{"id","principal","by","effect","reach","rights","from_ms","to_ms"}]; no from_ms, to_ms: always
 *   rule_add   path principal effect rights [reach from_ms to_ms]     effect: "grant", "limit", "deny". reach: "this", "below", "both" (as it is without). result: {"id"}
 *   rule_remove   path id
 *   why        path [who]                               result: {"rights","class","of_class","grant","limit","deny"}
 *   users      result: [{"id","name","kind","tenant","signin","suspended"}]
 *   user_add   name [kind tenant signin]                kind: "user", "group", "role". result: {"id"}
 *   user_suspend  who suspended
 *   members    result: [{"member","of","from_ms","to_ms"}]
 *   member_add    member of [from_ms to_ms]             member_remove   member of
 *   tenants    result: [{"id","name","suspended","bytes","entries","bytes_most","entries_most"}]
 *   tenant_add    name [bytes_most entries_most]        result: {"id"}
 *   tenant_limits id bytes_most entries_most            tenant_suspend  id suspended        tenant_remove  id
 *   log        [what]                                   what goes into the audit trail: a list of "read", "change", "look", "must"; an empty one: nothing. Without: result: that list
 *   data_files most                                     bytes after which a new data file begins; 0: no new ones
 *   check      [quick]     clean     join     alike     result: REPORT
 *   git        ask                                      code in a folder, kept with the git that the user has installed and switched on. ask: {"do":..} as in utils/versioning/external/git/git.h; result: its
 *                                                       answer. What it may see and change is what the user of this file system may
 *   care       file [every_s alike join clean check]    a task that does that by itself. result: {"care"}
 *   care_state care                                     result: {"rounds","code","error","last":REPORT}
 *   care_stop  care
 *
 * ENTRY: {"id","name","kind","size","mode","perm","owner","group","policy","mtime_ms","names","attributes","versions","own_grants","rights","target"}. A name that is no UTF-8 is null, and its bytes
 *   are in "name64"; the same for target and for the texts of attributes. RIGHTS: a list of names as in "vcol fs": "read", "write", .. "own", or "all".
 * REPORT: {"folders","files","links","branches","rows","bytes","blobs","blobs_unused","packed","names","versions","data_files","joined","moved","alike","shared"} */
#ifndef VCOL_TOOLS_FS_H
#define VCOL_TOOLS_FS_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif

/* data: for "put", "write" and "attr_set" alone, else NULL. out: NULL, or the result behind what is in it. 0 or a VU_E_ code with a message */
int vcol_port_fs(const char *options, uint64_t n, const void *data, uint64_t ndata, WJBuf *out, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
