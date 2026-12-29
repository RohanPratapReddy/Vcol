/* replication.h: exact copies of a database file on other machines, which can be read, and one of which can take over on command (design: .dmp/design/os-sys-replication.md).
 *
 * A replica is byte for byte the same file. A database file is only extended (apart from zeros over dead ranges), so a replica needs the bytes behind its own end, and then the WAL.
 * Nothing is kept for slow replicas. After a vacuum, or when the replica holds anything that is not an earlier state of the primary, it gets the whole file.
 *
 *     primary   vrep_init once; vrep_open; then vrep_serve in a thread for every replica that connects
 *     replica   vrep_follow in a thread, again and again with a new connection
 *     failover  vrep_promote on the replica that is furthest ahead (vrep_status tells), then the others follow it
 *
 * Only database files (vdb_is). What sessions of keys hold in memory is not in the file before it is flushed. The role stands in path.repl; path.repl.lock belongs to the process
 * that replicates. Functions return VU_OK or a VU_E_ code with a message in err.
 *
 * STATE: tested with two replicas over sockets of one machine (src/tests/sys.c). Every commit asks vrep_may_write, so a replica refuses changes, and tells vrep_committed. Commits of
 * other processes are noticed by looking at the file every 100 ms. The w5_ functions on a table of a database file know only 0 and -1: for them an unconfirmed commit is a warning in the log.
 * path.repl.dead: dead ranges that a replica could not overwrite yet because somebody read. When the machine loses power between two steps, ranges can be missing in it that
 * the primary has forgotten; vdb_vacuum on the primary brings a clean copy. */
#ifndef VCOL_REPLICATION_H
#define VCOL_REPLICATION_H
#include "../../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The commit is on this machine and stays, but not enough replicas have confirmed it in time. Never try it again: the rows would be there twice. To move to utils.h */
#ifndef VU_E_UNCONFIRMED
#define VU_E_UNCONFIRMED (-16)
#endif

/* The stream to the other side. read: 1 or more bytes, 0: closed, VREP_FAILED, VREP_AGAIN: nothing came for a while; it must come back after a second or so. write: all or VREP_FAILED.
 * trusted: the caller vouches that the stream is encrypted, or does not leave this machine, and that the other side is who it says: a replica gets everything. Without it nothing begins.
 * On one machine sys_chan_* (sys/sys.h) fits: {sys_chan_read, sys_chan_write, sys_chan_close, chan, 1} */
enum { VREP_CLOSED = 0, VREP_FAILED = -1, VREP_AGAIN = -2 };
typedef struct {
    int64_t (*read)(void *ctx, void *p, size_t n);
    int64_t (*write)(void *ctx, const void *p, size_t n);
    void (*close)(void *ctx);                   /* may be NULL; vrep_serve and vrep_follow call it at their end */
    void *ctx;
    int trusted;
} VrepIo;

typedef struct {
    uint32_t size;                              /* sizeof this struct */
    uint32_t confirm;                           /* a commit returns when so many replicas have it on their disks. 0: at once. With n machines, n / 2 puts it on more than half */
    uint32_t confirm_ms;                        /* 0: 3000. Then VU_E_UNCONFIRMED */
    uint32_t alone_ms;                          /* no more changes when so long nothing was heard from `confirm` (at least one) replicas; 0: never */
    uint32_t alive_ms;                          /* 0: 1000. A side that says nothing for five times as long is given up */
} VrepOpt;
/* compared in this order. transaction: the last commit in the WAL, 0: there is none */
typedef struct { uint64_t term, generation, transaction; } VrepPos;
typedef struct Vrep Vrep;

int vrep_init(const char *path, const char *node, char *err, size_t errlen);              /* path becomes the primary of a new group. node: [A-Za-z0-9_-], up to 63 */
/* the primary, for the time it is open. One process at a time; VU_E_BUSY: another one has it. With confirm > 0 only this process may write */
int vrep_open(const char *path, const VrepOpt *o, Vrep **out, char *err, size_t errlen);
int vrep_serve(Vrep *r, const VrepIo *io, char *err, size_t errlen);                      /* one replica, until it goes (VU_OK) or something fails. Safe for several threads */
void vrep_close(Vrep *r);                                                                 /* ends every vrep_serve and waits for them */
/* a replica, until the connection ends (VU_OK), *stop is not 0 (VU_OK) or something fails. Without a file it begins with a copy; a file that belongs to no group is never touched.
 * VU_E_FENCED: the other side is older than this one. VU_E_IO, VU_E_BUSY: connect again after a while */
int vrep_follow(const char *path, const char *node, const VrepIo *io, const volatile int *stop, char *err, size_t errlen);
/* the replica becomes the primary, in a new term. No vrep_follow may run on it. It cannot see the other replicas: compare their vrep_status first, and stop the old primary.
 * force: also for a file that is fenced */
int vrep_promote(const char *path, int force, char *err, size_t errlen);
int vrep_leave(const char *path, char *err, size_t errlen);                               /* an ordinary file again, with an id of its own */

int vrep_position(const char *path, VrepPos *out, char *err, size_t errlen);
int vrep_wait(const char *path, const VrepPos *to, uint32_t ms, char *err, size_t errlen);        /* until this file has it, for reading on a replica what was written. VU_E_BUSY: not yet */
/* {"role","group","node","term","generation","transaction","history":[..]} and, where vrep_open runs in this process, "replicas":[{"node","live","term","generation","transaction",
 * "behind_bytes","silent_ms","bytes_sent","copies","errors"}] */
int vrep_status(const char *path, WJBuf *json, char *err, size_t errlen);

/* ---- for db.c */
int vrep_may_write(const char *file, char *err, size_t errlen);                           /* before a change. VU_OK, VU_E_PERM: a replica, VU_E_FENCED, VU_E_BUSY: alone for too long */
/* after a commit, when it is on the disk and no lock is held. Wakes the senders; waits when confirm says so. Costs one atomic load when nothing is replicated by this process */
int vrep_committed(const char *file, uint64_t generation, uint64_t transaction, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
