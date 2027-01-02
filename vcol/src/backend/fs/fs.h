/* fs.h: a file system inside a database file: folders and files as unstructured trees (SPEC 19.16), their bytes in blobs, rights for users, groups and roles.
 * The code is a part of vcol.c, after utils/archive/archive.c, logging/ and workers/, in this order: permissions/permissions.c, kernels.c, store.c, files.c, branch.c, content.c, side.c, people.c, fs.c, jobs.c,
 *   mount/mount.c, mount/fuse.c, mount/nfs.c, mount/projfs.c. Mounting has a header of its own: mount/mount.h.
 *
 * HOW IT LIES IN THE FILE. A folder tree is cut into branches: one row of the table "tree" is one tree value with at most VFS_NODES_MOST nodes, all below one folder. A folder whose entries
 *   have a branch of their own names its row; a folder with more entries than one branch holds has an index: a branch of nodes of the kind VFS_BRANCH, each with the first name of a range.
 *   Nowhere stands a path, only the ids of the folders above a branch, so a rename changes one node.
 * BYTES. A file is a list of pieces (blob, offset, length; or zeros), in rows of the table "contents", with rows above rows for large files. A blob is never changed. Same files share blobs, and
 *   similar ones the stretches that are the same in both. The blobs lie in this file, or, from a size on that the owner sets, in data files beside it: NAME.data/1.vcol, 2.vcol ..
 *   A file of up to VFS_SMALL_MOST bytes stands in the tree itself: no blob, no pieces. It gets them with its first version or its second name.
 * SAFETY. Whatever is read is checked here and, by itself, by the Rust crate _safe/fs (check.h); so is whatever is about to be written. A right counts only when both agree on it.
 * WHEN A CALL RETURNS VU_OK, its change is on the disk (unless the file was opened with VDB_NORMAL). Readers keep the state they began with; writers take turns.
 *   Writers of one process that wait at the same time share one flush. Meanwhile others can see a change that a power cut may still take away; who made it has not been told that it is done.
 * THREADS. One Vfs is used by one thread at a time: calls wait for each other. Open the file once more for reading in parallel.
 * RIGHTS hold for whoever comes through these functions. Against somebody who has the file itself only encryption helps.
 * TENANTS see only their own folder, as "/". Bytes are never shared between two of them: one could find out what the other has.
 * ACCESS LOG. Refusals and changes of rights always go into the audit trail of the process, if one runs. vfs_log says what else does.
 * NOT YET: two entries changing places in one step. */
#ifndef VCOL_FS_H
#define VCOL_FS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ---- limits. _safe/fs/src/limits.rs has the same numbers: change both together */
#define VFS_LAYOUT 1u                                                 /* version of the tables */
#define VFS_NAME_MOST 1024u                                           /* bytes of a name */
#define VFS_TARGET_MOST 32767u                                        /* bytes of the target of a link, and of a path */
#define VFS_SMALL_MOST 256u                                           /* bytes of a file that stands in the tree itself, */
#define VFS_SMALL_ALL (64u << 10)                                     /* and of all of them in one branch, more or less: each change of a branch writes them again. Both to be measured */
#define VFS_DEEP_MOST 1024u                                           /* folders above an entry */
#define VFS_NODES_MOST 1024u                                          /* nodes of a branch; pieces of a row */
#define VFS_LEVELS_MOST 6u                                            /* rows above rows of one file */
#define VFS_BLOB_MOST (16u << 20)                                     /* bytes of a blob, unpacked */
#define VFS_FRAME (128u << 10)                                        /* a blob is packed in frames of this size, each by itself */
#define VFS_SIZE_MOST (1ull << 60)                                    /* bytes of a file */
#define VFS_ID_MOST (1ull << 62)
#define VFS_ATTR_NAME_MOST 255u                                       /* bytes of the name of an extended attribute, */
#define VFS_ATTR_MOST (64u << 10)                                     /* of its value, */
#define VFS_ATTRS_MOST (1u << 20)                                     /* and of all at one entry together */
#define VFS_VERSIONS_MOST 1000u                                       /* older versions of a file */
#define VFS_NAMES_MOST 65000u                                         /* names of one file */
#define VFS_GROUPS_DEEP 16u                                           /* a group in a group in a group .. */

/* ---- kinds of nodes */
enum { VFS_FOLDER = 1, VFS_FILE = 2, VFS_LINK = 3, VFS_BRANCH = 4 /* never seen outside */ };

/* ---- rights. Bits 0 to 7 stand in the same place in masks of 8 bits; there bit 6 is ADMIN, all four rights over the rights */
enum {
    VFS_READ = 0x0001, VFS_WRITE = 0x0002, VFS_APPEND = 0x0004, VFS_DELETE = 0x0008, VFS_EXECUTE = 0x0010 /* of a folder: enter it */, VFS_EXPORT = 0x0020, VFS_WRITE_ACL = 0x0040,
    VFS_AUDIT = 0x0080, VFS_READ_META = 0x0100, VFS_WRITE_META = 0x0200, VFS_LOCK = 0x0400, VFS_RENAME = 0x0800, VFS_DISCOVER = 0x1000, VFS_DELEGATE = 0x2000, VFS_READ_ACL = 0x4000,
    VFS_OWN = 0x8000, VFS_ALL = 0xFFFF
};
/* how the rights of owner, group and others are kept: Linux: the 16 bits of st_mode; three masks of 8 bits (owner << 16, group << 8, others); three of 16 (owner << 32, group << 16, others) */
enum { VFS_LINUX = 0, VFS_MASK8 = 1, VFS_MASK16 = 2 };
enum { VFS_OWNER = 0, VFS_GROUP = 1, VFS_OTHERS = 2 };                /* one of them counts, never several */

uint16_t vfs_mask_widen(uint8_t m);                                   /* 8 -> 16 bits */
uint8_t vfs_mask_narrow(uint16_t m);                                  /* 16 -> 8 bits: a group only when all of its rights are there. Never more than before */
int vfs_perm_ok(int mode, uint64_t perm, int kind);                   /* 1: these bits can stand at an entry of this kind */
/* another mode for the same entry. lost (may be NULL): for each class the rights that the new mode cannot say. -> VU_OK, VU_E_ARG */
int vfs_perm_convert(int from, uint64_t perm, int to, int kind, uint64_t *out, uint16_t lost[3]);
/* what one class has. For VFS_LINUX the owner also has what Linux always leaves them: seeing and changing the rights and the time */
uint16_t vfs_perm_class(int mode, uint64_t perm, int kind, int who);

/* ---- who. Ids of "principals" */
#define VFS_ADMIN 1ull                                                /* may always change policies, users and groups, and nothing more by that */
#define VFS_EVERYBODY 2ull                                            /* everybody belongs to it */
enum { VFS_USER = 1, VFS_USERS = 2 /* a group */, VFS_ROLE = 3, VFS_ALLUSERS = 4 /* only VFS_EVERYBODY */ };
enum { VFS_GRANT = 1, VFS_LIMIT = 2, VFS_DENY = 3 };
enum { VFS_THIS = 1, VFS_BELOW = 2, VFS_BOTH = 3 };                   /* where a rule holds */
#define VFS_EVER_FROM INT64_MIN
#define VFS_EVER_TO INT64_MAX
typedef struct { uint64_t id, tenant, signin; int kind, suspended; const char *name; } VfsPrincipal;      /* signin: the number in the users file of Vcol, 0: none */
typedef struct { uint64_t member, of; int64_t from, to; } VfsMember;  /* times in ms since 1970, from <= now < to */
typedef struct { uint64_t id, principal, by; int64_t from, to; int effect, reach; uint16_t mask; } VfsRule;

/* ---- opening */
typedef struct Vfs Vfs;
typedef struct {
    int read_only, durability;                                        /* as in VdbOpt */
    uint32_t wait_ms, idle_ms;                                        /* the same */
    int level;                                                        /* of zstd, 0: 3 */
    uint64_t user;                                                    /* who asks, 0: VFS_ADMIN */
} VfsOpt;
/* a new file; an existing one is not touched (VU_E_EXISTS). mode, perm: of the top folder, perm 0: 0755 in that mode */
int vfs_make(const char *file, int mode, uint64_t perm, char *err, size_t errlen);
int vfs_open(const char *file, const VfsOpt *o, Vfs **out, char *err, size_t errlen);
int vfs_close(Vfs *v, char *err, size_t errlen);
/* who asks from now on. Whoever calls this must have checked who it is: the library does not ask for a password here */
int vfs_as(Vfs *v, uint64_t user, char *err, size_t errlen);

/* ---- entries. A path begins with '/', has no empty names, no '.' and no '..'. "/" is the top folder */
typedef struct {
    int kind, mode;
    uint64_t id, size, perm, owner, group, policy;
    int64_t mtime;                                                    /* ns since 1970 */
    uint64_t names;                                                   /* how many names the file has; 1 for all else. They all have the same id */
    int attributes, versions;                                         /* 1: it has some */
    int own_grants;                                                   /* rules above that GRANT do not count from here on */
    uint16_t right;                                                   /* what the one who asks may do here */
    const char *name; uint32_t name_len;                              /* until the next call. A name is bytes: is it no UTF-8, unicode is 0 */
    int unicode;
    const uint8_t *target; uint32_t target_len;                       /* of a link */
} VfsEntry;
int vfs_stat(Vfs *v, const char *path, VfsEntry *out, char *err, size_t errlen);
/* the entries of a folder in the order of their names, those behind `after` (NULL: all). each: not 0 ends it. It must not call functions of v */
int vfs_list(Vfs *v, const char *path, const char *after, int (*each)(void *who, const VfsEntry *e), void *who, char *err, size_t errlen);
/* mode < 0: that of the folder it goes into; perm 0: 0755 for folders, 0644 for files */
int vfs_folder(Vfs *v, const char *path, int mode, uint64_t perm, char *err, size_t errlen);
int vfs_link(Vfs *v, const char *path, const uint8_t *target, uint64_t len, char *err, size_t errlen);      /* a symbolic one. Nothing here follows it */
/* another name for a file (a hard link): both are the same file, with one size, one owner and one set of rights. Whoever does it owns the file, or may read and write it */
int vfs_name(Vfs *v, const char *path, const char *as, char *err, size_t errlen);
int vfs_remove(Vfs *v, const char *path, char *err, size_t errlen);   /* a file, a link, an empty folder. The bytes of a file, its attributes and versions go with its last name */
/* another name or another folder. A folder cannot go into itself. An entry that is there already: an error, or, with over, it goes in the same step (a folder only when it is empty, and only for a folder) */
int vfs_move(Vfs *v, const char *from, const char *to, int over, char *err, size_t errlen);
int vfs_time(Vfs *v, const char *path, int64_t mtime, char *err, size_t errlen);

/* ---- bytes */
int vfs_put(Vfs *v, const char *path, const uint8_t *p, uint64_t n, char *err, size_t errlen);      /* a whole file, new or in the place of the old bytes */
/* many entries, one after the other, as if each had been a call of its own, but in few steps: up to VFS_MANY entries or 16 MiB become one commit, and small files stand side by side in one blob. After a crash
 * the first ones are there, each whole. *done (may be NULL): so many are in; the next one is that which failed, if it was not the disk */
#define VFS_MANY 1000u
typedef struct {
    int kind;                                                         /* VFS_FOLDER: one that is there is fine; VFS_FILE: as vfs_put; VFS_LINK: p is its target; 0: only the letters of an entry */
    const char *path; const uint8_t *p; uint64_t n;
    int letters;                                                      /* the nine letters rwx of Linux for a new entry, 0 to 0777; -1: the usual ones. An entry with masks keeps those */
    int64_t mtime;                                                    /* ns since 1970, 0: now. A folder that is there gets it too */
} VfsItem;
int vfs_many(Vfs *v, const VfsItem *item, uint32_t n, uint32_t *done, char *err, size_t errlen);
int vfs_write(Vfs *v, const char *path, uint64_t at, const uint8_t *p, uint64_t n, char *err, size_t errlen);      /* the file must be there. Behind its end: zeros in between */
/* several places in one step: rising, none on another. All of it or nothing */
typedef struct { uint64_t at; const uint8_t *p; uint64_t n; } VfsPart;
int vfs_writes(Vfs *v, const char *path, const VfsPart *part, uint32_t n, char *err, size_t errlen);
int vfs_cut(Vfs *v, const char *path, uint64_t size, char *err, size_t errlen);      /* shorter, or longer with zeros */
int vfs_read(Vfs *v, const char *path, uint64_t at, uint8_t *out, uint64_t n, uint64_t *got, char *err, size_t errlen);      /* got < n: the file ends there */

/* ---- extended attributes: a name and any bytes, at every kind of entry. READ_META to see them, WRITE_META to change them */
int vfs_attr_set(Vfs *v, const char *path, const char *name, const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vfs_attr_get(Vfs *v, const char *path, const char *name, uint8_t *out, uint64_t cap, uint64_t *n, char *err, size_t errlen);      /* *n: its length. cap smaller: nothing is written, VU_OK */
int vfs_attr_remove(Vfs *v, const char *path, const char *name, char *err, size_t errlen);
int vfs_attr_list(Vfs *v, const char *path, int (*each)(void *who, const char *name, const uint8_t *p, uint64_t n), void *who, char *err, size_t errlen);      /* by name; not 0 ends it */

/* ---- older versions of a file: what it was before a change. They share all bytes that are the same, and hold for all names of the file */
typedef struct { uint64_t no, size, by; int64_t mtime, saved; } VfsVersion;      /* no: 1, 2 .. for each file. mtime: of the file then, ns. saved: when and by whom it was replaced, ms */
/* how many are kept of each file, 0: none (as it begins). A change makes a version only when the newest one is older than gap_ms or was made by somebody else: so a program that writes in many small
 * steps makes one. Fewer than before: the oldest ones of a file go with its next change. Only VFS_ADMIN */
int vfs_versions_keep(Vfs *v, uint32_t most, uint64_t gap_ms, char *err, size_t errlen);
int vfs_version_save(Vfs *v, const char *path, uint64_t *no, char *err, size_t errlen);      /* now, whatever is set. *no 0: the file is empty, and an empty one is not kept */
int vfs_versions(Vfs *v, const char *path, int (*each)(void *who, const VfsVersion *x), void *who, char *err, size_t errlen);      /* the oldest first; READ_META */
int vfs_version_read(Vfs *v, const char *path, uint64_t no, uint64_t at, uint8_t *out, uint64_t n, uint64_t *got, char *err, size_t errlen);      /* READ, as the file has it now */
int vfs_version_restore(Vfs *v, const char *path, uint64_t no, char *err, size_t errlen);      /* the file becomes it; what the file was is kept as a version. WRITE */
int vfs_version_drop(Vfs *v, const char *path, uint64_t no, char *err, size_t errlen);      /* 0: all of them. DELETE */

/* ---- rights at an entry */
int vfs_perm(Vfs *v, const char *path, int mode, uint64_t perm, char *err, size_t errlen);
int vfs_owner(Vfs *v, const char *path, uint64_t owner, uint64_t group, char *err, size_t errlen);
int vfs_policy(Vfs *v, const char *path, uint64_t policy, int own_grants, char *err, size_t errlen);      /* 0: none */
int vfs_rule_add(Vfs *v, const char *path, const VfsRule *r, uint64_t *id, char *err, size_t errlen);      /* to the policy that hangs there; if there is none, a new one. r->id, r->by: not looked at */
int vfs_rule_remove(Vfs *v, const char *path, uint64_t id, char *err, size_t errlen);
int vfs_rules(Vfs *v, const char *path, int (*each)(void *who, const VfsRule *r), void *who, char *err, size_t errlen);      /* of the policy that hangs there; READ_ACL */
/* why somebody (0: who asks) may do what they may do there. For oneself READ_ACL is needed, for others VFS_ADMIN */
typedef struct { uint16_t right, cls, grant, limit, deny; int who; } VfsWhy;      /* cls: of the class `who`. right = (cls | grant) & limit & ~deny */
int vfs_why(Vfs *v, const char *path, uint64_t user, VfsWhy *out, char *err, size_t errlen);

/* ---- users, groups, roles: only VFS_ADMIN */
int vfs_principal_add(Vfs *v, const VfsPrincipal *p, uint64_t *id, char *err, size_t errlen);
int vfs_principal_suspend(Vfs *v, uint64_t id, int suspended, char *err, size_t errlen);
int vfs_member_add(Vfs *v, const VfsMember *m, char *err, size_t errlen);
int vfs_member_remove(Vfs *v, uint64_t member, uint64_t of, char *err, size_t errlen);
int vfs_principals(Vfs *v, int (*each)(void *who, const VfsPrincipal *p), void *who, char *err, size_t errlen);      /* not 0 ends it. It must not call functions of v */
int vfs_members(Vfs *v, int (*each)(void *who, const VfsMember *m), void *who, char *err, size_t errlen);

/* ---- tenants: only VFS_ADMIN. Each has a folder in "/" with its name, and users, groups and policies of its own. Whoever belongs to it sees that folder as "/" and nothing outside of it */
typedef struct { uint64_t id; const char *name; int suspended; uint64_t bytes_most, entries_most, bytes, entries; } VfsTenant;      /* .._most 0: no limit. bytes: of all its files and their versions, before packing */
int vfs_tenant_add(Vfs *v, const VfsTenant *t, uint64_t *id, char *err, size_t errlen);      /* name, bytes_most, entries_most */
int vfs_tenant_limits(Vfs *v, uint64_t id, uint64_t bytes_most, uint64_t entries_most, char *err, size_t errlen);      /* below what it has: nothing goes, and nothing more comes in */
int vfs_tenant_suspend(Vfs *v, uint64_t id, int suspended, char *err, size_t errlen);      /* its users have no rights at all until it is taken back */
int vfs_tenant_remove(Vfs *v, uint64_t id, char *err, size_t errlen);      /* one whose folder is empty and that has no users, groups or policies */
int vfs_tenants(Vfs *v, int (*each)(void *who, const VfsTenant *t), void *who, char *err, size_t errlen);

/* ---- the whole file: only VFS_ADMIN */
/* what of the allowed access goes into the audit trail: some of these together, 0: nothing (as it begins). It holds for everybody who opens the file with this library, not for a program that reads the
 * tables by itself. The same user doing the same with the same entry again within a minute is written down once */
enum { VFS_LOG_READ = 1 /* bytes */, VFS_LOG_CHANGE = 2, VFS_LOG_LOOK = 4 /* names, sizes, attributes */, VFS_LOG_MUST = 8 /* without a trail that runs these calls are refused */ };
int vfs_log(Vfs *v, int what, char *err, size_t errlen);
int vfs_logged(Vfs *v, int *what, char *err, size_t errlen);
/* data files: when the blobs of this file, or of the newest data file, have more than file_most packed bytes, the next ones go into a new one. 0: no new ones. Blobs stay where they are until
 * vfs_join or vfs_clean moves them. All data files belong to the file: copy and move them together */
int vfs_data_files(Vfs *v, uint64_t file_most, char *err, size_t errlen);
typedef struct {
    uint64_t folders, files, links, branches, rows, bytes, blobs, blobs_unused, packed;
    uint64_t names, versions, data_files;                             /* names beyond the first one of a file */
    uint64_t joined, moved, alike, shared;                            /* vfs_join: blobs that are no longer named, bytes that moved. vfs_alike: files that share more now, and how many bytes */
} VfsReport;
int vfs_check(Vfs *v, int bytes, VfsReport *out, char *err, size_t errlen);      /* every rule of the layout. bytes 1: every blob is unpacked, too */
int vfs_clean(Vfs *v, VfsReport *out, char *err, size_t errlen);      /* blobs that no file names any more leave the file. From a data file they go one vfs_clean later, because others may still be reading them */
/* short blobs, and those of which files use less than half, become full ones: nothing in a file changes. In steps, a writer waits for one of them at most. stop (NULL: none): not 0 ends it between two */
int vfs_join(Vfs *v, const volatile int *stop, VfsReport *out, char *err, size_t errlen);
/* files of one tenant with the same extension are compared, those that have most in common with each other, and stretches that are the same (at least 4 KiB) are kept once. Only those of up to
 * 16 MiB, and groups in which something is new. In steps, as vfs_join. The room comes back with vfs_join and vfs_clean */
int vfs_alike(Vfs *v, const volatile int *stop, VfsReport *out, char *err, size_t errlen);

/* ---- all of that by itself, as a task of workers/ that comes after all others, with a handle of its own */
typedef struct {
    uint32_t every_s;                                                 /* 0: once */
    int alike, join, clean, check;                                    /* what is done, in this order. All 0: the first three */
} VfsCare;
typedef struct VfsCaring VfsCaring;
int vfs_care_start(const char *file, const VfsCare *c, VfsCaring **out, char *err, size_t errlen);
int vfs_care_state(VfsCaring *c, VfsReport *last, uint64_t *rounds, char *err, size_t errlen);      /* -> how the last round ended, VU_OK: well */
int vfs_care_stop(VfsCaring *c, char *err, size_t errlen);            /* ends it between two steps, waits for that, and frees c */
/* for the tests: the wide loops against the plain ones -> 1: the same, 0: this processor has none, or an error */
int vfs_kernels_check(uint64_t seed, uint32_t rounds, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
