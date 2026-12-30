/* vfile.h: two things that stand between the library and its files. vcol.c includes vfile.c before every module that opens a file, so none of them knows of it.
 *
 * 1. FILES THAT ARE NOT ON THE DISK AS THEY ARE READ. vfi_mount gives a name for bytes that a function hands out: the content of a sealed or encrypted file, compared and decrypted on the way
 *    (utils/seal/seal.c). Whoever opens that name (a table, a container, a database, an archive) reads through that function and needs no code for it. The name cannot be guessed, and it holds
 *    only inside this process. Nothing can be written there, and there is no file beside it: no WAL and no mark that somebody else may have put next to a sealed file counts.
 *
 * 2. CHANGES THAT CAN BE TAKEN BACK. Between vun_begin and vun_commit the old bytes of the named files are written to <file>.undo, on the disk, before anything goes over them. vun_rollback, or
 *    after a crash vun_mend, puts them back. It costs the room of what is overwritten, not of a copy: what is appended costs nothing.
 *
 * 3. THE STATE BEFORE SUCH A CHANGE, for every other program. Who opens a file for reading only while its journal is there gets the file as it was before the change began, put together from the file
 *    and the journal while it is read: a change is seen when it is finished, and not before, also when the program that made it died and nobody has taken it back yet. The same holds for the other
 *    threads of the program that makes the change: only the one that called vun_begin and those that work for it (w5_map, tasks that it starts) see the file as it is, and only they may write to it
 *    (EBUSY for all others). So a change ends in the thread in which it began. Versions of Vcol that know no journals refuse the file as long as the change is open: its last bytes are no end.
 *
 * 4. FILES THAT ARE ENCRYPTED WHERE THEY STAND (protected). After vfi_guard(path, key) this process reads and writes the database file `path`, and everything whose name begins with its name and a dot
 *    (WAL, log, comments, temporary files) or that holds its programs (.qvcol), through AES-256-XTS in pieces of 512 bytes. In front of each file stand 512 bytes that say so ("VCOLPROT") and hold
 *    a random number from which, with the key, the keys of this file are made; sizes and places are given without them. Behind them stand as many bytes as before in the same order, so that locks, appending and the order of writes stay as they are. It is what encryption of a whole disk does, for single files, and it promises the same: who reads the disk learns nothing
 *    but sizes and which places changed. It does not find changes by somebody else; for that there are seals. A file without this head is read as it is, also when its name is guarded. Other programs, also of the same account, see no Vcol file.
 *    The last bytes of a file, when it does not end at a multiple of 16, are covered by a key stream of their place. Two processes with the key may use such a file at once, but one that reads just those
 *    last bytes while another one appends can get wrong ones; the checksums of Vcol find that, and the read fails.
 *
 * 5. FILES THAT LIE IN Config.vcol (utils/config/config.h): whoever opens, asks for, renames or removes "sales.qvcol" gets the one in there, and what is new goes there. It has no other name for that.
 *
 * Internal, not installed. */
#ifndef VCOL_VFILE_H
#define VCOL_VFILE_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif

#define VFI_MARK '\x1e'                                                /* in such a name: the real one, this, 32 hex digits */
typedef struct VfiIo {
    int64_t (*pread)(void *ctx, void *out, size_t n, uint64_t off);   /* as many bytes as it likes, 0: the end, -1: with a reason in vfi_why. Several threads call it at once */
    void (*close)(void *ctx);
    void *ctx;
    uint64_t size;
    int (*member)(void *ctx, const char *path, char **name);         /* NULL, or: this one names other files. 1: *name (free it) is what to open in place of path; 0: path itself */
    const V9Stat *st;                                                  /* NULL, or: it stands on no disk of this machine, and these are its times and its number; path is only a text then */
    /* NULL, or: a file that lies in another one of this disk (utils/config) and can grow there. pwrite as pread; the others 0, or -1 with errno */
    int64_t (*pwrite)(void *ctx, const void *buf, size_t n, uint64_t off);
    int (*cut)(void *ctx, uint64_t size);
    int (*sync)(void *ctx);
    int (*stat)(void *ctx, V9Stat *st);                               /* it says how long the file is now, in place of size and st */
    void *(*map)(void *ctx, uint64_t off, size_t len);
    /* NULL, or: it is a folder (utils/package). Behind the name of vfi_mount and a / stand its files: rel, with / between folders. 1: *io and *st are of that file, 0: there is none */
    int (*inside)(void *ctx, const char *rel, struct VfiIo *io, V9Stat *st);
} VfiIo;
int vfi_mount(const char *path, const VfiIo *io, char **name);          /* path: the file it stands for, whose times and number it shows. 0, or -1 with errno; then io->close was not called. free(*name) */
void vfi_unmount(const char *name);                                    /* files that are open under it stay readable until they are closed */
int vfi_member(const char *set, const char *path, char **name);        /* asks the one that is mounted as set. 0 also when set is an ordinary name */
int vfi_is(const char *path);                                          /* 1: such a name, or one made from it */
void vfi_clean(char *text);                                            /* a message: the real name in place of such names */
int vfi_stat(const char *path, V9Stat *st);                            /* v9_stat for both kinds. The modules of vcol.c say v9_stat */
const char *vfi_why(void);                                             /* why the last read of this thread failed, "": as errno says */
void vfi_why_set(const char *text);

#define VFI_KEY 96                                                    /* two keys of XTS and one for the last bytes, all of them random */
int vfi_guard(const char *path, const uint8_t key[VFI_KEY]);           /* from now on, until the process ends. 0, or -1 with errno */
void vfi_guard_off(const char *path);                                  /* it is an ordinary file (again) */
int vfi_guarded(const char *path);                                     /* 1: this name is read and written that way */
int vfi_protected(const char *path, const uint8_t *key);               /* 1: encrypted with this key (NULL: with any); 0: an ordinary Vcol file; 2: neither, or another key; -1: errno */
/* `to`, which must not exist, becomes path encrypted (on) or decrypted, and is on the disk. 0, or -1 with errno */
int vfi_recode(const char *path, const char *to, const uint8_t key[VFI_KEY], int on);

typedef struct VunChange VunChange;
/* master: the file by whose name the change is found again. One change at a time in a process. VU_E_BUSY: another program is changing it so. What a dead one left is taken back first */
int vun_begin(const char *master, VunChange **u, char *err, size_t errlen);
/* from here on this file is protected; it need not exist: then it is removed when the change is taken back. own 0: something that lies beside a file, like its WAL */
int vun_file(VunChange *u, const char *path, int own, char *err, size_t errlen);
/* who reads a piece of this file, or writes to it, has it compared first: check says 0, or -1 with a reason in vfi_why, for the bytes at off .. off + n as they stand at fd. Several threads call it.
 * It reads with vfi_plain_pread and remembers what it has compared; ctx has to be there until the change ends. The file is not mapped while it is watched */
int vun_watch(VunChange *u, const char *path, int (*check)(void *ctx, int fd, uint64_t off, uint64_t n), void *ctx);
int64_t vfi_plain_pread(int fd, void *buf, size_t n, uint64_t off);
/* 1: *name (vfi_unmount, free) opens this file as it was before the change of this thread. 0: it is in none, or another file has its name by now */
int vun_before(const char *path, char **name);
/* u: NULL: the change of this thread. dirty[k] becomes 1 for each of n pieces of `piece` bytes of the old file in which something was written over. -> 1: another file has the name now, so nothing is as it was */
int vun_dirty(VunChange *u, const char *path, uint64_t piece, uint8_t *dirty, uint64_t n);
uint64_t vun_touched(const VunChange *u);                             /* grows with every change of a protected file with own */
void vun_secret(void);                                                /* what the change of this thread takes out of its files is not to be found on the disk afterwards: files that another one replaces are written over with
                                                                       * zeros at its end, when nobody else has them open. The journal itself is always unreadable then: its key is gone */
int vun_commit(VunChange *u, char *err, size_t errlen);                  /* everything stays. u is gone */
int vun_rollback(VunChange *u, char *err, size_t errlen);                /* nothing stays. No file of it may be mapped. u is gone */
int vun_has(const char *path);                                        /* 1: and this file is protected by it */
int vun_open(void);                                                   /* 1: this process has such a change open */
/* what a program that died, or a crash, left at this file is taken back. 1: that was done, 0: nothing was there, or it is the change of this process; VU_E_BUSY: a living program is at it */
int vun_mend(const char *path, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
