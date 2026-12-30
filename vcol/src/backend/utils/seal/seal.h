/* seal.h: a seal behind a Vcol file says who closed it and finds every change, also one by somebody who computes all checksums again. Design: .dmp/.seal/seal-design.md.
 *
 * WHAT CAN BE SEALED: a table, a table with changes (container), a database file, an archive. Level 1 leaves the file readable by all, with the seal behind its content; level 3 writes a
 * new file .vcolx in which all of it is encrypted. Level 2 stays in place and encrypts names, types, statistics, dictionaries and places of the chunks; the chunks themselves stay as they are.
 * All three are for every kind of file. A set of partition files is sealed by the name of its lookup file *.ptn.lku, at level 1 or 2: one proof there for all of its files. At level 2 one secret
 * opens the structure of every file, and the lookup file, which names columns, ranges and places, is encrypted as a whole: it can only be used through vsl_mount.
 *
 * WHO: a password (Argon2 and HMAC-SHA256: whoever can check can also seal) or a pair of keys (ML-DSA: only the private one seals; ML-KEM: only the receiver opens level 3).
 *
 * A SEALED FILE (level 1) is read like any other, and then nobody checks the seal. vsl_check checks it; vsl_mount and vsl_open read it through its seal, so that every byte is compared before
 * it is used, whatever is in it and at whatever level. Repair bytes stand behind the seal and are no part of it. Every change is refused with VU_E_PERM: vsl_unseal takes the seal off, vsl_change_begin .. vsl_change_end change the file with the key
 * and seal it again.
 *
 * Internal, not installed. Part of vcol.c, which includes seal.c after the archive; used by the program vcol. Functions return VU_OK (0) or a VU_E_ code (< 0) with a message. */
#ifndef VCOL_SEAL_H
#define VCOL_SEAL_H
#include "../../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================ 1. keys */

typedef struct VslKey VslKey;                                         /* a password, or a private or public key. Kept out of core dumps and swap where the system allows it, wiped at the end */
int vsl_key_password(VslKey **k, const char *password, char *err, size_t errlen);
/* NAME.pub, or NAME.key with the password it was written with (NULL: none). VU_E_PERM: it has one, or another */
int vsl_key_read(VslKey **k, const char *path, const char *password, char *err, size_t errlen);
void vsl_key_free(VslKey *k);
int vsl_key_is(const char *path);                                     /* 1: a key file of this kind, 0: something else, also a key for Ed25519 */
int vsl_key_private(const VslKey *k);                                 /* 1: it can seal */
/* ML-DSA-65 with ML-KEM-768, strong: ML-DSA-87 with ML-KEM-1024. Neither file may exist */
/* a secret of 32 bytes for the holder of a key, and texts under such a secret (addresses in the map of a cluster, db/nosql/cluster.c). what: bound to it, the same is needed to open it.
 * vsl_give: ML-KEM with the public key that vsl_key_kem gives (npk says which size) -> 1136 or 1616 bytes. Neither says who wrote it. 0, or -1 */
size_t vsl_key_kem(const VslKey *k, const uint8_t **pk);
int vsl_give(const uint8_t *pk, size_t npk, const char *what, const uint8_t secret[32], WJBuf *out);
int vsl_given(const VslKey *k, const char *what, const uint8_t *p, size_t n, uint8_t secret[32]);
int vsl_text_shut(const uint8_t secret[32], const char *what, const char *text, WJBuf *out);      /* its length is seen only in steps of 64 bytes */
char *vsl_text_open(const uint8_t secret[32], const char *what, const uint8_t *p, size_t n);      /* NULL: another secret, another what, or changed */
void vsl_wipe(void *p, size_t n);
int vsl_keygen(const char *priv, const char *pub, const char *password, int strong, char fp[65], char *err, size_t errlen);

/* ================================================================ 2. sealing */

enum { VSL_IMAGE = 1, VSL_BOX = 2, VSL_DB = 3, VSL_LOOKUP = 4 };      /* what a seal is behind */
enum { VSL_AUTO = 0, VSL_CHACHA = 1, VSL_AES = 2 };                   /* the cipher of level 3 */

typedef struct {
    int sealed, proven, level;                                        /* proven: by a key that the caller gave. level: 1, 2 or 3 */
    int whole;                                                        /* every byte was compared, not only the tables */
    int kind;                                                         /* VSL_IMAGE .. */
    uint64_t number; int64_t time;                                    /* of the seal: 1, 2, ..; ms since 1970, as the computer of the one who sealed it said */
    uint8_t id[16];
    uint32_t nproofs; char fp[8][65];                                 /* who says to have sealed it; "password" */
    char who[65];                                                     /* the first one that was proven */
    uint32_t argon_kib;                                               /* memory of the first password slot, 0: none */
    char attributes[4097];                                            /* lines name=value: file, note, to */
} VslInfo;

typedef struct {
    const VslKey *const *keys; uint32_t nkeys;                        /* passwords and private keys, 8 at most, 4 passwords at most */
    const VslKey *const *to; uint32_t nto;                            /* level 2 and 3: who can open it. Needs a private key in keys */
    int level;                                                        /* 1 or 0: in place; 2: in place, structure hidden; 3: into the new file out */
    int each;                                                         /* a set: every file also gets a proof of its own, so that it can be checked alone */
    int argon_d;                                                      /* Argon2d in place of Argon2id */
    int cipher;                                                       /* VSL_AUTO .. */
    int replace;                                                      /* level 3: out may exist */
    const char *file, *note, *out;                                    /* file, note: written into the seal, readable by all at level 1 */
    VslInfo *was, *now;                                               /* NULL, or: the seal that it had, and the new one */
} VslSeal;
/* The file is checked completely first, old values that were deleted leave it, and a database gets what is in its WAL. A file with a seal gets a new one with the next number when one
 * of the keys fits the old one; the proofs of others go with the old seal. Repair bytes stay: they are made again and cover the seal. A set is sealed as a whole or not at all, also when the
 * system dies */
int vsl_seal(const char *path, const VslSeal *o, char *err, size_t errlen);
/* level 3 of a plain table that is only in memory (utils/users/ucred.c): image, n: a whole file. number, id: of the seal; the caller counts, and holds the lock. Of o: keys, to, cipher, note, file,
 * now. `to` is replaced in one step; the image itself is never written anywhere */
int vsl_shut(const uint8_t *image, uint64_t n, const VslSeal *o, uint64_t number, const uint8_t id[16], const char *to, char *err, size_t errlen);

/* ================================================================ 3. checking, opening */

typedef struct {
    const VslKey *const *keys; uint32_t nkeys;                        /* who may have sealed it. At least one of them must have, and every one that did must be right */
    const VslKey *const *own; uint32_t nown;                          /* level 2 and 3: what opens it, when that is another key */
    int quick;                                                        /* the proof, the first and the last MiB, and every piece that is read when its tables are opened; not the rest of the data */
    int remember;                                                     /* write it into the list of known seals */
    uint64_t min_number;                                              /* 0, or an older seal is refused */
    uint64_t argon_max_kib;                                           /* 0: 1 GiB */
    const char *file;                                                 /* NULL, or the name it must have been sealed for */
} VslOpen;
/* VU_E_CORRUPT: changed, or there is no seal; VU_E_PERM: sealed, but none of the keys fits. Also compares with the list of known seals. Level 2: who has only the public key can check it too */
int vsl_check(const char *path, const VslOpen *o, VslInfo *out, char *err, size_t errlen);
/* THE FILE, OR THE WHOLE SET (its lookup file), READ THROUGH ITS SEAL. The proof is checked here. *name is then a name that this process can open like a file: a table, a table with changes, a database (vdb_open for reading), an
 * archive (vac_open for reading). Every MiB is compared in memory of its own before anything of it is handed out, and what is hidden or encrypted is decrypted there: nothing of it goes to the
 * disk. A piece that was changed is an error of the call that reads it. o->quick is not used. The name works until vsl_unmount, which also frees it; what is open then stays open, but a database
 * opens its file again and again: unmount after vdb_close */
int vsl_mount(const char *path, const VslOpen *o, char **name, VslInfo *info, char *err, size_t errlen);
void vsl_unmount(char *name);
/* the same for one table; path may be the address of a table in a database file. w5set_close ends it all */
int vsl_open(const char *path, const VslOpen *o, int profile, W5Many **out, VslInfo *info, char *err, size_t errlen);
/* what the file says of itself: nothing of it is proven */
int vsl_info(const char *path, VslInfo *out, char *err, size_t errlen);
/* level 1: takes the seal off, or with out writes a copy without it. Level 3: writes the content into out. The proof is checked first; force: not at level 1, for anybody can cut a seal off.
 * replace: out may exist */
int vsl_unseal(const char *path, const char *out, const VslOpen *o, int force, int replace, VslInfo *was, char *err, size_t errlen);

/* ================================================================ 4. changing a sealed file with the key */

typedef struct VslChange VslChange;
/* Checks every byte, then takes the seal off where the file stands, with a journal <file>.undo beside it that has the old bytes of everything that is written over: no copy of the file. Everything
 * is then done to vsl_change_path, which is the file itself. After a crash the next one who wants to change or check it gets the old state back, with its seal; so it is with a set and all of its
 * files. o: passwords or private keys, of which one fits; to: again who can open it, for level 2 with receivers; note, file: NULL: as before; level and out: 0. One change at a time in a process;
 * others who want to change or check the file are told VU_E_BUSY. Other processes that read it meanwhile, or after a crash, get the old state out of the journal, also without the key; so do
 * the other threads of this process, and they cannot write to it (EBUSY). Only the thread that called this one, and those that work for it, see the file as it is: vsl_change_end belongs into that
 * same thread. Versions of Vcol that know no journal find 64 bytes at the end of a half-changed file that they cannot read, and refuse it. For the new seal only the pieces of 1 MiB are read again that were written to */
int vsl_change_begin(const char *path, const VslSeal *o, VslChange **c, char *err, size_t errlen);
/* keep: the file gets a seal with the next number, unless nothing was written to it (then it is as it was, and *o->now has sealed 0). Else, and after an error, it is as it was, with its old seal. No
 * table of it may be open here. c is gone */
int vsl_change_end(VslChange *c, int keep, char *err, size_t errlen);

int vsl_forget(const char *path, char *err, size_t errlen);           /* out of the list of known seals. VU_E_NOTFOUND: it was not in it */

#ifdef __cplusplus
}
#endif
#endif
