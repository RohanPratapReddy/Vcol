/* tables.h: characters of Shift-JIS, EUC-KR, GB18030 and Big5 in binary tables that are used where they lie. Part of vcol.c, not installed. Design: .dmp/design/viewers.md, section 3.5
 *
 * The format VTAB, little endian, each part at a multiple of 64 bytes, no pointers:
 *   0  "VTAB", version u32 = 1, tables u32, 0 u32, size of the whole u64, CRC-32 of everything behind the first 64 bytes u32
 *   64 + 64 k, one per table: name[16], first and last lead byte, first and last second byte u8, characters u32, array: place u32 and entries u32, hash map: place u32, slots u32, multiplier u32, longest way u32,
 *   list: place u32 and entries u32. Places are bytes from the beginning
 * array: u16 per pair of bytes, 0: no character. hash map: slots of character u16 and bytes u16, 0: empty; a character c begins at (c * multiplier mod 2^32) * slots >> 32 and lies at most "longest way" slots further.
 * list, sorted, two u32: of Big5 the bytes and a character above FFFF, or two characters as a << 21 | b; of GB18030 where a stretch of its four byte characters begins, and its first character */
#ifndef VCOL_HEX_TABLES_H
#define VCOL_HEX_TABLES_H
#include "../../viewer.h"
enum { HXT_SHIFT_JIS, HXT_EUC_KR, HXT_GB18030, HXT_BIG5, HXT_ALL };
typedef struct { const uint16_t *v; int swap; } HxtImage;             /* swap: a mapped file on a computer that counts the other way round */
typedef struct { uint8_t l0, l1, t0, t1; uint32_t array, map, slots, mult, most, list, nlist; } HxtHead;
#endif
