/* utils/seal/libs.c: the three libraries of others that sealing is built on (.dmp/.seal/seal-design.md, 11.1), as one part of vcol.c. Not a line of them is changed:
 *
 *     mlkem/    mlkem-native 2.1.0        ML-KEM-768 and -1024 (FIPS 203)     a secret for the owner of a key pair
 *     mldsa/    mldsa-native 2.1.0        ML-DSA-65 and -87 (FIPS 204)        signatures
 *     argon2/   phc-winner-argon2 20190702    Argon2d, i, id (RFC 9106)       keys from passwords
 *
 * Commits and licences are in NOTICE. Vcol's part is in the files beside the three folders: *_config.h, argon2_names.h, argon2_blake2.h and this one.
 * A new version: copy the same files over the old ones, look at the differences, compare argon2_blake2.h, run src/tests/seal_libs.c.
 *
 * Nobody calls it yet; keys, proofs and the seal itself come into seal.c.
 *
 * NAMES, with 768 or 1024 and 65 or 87. All but vsl_argon2_* give 0 when they went well and a negative number otherwise; the result must be looked at.
 *     vsl_mlkem768_keypair(pk, sk)                     vsl_mlkem768_keypair_derand(pk, sk, seed of 64 bytes: d | z)
 *     vsl_mlkem768_enc(ct, ss, pk)                     vsl_mlkem768_enc_derand(ct, ss, pk, 32 bytes)
 *     vsl_mlkem768_dec(ss, ct, sk)                     a forged ct gives 0 and another secret, as FIPS 203 wants: only the use of the secret shows it
 *     vsl_mlkem768_check_pk(pk), _check_sk(sk)         enc and dec do them themselves
 *     vsl_mldsa65_keypair(pk, sk)                      vsl_mldsa65_keypair_internal(pk, sk, seed of 32 bytes)
 *     vsl_mldsa65_signature(sig, m, mlen, ctx, ctxlen, sk)     with random numbers in it
 *     vsl_mldsa65_verify(sig, m, mlen, ctx, ctxlen, pk)        0: genuine
 *     vsl_argon2_ctx(argon2_context *, Argon2_d, Argon2_i or Argon2_id)        ARGON2_OK (0) or an error of argon2.h; starts context.threads threads itself */
#ifndef VSL_LIBS_C
#define VSL_LIBS_C
/* everything of the system that the three ask for, before their names and settings are in force */
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <process.h>
#else
#include <pthread.h>
#endif
#include "../../vcol.h"                          /* v9_random_bytes */

enum {
    VSL_KEM_SEED = 64, VSL_KEM_COINS = 32, VSL_KEM_SECRET = 32,
    VSL_KEM768_PK = 1184, VSL_KEM768_SK = 2400, VSL_KEM768_CT = 1088,
    VSL_KEM1024_PK = 1568, VSL_KEM1024_SK = 3168, VSL_KEM1024_CT = 1568,
    VSL_DSA_SEED = 32, VSL_DSA_RND = 32, VSL_DSA_PREFIX = 2 + 255 + 11 + 64,
    VSL_DSA65_PK = 1952, VSL_DSA65_SK = 4032, VSL_DSA65_SIG = 3309,
    VSL_DSA87_PK = 2592, VSL_DSA87_SK = 4896, VSL_DSA87_SIG = 4627
};

/* memory on an address that divides by 32, as mldsa-native wants it. In front of it stands what malloc gave */
static void *vsl_lib_alloc(size_t n) {
    if (n > SIZE_MAX - 64) return NULL;
    uint8_t *raw = (uint8_t *)malloc(n + 64);
    if (!raw) return NULL;
    uint8_t *p = raw + (64 - ((uintptr_t)raw & 31));                  /* 33 to 64 bytes further: room for one pointer */
    memcpy(p - sizeof raw, &raw, sizeof raw);
    return p;
}
static void vsl_lib_free(void *p) {
    uint8_t *raw;
    if (!p) return;
    memcpy(&raw, (uint8_t *)p - sizeof raw, sizeof raw);
    free(raw);
}

/* Vcol is built with -Wall -Wextra -Werror; these are the warnings that code of others in one unit gives: functions and tables that nobody calls here, checks for
 * other sizes of numbers. No warning about wrong memory or missing values is switched off. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif

/* ---- ML-KEM. The first include brings what both strengths share, the last one takes all macros back (the pattern of examples/monolithic_build_multilevel) */
#define MLK_CONFIG_FILE "../../mlkem_config.h"               /* as seen from mlkem/src/common.h */
#define MLK_CONFIG_MONOBUILD_KEEP_SHARED_HEADERS
#define MLK_CONFIG_MULTILEVEL_WITH_SHARED
#define MLK_CONFIG_PARAMETER_SET 768
#include "mlkem/mlkem_native.c"
#undef MLK_CONFIG_PARAMETER_SET
#undef MLK_CONFIG_MULTILEVEL_WITH_SHARED
#undef MLK_CONFIG_MONOBUILD_KEEP_SHARED_HEADERS
#define MLK_CONFIG_MULTILEVEL_NO_SHARED
#define MLK_CONFIG_PARAMETER_SET 1024
#include "mlkem/mlkem_native.c"
#undef MLK_CONFIG_PARAMETER_SET
#undef MLK_CONFIG_MULTILEVEL_NO_SHARED
#undef MLK_CONFIG_FILE

/* ---- ML-DSA, the same way */
#define MLD_CONFIG_FILE "../../mldsa_config.h"
#define MLD_CONFIG_MONOBUILD_KEEP_SHARED_HEADERS
#define MLD_CONFIG_MULTILEVEL_WITH_SHARED
#define MLD_CONFIG_PARAMETER_SET 65
#include "mldsa/mldsa_native.c"
#undef MLD_CONFIG_PARAMETER_SET
#undef MLD_CONFIG_MULTILEVEL_WITH_SHARED
#undef MLD_CONFIG_MONOBUILD_KEEP_SHARED_HEADERS
#define MLD_CONFIG_MULTILEVEL_NO_SHARED
#define MLD_CONFIG_PARAMETER_SET 87
#include "mldsa/mldsa_native.c"
#undef MLD_CONFIG_PARAMETER_SET
#undef MLD_CONFIG_MULTILEVEL_NO_SHARED
#undef MLD_CONFIG_FILE

/* ---- Argon2. Its functions are not static, so they are hidden: a shared library does not offer them */
#if (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)
#pragma GCC visibility push(hidden)
#endif
#include "argon2_names.h"
#include "argon2/argon2.h"
#include "argon2_blake2.h"
#include "argon2/blake2/blake2b.c"
#ifdef _DEFAULT_SOURCE                           /* core.c defines it as well, with another value; the headers of the system have been read by now */
#undef _DEFAULT_SOURCE
#define VSL_DEFAULT_SOURCE
#endif
#include "argon2/core.c"
#ifdef VSL_DEFAULT_SOURCE
#undef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#undef VSL_DEFAULT_SOURCE
#endif
#include "argon2/ref.c"
#include "argon2/thread.c"
#include "argon2/encoding.c"
#include "argon2/argon2.c"
#define VSL_ARGON2_NAMES_END
#include "argon2_names.h"
#undef VSL_ARGON2_NAMES_END
#if (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)
#pragma GCC visibility pop
#endif

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
#endif
