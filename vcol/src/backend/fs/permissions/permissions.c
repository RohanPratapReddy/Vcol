/* permissions.c: masks of rights and the three ways to keep them (fs.h). Only sums with bits: no file, no memory, no state. Part of vcol.c.
 * No conversion ever gives a right that was not there: from narrow to wide the rights of a group are added that belong to it, from wide to narrow a group counts only when it is whole. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_permissions_part_of_vcol_c;
#else
#include "../fs.h"

/* what each bit of the narrow mask means in the wide one */
static const uint16_t fsp_wide[8] = {
    VFS_READ | VFS_READ_META | VFS_DISCOVER, VFS_WRITE | VFS_WRITE_META | VFS_LOCK, VFS_APPEND, VFS_DELETE | VFS_RENAME, VFS_EXECUTE, VFS_EXPORT,
    VFS_WRITE_ACL | VFS_DELEGATE | VFS_READ_ACL | VFS_OWN, VFS_AUDIT};
#define FSP_OWNER_ALWAYS (VFS_READ_META | VFS_WRITE_META | VFS_READ_ACL | VFS_WRITE_ACL | VFS_DISCOVER)      /* what the owner has with Linux whatever the letters say */
#define FSP_IFMT 0170000u
#define FSP_IFDIR 0040000u
#define FSP_IFREG 0100000u
#define FSP_IFLNK 0120000u
#define FSP_STICKY 01000u

uint16_t vfs_mask_widen(uint8_t m) { uint16_t w = 0; for (int k = 0; k < 8; k++) if (m >> k & 1) w |= fsp_wide[k]; return w; }
uint8_t vfs_mask_narrow(uint16_t m) { uint8_t r = 0; for (int k = 0; k < 8; k++) if ((m & fsp_wide[k]) == fsp_wide[k]) r |= (uint8_t)(1u << k); return r; }

static uint32_t fsp_format(int kind) { return kind == VFS_FOLDER ? FSP_IFDIR : kind == VFS_LINK ? FSP_IFLNK : FSP_IFREG; }
int vfs_perm_ok(int mode, uint64_t perm, int kind) {
    if (kind != VFS_FOLDER && kind != VFS_FILE && kind != VFS_LINK) return 0;
    if (mode == VFS_LINUX) return perm <= 0xFFFF && (perm & FSP_IFMT) == fsp_format(kind);
    if (mode == VFS_MASK8) return perm < 1ull << 24;
    return mode == VFS_MASK16 && perm < 1ull << 48;
}
static uint8_t fsp_letters(uint32_t rwx, int folder) {               /* three letters of Linux -> a narrow mask */
    return (uint8_t)((rwx & 4 ? VFS_READ | VFS_EXPORT : 0) | (rwx & 2 ? VFS_WRITE | VFS_APPEND | (folder ? VFS_DELETE : 0) : 0) | (rwx & 1 ? VFS_EXECUTE : 0));
}
/* the rights of a class, as a wide mask, without what Linux gives the owner in any case */
static uint16_t fsp_class(int mode, uint64_t perm, int kind, int who) {
    if (!vfs_perm_ok(mode, perm, kind) || who < VFS_OWNER || who > VFS_OTHERS) return 0;
    const int up = 2 - who;                                           /* the owner stands highest in all three */
    if (mode == VFS_LINUX) return vfs_mask_widen(fsp_letters((uint32_t)(perm >> 3 * up) & 7, kind == VFS_FOLDER));
    if (mode == VFS_MASK8) return vfs_mask_widen((uint8_t)(perm >> 8 * up));
    return (uint16_t)(perm >> 16 * up);
}
uint16_t vfs_perm_class(int mode, uint64_t perm, int kind, int who) {
    if (!vfs_perm_ok(mode, perm, kind)) return 0;
    return (uint16_t)(fsp_class(mode, perm, kind, who) | (mode == VFS_LINUX && who == VFS_OWNER ? FSP_OWNER_ALWAYS : 0));
}
int vfs_perm_convert(int from, uint64_t perm, int to, int kind, uint64_t *out, uint16_t lost[3]) {
    if (!out || !vfs_perm_ok(from, perm, kind) || to < VFS_LINUX || to > VFS_MASK16) return VU_E_ARG;
    if (lost) memset(lost, 0, 3 * sizeof *lost);
    if (from == to) { *out = perm; return VU_OK; }
    uint64_t r = to == VFS_LINUX ? fsp_format(kind) : 0;
    for (int who = VFS_OWNER; who <= VFS_OTHERS; who++) {
        const int up = 2 - who;
        const uint16_t was = fsp_class(from, perm, kind, who);
        if (to == VFS_LINUX) {
            const uint8_t m = vfs_mask_narrow(was);
            for (uint32_t x = 1; x <= 4; x <<= 1) { const uint8_t need = fsp_letters(x, kind == VFS_FOLDER); if ((m & need) == need) r |= (uint64_t)x << 3 * up; }
        } else if (to == VFS_MASK8) r |= (uint64_t)vfs_mask_narrow(was) << 8 * up;
        else r |= (uint64_t)was << 16 * up;
    }
    if (lost) for (int who = VFS_OWNER; who <= VFS_OTHERS; who++) lost[who] = (uint16_t)(fsp_class(from, perm, kind, who) & ~fsp_class(to, r, kind, who));
    *out = r;
    return VU_OK;
}
/* the usual rights of a new entry in this mode */
static uint64_t fsp_usual(int mode, int kind) {
    const uint64_t letters = fsp_format(kind) | (kind == VFS_FOLDER ? 0755u : kind == VFS_LINK ? 0777u : 0644u);
    uint64_t r = 0;
    if (vfs_perm_convert(VFS_LINUX, letters, mode, kind, &r, NULL)) return letters;
    /* with masks nothing says who may delete it or change its rights, so the owner is given that */
    return mode == VFS_MASK8 ? r | 0x48ull << 16 : mode == VFS_MASK16 ? r | (uint64_t)vfs_mask_widen(0x48) << 32 : r;
}
#endif
