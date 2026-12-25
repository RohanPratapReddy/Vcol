/* kernels/cpu/utf8.h: the tables of the UTF-8 check, for every processor that can look up 16 bytes at a time. Part of vcol.c.
 *
 * The first two bytes of a character decide nearly everything. Three tables of 16 name the mistakes that are possible after the high half, the low half and before the next high
 * half, and what all three name is one (the method of Keiser and Lemire, "Validating UTF-8 in less than one instruction per byte") */
#ifndef VCOL_KERNELS_UTF8_H
#define VCOL_KERNELS_UTF8_H
enum { U_SHORT = 1, U_LONG = 2, U_OVER3 = 4, U_LARGE = 8, U_SURR = 16, U_OVER2 = 32, U_LARGE8 = 64, U_OVER4 = 64, U_CONTS = 128, U_ANY = U_SHORT | U_LONG | U_CONTS };
#define UTF8_TABLES \
    static const uint8_t t1[16] = {U_LONG, U_LONG, U_LONG, U_LONG, U_LONG, U_LONG, U_LONG, U_LONG, U_CONTS, U_CONTS, U_CONTS, U_CONTS, U_SHORT | U_OVER2, U_SHORT, U_SHORT | U_OVER3 | U_SURR, U_SHORT | U_LARGE | U_LARGE8 | U_OVER4}, \
        t2[16] = {U_ANY | U_OVER3 | U_OVER2 | U_OVER4, U_ANY | U_OVER2, U_ANY, U_ANY, U_ANY | U_LARGE, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, \
                  U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8 | U_SURR, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8}, \
        t3[16] = {U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_LONG | U_OVER2 | U_CONTS | U_OVER3 | U_LARGE8 | U_OVER4, U_LONG | U_OVER2 | U_CONTS | U_OVER3 | U_LARGE, \
                  U_LONG | U_OVER2 | U_CONTS | U_SURR | U_LARGE, U_LONG | U_OVER2 | U_CONTS | U_SURR | U_LARGE, U_SHORT, U_SHORT, U_SHORT, U_SHORT};
#endif
