/* check.h: the second look, in Rust (_safe/fs). C hands over a flat copy of what it has read or is about to write, and Rust finds out by itself whether every rule holds. It takes nothing for
 * granted that C has checked. The structs, numbers and functions stand by hand in _safe/fs/src/ffi.rs, the copies in _safe/fs/src/image.rs: change both together.
 *
 * The copies, all numbers with the lowest byte first, nothing between them and nothing behind them:
 *   branch  "VFSB", u32 1, u64 id, u64 next free id, u32 form (0: the entries of a folder, 1: a range of them), u32 folders above, u32 nodes, u32 bytes, u32 low_len, u32 high_len,
 *           the ids of the folders (u64 each), the nodes (104 bytes each), the bytes (names and targets), low, high (the names between which a range lies: low <= name < high; 0 long: open)
 *           The mark 4 of a node: the file has several names; link is the id of its shared row, and all else but kind, name and ext is 0
 *     node  u32 kind, i32 parent, u32 name (place in the bytes), u32 name_len, u32 target, u32 target_len, u32 mode, u32 marks, u64 key, ext, link, size, i64 mtime, u64 perm, owner, group, policy
 *   pieces  "VFSP", u32 1, u64 file, u64 row, u32 level, u32 pieces, u64 length, u64 next free id, u64 next free blob, the pieces (32 bytes each)
 *     piece u32 kind (1 bytes, 2 zeros, 3 a row), u32 raw (length of the blob), u64 where (blob or row), u64 offset, u64 length
 *   rights  "VFSR", u32 1, u32 principals, members, policies, rules, tenants, then these:
 *     tenant    u64 id, u64 home, u32 suspended, u32 0
 *     principal u64 id, u64 tenant, u32 kind, u32 suspended      member u64 member, u64 of, i64 from, i64 to
 *     policy    u64 id, u64 tenant, u32 enabled, u32 0           rule   u64 id, policy, principal, by, i64 from, to, u32 effect, mask, reach, 0
 *   shared  "VFSH", u32 1, u64 next free id, u64 id, names, tenant, u32 mode, u32 marks, u64 link, size, i64 mtime, u64 perm, owner, group, policy
 *   attributes "VFSA", u32 1, u64 id, u64 next free id, then the list as it is stored: u32 how many, and for each u32 name_len, u32 value_len, name, value; the names rise
 *   versions   "VFSV", u32 1, u64 id, u64 next free id, then the list as it is stored: u32 how many, and for each u64 no, file (0: none), size, i64 mtime, u64 by, i64 saved; the numbers rise */
#ifndef VCOL_FS_CHECK_H
#define VCOL_FS_CHECK_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 0: every rule holds. -1: refused, err says why */
int vcol_safe_fs_branch(const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vcol_safe_fs_pieces(const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vcol_safe_fs_shared(const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vcol_safe_fs_attributes(const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vcol_safe_fs_versions(const uint8_t *p, uint64_t n, char *err, size_t errlen);

/* users, groups and rules, checked once and then asked many times. One handle is used by one thread at a time */
typedef struct VcolSafeFsRights VcolSafeFsRights;
VcolSafeFsRights *vcol_safe_fs_rights_open(const uint8_t *p, uint64_t n, char *err, size_t errlen);      /* NULL: refused */
void vcol_safe_fs_rights_close(VcolSafeFsRights *r);
typedef struct { uint64_t policy; uint32_t own_grants, here; } VcolSafeFsStep;      /* one for each folder from the top on, then the entry itself (here 1). Those with neither may be left out */
typedef struct {
    uint64_t user; int64_t now;                                       /* ms since 1970 */
    uint64_t perm, owner, group, tenant; uint32_t mode, kind;         /* of the entry */
    const VcolSafeFsStep *step; uint64_t nstep;
} VcolSafeFsAsk;
typedef struct { uint32_t right, cls, grant, limit, deny, who; } VcolSafeFsAnswer;
int vcol_safe_fs_right(VcolSafeFsRights *r, const VcolSafeFsAsk *a, VcolSafeFsAnswer *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
