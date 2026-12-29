/* kernels.h: the loops between an add-on and the media functions, once in plain C and again for processors that do many numbers at a time. Part of vcol.c.
 *
 * What add-ons cost in Vcol is what is done with each number of each picture: 25 million of them for one in 4K. The rules are those of kernels/kernel.h: every version gives the same bytes, plain C
 * is the judge; the caller has checked everything; no memory is taken; data may lie at any address. All arithmetic for colours is with whole numbers, so that no processor rounds differently.
 *
 * A graphics card does not do this work: its result would have to come back into memory, and .dmp/design/kernels.md has measured that this is slower than one thread with AVX2. Cards and chips for
 * networks are for the add-ons themselves, where the arithmetic is: the condition devices= (launch.c). */
#ifndef VCOL_ADDONS_KERNELS_H
#define VCOL_ADDONS_KERNELS_H
/* from Yuv to red, green, blue: (y - black) * light + a share of the two colours, all shifted by `shift` */
typedef struct { int32_t black, half, top, light, vr, ug, vg, ub, shift, most; } AdColour;
typedef struct {
    const char *name;
    /* n places of one line -> 3 * n numbers. each: bytes of a number (1, 2), in and out. across: 1 when two places share one u and one v. Reads n numbers of y, and n or (n + 1) / 2 of u and v */
    void (*colour)(uint8_t *out, const uint8_t *y, const uint8_t *u, const uint8_t *v, uint64_t n, unsigned each, int across, const AdColour *k);
    /* whole numbers of 1 or 2 bytes as double */
    void (*widen)(double *out, const uint8_t *x, uint64_t n, unsigned each);
    /* x[i] * by, from 0 to 255 and rounded; what is no number becomes 0 */
    void (*narrow)(uint8_t *out, const double *x, uint64_t n, double by);
    /* samples as floats from -1 to 1. bits: 16 or 32 of a whole number; real: they are floats already, and what is not finite becomes 0 */
    void (*samples)(float *out, const uint8_t *x, uint64_t n, unsigned bits, int real);
} AdKernels;
static const AdKernels *ad_kernels(void);                             /* the version that vk() has chosen too, so VCOL_KERNELS counts here as well */

/* A picture of an add-on (a->kind 1) as 1, 3 or 4 numbers for each place, on up to `threads` threads. 0, or -1: it has not as many bytes as it should */
static int ad_picture(const VcolAddonAnswer *a, double *out, int threads);
/* red, green, blue with 8 bits of a picture with ch numbers for each place; grey three times */
static void ad_rgb(const double *x, uint64_t places, uint32_t ch, double by, uint8_t *out, int threads);
#endif
