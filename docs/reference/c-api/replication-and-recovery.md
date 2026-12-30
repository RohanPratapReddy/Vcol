# Replication, checkpoints and recovery

Keeping databases safe.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Replication

From programs: [`vcol replica`](../cli/databases.md#vcol-replica) and `vcol net follow`. The [guide](../../guides/replication.md) shows how.

### Inside the library: `utils/replication/replication.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
#define VU_E_UNCONFIRMED (-16)

/* The stream to the other side. read: 1 or more bytes, 0: closed, VREP_FAILED, VREP_AGAIN: nothing came
 * for a while; it must come back after a second or so. write: all or VREP_FAILED. trusted: the caller
 * vouches that the stream is encrypted, or does not leave this machine, and that the other side is who it
 * says: a replica gets everything. Without it nothing begins. On one machine sys_chan_* (sys/sys.h) fits:
 * {sys_chan_read, sys_chan_write, sys_chan_close, chan, 1} */
enum { VREP_CLOSED = 0, VREP_FAILED = -1, VREP_AGAIN = -2 };

typedef struct {
    int64_t (*read)(void *ctx, void *p, size_t n);
    int64_t (*write)(void *ctx, const void *p, size_t n);
    /* may be NULL; vrep_serve and vrep_follow call it at their end */
    void (*close)(void *ctx);
    void *ctx;
    int trusted;
} VrepIo;

typedef struct {
    uint32_t size;                              /* sizeof this struct */
    /* a commit returns when so many replicas have it on their disks. 0: at once. With n machines, n / 2
     * puts it on more than half */
    uint32_t confirm;
    uint32_t confirm_ms;                        /* 0: 3000. Then VU_E_UNCONFIRMED */
    /* no more changes when so long nothing was heard from `confirm` (at least one) replicas; 0: never */
    uint32_t alone_ms;
    /* 0: 1000. A side that says nothing for five times as long is given up */
    uint32_t alive_ms;
} VrepOpt;

/* compared in this order. transaction: the last commit in the WAL, 0: there is none */
typedef struct { uint64_t term, generation, transaction; } VrepPos;

typedef struct Vrep Vrep;

/* path becomes the primary of a new group. node: [A-Za-z0-9_-], up to 63 */
int vrep_init(const char *path, const char *node, char *err, size_t errlen);

/* the primary, for the time it is open. One process at a time; VU_E_BUSY: another one has it. With confirm
 * > 0 only this process may write */
int vrep_open(const char *path, const VrepOpt *o, Vrep **out, char *err, size_t errlen);

/* one replica, until it goes (VU_OK) or something fails. Safe for several threads */
int vrep_serve(Vrep *r, const VrepIo *io, char *err, size_t errlen);

/* ends every vrep_serve and waits for them */
void vrep_close(Vrep *r);

/* a replica, until the connection ends (VU_OK), *stop is not 0 (VU_OK) or something fails. Without a file
 * it begins with a copy; a file that belongs to no group is never touched. VU_E_FENCED: the other side is
 * older than this one. VU_E_IO, VU_E_BUSY: connect again after a while */
int vrep_follow(const char *path, const char *node, const VrepIo *io, const volatile int *stop, char *err,
    size_t errlen);

/* the replica becomes the primary, in a new term. No vrep_follow may run on it. It cannot see the other
 * replicas: compare their vrep_status first, and stop the old primary. force: also for a file that is
 * fenced */
int vrep_promote(const char *path, int force, char *err, size_t errlen);

/* an ordinary file again, with an id of its own */
int vrep_leave(const char *path, char *err, size_t errlen);

int vrep_position(const char *path, VrepPos *out, char *err, size_t errlen);

/* until this file has it, for reading on a replica what was written. VU_E_BUSY: not yet */
int vrep_wait(const char *path, const VrepPos *to, uint32_t ms, char *err, size_t errlen);

/* {"role","group","node","term","generation","transaction","history":[..]} and, where vrep_open runs in
 * this process, "replicas":[{"node","live","term","generation","transaction",
 * "behind_bytes","silent_ms","bytes_sent","copies","errors"}] */
int vrep_status(const char *path, WJBuf *json, char *err, size_t errlen);
```

## Checkpoints

A checkpoint takes what is in the log of a database (`NAME.vcol.wal`) into the file.

```c
/* small commits go to path.wal, with one flush */
int vdb_wal(Vdb *d, int on, char *err, size_t errlen);

/* what is in the WAL goes into the file */
int vdb_checkpoint(Vdb *d, char *err, size_t errlen);
```

Of plain files a checkpoint is a mark that lets a change that was broken off be finished or taken back.

### Inside the library: `utils/checkpoints/checkpoints.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum {
    /* something goes behind the end: rows, changes, versions. The repair bytes are cut off for it, so the
     * record keeps them */
    VCK_APPEND = 1,
    /* the file is written anew beside the old one, which stays whole until the new one takes its place */
    VCK_REWRITE,
    VCK_PROTECT,                                                      /* new repair bytes, nothing else */
    /* damaged places are written again from the repair bytes */
    VCK_MEND,
    VCK_KINDS
};

/* what vck_read found. BROKEN: a damaged record, to be ignored */
enum { VCK_NONE = 0, VCK_GOOD = 1, VCK_BROKEN = 2 };

/* db: 1: a database file */
typedef struct { uint64_t end, size, gen; uint8_t tail[32]; int db; } VckState;

typedef struct { uint64_t off, len; } VckPlace;

typedef struct {
    int op, pct;
    VckState was;                                                     /* the good state */
    int64_t time;
    uint64_t salt, wal_end;
    /* name of the new file, without its folder; NULL: none */
    char *next;
    VckPlace *place; uint32_t nplace;                                 /* MEND: what was damaged */
    /* the repair bytes in the record: how many, and where */
    uint64_t kept, kept_at;
    uint8_t prefix[VCOL_HDR_PREFIX_LEN];
} Vck;

/* Every function returns VU_OK or a VU_E_ code (< 0) with a message, unless it says something else. The
 * caller has the writers' lock of the file - <file>.ckpt; free() */
char *vck_path(const char *file);

/* the state the file is in now, from its last bytes alone: nothing in front of them is checked */
int vck_state(const char *file, VckState *out, char *err, size_t errlen);

/* 1: the same state. Repair bytes do not matter */
int vck_same(const VckState *a, const VckState *b);

/* writes the record down, on the disk when it returns. next: REWRITE: the path of the new file, made by
 * tmp_name(file, "new"), else NULL. VU_E_CONFLICT: there is one of a change that did not end: recovery
 * first */
int vck_begin(const char *file, int op, const char *next, const VckPlace *place, uint32_t nplace, char *err,
    size_t errlen);

/* -> VCK_NONE, VCK_GOOD (vck_free it), VCK_BROKEN, or a VU_E_ code: it is there and could not be read */
int vck_read(const char *file, Vck *out, char *err, size_t errlen);

void vck_free(Vck *k);

/* the new state is flushed, or the old one is back: the record goes. None there: VU_OK */
int vck_done(const char *file, char *err, size_t errlen);

/* the repair bytes of the record behind the good state again, where the file ends now. VU_E_CONFLICT: it
 * does not end there. The record stays */
int vck_put_back(const char *file, const Vck *k, char *err, size_t errlen);

/* a database: what waits in its WAL goes into the file, as vdb_checkpoint does for an open handle. Takes
 * the lock itself. A file without a WAL, or a plain one: nothing to do */
int vck_flush(const char *file, char *err, size_t errlen);
```

## Recovery

Writers put right by themselves what a crash left behind. What is damaged stays as it is until somebody asks for a repair.

```c
/* finds what an interrupted append left; fix: cut the file back there (backup: a copy first). status:
 * "ok", "repairable", "repaired", or why not */
int w5box_repair(const char *path, int fix, const char *backup, char *status, size_t slen,
    uint64_t *truncate_to, char *err, size_t errlen);

int w5_fec_verify(const char *path, uint32_t *bad_shards, char *err, size_t errlen);
int w5_fec_repair(const char *path, int fix, uint32_t *repaired_shards, char *err, size_t errlen);
```

### Inside the library: `utils/recovery/recovery.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum {                                                                /* what was found; 0: the file is whole */
    /* a checkpoint: a change did not end, or its last step was not reached */
    VRC_CHANGE = 1,
    VRC_TAIL = 2,                                                     /* bytes behind the last good state */
    /* damaged places that the repair bytes can mend */
    VRC_PLACES = 4,
    /* the repair bytes the file had are gone or damaged */
    VRC_UNPROTECTED = 8,
    VRC_LEFT = 16,                                                    /* an unfinished new file of a rewrite */
    /* a damaged checkpoint. It does no harm */
    VRC_RECORD = 32,
    /* a finished state is damaged and cannot be mended here. Nothing is written */
    VRC_DAMAGED = 64
};

enum { VRC_FROM_FILE = 1, VRC_FROM_DB, VRC_FROM_WAL, VRC_FROM_UNDO };

typedef struct {
    /* VRC_*; left: what is still there afterwards (vrc_look: all of it) */
    int found, left;
    /* where the good state ends; bytes behind it */
    uint64_t end, tail;
    uint32_t places;                                                  /* damaged pieces */
    /* the file the tail was saved in, NULL: none was needed */
    char *rescue;
    char what[400];                                                   /* the same in words */
} VrcReport;

void vrc_free(VrcReport *r);

/* deep: every checksum of the file is tested, else only that its last state can be opened. Both take the
 * writers' lock. -> VU_OK when it could be judged: look at r->left; else a VU_E_ code - writes nothing */
int vrc_look(const char *file, int deep, VrcReport *r, char *err, size_t errlen);

int vrc_fix(const char *file, int deep, VrcReport *r, char *err, size_t errlen);

/* the same for a caller that has the lock (w5box_lock of a plain file) */
int vrc_held(const char *file, int fix, int deep, VrcReport *r, char *err, size_t errlen);

/* the bytes [from, to) of fd are saved. *rescue: malloc'ed name, NULL: they were all zero, there was
 * nothing to save. kind: VRC_FROM_* */
int vrc_save(const char *file, int fd, uint64_t from, uint64_t to, uint64_t gen, int kind, char **rescue,
    char *err, size_t errlen);

/* the images in a rescue file that are whole. free(*out). VU_E_CORRUPT: the rescue file itself is damaged
 * - change: 1: it says what an update or delete did, no rows of its own */
typedef struct { uint64_t off, len, rows; uint32_t cols; int change; } VrcImage;

int vrc_images(const char *part, VrcImage **out, uint32_t *n, char *err, size_t errlen);

/* the rows of image k go to the end of the file, as an append of their own. Only when somebody asks for
 * it: the write they come from never returned without an error. The rescue file stays */
int vrc_add_rows(const char *part, uint32_t k, const char *file, char *err, size_t errlen);

/* takes the last change of a plain file back, as long as no rewrite has cleaned it out. What it wrote goes
 * into a rescue file. VU_E_NOTFOUND: nothing to take back */
int vrc_undo(const char *file, char **rescue, char *err, size_t errlen);
```

## Cleanup

A value leaves a file only because a finished change has deleted or replaced it.

```c
/* one table: its old bytes are dead, and overwritten once nobody reads them */
int vdb_fold(Vdb *d, const char *table, const W5Write *w, char *err, size_t errlen);

/* the file without dead bytes, every table in one piece. into: as another file, this one stays */
int vdb_vacuum(Vdb *d, const char *into, char *err, size_t errlen);
```

### Inside the library: `utils/cleanup/cleanup.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* removes them now, from a plain file or from all tables of a database file. Takes the locks itself and
 * waits up to ten seconds for others. VU_OK: nothing waits any more. Else a VU_E_ code, and the file shows
 * what it showed before: BUSY: others use it; FULL: not enough space beside it; CORRUPT: it has to be
 * repaired first; CONFLICT: the new file did not show the same as the old one. Whoever is about to give
 * the file away has to stop then: the old values are still in it */
int cln_file(const char *file, char *err, size_t errlen);

/* before a file is signed, encrypted, sealed or moved: cln_file when old values wait, and of a database
 * what is in its WAL goes into the file. An error: do not give it away */
int cln_before(const char *file, char *err, size_t errlen);

/* for a set, which has seen that old values wait (cln_waits): next, beside the file, becomes the same
 * without them, compared and on the disk. The file is not touched: it is replaced when the lookup file
 * knows the new one. An error: nothing of next is left */
int cln_beside(const char *file, const char *next, char *err, size_t errlen);

/* 1: old values are in it that have to go, 0: none; else a VU_E_ code */
int cln_waits(const char *file, char *err, size_t errlen);
```

---

[Back to the overview](README.md)
