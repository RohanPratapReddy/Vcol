/* ucred.h: the users of this computer's Vcol and what they sign in with, in one encrypted file. Internal, not installed.
 *
 * THE FILE is ucred.vcol in the data folder of Vcol (vos_dir, VOS_DATA): ~/.local/share/vcol on Linux, %LOCALAPPDATA%\vcol\data on Windows, ~/Library/Application Support/vcol on macOS, or
 * VCOL_DATA_DIR. Nobody can name another place. It is a table with one row for each user, encrypted as a whole (level 3 of utils/seal): without the key nobody sees names, columns or how many there are.
 *
 * OPENING decrypts it into memory, CLOSING encrypts it again with a new secret and wipes the memory. Decrypted bytes are never written to the disk. Every change of a user is also written at once,
 * encrypted: a right that was taken away must not come back because a program was killed. Only the times of sign-ins and single wrong passwords wait until the file is closed.
 *
 * THE KEY is a password of 12 bytes or more (Argon2id), or a private key NAME.key of vcol keygen --pq. It is not kept anywhere: who loses it loses the file.
 *
 * SEVERAL programs may have it open (vcol app, vcol net serve, vcol users). Every call looks whether another one has written, and reads the new state first; one at a time writes, the next one waits
 * 3 seconds and is told VU_E_BUSY. When the file is gone or has got another key, every call fails: nobody goes on with rights that may not hold any more. An older copy that is put in its place is refused on this computer (the list of known seals).
 *
 * PASSWORDS are kept as Argon2id hashes ("$argon2id$v=19$m=19456,t=2,p=1$..") and never leave this module, nor do the hashes. OAUTH: who the provider says it is (issuer and subject), no tokens.
 *
 * PROTECTED DATABASES are encrypted on the disk (utils/os/vfile.h, 4) with a random key that stands only in this file. So other programs of the same account cannot read them, but who loses this
 * file or its password loses those databases too: keep a copy of both. */
#ifndef VCOL_UCRED_H
#define VCOL_UCRED_H
#include "../seal/seal.h"
#include "../os/vfile.h"

typedef struct VucStore VucStore;
enum { VUC_RIGHTS = 4097 };                                           /* room for permissions, with the 0 at the end */
enum { VUC_ACTIVE = 1, VUC_OFF = 2 };
enum { VUC_OPEN = 0, VUC_CREATE = 1 };                                /* CREATE: only when there is none */

/* key: stays the caller's, until vuc_close. VU_E_NOTFOUND: there is no such file; VU_E_PERM: another key; VU_E_CORRUPT: changed, or an older state */
int vuc_open(VucStore **c, const VslKey *key, int how, char *err, size_t errlen);
/* encrypts what has not been written yet, wipes. c is gone also after an error, which says that the last sign-in times are lost */
int vuc_close(VucStore *c, char *err, size_t errlen);
int vuc_place(char **path, char *err, size_t errlen);                 /* where the file is or would be; free it */
int vuc_rekey(VucStore *c, const VslKey *key, char *err, size_t errlen);      /* another key from now on. Copies of the old file still open with the old one */

/* NULL and -1: stays as it is, or for a new user: nothing, the usual */
typedef struct {
    const char *name;                                                 /* 1 to 200 bytes, no @. Names, addresses and OAuth accounts are there once; A is a in ASCII */
    const char *email;                                                /* "": none */
    const char *oauth_issuer, *oauth_subject;                         /* both or none; "" and "": taken away */
    const char *password;                                             /* 8 bytes or more; "": taken away, then the user needs OAuth */
    const char *net_key;                                              /* the fingerprint of the key with which the user comes over vcol net; "": none */
    const char *permissions;                                          /* "select, insert": select insert update delete create alter drop execute grant, or all, for every file; "": none. With
                                                                         on "/folder/file.vcol", on "/folder/" with a star behind it or on "/folder/file.vcol#DATABASE.TABLE" only there; ; between several.
                                                                         users: may change the users themselves, which is all power there is */
    const char *policies;                                             /* a JSON object, all of it optional, and nothing else is taken:
                                                                         {"max_failed": 5, "lock_minutes": 15, "password_days": 0 (never too old), "expires_ms": 0 (never), "idle_minutes": 30 (0: never; so long without a question, then vcol app signs out),
                                                                          "sign_in": "any" | "password" | "oauth" | "key"} */
    int status, must_change;                                          /* VUC_ACTIVE ..; 1: the password has to be changed at the next sign-in */
} VucSet;
/* idx 0: a new user, whose number comes back in *made. A number is never given twice. All of it or nothing */
int vuc_set(VucStore *c, int64_t idx, const VucSet *s, int64_t *made, char *err, size_t errlen);
int vuc_remove(VucStore *c, int64_t idx, char *err, size_t errlen);
int64_t vuc_find(VucStore *c, const char *name);                      /* a name or an e-mail address -> its number, 0: nobody */

enum { VUC_IN = 0, VUC_IN_CHANGE = 1 };                               /* CHANGE: it is right, but nothing else may be done before vuc_set with another password */
/* VU_E_PERM: no. The message does not say whether there is such a user, or whether the account is locked; it takes as long either way */
int vuc_login(VucStore *c, const char *name, const char *password, int64_t *idx, int *how, char *err, size_t errlen);
/* the caller has checked the ID token of the provider completely (signature, audience, time, nonce): nothing of it is checked here */
int vuc_login_oauth(VucStore *c, const char *issuer, const char *subject, int64_t *idx, char *err, size_t errlen);
/* who user idx is and what holds now. VU_E_PERM: gone, switched off or expired. permissions: as above; for one file: rg_cap_make (db/code/rights.c) */
typedef struct { int64_t idx, idle_ms; char name[201], permissions[VUC_RIGHTS]; int manage, some; } VucNow;      /* manage: may change the users; some: there is any right */
int vuc_now(VucStore *c, int64_t idx, VucNow *o, char *err, size_t errlen);
/* the user with this key. The caller has proven that the other side has it (utils/socks/secure.c) */
int vuc_login_key(VucStore *c, const char *fp, VucNow *o, char *err, size_t errlen);
/* a user changes the own password. A wrong old one counts like a wrong sign-in; the new one has to be another one */
int vuc_change(VucStore *c, int64_t idx, const char *was, const char *password, char *err, size_t errlen);

/* who signs users in by OAuth. issuer "" takes the provider away. client_secret: "" when it gave none */
typedef struct { char name[65], issuer[513], client_id[257], client_secret[513]; } VucProvider;
int vuc_provider_set(VucStore *c, const VucProvider *v, char *err, size_t errlen);
int vuc_provider(VucStore *c, const char *name, uint32_t at, VucProvider *o, char *err, size_t errlen);      /* by name, or with NULL number at, from 0; VU_E_NOTFOUND. Wipe *o */

/* path: as it will be opened. If it is protected, this process reads and writes it decrypted from now on; an ordinary file, or none, is left as it is. make: it is about to be created, protected */
int vuc_guard(VucStore *c, const char *path, int make, char *err, size_t errlen);
/* encrypts a database file and everything beside it where they stand, or (on 0) decrypts them. Nobody may be changing it. The old bytes are given back to the disk, not overwritten */
int vuc_protect(VucStore *c, const char *path, int on, char *err, size_t errlen);

/* [{"idx","name","email","oauth_issuer","oauth_subject","net_key","password": true when there is one,"permissions","policies":{..},"status","must_change","failed","locked_until_ms","created_ms","changed_ms",
 *   "password_ms","login_ms"}]. idx 0: all of them */
int vuc_list(VucStore *c, int64_t idx, WJBuf *out, char *err, size_t errlen);
#endif
