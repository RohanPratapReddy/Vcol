# Permissions and users: `utils/perms`, `utils/users`

Who may do what.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Three layers that do not replace each other:

| Layer | Belongs to | Functions |
|---|---|---|
| Permissions of a file | a file | `vcol_port_perms` |
| Rights in a database | the tables of a database file | `GRANT`, `REVOKE`; `vdb_as`, `vdb_may` in `db/db.h` |
| The users of an installation | `ucred.vcol` | [`vcol user`](../cli/safety.md#vcol-users) |

Permissions keep programs from mistakes, not people from a file: whoever can write it can change them.

## Permissions

Header: `porting/tools/version/version.h`.

```c
int vcol_port_perms(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

| `do` | Options | What it does |
|---|---|---|
| `get` | `path` | `{"permissions":"rwac-uvp","name","bits","versions_inside","signed","sealed","files","differ"}` |
| `set` | `path [to allow deny versions_inside drop_versions now unsign]` | A name (`all`, `readonly`, `append-only`, `no-delete`, `inbox`, `locked`) or letters of `rwacduvp` |

### Inside the library: `utils/perms/perms.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum {
    /* `set` counts: these bits and no others; allow and deny come after it */
    VCOL_PERMS_SET = 1,
    /* "write" is taken away at once: deleted values that are still in the file stay in it until it is
     * allowed again */
    VCOL_PERMS_NOW = 2,
    /* a signature inside the file covers the bits: take it off */
    VCOL_PERMS_UNSIGN = 4,
    /* with inner -1: the versions inside the file go. Without it: VU_E_CONFLICT when there are some */
    VCOL_PERMS_DROP = 8
};

typedef struct {
    int flags;                                                        /* VCOL_PERMS_* */
    uint8_t set, allow, deny;                                         /* VCOL_MAY_* */
    /* versions inside the file: 1 allowed, -1 not allowed, 0 as it is */
    int inner;
} VcolPermsNew;

/* inner: 1: allowed. Of a set: what all its files allow; differ: how many of them allow something else */
typedef struct { uint8_t bits; int inner, signed_, sealed; uint64_t files, differ; } VcolPerms;

/* path: a file, a table inside a database file (the bits are those of the file), or the lookup file
 * *.ptn.lku of a set: then all its files */
int vcol_perms_get(const char *path, VcolPerms *out, char *err, size_t errlen);

/* takes the lock of the file as a writer does. After a crash in the middle of a set: the same call again
 * ends it */
int vcol_perms_change(const char *path, const VcolPermsNew *o, VcolPerms *out, char *err, size_t errlen);

int vcol_perms_set(const char *path, uint8_t bits, int flags, char *err, size_t errlen);

/* "rwac-uvp" and its zero */
void vcol_perms_text(uint8_t bits, char out[9]);

/* a name (all, readonly, append-only, no-delete, inbox, locked), or letters in any order. "" and "-" are
 * none. VU_E_ARG: neither */
int vcol_perms_parse(const char *text, uint8_t *bits, char *err, size_t errlen);

/* such a name, or NULL */
const char *vcol_perms_name(uint8_t bits);

/* VU_OK, or VU_E_PERM with a text that says how to allow it. a c d u ask for w too. A file that is not
 * there, or no file of ours: VU_OK, whoever opens it says so */
int vcol_may(const char *path, uint32_t need, char *err, size_t errlen);

/* 1: this thread looks at files to say what they are, not to hand over values: "read" is not asked for.
 * -1: that is over */
void vcol_perms_look(int more);
```

## Users

### In a database file

```c
/* Users, roles and what they may do lie in <name>.qvcol as well and are made with commands: CREATE USER
 * ann ACCOUNT '1000' KEY 'FINGERPRINT' PASSWORD '..', CREATE ROLE, GRANT select ON t TO ann, REVOKE, SHOW
 * GRANTS. SET RIGHTS says whom they go by: accounts (of the computer, and keys of the network), network
 * (keys only; whoever works here has all rights), passwords (LOGIN), off. From a server: SET RIGHTS
 * passwords AS name PASSWORD '..', a user who may grant. The account that owns the file has all rights
 * until it logs in as somebody. Rights hold for everything that goes through a Vdb. Whoever may read a
 * file that is not sealed can read it with another program as well: against that the file has to be
 * sealed, or to lie behind the network. Triggers, functions and procedures run with all rights, so only
 * who may grant makes them. vdb_as: who is at the other end, for a server, before anything else:
 * "key:FINGERPRINT" or "account:NUMBER"; NULL: this program itself. vdb_login: name NULL logs out.
 * vdb_may: may it do all of this with the table (NULL: with the whole database in use)? 0: is there
 * anything at all that it may do? VU_OK or VU_E_PERM. vdb_whole_file: may who have the file as it is, byte
 * by byte? Only with all rights; also VU_OK for a file without rights, and for one that is no database
 * file */
enum { VDB_MAY_SELECT = 1, VDB_MAY_INSERT = 2, VDB_MAY_UPDATE = 4, VDB_MAY_DELETE = 8, VDB_MAY_CREATE = 16,
    VDB_MAY_ALTER = 32, VDB_MAY_DROP = 64, VDB_MAY_EXECUTE = 128, VDB_MAY_GRANT = 256 };

int vdb_as(Vdb *d, const char *who, char *err, size_t errlen);
int vdb_login(Vdb *d, const char *name, const char *password, char *err, size_t errlen);
int vdb_may(Vdb *d, const char *table, uint32_t rights, char *err, size_t errlen);
int vdb_whole_file(const char *path, const char *who, char *err, size_t errlen);
```

### Inside the library: `utils/users/ucred.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
typedef struct VucStore VucStore;

/* room for permissions, with the 0 at the end */
enum { VUC_RIGHTS = 4097 };

enum { VUC_ACTIVE = 1, VUC_OFF = 2 };

/* CREATE: only when there is none */
enum { VUC_OPEN = 0, VUC_CREATE = 1 };

/* key: stays the caller's, until vuc_close. VU_E_NOTFOUND: there is no such file; VU_E_PERM: another key;
 * VU_E_CORRUPT: changed, or an older state */
int vuc_open(VucStore **c, const VslKey *key, int how, char *err, size_t errlen);

/* encrypts what has not been written yet, wipes. c is gone also after an error, which says that the last
 * sign-in times are lost */
int vuc_close(VucStore *c, char *err, size_t errlen);

/* where the file is or would be; free it */
int vuc_place(char **path, char *err, size_t errlen);

/* another key from now on. Copies of the old file still open with the old one */
int vuc_rekey(VucStore *c, const VslKey *key, char *err, size_t errlen);

/* NULL and -1: stays as it is, or for a new user: nothing, the usual */
typedef struct {
    /* 1 to 200 bytes, no @. Names, addresses and OAuth accounts are there once; A is a in ASCII */
    const char *name;
    const char *email;                                                /* "": none */
    const char *oauth_issuer, *oauth_subject;                         /* both or none; "" and "": taken away */
    /* 8 bytes or more; "": taken away, then the user needs OAuth */
    const char *password;
    /* the fingerprint of the key with which the user comes over vcol net; "": none */
    const char *net_key;
    /* "select, insert": select insert update delete create alter drop execute grant, or all, for every
     * file; "": none. With on "/folder/file.vcol", on "/folder/" with a star behind it or on
     * "/folder/file.vcol#DATABASE.TABLE" only there; ; between several. users: may change the users
     * themselves, which is all power there is */
    const char *permissions;
    /* a JSON object, all of it optional, and nothing else is taken: {"max_failed": 5, "lock_minutes": 15,
     * "password_days": 0 (never too old), "expires_ms": 0 (never), "idle_minutes": 30 (0: never; so long
     * without a question, then vcol app signs out), "sign_in": "any" | "password" | "oauth" | "key"} */
    const char *policies;
    /* VUC_ACTIVE ..; 1: the password has to be changed at the next sign-in */
    int status, must_change;
} VucSet;

/* idx 0: a new user, whose number comes back in *made. A number is never given twice. All of it or nothing */
int vuc_set(VucStore *c, int64_t idx, const VucSet *s, int64_t *made, char *err, size_t errlen);

int vuc_remove(VucStore *c, int64_t idx, char *err, size_t errlen);

/* a name or an e-mail address -> its number, 0: nobody */
int64_t vuc_find(VucStore *c, const char *name);

/* a user changes the own password. A wrong old one counts like a wrong sign-in; the new one has to be
 * another one */
int vuc_change(VucStore *c, int64_t idx, const char *was, const char *password, char *err, size_t errlen);

/* who signs users in by OAuth. issuer "" takes the provider away. client_secret: "" when it gave none */
typedef struct { char name[65], issuer[513], client_id[257], client_secret[513]; } VucProvider;

int vuc_provider_set(VucStore *c, const VucProvider *v, char *err, size_t errlen);

/* by name, or with NULL number at, from 0; VU_E_NOTFOUND. Wipe *o */
int vuc_provider(VucStore *c, const char *name, uint32_t at, VucProvider *o, char *err, size_t errlen);

/* path: as it will be opened. If it is protected, this process reads and writes it decrypted from now on;
 * an ordinary file, or none, is left as it is. make: it is about to be created, protected */
int vuc_guard(VucStore *c, const char *path, int make, char *err, size_t errlen);

/* encrypts a database file and everything beside it where they stand, or (on 0) decrypts them. Nobody may
 * be changing it. The old bytes are given back to the disk, not overwritten */
int vuc_protect(VucStore *c, const char *path, int on, char *err, size_t errlen);

/* [{"idx","name","email","oauth_issuer","oauth_subject","net_key","password": true when there is
 * one,"permissions","policies":{..},"status","must_change","failed","locked_until_ms","created_ms","changed_ms",
 * "password_ms","login_ms"}]. idx 0: all of them */
int vuc_list(VucStore *c, int64_t idx, WJBuf *out, char *err, size_t errlen);
```

## Signing in

`vdb_login` signs in at a database file. The users of an installation sign in with `vcol app --login` or `vcol net`.

### Inside the library: `utils/users/ucred.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* CHANGE: it is right, but nothing else may be done before vuc_set with another password */
enum { VUC_IN = 0, VUC_IN_CHANGE = 1 };

/* VU_E_PERM: no. The message does not say whether there is such a user, or whether the account is locked;
 * it takes as long either way */
int vuc_login(VucStore *c, const char *name, const char *password, int64_t *idx, int *how, char *err,
    size_t errlen);

/* the caller has checked the ID token of the provider completely (signature, audience, time, nonce):
 * nothing of it is checked here */
int vuc_login_oauth(VucStore *c, const char *issuer, const char *subject, int64_t *idx, char *err,
    size_t errlen);

/* who user idx is and what holds now. VU_E_PERM: gone, switched off or expired. permissions: as above; for
 * one file: rg_cap_make (db/code/rights.c) - manage: may change the users; some: there is any right */
typedef struct { int64_t idx, idle_ms; char name[201], permissions[VUC_RIGHTS]; int manage, some; } VucNow;

int vuc_now(VucStore *c, int64_t idx, VucNow *o, char *err, size_t errlen);

/* the user with this key. The caller has proven that the other side has it (utils/socks/secure.c) */
int vuc_login_key(VucStore *c, const char *fp, VucNow *o, char *err, size_t errlen);
```

---

[Back to the overview](README.md)
