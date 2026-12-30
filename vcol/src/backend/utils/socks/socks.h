/* socks.h: Vcol over a network. Internal, not installed. Part of vcol.c, which includes these files last of all:
 *
 *     tcp.c       addresses, listening, connecting, bytes in and out; Windows too
 *     secure.c    who is on the other side, and encryption: a VsoLink
 *     protocol.c  what is said over a VsoLink, and how files are sent: only the pieces that the other side does not have
 *     server.c    one folder of Vcol files for those who are on a list
 *     client.c    files there and back, reading a file where it is, tasks, live copies
 *
 * Used by the program vcol (cmd/net.c) and, as the task "net" of the workers (workers/workport.h), by all languages.
 *
 * WHO IS WHO. Both sides have a pair of keys as for seals (vcol keygen NAME --pq). The client names the key of the server (NAME.pub or its fingerprint) before it connects; the server has a list of
 * the fingerprints it lets in. There are no certificates, no passwords, and nobody is believed at first sight.
 *
 * WHAT NOBODY ELSE CAN DO. Read or change anything on the way; learn who the client is (a stranger who connects learns the key of the server, and the version); read a recording later, also with both key files, and
 * also with a quantum computer: the secret of a connection comes from X25519 and ML-KEM-768 together, new each time, and the keys only sign (ML-DSA). An attacker sees addresses, times and amounts.
 *
 * This is a protocol of our own, made of known parts in the known order of SIGMA-I and TLS 1.3. NOBODY FROM OUTSIDE HAS EXAMINED IT YET: until then put it behind a VPN or a firewall when it
 * matters. Browsers and database programs cannot speak it; for those the design has the program vcol-server with TLS (.dmp/design/vcol-commands.md, part C).
 *
 * WHAT A CLIENT IS TRUSTED WITH stands in the list; nothing more than its line is possible. Files that somebody may send (u) are later read by the ordinary readers when a task names them: give u only
 * to those whose files you would open. The same holds the other way round for a server.
 *
 * Windows and macOS from documentation only. */
#ifndef VCOL_SOCKS_H
#define VCOL_SOCKS_H
#include "../../vcol.h"
#include "../seal/seal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================ 1. an encrypted stream */

/* ADDRESS: host, host:port, [IPv6]:port; to listen on also :port, all addresses of this machine */
#define VSO_PORT "8266"
#define VSO_HERE "127.0.0.1:" VSO_PORT

typedef struct VsoLink VsoLink;
enum { VSO_CLOSED = 0, VSO_FAILED = -1, VSO_AGAIN = -2 };
/* key: private. server: 64 hex digits. ms: for all of it, 0: 15000. VU_E_PERM: somebody else answers there, or he does not let this key in */
int vso_link_open(const char *address, const VslKey *key, const char *server, uint32_t ms, VsoLink **out, char *err, size_t errlen);
const char *vso_link_peer(const VsoLink *l);                          /* the fingerprint of the other side, proven */
/* as sys_chan_*, for VrepIo: at least one byte, VSO_CLOSED, VSO_AGAIN (nothing for a second), VSO_FAILED; all or VSO_FAILED. One thread may read while another one writes */
int64_t vso_link_read(void *link, void *p, size_t n);
int64_t vso_link_write(void *link, const void *p, size_t n);
void vso_link_close(void *link);

/* ================================================================ 2. the server */

/* the list, one client a line (or the file of users: VsoServe.users); what stands behind # is a remark:
 *     FINGERPRINT RIGHTS [FOLDER]        3f..e1 rw sales        only the folder sales of the one that is served
 * RIGHTS: r read (list, get, tasks that change nothing), w change (tasks), u send files, f follow a database as a live copy,
 *     p programs: from the database app also change, approve and run the programs and commands that stand in the files (only together with w). What is approved is approved for this account of the server,
 *     so for all who use these files there: give p only to those who may decide what runs on this computer; - none.
 * With w the database app can also save exports and copies in the folder.
 * On POSIX nobody else may be able to write to the file. It is looked at again every second or two: who is taken out can ask for nothing more; a copy that follows ends with its connection */
typedef struct {
    const char *address;                                              /* NULL: VSO_HERE, this machine only */
    const char *folder;                                               /* only names .vcol .vcolx .lku .sig in it are seen; no links, no hidden names */
    const VslKey *key;
    const char *list;                                                 /* or NULL, when there are users */
    struct VucStore *users;                                           /* utils/users/ucred.h: who has the key of a user (net_key) comes in, and may do what the permissions of the user say, up to single tables. Without a
                                                                         right on all of a file no whole file goes out or in, only commands: sql, doc, key, step, blocks. Stays the caller's */
    uint32_t most;                                                    /* connections, 0: 256 */
    uint64_t file_most;                                               /* of a file that is sent here, 0: 1 TiB */
    const volatile int *stop;                                         /* not 0: it ends; what has begun is finished */
    void (*say)(void *ctx, const char *text);                         /* or NULL: who comes and goes, on any thread */
    void *ctx;
} VsoServe;
int vso_serve(const VsoServe *o, char *err, size_t errlen);           /* until *stop */

/* ================================================================ 3. the client */

/* One connection. Calls from several threads wait for each other; for more at once open more. When it breaks, what only reads connects again and goes on where it was, three times, and so does
 * vso_put, which the server recognises. A task is never sent twice: VU_E_IO then means that nobody knows whether it was done */
typedef struct VsoClient VsoClient;
int vso_open(const char *address, const VslKey *key, const char *server, VsoClient **out, char *err, size_t errlen);
void vso_close(VsoClient *c);                                         /* also ends what is mounted by it */
const char *vso_about(VsoClient *c);                                  /* {"rights","folder"} as the server has it */
int vso_ping(VsoClient *c, double *ms, char *err, size_t errlen);
int vso_list(VsoClient *c, const char *folder, WJBuf *out, char *err, size_t errlen);      /* "": all. [{"path","kind":"file"|"folder","size","mtime_ms"}] */
int vso_stat(VsoClient *c, const char *path, WJBuf *out, char *err, size_t errlen);        /* {"path","size","mtime_ms","database","waiting","etag"}, and "rows","columns" when its first bytes say so */
/* the file appears whole or not at all. Of a database one state with its WAL is made for the way. mode: VU_CREATE, VU_REPLACE; a database that is there is never replaced */
int vso_get(VsoClient *c, const char *path, const char *to, int mode, uint64_t *bytes, char *err, size_t errlen);
int vso_put(VsoClient *c, const char *from, const char *path, int mode, uint64_t *bytes, char *err, size_t errlen);
uint64_t vso_moved(const VsoClient *c);                               /* bytes of the last get or put that went over the network. An older file of the same name saves the rest: with VU_REPLACE */
/* a task as VCOL_WORK_START takes it, with paths in the folder there: sql doc read count stat versions check verify digest, and with w: write append upsert delete drop_columns rename_column
 * compact clean restore drop_versions fec_add fec_repair copy backup. "from" with a file is not taken, nor commands of SQL that name files. out: the result as VCOL_WORK_WAIT gives it */
int vso_work(VsoClient *c, const char *task, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* a name for a file there: every function that reads takes it, and only what is needed comes over the network. Not for a database with commits in its WAL (get, or a task). When the file is changed
 * there meanwhile, reading fails with VU_E_CONFLICT in the text: open it again. free(*name) after vso_unmount */
int vso_mount(VsoClient *c, const char *path, char **name, char *err, size_t errlen);
void vso_unmount(const char *name);
/* `to` becomes and stays a copy of the database `path` there (vrep_follow; there it needs vrep_init once), until *stop or an error. The connection is used up: only vso_close is left */
int vso_follow(VsoClient *c, const char *path, const char *to, const char *node, const volatile int *stop, char *err, size_t errlen);

/* all of the above in one call, for the workers: connects, does one thing and goes.
 * what: ping list stat get put work. path: there; to: here (get), from: here (put); task: work */
typedef struct { const char *what, *address, *key, *password, *server, *path, *to, *from; int replace; const char *task; uint64_t ntask; } VsoDo;
int vso_do(const VsoDo *o, WJBuf *out, char *err, size_t errlen);
/* 64 hex digits, or the name of a file NAME.pub -> its fingerprint */
int vso_who(const char *text, char fp[65], char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
