/* utils/seal/mlkem_config.h: Vcol's settings for mlkem-native (mlkem/), which stays as it came. mlkem/src/common.h includes this file by the name in MLK_CONFIG_FILE.
 * The strength (MLK_CONFIG_PARAMETER_SET) and which half of the code is taken stand in libs.c, because they change from one include to the next. */
#ifndef VSL_MLKEM_CONFIG_H
#define VSL_MLKEM_CONFIG_H
#define MLK_CONFIG_NAMESPACE_PREFIX vsl_mlkem                /* vsl_mlkem768_keypair, vsl_mlkem1024_dec ... */
#define MLK_CONFIG_MULTILEVEL_BUILD
#define MLK_CONFIG_INTERNAL_API_QUALIFIER static              /* all of it is one unit with vcol.c: nothing is visible outside */
#define MLK_CONFIG_EXTERNAL_API_QUALIFIER static
/* Plain C: neither MLK_CONFIG_USE_NATIVE_BACKEND_ARITH nor _FIPS202, and their folders native/ are not here. MLK_CONFIG_NO_ASM is left off on purpose: without it
 * GCC and Clang get empty asm statements, which are no instructions but keep the compiler from turning secret values into branches. */
#define MLK_CONFIG_CUSTOM_RANDOMBYTES
static inline int mlk_randombytes(uint8_t *out, size_t n) { return v9_random_bytes(out, n) ? -1 : 0; }     /* not 0: nothing is made */
#endif
