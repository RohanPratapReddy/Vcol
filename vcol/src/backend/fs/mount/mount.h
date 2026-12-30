/* mount.h: a file system of fs.h as a folder or drive of the operating system. mount.c is the same for all systems; fuse.c (Linux), projfs.c (Windows) and nfs.c (macOS) translate.
 * WINDOWS and MACOS differ from what stands here in a few places: see the begin of projfs.c and nfs.c.
 *
 * WHO. A mount asks as one user of the file system, whoever reads it. With allow_other the other users of this computer get in, too, and may then do ALL that this one user may do.
 * EXPORT. A program that reads a file can write its bytes anywhere. So a file can be opened for reading here only by who has READ and EXPORT.
 * WHEN IS IT ON THE DISK? When fsync or close has returned, or after 5 seconds. With sync: after every write. What was written before that is lost in a crash, and the file is as at its last
 *   commit, never a mixture. A crash of the mounting program leaves files that were deleted while they were open, under the name .vcol-open-<number>.
 * MEMORY. At most 8 MiB that wait to be written for each file, 32 MiB for all. */
#ifndef VCOL_FS_MOUNT_H
#define VCOL_FS_MOUNT_H
#include "../fs.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int read_only, sync, allow_other, no_exec;
    uint64_t user;                                                    /* of the file system, 0: VFS_ADMIN */
    uint32_t threads;                                                 /* 0: 4 */
} VmtOpt;

/* ---- for programs. Returns when somebody has unmounted it or *stop is not 0; everything is written then. ready (or NULL) is called once when the folder can be used */
int vfs_mount(const char *file, const char *folder, const VmtOpt *o, const volatile int *stop, void (*ready)(void *who), void *who, char *err, size_t errlen);
int vfs_unmount(const char *folder, char *err, size_t errlen);        /* only one of Vcol. VU_E_BUSY: a program still uses it */
int vfs_mounts(int (*each)(void *who, const char *file, const char *folder, int read_only), void *who, char *err, size_t errlen);

/* ---- the core, for the translators and the tests. A number stands for an entry until it was forgotten as often as it was given out; 1 is the top folder. For many threads */
typedef struct Vmt Vmt;
typedef struct VmtHandle VmtHandle;
enum { VMT_READ = 1, VMT_WRITE = 2, VMT_APPEND = 4 /* behind the end only is enough */, VMT_CUT = 8 };
enum { VMT_E_NOTEMPTY = -100, VMT_E_NOTFOLDER = -101, VMT_E_FOLDER = -102, VMT_E_NOATTR = -103 };      /* beside the VU_E_ codes */
typedef struct { uint64_t no, size, names; int64_t mtime; int kind, mine; uint32_t mode; uint16_t right; } VmtAttr;      /* mode: the letters of Linux without the kind. mine: the one who asks owns it */
typedef struct { char *name; uint64_t no; int kind; } VmtEntry;
int vmt_open(const char *file, const VmtOpt *o, Vmt **out, char *err, size_t errlen);
int vmt_close(Vmt *m, char *err, size_t errlen);                      /* nobody uses it any more. Writes what waits */
int vmt_lookup(Vmt *m, uint64_t in, const char *name, VmtAttr *out, char *err, size_t errlen);      /* gives the number out */
void vmt_forget(Vmt *m, uint64_t no, uint64_t times);
int vmt_up(Vmt *m, uint64_t no, VmtAttr *out, char *err, size_t errlen);      /* the folder above, "/" for itself; gives the number out */
int vmt_may(Vmt *m, uint64_t in, const char *name, uint16_t bit, char *err, size_t errlen);      /* VU_OK: it could be deleted (VFS_DELETE), moved (VFS_RENAME) */
int vmt_attr(Vmt *m, uint64_t no, VmtAttr *out, char *err, size_t errlen);
int vmt_target(Vmt *m, uint64_t no, char **out, char *err, size_t errlen);      /* of a link; free() */
int vmt_make(Vmt *m, uint64_t in, const char *name, int kind, uint32_t mode, const char *target, VmtAttr *out, char *err, size_t errlen);      /* gives the number out */
int vmt_name(Vmt *m, uint64_t no, uint64_t in, const char *name, VmtAttr *out, char *err, size_t errlen);      /* gives it out once more */
int vmt_remove(Vmt *m, uint64_t in, const char *name, int folder, char *err, size_t errlen);
int vmt_rename(Vmt *m, uint64_t in, const char *name, uint64_t to, const char *as, int over, char *err, size_t errlen);
int vmt_mode(Vmt *m, uint64_t no, uint32_t mode, char *err, size_t errlen);      /* VU_E_UNSUPPORTED: this entry has masks, which letters cannot say */
int vmt_time(Vmt *m, uint64_t no, int64_t mtime, char *err, size_t errlen);
int vmt_cut(Vmt *m, uint64_t no, VmtHandle *h, uint64_t size, char *err, size_t errlen);      /* h: opened for writing, or NULL */
int vmt_begin(Vmt *m, uint64_t no, int how, VmtHandle **out, char *err, size_t errlen);      /* opens a file (VMT_READ ..) or a folder (0) */
int vmt_end(Vmt *m, VmtHandle *h, char *err, size_t errlen);
int vmt_read(Vmt *m, VmtHandle *h, uint64_t at, uint8_t *out, uint64_t n, uint64_t *got, char *err, size_t errlen);
int vmt_write(Vmt *m, VmtHandle *h, uint64_t at, const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vmt_store(Vmt *m, uint64_t no, const uint8_t *p, uint64_t n, char *err, size_t errlen);      /* all bytes of a file anew, in one step and on the disk */
int vmt_keep(Vmt *m, uint64_t no, char *err, size_t errlen);           /* what the file is now becomes a version of it */
int vmt_hole(Vmt *m, VmtHandle *h, uint64_t at, uint64_t n, char *err, size_t errlen);
int vmt_sync(Vmt *m, VmtHandle *h, char *err, size_t errlen);         /* on the disk when it returns. Also says once what went wrong with earlier writes */
int vmt_entry(Vmt *m, VmtHandle *h, uint64_t k, VmtEntry *out, char *err, size_t errlen);      /* entry k of an open folder -> 1, 0: there are no more. out->name: free() */
int vmt_attr_get(Vmt *m, uint64_t no, const char *name, uint8_t *out, uint64_t cap, uint64_t *n, char *err, size_t errlen);
int vmt_attr_set(Vmt *m, uint64_t no, const char *name, const uint8_t *p, uint64_t n, int must, char *err, size_t errlen);      /* p NULL: it goes. must 1: only a new one, 2: only one that is there */
int vmt_attr_list(Vmt *m, uint64_t no, int (*each)(void *who, const char *name, const uint8_t *p, uint64_t n), void *who, char *err, size_t errlen);
void vmt_tick(Vmt *m, uint64_t older_ms);                             /* writes what has waited so long, all in one flush */
void vmt_autosave(Vmt *m);                                            /* to be called about twice in a second: writes what is due by the times of this file (utils/autosave), which may change meanwhile */
int vmt_times(Vmt *m, uint64_t *after, uint64_t *every);              /* those times in ms, UINT64_MAX: never. 0: none of them. Only on the thread that calls vmt_autosave */

/* ---- nfs.c: the core as an NFS server (version 3) for this computer, which macOS mounts. It is there on Linux as well, so that it can be tested. seen: the path that is mounted, with a secret in it */
typedef struct Vmn Vmn;
int vmn_open(Vmt *m, const char *file, const VmtOpt *o, Vmn **out, uint16_t *port, char seen[1024], char *err, size_t errlen);
void vmn_mounted(Vmn *s);                                             /* from now on nobody gets in any more who is not in */
void vmn_close(Vmn *s);                                               /* before vmt_close */
#ifdef __cplusplus
}
#endif
#endif
