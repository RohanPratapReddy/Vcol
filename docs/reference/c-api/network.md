# Network: `utils/socks/socks.h`

Serving and connecting.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers. The protocol has not been examined by anybody outside the project.

## Types

The network has no installed header. Programs use it in two ways:

- as the task `net` of the [workers](workers.md), for one step;
- with the program: [`vcol net`](../cli/databases.md#vcol-net).

```json
{"op":"net","do":"get","address":"data.example:8266","key":"me.key","server":"server.pub","path":"sales.vcol","to":"sales.vcol"}
```

| `do` | Options | What it does |
|---|---|---|
| `ping` | | Whether the other side answers |
| `list` | `[path]` | Files and folders there |
| `stat` | `path` | About one file |
| `get` | `path to [replace]` | A file from there |
| `put` | `from path [replace]` | A file to there |
| `work` | `task` | A task for the files there |

All take `address`, `key` with `password` if it has one, and `server`. What is said on the way stands under [Network protocol](../network-protocol.md).

### Inside the library: `utils/socks/socks.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* ADDRESS: host, host:port, [IPv6]:port; to listen on also :port, all addresses of this machine */
#define VSO_PORT "8266"

#define VSO_HERE "127.0.0.1:" VSO_PORT
typedef struct VsoLink VsoLink;
enum { VSO_CLOSED = 0, VSO_FAILED = -1, VSO_AGAIN = -2 };
```

## Keys

Both sides have a pair of keys, made with `vcol keygen NAME --pq`. The client names the key of the server before it connects, and the server has a list of the keys that it lets in.

### Inside the library: `utils/socks/socks.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* 64 hex digits, or the name of a file NAME.pub -> its fingerprint */
int vso_who(const char *text, char fp[65], char *err, size_t errlen);
```

## Serving

### Inside the library: `utils/socks/socks.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* the list, one client a line (or the file of users: VsoServe.users); what stands behind # is a remark:
 * FINGERPRINT RIGHTS [FOLDER] 3f..e1 rw sales only the folder sales of the one that is served RIGHTS: r
 * read (list, get, tasks that change nothing), w change (tasks), u send files, f follow a database as a
 * live copy, p programs: from the database app also change, approve and run the programs and commands that
 * stand in the files (only together with w). What is approved is approved for this account of the server,
 * so for all who use these files there: give p only to those who may decide what runs on this computer; -
 * none. With w the database app can also save exports and copies in the folder. On POSIX nobody else may
 * be able to write to the file. It is looked at again every second or two: who is taken out can ask for
 * nothing more; a copy that follows ends with its connection */
typedef struct {
    const char *address;                                              /* NULL: VSO_HERE, this machine only */
    /* only names .vcol .vcolx .lku .sig in it are seen; no links, no hidden names */
    const char *folder;
    const VslKey *key;
    const char *list;                                                 /* or NULL, when there are users */
    /* utils/users/ucred.h: who has the key of a user (net_key) comes in, and may do what the permissions
     * of the user say, up to single tables. Without a right on all of a file no whole file goes out or in,
     * only commands: sql, doc, key, step, blocks. Stays the caller's */
    struct VucStore *users;
    uint32_t most;                                                    /* connections, 0: 256 */
    /* of a file that is sent here, 0: 1 TiB */
    uint64_t file_most;
    /* not 0: it ends; what has begun is finished */
    const volatile int *stop;
    /* or NULL: who comes and goes, on any thread */
    void (*say)(void *ctx, const char *text);
    void *ctx;
} VsoServe;

/* until *stop */
int vso_serve(const VsoServe *o, char *err, size_t errlen);
```

## Connecting

### Inside the library: `utils/socks/socks.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* key: private. server: 64 hex digits. ms: for all of it, 0: 15000. VU_E_PERM: somebody else answers
 * there, or he does not let this key in */
int vso_link_open(const char *address, const VslKey *key, const char *server, uint32_t ms, VsoLink **out,
    char *err, size_t errlen);

/* the fingerprint of the other side, proven */
const char *vso_link_peer(const VsoLink *l);

/* as sys_chan_*, for VrepIo: at least one byte, VSO_CLOSED, VSO_AGAIN (nothing for a second), VSO_FAILED;
 * all or VSO_FAILED. One thread may read while another one writes */
int64_t vso_link_read(void *link, void *p, size_t n);

int64_t vso_link_write(void *link, const void *p, size_t n);
void vso_link_close(void *link);

/* One connection. Calls from several threads wait for each other; for more at once open more. When it
 * breaks, what only reads connects again and goes on where it was, three times, and so does vso_put, which
 * the server recognises. A task is never sent twice: VU_E_IO then means that nobody knows whether it was
 * done */
typedef struct VsoClient VsoClient;

int vso_open(const char *address, const VslKey *key, const char *server, VsoClient **out, char *err,
    size_t errlen);

/* also ends what is mounted by it */
void vso_close(VsoClient *c);

/* {"rights","folder"} as the server has it */
const char *vso_about(VsoClient *c);

int vso_ping(VsoClient *c, double *ms, char *err, size_t errlen);

/* "": all. [{"path","kind":"file"|"folder","size","mtime_ms"}] */
int vso_list(VsoClient *c, const char *folder, WJBuf *out, char *err, size_t errlen);

/* {"path","size","mtime_ms","database","waiting","etag"}, and "rows","columns" when its first bytes say so */
int vso_stat(VsoClient *c, const char *path, WJBuf *out, char *err, size_t errlen);

/* the file appears whole or not at all. Of a database one state with its WAL is made for the way. mode:
 * VU_CREATE, VU_REPLACE; a database that is there is never replaced */
int vso_get(VsoClient *c, const char *path, const char *to, int mode, uint64_t *bytes, char *err,
    size_t errlen);

int vso_put(VsoClient *c, const char *from, const char *path, int mode, uint64_t *bytes, char *err,
    size_t errlen);

/* bytes of the last get or put that went over the network. An older file of the same name saves the rest:
 * with VU_REPLACE */
uint64_t vso_moved(const VsoClient *c);

/* a task as VCOL_WORK_START takes it, with paths in the folder there: sql doc read count stat versions
 * check verify digest, and with w: write append upsert delete drop_columns rename_column compact clean
 * restore drop_versions fec_add fec_repair copy backup. "from" with a file is not taken, nor commands of
 * SQL that name files. out: the result as VCOL_WORK_WAIT gives it */
int vso_work(VsoClient *c, const char *task, uint64_t n, WJBuf *out, char *err, size_t errlen);

/* a name for a file there: every function that reads takes it, and only what is needed comes over the
 * network. Not for a database with commits in its WAL (get, or a task). When the file is changed there
 * meanwhile, reading fails with VU_E_CONFLICT in the text: open it again. free(*name) after vso_unmount */
int vso_mount(VsoClient *c, const char *path, char **name, char *err, size_t errlen);

void vso_unmount(const char *name);

/* `to` becomes and stays a copy of the database `path` there (vrep_follow; there it needs vrep_init once),
 * until *stop or an error. The connection is used up: only vso_close is left */
int vso_follow(VsoClient *c, const char *path, const char *to, const char *node, const volatile int *stop,
    char *err, size_t errlen);

/* all of the above in one call, for the workers: connects, does one thing and goes. what: ping list stat
 * get put work. path: there; to: here (get), from: here (put); task: work */
typedef struct { const char *what, *address, *key, *password, *server, *path, *to, *from; int replace;
    const char *task; uint64_t ntask; } VsoDo;

int vso_do(const VsoDo *o, WJBuf *out, char *err, size_t errlen);
```

---

[Back to the overview](README.md)
