/* config.h: Config.vcol, the one file of a folder that holds what belongs to its data and is no data: programs (.qvcol), summaries and pages (.dvcol), histories (.vcol.hist), lookup files (.ptn.lku,
 * .ver.lku), signatures (.vcol.sig), notes (.vcol.db). Each lies in there with the bytes that it would have as a file of its own.
 *
 * Nobody has to know: utils/os/vfile.c asks here whenever a file with such a name is opened, asked for, renamed or removed. What lies beside the data from earlier is read as before, and goes in with its
 * next change. Files of versions (NAME.versions/) are data and stay files; so do locks, logs and all that belongs to a running program or to this computer. ucred.vcol never goes in.
 *
 * Format: SPEC-CONFIG. Two roots, of which the newer one counts: after a power cut there is the old or the new state. Rooms that a root or a reader still needs are not written to, so readers and writers
 * never wait for each other. */
#ifndef VCOL_CONFIG_H
#define VCOL_CONFIG_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* _safe/src/config.rs and package.rs look at every frame before the code here does; ffi/src/lib.rs declares the same by hand. read: 0, or not 0 when these bytes cannot be read */
typedef int (*VcolSafeRead)(void *ctx, uint8_t *out, size_t n, uint64_t off);
typedef struct { uint64_t gen, at, size, files, next, end; uint8_t digest[32]; } VcolSafeState;
typedef struct { uint8_t id[32]; uint64_t form, n; VcolSafeState state[2]; } VcolSafeConfig;      /* the newest first. form: 0 from before there were uids, 2 with them */
typedef struct { uint8_t id[16], digest[32], list[32]; uint64_t files, size, end; } VcolSafePackage;
typedef struct { uint8_t id[16], whole[32], piece[32]; uint32_t number, parts; uint64_t at, length, size; } VcolSafePart;
int vcol_safe_here(void);                                             /* 0: this library was built without the checker in Rust. Then everything stays beside the data */
int vcol_safe_config(VcolSafeRead read, void *ctx, uint64_t size, VcolSafeConfig *out, char *err, size_t errlen);
int vcol_safe_list(const uint8_t *p, size_t n, uint64_t files, uint64_t low, uint64_t end, int form, char *err, size_t errlen);
int vcol_safe_package(VcolSafeRead read, void *ctx, uint64_t size, VcolSafePackage *out, char *err, size_t errlen);
int vcol_safe_part(VcolSafeRead read, void *ctx, uint64_t size, VcolSafePart *out, char *err, size_t errlen);

/* where: a folder, a file in it, or its Config.vcol. ask: a JSON object, "do":
 *   list                      {"path","exists","files":[{"name","kind","bytes","changed","of","alone"}],"beside":[..]}: alone: there is no data file that it belongs to; beside: what lies beside and not in there
 *   check                     every file in it, with the checks of its own kind: {"files":[{"name","ok","why"}],"wrong":n}
 *   out   name to             a copy of it as a file of its own
 *   take  name                what lies beside goes in now. In place of a different one in there only with "replace":true
 *   rename name to            another name, with the same ending: from then on it belongs to the data that this name stands for
 *   drop  name                removes it. Nothing else has it then. Only a history, and what belongs to data that are not there any more, and what is there twice: everything else is part of its data (VU_E_PERM)
 *   tidy                      closes the holes, when nobody reads it. With "gone":true it removes what belongs to data that are not in the folder any more: {"gone":[names]} */
int vcol_config(const char *where, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
