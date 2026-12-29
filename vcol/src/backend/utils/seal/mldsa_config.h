/* utils/seal/mldsa_config.h: Vcol's settings for mldsa-native (mldsa/), which stays as it came. mldsa/src/common.h includes this file by the name in MLD_CONFIG_FILE.
 * The strength (MLD_CONFIG_PARAMETER_SET) and which half of the code is taken stand in libs.c, because they change from one include to the next. */
#ifndef VSL_MLDSA_CONFIG_H
#define VSL_MLDSA_CONFIG_H
#define MLD_CONFIG_NAMESPACE_PREFIX vsl_mldsa                /* vsl_mldsa65_signature, vsl_mldsa87_verify ... */
#define MLD_CONFIG_MULTILEVEL_BUILD
#define MLD_CONFIG_INTERNAL_API_QUALIFIER static
#define MLD_CONFIG_EXTERNAL_API_QUALIFIER static
/* Plain C, and MLD_CONFIG_NO_ASM left off, both for the reasons in mlkem_config.h. */
#define MLD_CONFIG_CUSTOM_RANDOMBYTES
static inline int mld_randombytes(uint8_t *out, size_t n) { return v9_random_bytes(out, n) ? -1 : 0; }
/* One signature of ML-DSA-87 needs 107 KB for its arrays. Threads of musl have 128 KB of stack, so they come from the heap; without memory the call gives
 * MLD_ERR_OUT_OF_MEMORY. The library wipes them itself before it gives them back. */
#define MLD_CONFIG_CUSTOM_ALLOC_FREE
#define MLD_CUSTOM_ALLOC(v, T, N) T *v = (T *)vsl_lib_alloc(sizeof(T) * (size_t)(N))
#define MLD_CUSTOM_FREE(v, T, N) vsl_lib_free(v)
#endif
