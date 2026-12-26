/* recovery.h: what a crash or damage left behind in a file is found and put right (design: .dmp/design/versioning.md, section 15 "Protection of the clean-up" and "Checkpoints").
 * Internal, not installed. STATE: written 2026-12-25, part of vcol.c, called wherever a writer takes the lock of a file, never compiled.
 *
 * THE RULES
 *   - the order is: mend with the repair bytes, check, find the last good state, finish the change or take it back. Only then may utils/cleanup do anything
 *   - bytes that nobody knows are kept: what a write that did not end left behind is saved as <file>.rescue-<n>.vcol.part and flushed before it is cut off
 *   - a finished state that is damaged is never cut off to get at an older one. Nothing is written then: `vcol repair` does that, when somebody asks for it
 *
 * A RESCUE FILE: 96 bytes, up to 7 zeros so that everything stands on a multiple of 8 as it did in the file, the bytes. Little endian
 *     | 0 "VRS5" | 4 version u16: 1 | 6 kind u16, VRC_FROM_* | 8 where they stood u64 | 16 how many u64 | 24 generation of the good state u64 | 32 time i64, ms since 1970 | 40 zeros |
 *     | 64 SHA-256 of the 96 bytes, with these as zero, and of the bytes. All 96 are zero until the rest is on the disk */
#ifndef VCOL_RECOVERY_H
#define VCOL_RECOVERY_H
#include "../../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {                                                                /* what was found; 0: the file is whole */
    VRC_CHANGE = 1,                                                   /* a checkpoint: a change did not end, or its last step was not reached */
    VRC_TAIL = 2,                                                     /* bytes behind the last good state */
    VRC_PLACES = 4,                                                   /* damaged places that the repair bytes can mend */
    VRC_UNPROTECTED = 8,                                              /* the repair bytes the file had are gone or damaged */
    VRC_LEFT = 16,                                                    /* an unfinished new file of a rewrite */
    VRC_RECORD = 32,                                                  /* a damaged checkpoint. It does no harm */
    VRC_DAMAGED = 64                                                  /* a finished state is damaged and cannot be mended here. Nothing is written */
};
enum { VRC_FROM_FILE = 1, VRC_FROM_DB, VRC_FROM_WAL, VRC_FROM_UNDO };
typedef struct {
    int found, left;                                                  /* VRC_*; left: what is still there afterwards (vrc_look: all of it) */
    uint64_t end, tail;                                               /* where the good state ends; bytes behind it */
    uint32_t places;                                                  /* damaged pieces */
    char *rescue;                                                     /* the file the tail was saved in, NULL: none was needed */
    char what[400];                                                   /* the same in words */
} VrcReport;
void vrc_free(VrcReport *r);

/* deep: every checksum of the file is tested, else only that its last state can be opened. Both take the writers' lock. -> VU_OK when it could be judged: look at r->left; else a VU_E_ code */
int vrc_look(const char *file, int deep, VrcReport *r, char *err, size_t errlen);      /* writes nothing */
int vrc_fix(const char *file, int deep, VrcReport *r, char *err, size_t errlen);
/* the same for a caller that has the lock (w5box_lock of a plain file) */
int vrc_held(const char *file, int fix, int deep, VrcReport *r, char *err, size_t errlen);

/* the bytes [from, to) of fd are saved. *rescue: malloc'ed name, NULL: they were all zero, there was nothing to save. kind: VRC_FROM_* */
int vrc_save(const char *file, int fd, uint64_t from, uint64_t to, uint64_t gen, int kind, char **rescue, char *err, size_t errlen);

/* the images in a rescue file that are whole. free(*out). VU_E_CORRUPT: the rescue file itself is damaged */
typedef struct { uint64_t off, len, rows; uint32_t cols; int change; } VrcImage;       /* change: 1: it says what an update or delete did, no rows of its own */
int vrc_images(const char *part, VrcImage **out, uint32_t *n, char *err, size_t errlen);
/* the rows of image k go to the end of the file, as an append of their own. Only when somebody asks for it: the write they come from never returned without an error. The rescue file stays */
int vrc_add_rows(const char *part, uint32_t k, const char *file, char *err, size_t errlen);

/* takes the last change of a plain file back, as long as no rewrite has cleaned it out. What it wrote goes into a rescue file. VU_E_NOTFOUND: nothing to take back */
int vrc_undo(const char *file, char **rescue, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
