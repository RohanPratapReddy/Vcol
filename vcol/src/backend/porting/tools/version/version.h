/* version.h: versions and branches of a dataset (utils/versioning/versioning.h) and what may be done with a file (utils/perms/perms.h) for the packages of all languages; the code is
 * version.c, a part of vcol.c. Both functions take options as a JSON object and give JSON back. "do" says what, "path" is the dataset or its *.ver.lku:
 *
 *     {"do":"init","path":"sales.vcol"}                                   ->   {"version":1}
 *     {"do":"branch","path":"sales.vcol","name":"dev"}
 *     {"do":"commit","path":"sales.vcol","branch":"dev","note":"prices"}  ->   {"version":2,"changed":true}
 *     {"do":"merge","path":"sales.vcol","version":"dev","into":"main"}    ->   {"version":3,"versions":1,"conflicts":0,"waits":false,"forward":true,"details":..}
 *
 * A version is named by its number or a text: "dev" (the newest of a branch), "release 1" (a label), "dev~2" (two before), "" (the newest of the open branch). Tables of a version are read as
 * usual, from the address that "address" gives, or as "sales.vcol@dev". The rows of a branch are changed as usual too, in the file that "work" names; "commit" makes a version of it.
 *
 *   init       [branch author note most_diffs most_percent ecc]    is          -> true or false
 *   find       [version]           -> {"version":n}                tables      [version]  -> [{"id","database","table","rows","columns","rules"}]
 *   address    [version database table]  -> {"address"}, null: the table has no rows           file        [version]  -> {"path","temporary"}: temporary: remove it after use
 *   export     to [version replace]                                work        [branch]   -> {"path"}
 *   commit     [branch note author complete checkpoint]            discard     [branch database table]: back to the newest version
 *   branch     name [from]         rename  name to                 delete      name [force]
 *   protect unprotect close reopen switch   name                   reset       name from [force]
 *   label      name [version]      unlabel name                    keep        version [on]: clean never takes it      limits      [most_diffs most_percent]
 *   status     [branch]            log     [version most all table]            show [version]       branches       labels
 *   diff       from [to | work] [database table rows most]  -> {"same",..}: work: the working file of this branch, "": of the open one
 *   who        table column row [version database]                 the version that changed this cell last
 *   merge      version [into]      rebase  [into onto]             pick        version [into]       revert         version [into]       squash    version [into]
 *              all of them: [note author prefer dry force]; prefer: "ask", "ours", "theirs". "waits": true: nothing has changed yet, there is something to decide:
 *   conflicts  [branch]  -> {"open":n,"conflicts":[..]}            resolve     take: "ours", "theirs", or value: a text; which: all, n, or table [column row database]  -> {"left":n}
 *   finish     [branch]            stop    [branch]: gives up, the branch is as it was
 *   stash      [branch note]       stashes                         unstash     [branch name]        unstash_drop   [name]
 *   clean      [days dry deep]     complete version                verify      [version]  -> {"bad":n,"details":..}         rebuild
 *   purge      where: [[column, op, value, value2], ..] [any database table]     the rows leave EVERY version. op: = != < <= > >= ^= between null notnull
 *
 * vcol_port_perms, what may be done with a file. They keep programs from mistakes, not people from the file:
 *   get  -> {"permissions":"rwac-uvp","name":"no-delete" or null,"bits":n,"versions_inside":true,"signed":false,"sealed":false,"files":1,"differ":0}
 *   set        [to allow deny]: a name (all readonly append-only no-delete inbox locked) or letters of rwacduvp. [versions_inside: true, false] [drop_versions now unsign]. As "get" */
#ifndef VCOL_TOOLS_VERSION_H
#define VCOL_TOOLS_VERSION_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif

/* out: NULL, or the result behind what is in it; nothing is added when there is no result. 0 or a VU_E_ code with a message */
int vcol_port_versions(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
int vcol_port_perms(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
