/* connect.h: tasks for all languages (workers/workport.h) over parts that otherwise only the program vcol or C code reaches. Every call takes a JSON object with "do" and gives JSON; nothing here has a
 * logic of its own. Part of vcol.c. Not for tasks that may not name files, and not over vcol net.
 *
 * What stays open behind a task (an opened seal, a mounted file system, a copy that follows, a lease, a channel, a file on another computer) has a number. It lives in this process until it is
 * closed by that number, or until the program or VCOL_WORK_END ends it. */
#ifndef VCOL_CONNECT_H
#define VCOL_CONNECT_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* KEYS. "key": "NAME.key" or "NAME.pub", {"file","password"}, {"password"}, or a list of these.
 *
 * SEALS (utils/seal/seal.h)
 *   keygen  key pub [password strong]                                        {"fingerprint"}
 *   seal    path key [to level each argon_d cipher name note out replace]    {"number","who",..}. level 2: names and types hidden, 3: all of it, into the new file out. cipher: auto, aes, chacha
 *   info    path                                                             what the file says of itself, not proven
 *   check   path key [own quick remember min_number name]                    as info, proven
 *   unseal  path key [own out replace force]
 *   open    path key [own remember min_number name]                          {"seal":7,"name":..}: every call that reads takes this name; nothing decrypted goes to the disk
 *   close   seal                                                             after what was opened under that name
 *   forget  path                                                             out of the list of known seals */
int vcol_seal(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* THE FILE OF USERS (utils/users/ucred.h). All but place: key. Each call opens and closes the file: with a password that takes about a second, with a key file it does not
 *   place                                       {"path","exists"}
 *   init
 *   list    [user]                              user: a number, a name or an e-mail address
 *   add     name [..]                           {"idx"}. also set: email password permissions policies oauth_issuer oauth_subject net_key active must_change
 *   set     user [.. name]                      what is not there stays as it is
 *   remove  user
 *   check   user password                       {"idx","change"}: change: another password is needed first
 *   rekey   new_key
 *   providers / provider name issuer client_id [client_secret] / remove_provider name
 *   protect path / unprotect path               encrypts a database on the disk, or decrypts it
 *   unlock  path                                this process may open a protected database from now on */
int vcol_users(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* LIVE COPIES of a database file (utils/replication/replication.h), over a socket of this computer. Another computer: vcol net follow
 *   init    path node
 *   status  path                                as vrep_status
 *   wait    path term generation transaction [ms]
 *   promote path [force] / leave path
 *   serve   path socket [confirm confirm_ms alone_ms]     {"replica":3}: copies may come to socket from now on
 *   follow  path node socket                              {"replica":4}: it follows, and connects again by itself
 *   list                                        [{"replica","path","socket","serves","connected","copies","ended","error"}]
 *   stop    replica */
int vcol_replica(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* A FOLDER OF FILES AS ONE TABLE (vu_ds_ in utils/utils.h), and folders named after values: day=2026-12-30/region=eu
 *   list    path [state]                        {"state","time_ms","files":[{"path","rows","bytes","sha256"}]}
 *   read    path [state columns where any sort skip most]
 *   add     path files [id digest if_state op]  / remove path files                {"state","known"}: known: the delivery id was in already
 *   compact path [bytes level]                  {"merged"}
 *   vacuum  path [states older_ms apply]        without apply only what it would do
 *   files   path [pattern where]                every file below it, with the values in its folder names; where only reads those
 *   name    values                              {"name"}: values: {"day":"2026-12-30","region":null} */
int vcol_folder(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* A FILE SYSTEM IN A .vcol AS A FOLDER of this computer (fs/mount/mount.h): open path at [user read_only sync allow_other no_exec] {"mount":5}, close mount | at, list */
int vcol_mount(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* LEASES: a lock that runs out (vu_lease_ in utils/utils.h): take path ms {"lease","token","until_ms"}, renew lease ms, check lease, drop lease. CHANNELS between tasks: new [size] {"channel"},
 * send channel value [ms], receive channel [ms] {"value"} or {"closed":true}, close channel, free channel. A value is any JSON; "ms" over: VU_E_BUSY */
int vcol_lease(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
int vcol_channel(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* FILES BY AGE (vu_lifecycle): path, rules: [{"files":"*.vcol","days":30,"then":"remove" | "move" | "compact" | "tell","to":"OTHER FOLDER"}], [apply now_ms]. Of the rules that fit a file the one
 * with the highest age counts. Without apply it only says what it would do. A file that a dataset (vcol_folder) names in any of its states, or that stands beside a lookup file NAME.lku, is never touched. {"files":[{"path","then","done","error"}]} */
int vcol_tidy(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* PARTS OF ONE TREE OR GRAPH of a table, without its whole column (utils/graphs/graph.h): path column row [version], nodes counted from 0 inside it
 *   tree      [fields]                          {"nodes":[{"parent","depth","kind","key",..}]}
 *   children  [node] / subtree node             {"nodes":[..]}: their numbers; without node: the roots
 *   values    field [first count]               the values of one field, only those are read
 *   graph     [fields]                          {"directed","nodes":[..],"edges":[{"source","target",..}]}
 *   near      node [arriving]                   {"edges":[{"edge","node"}]}
 *   touching  node                              edges with any number of nodes: {"edges":[{"edge","side"}]} */
int vcol_nodes(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* A FILE ON ANOTHER COMPUTER as a name that every reading call here takes (vso_mount): only what is needed comes over the network, and blocks that were read stay in memory */
int vcol_far_open(const char *address, const char *key, const char *password, const char *server, const char *path, WJBuf *out, char *err, size_t errlen);      /* {"far":9,"name":..} */
int vcol_far_close(int64_t far, char *err, size_t errlen);
void cn_end(void);                                                    /* everything that has a number */
#ifdef __cplusplus
}
#endif
#endif
