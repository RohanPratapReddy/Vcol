/* kernels/gpu/gpu.h: decoding on a graphics card. Part of vcol.c, and of the kernels for the card, which are compiled by themselves (nvidia/cells_device.h).
 *
 * A card is used only when the caller asks for it (w5set_card_read in vcol.h). The memory on it is the caller's: Vcol takes none, frees none and remembers no address after the call.
 * The processor unpacks what only it can unpack (zstd, entropy coders) and checks every length and every index; the card does the last steps, those that make many bytes of few,
 * so that the few bytes travel and not the many. */
#ifndef VCOL_KERNELS_GPU_H
#define VCOL_KERNELS_GPU_H

enum { CELL_GROUP = 256 };                                 /* numbers that one group of threads makes */
enum { CELL_PLANES, CELL_BITS, CELL_NUMBERS, CELL_RUNS };
/* One chunk: n numbers of w bytes at out. In this order, what is not 0: the source; running sums; + add; a table or a quotient. Addresses are of the card. */
typedef struct {
    unsigned long long out, src[8];                        /* PLANES: byte k of every number, 0: it is byte k of fixed. BITS, NUMBERS: src[0]. RUNS: values in src[0], where each ends (u32) in src[1] */
    unsigned long long fixed, base;                        /* base: u64 per group. Sums: the first number of the group. RUNS: the run it begins in, and one more at the end */
    unsigned long long add, table;                         /* table: numbers of w bytes; the processor has checked that every index is inside */
    double by;                                             /* not 0: signed number / by, as a floating point number of w bytes */
    unsigned int n, group;                                 /* group: the first of its groups */
    unsigned int kind, bits, sw, w;                        /* sw: bytes of a number of the source */
    unsigned int sums, zig;                                /* sums: number 0 of a group is base, number i + 1 is number i plus difference i; zig: differences 0, -1, 1, -2 ... as 0, 1, 2, 3 */
} CardCell;
#endif
