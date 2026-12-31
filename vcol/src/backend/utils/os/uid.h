/* uid.h: what a file is called for ever, whatever its name is (uid.c). Internal, not installed */
#ifndef VCOL_UID_H
#define VCOL_UID_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* the uid of a new file: its first hash (32), then the next value of the counter (32, little-endian). 0, or -1: no random numbers. Any thread */
int vcol_uid_new(const uint8_t first[32], uint8_t out[64]);
int vcol_uid_count(uint8_t out[32]);
/* v + n, modulo 2^256 */
void vcol_uid_add(uint8_t v[32], uint32_t n);
#ifdef __cplusplus
}
#endif
#endif
