# Documents and keys: `db/nosql/nosql.h`

The document and key-value calls.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Header: `db/nosql/nosql.h`. Link with `libvcol`.
`db/db.h` includes it.

```c
enum { VDB_R_EACH, VDB_R_ALWAYS, VDB_R_EVERYSEC, VDB_R_NO };

/* max_memory: for decoded values, 0: 256 MiB. More are read again when they are needed; changes are never
 * thrown away */
typedef struct { int sync; uint64_t max_memory; } VdbKeyOpt;

typedef struct VdbKeys VdbKeys;
typedef struct VdbKeyConn VdbKeyConn;
```

## Documents

```c
int vdb_doc(struct Vdb *d, const char *command, uint64_t n, WJBuf *reply, char *err, size_t errlen);

/* one BSON document <-> canonical Extended JSON, which keeps int32, int64, double, dates, ObjectId,
 * Decimal128 .. apart, so the way back gives the same bytes */
int vdb_bson_to_json(const void *bson, uint64_t n, WJBuf *json, char *err, size_t errlen);

int vdb_json_to_bson(const char *json, uint64_t n, WJBuf *bson, char *err, size_t errlen);
```

The [guide](../../guides/documents-and-keys.md) shows the commands.

## Keys

```c
/* d is used by it alone until it is closed */
int vdb_key_open(struct Vdb *d, const VdbKeyOpt *o, VdbKeys **out, char *err, size_t errlen);

int vdb_key_flush(VdbKeys *s, char *err, size_t errlen);

/* some ten times a second: expired keys, changes that are due */
int vdb_key_tick(VdbKeys *s, char *err, size_t errlen);

/* writes first; an error: s is still open */
int vdb_key_close(VdbKeys *s, char *err, size_t errlen);

/* without what is not written */
void vdb_key_abandon(VdbKeys *s);

VdbKeyConn *vdb_key_connect(VdbKeys *s);
void vdb_key_leave(VdbKeyConn *c);

/* one command; the answer in the protocol RESP2 (after HELLO 3: RESP3) is added to reply, errors of
 * commands too. < 0: the file, it is in the answer as well. run: 1 for a command that waits (BLPOP ..):
 * nothing was answered; run it again when something has changed, and with late = 1 when vdb_key_until (ms,
 * 0: never) has come. vdb_key waits by itself. */
int vdb_key_run(VdbKeyConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply,
    int late, char *err, size_t errlen);

int vdb_key(VdbKeyConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply,
    char *err, size_t errlen);
int64_t vdb_key_until(const VdbKeyConn *c);

/* 1: messages of channels that came in */
int vdb_key_mail(VdbKeyConn *c, WJBuf *out);
```

## Cluster

Keys can be spread over several computers. A command that belongs to another node is sent there as a task:

```c
/* a command for keys that came as a task from another node of a cluster:
 * {"command":[base64..],"how":"here"|"move","late","proto"} -> {"reply":base64[,"wait":ms]}. d: opened for
 * whoever asks */
int vdb_key_task(Vdb *d, const char *task, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

---

[Back to the overview](README.md)
