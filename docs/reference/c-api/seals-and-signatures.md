# Seals and signatures: `utils/seal/seal.h`

Keys, encryption and proofs.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Three things that differ:

| | Says who made it | Hides it | Functions |
|---|---|---|---|
| Signature (Ed25519) | yes | no | `w5_sign_inside`, `w5_sign`, `w5_check_sig` in `vcol.h` |
| Encrypted file with a secret | no | yes | `w5_seal`, `w5_unseal`, `w5set_open_sealed` in `vcol.h` |
| Seal, levels 1 to 3 | yes | level 2 in part, level 3 all | [`vcol seal`](../cli/safety.md#vcol-seal) and the functions below |

The methods are named under [Cryptography](../../legal/cryptography.md).

### Inside the library: `utils/seal/seal.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* a password, or a private or public key. Kept out of core dumps and swap where the system allows it,
 * wiped at the end */
typedef struct VslKey VslKey;

/* what a seal is behind */
enum { VSL_IMAGE = 1, VSL_BOX = 2, VSL_DB = 3, VSL_LOOKUP = 4 };

/* the cipher of level 3 */
enum { VSL_AUTO = 0, VSL_CHACHA = 1, VSL_AES = 2 };

typedef struct {
    /* proven: by a key that the caller gave. level: 1, 2 or 3 */
    int sealed, proven, level;
    /* every byte was compared, not only the tables */
    int whole;
    int kind;                                                         /* VSL_IMAGE .. */
    /* of the seal: 1, 2, ..; ms since 1970, as the computer of the one who sealed it said */
    uint64_t number; int64_t time;
    uint8_t id[16];
    /* who says to have sealed it; "password" */
    uint32_t nproofs; char fp[8][65];
    char who[65];                                                     /* the first one that was proven */
    /* memory of the first password slot, 0: none */
    uint32_t argon_kib;
    char attributes[4097];                                            /* lines name=value: file, note, to */
} VslInfo;

typedef struct {
    /* passwords and private keys, 8 at most, 4 passwords at most */
    const VslKey *const *keys; uint32_t nkeys;
    /* level 2 and 3: who can open it. Needs a private key in keys */
    const VslKey *const *to; uint32_t nto;
    /* 1 or 0: in place; 2: in place, structure hidden; 3: into the new file out */
    int level;
    /* a set: every file also gets a proof of its own, so that it can be checked alone */
    int each;
    int argon_d;                                                      /* Argon2d in place of Argon2id */
    int cipher;                                                       /* VSL_AUTO .. */
    int replace;                                                      /* level 3: out may exist */
    /* file, note: written into the seal, readable by all at level 1 */
    const char *file, *note, *out;
    /* NULL, or: the seal that it had, and the new one */
    VslInfo *was, *now;
} VslSeal;

typedef struct {
    /* who may have sealed it. At least one of them must have, and every one that did must be right */
    const VslKey *const *keys; uint32_t nkeys;
    /* level 2 and 3: what opens it, when that is another key */
    const VslKey *const *own; uint32_t nown;
    /* the proof, the first and the last MiB, and every piece that is read when its tables are opened; not
     * the rest of the data */
    int quick;
    /* write it into the list of known seals */
    int remember;
    uint64_t min_number;                                              /* 0, or an older seal is refused */
    uint64_t argon_max_kib;                                           /* 0: 1 GiB */
    /* NULL, or the name it must have been sealed for */
    const char *file;
} VslOpen;

typedef struct VslChange VslChange;
```

## Keys

```c
/* Detached Ed25519 signatures of whole files, see w5sign.c. All return 0 or -1 with a message in err. fp:
 * the key's fingerprint, 64 hex digits. */
int w5_keygen(const char *private_path, const char *public_path, const char *password, char fp[65], char *err,
    size_t errlen);
```

### Inside the library: `utils/seal/seal.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
int vsl_key_password(VslKey **k, const char *password, char *err, size_t errlen);

/* NAME.pub, or NAME.key with the password it was written with (NULL: none). VU_E_PERM: it has one, or
 * another */
int vsl_key_read(VslKey **k, const char *path, const char *password, char *err, size_t errlen);

void vsl_key_free(VslKey *k);

/* 1: a key file of this kind, 0: something else, also a key for Ed25519 */
int vsl_key_is(const char *path);

/* 1: it can seal */
int vsl_key_private(const VslKey *k);

/* ML-DSA-65 with ML-KEM-768, strong: ML-DSA-87 with ML-KEM-1024. Neither file may exist a secret of 32
 * bytes for the holder of a key, and texts under such a secret (addresses in the map of a cluster,
 * db/nosql/cluster.c). what: bound to it, the same is needed to open it. vsl_give: ML-KEM with the public
 * key that vsl_key_kem gives (npk says which size) -> 1136 or 1616 bytes. Neither says who wrote it. 0, or
 * -1 */
size_t vsl_key_kem(const VslKey *k, const uint8_t **pk);

int vsl_give(const uint8_t *pk, size_t npk, const char *what, const uint8_t secret[32], WJBuf *out);
int vsl_given(const VslKey *k, const char *what, const uint8_t *p, size_t n, uint8_t secret[32]);

/* its length is seen only in steps of 64 bytes */
int vsl_text_shut(const uint8_t secret[32], const char *what, const char *text, WJBuf *out);

/* NULL: another secret, another what, or changed */
char *vsl_text_open(const uint8_t secret[32], const char *what, const uint8_t *p, size_t n);

void vsl_wipe(void *p, size_t n);
int vsl_keygen(const char *priv, const char *pub, const char *password, int strong, char fp[65], char *err,
    size_t errlen);
```

## Sealing

```c
/* The signature inside a safe file: a block behind it that also signs a file name, a time ("now", or as
 * YYYY-MM-DDTHH:MM:SSZ) and a version (-1: none); NULL: not signed. Up to 8 keys can sign one file, all of
 * them the same names and values (NULL, NULL, -1: those that are there). The file is checked first, and
 * replaced as a whole. w5set_open_safe with keys checks it. w5_sign_remove takes the block off */
int w5_sign_inside(const char *path, const char *private_path, const char *password, const char *file,
    const char *time, int64_t version, char fp[65], char *err, size_t errlen);

int w5_sign_remove(const char *path, char *err, size_t errlen);

/* Encrypted files, name.vcolx: ChaCha20-Poly1305 around a finished file of any kind, with 32 secret bytes.
 * Whoever has them can also make such files: this hides, a signature says who made it. Every call makes a
 * new salt; a file is never changed in place. w5set_open_sealed opens one image without decrypting it
 * whole and keeps nothing decrypted on the disk; for files from others there is w5set_open_safe with
 * .secret */
int w5_seal(const char *path, const char *out, const uint8_t secret[32], char *err, size_t errlen);

/* writes sig_path (default path + ".sig"); its name goes to out_path */
int w5_sign(const char *path, const char *private_path, const char *sig_path, const char *password,
    char *out_path, size_t outlen, char *err, size_t errlen);
```

### Inside the library: `utils/seal/seal.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* The file is checked completely first, old values that were deleted leave it, and a database gets what is
 * in its WAL. A file with a seal gets a new one with the next number when one of the keys fits the old
 * one; the proofs of others go with the old seal. Repair bytes stay: they are made again and cover the
 * seal. A set is sealed as a whole or not at all, also when the system dies */
int vsl_seal(const char *path, const VslSeal *o, char *err, size_t errlen);

/* level 3 of a plain table that is only in memory (utils/users/ucred.c): image, n: a whole file. number,
 * id: of the seal; the caller counts, and holds the lock. Of o: keys, to, cipher, note, file, now. `to` is
 * replaced in one step; the image itself is never written anywhere */
int vsl_shut(const uint8_t *image, uint64_t n, const VslSeal *o, uint64_t number, const uint8_t id[16],
    const char *to, char *err, size_t errlen);

/* Checks every byte, then takes the seal off where the file stands, with a journal <file>.undo beside it
 * that has the old bytes of everything that is written over: no copy of the file. Everything is then done
 * to vsl_change_path, which is the file itself. After a crash the next one who wants to change or check it
 * gets the old state back, with its seal; so it is with a set and all of its files. o: passwords or
 * private keys, of which one fits; to: again who can open it, for level 2 with receivers; note, file:
 * NULL: as before; level and out: 0. One change at a time in a process; others who want to change or check
 * the file are told VU_E_BUSY. Other processes that read it meanwhile, or after a crash, get the old state
 * out of the journal, also without the key; so do the other threads of this process, and they cannot write
 * to it (EBUSY). Only the thread that called this one, and those that work for it, see the file as it is:
 * vsl_change_end belongs into that same thread. Versions of Vcol that know no journal find 64 bytes at the
 * end of a half-changed file that they cannot read, and refuse it. For the new seal only the pieces of 1
 * MiB are read again that were written to */
int vsl_change_begin(const char *path, const VslSeal *o, VslChange **c, char *err, size_t errlen);

/* keep: the file gets a seal with the next number, unless nothing was written to it (then it is as it was,
 * and *o->now has sealed 0). Else, and after an error, it is as it was, with its old seal. No table of it
 * may be open here. c is gone */
int vsl_change_end(VslChange *c, int keep, char *err, size_t errlen);

/* out of the list of known seals. VU_E_NOTFOUND: it was not in it */
int vsl_forget(const char *path, char *err, size_t errlen);
```

## Opening

```c
int w5_unseal(const char *path, const char *out, const uint8_t secret[32], char *err, size_t errlen);
W5Many *w5set_open_sealed(const char *path, const uint8_t secret[32], int profile, char *err, size_t errlen);

/* the bytes of the file, only if they verify: the same buffer is hashed and handed back (free it) */
uint8_t *w5_read_verified(const char *path, const char *public_path, const char *sig_path, uint64_t *n,
    char *err, size_t errlen);
```

`w5set_open_safe` with `keys`, `secret` or `seal_keys` opens files from others: see [Tables](tables.md#files-from-others).

### Inside the library: `utils/seal/seal.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* THE FILE, OR THE WHOLE SET (its lookup file), READ THROUGH ITS SEAL. The proof is checked here. *name is
 * then a name that this process can open like a file: a table, a table with changes, a database (vdb_open
 * for reading), an archive (vac_open for reading). Every MiB is compared in memory of its own before
 * anything of it is handed out, and what is hidden or encrypted is decrypted there: nothing of it goes to
 * the disk. A piece that was changed is an error of the call that reads it. o->quick is not used. The name
 * works until vsl_unmount, which also frees it; what is open then stays open, but a database opens its
 * file again and again: unmount after vdb_close */
int vsl_mount(const char *path, const VslOpen *o, char **name, VslInfo *info, char *err, size_t errlen);

void vsl_unmount(char *name);

/* the same for one table; path may be the address of a table in a database file. w5set_close ends it all */
int vsl_open(const char *path, const VslOpen *o, int profile, W5Many **out, VslInfo *info, char *err,
    size_t errlen);

/* level 1: takes the seal off, or with out writes a copy without it. Level 3: writes the content into out.
 * The proof is checked first; force: not at level 1, for anybody can cut a seal off. replace: out may
 * exist */
int vsl_unseal(const char *path, const char *out, const VslOpen *o, int force, int replace, VslInfo *was,
    char *err, size_t errlen);
```

## Proofs

```c
int w5_check_sig(const char *path, const char *public_path, const char *sig_path, char fp[65], char *err,
    size_t errlen);
```

### Inside the library: `utils/seal/seal.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* VU_E_CORRUPT: changed, or there is no seal; VU_E_PERM: sealed, but none of the keys fits. Also compares
 * with the list of known seals. Level 2: who has only the public key can check it too */
int vsl_check(const char *path, const VslOpen *o, VslInfo *out, char *err, size_t errlen);

/* what the file says of itself: nothing of it is proven */
int vsl_info(const char *path, VslInfo *out, char *err, size_t errlen);
```

---

[Back to the overview](README.md)
