/* kernels/accelerators/accelerator.h: devices that are neither processor nor graphics card. Part of vcol.c.
 *
 * One so far: Intel QAT, in some server processors, finds the repetitions for zstd. It is used only when a write asks for it (W5Write.qat), because it finds other repetitions than
 * zstd does: the file holds the same values and every reader reads it, but its bytes differ from those of a write without it. Reading needs nothing of this. */
#ifndef VCOL_KERNELS_ACCELERATOR_H
#define VCOL_KERNELS_ACCELERATOR_H

enum { ACCEL_LEAST = 4096 };                               /* bytes: for less the way to the device and back is too long */
/* starts the device, once for a process -> 0: it is there; -1: it is not, err says why */
int accel_start(char *err, size_t errlen);
/* one zstd frame of src -> its length, or -1: not by the device, the caller compresses it as always. What comes back has been unpacked and compared. For all threads at once */
int64_t accel_zstd(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, int level);
/* frames made, blocks of them that the device refused, frames thrown away because they were wrong */
void accel_counts(uint64_t n[3]);
#endif
