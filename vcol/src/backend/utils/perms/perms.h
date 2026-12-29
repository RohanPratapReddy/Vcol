/* perms.h: what may be done with a file: the bits VCOL_MAY_* in byte 52 of its prefix, and VCOL_S_NO_INNER in byte 51 (vcol.h; design: .dmp/.versions/07-permissions.md).
 * They keep programs from mistakes, not people from the file: whoever can write it can change them. Every function returns VU_OK or a VU_E_ code (utils/utils.h). */
#ifndef VCOL_PERMS_H
#define VCOL_PERMS_H
#include "../../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    VCOL_PERMS_SET = 1,                                               /* `set` counts: these bits and no others; allow and deny come after it */
    VCOL_PERMS_NOW = 2,                                               /* "write" is taken away at once: deleted values that are still in the file stay in it until it is allowed again */
    VCOL_PERMS_UNSIGN = 4,                                            /* a signature inside the file covers the bits: take it off */
    VCOL_PERMS_DROP = 8                                               /* with inner -1: the versions inside the file go. Without it: VU_E_CONFLICT when there are some */
};
typedef struct {
    int flags;                                                        /* VCOL_PERMS_* */
    uint8_t set, allow, deny;                                         /* VCOL_MAY_* */
    int inner;                                                        /* versions inside the file: 1 allowed, -1 not allowed, 0 as it is */
} VcolPermsNew;
typedef struct { uint8_t bits; int inner, signed_, sealed; uint64_t files, differ; } VcolPerms;      /* inner: 1: allowed. Of a set: what all its files allow; differ: how many of them allow something else */

/* path: a file, a table inside a database file (the bits are those of the file), or the lookup file *.ptn.lku of a set: then all its files */
int vcol_perms_get(const char *path, VcolPerms *out, char *err, size_t errlen);
/* takes the lock of the file as a writer does. After a crash in the middle of a set: the same call again ends it */
int vcol_perms_change(const char *path, const VcolPermsNew *o, VcolPerms *out, char *err, size_t errlen);
int vcol_perms_set(const char *path, uint8_t bits, int flags, char *err, size_t errlen);

/* "rwac-uvp" and its zero */
void vcol_perms_text(uint8_t bits, char out[9]);
/* a name (all, readonly, append-only, no-delete, inbox, locked), or letters in any order. "" and "-" are none. VU_E_ARG: neither */
int vcol_perms_parse(const char *text, uint8_t *bits, char *err, size_t errlen);
const char *vcol_perms_name(uint8_t bits);                            /* such a name, or NULL */

/* VU_OK, or VU_E_PERM with a text that says how to allow it. a c d u ask for w too. A file that is not there, or no file of ours: VU_OK, whoever opens it says so */
int vcol_may(const char *path, uint32_t need, char *err, size_t errlen);
/* 1: this thread looks at files to say what they are, not to hand over values: "read" is not asked for. -1: that is over */
void vcol_perms_look(int more);

#ifdef __cplusplus
}
#endif
#endif
