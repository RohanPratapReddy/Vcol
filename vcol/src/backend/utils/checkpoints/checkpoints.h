/* checkpoints.h: the last state of a file that is known to be whole, written down before anything in the file changes (design: .dmp/design/versioning.md, section 15 "Checkpoints").
 *
 * utils/recovery acts on it after a crash, utils/cleanup uses it for its rewrite. Internal, not installed.
 *
 * THE RECORD is <file>.ckpt. It is there only while a change runs:
 *     vck_begin       it is on the disk before the first byte of the file changes
 *     the change      append, rewrite under another name, new repair bytes, mending
 *     vck_done        the new state is flushed: the record goes
 * A record that is found later tells of a change that did not end. One that is damaged is ignored: the file decides. It never makes a good file unreadable, and it is never a
 * reason to take values away.
 *
 * DATABASES have such a note in <file>.lock already (vr_note_put in db/db.c), and their WAL. The record is for Windows, where that note cannot be written. Never use both.
 *
 * Little endian. 424 bytes, then the name (padded to 8 with zeros), the places (offset u64, length u64 each), the kept repair bytes
 *     | off | size | field
 *     |   0 |   4  | "VCK5"
 *     |   4 |   2  | version: 2 (1 had the places of the repair bytes of the old header)
 *     |   6 |   1  | what the change is, VCK_*; + 128: of a database file
 *     |   7 |   1  | the redundancy of the file in percent, 0: it has no repair bytes
 *     |   8 |   8  | length of the record, all of it
 *     |  16 |   8  | end: up to here the good state reaches, without repair bytes
 *     |  24 |   8  | size of the file, with them
 *     |  32 |   8  | generation in its trailer, 0: one image alone
 *     |  40 |   8  | time, i64, ms since 1970
 *     |  48 |  32  | SHA-256 of the 72 bytes before end. They hold the checksums of what stands before them
 *     |  80 |   4  | length of the name of the new file, 0: none
 *     |  84 |   4  | number of places
 *     |  88 |   8  | length of the kept repair bytes: 0, or size - end
 *     |  96 |  24  | 0
 *     | 120 |   8  | database: salt of its WAL, else 0
 *     | 128 |   8  | database: end of the last commit in its WAL, 0: not known
 *     | 136 |  32  | SHA-256 of the record, these 32 bytes as zero
 *     | 168 | 256  | the first 256 bytes of the file, as they were: with them the size, the digests and the places of the repair bytes come back. Database: zeros */
#ifndef VCOL_CHECKPOINTS_H
#define VCOL_CHECKPOINTS_H
#include "../../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    VCK_APPEND = 1,                                                   /* something goes behind the end: rows, changes, versions. The repair bytes are cut off for it, so the record keeps them */
    VCK_REWRITE,                                                      /* the file is written anew beside the old one, which stays whole until the new one takes its place */
    VCK_PROTECT,                                                      /* new repair bytes, nothing else */
    VCK_MEND,                                                         /* damaged places are written again from the repair bytes */
    VCK_KINDS
};
enum { VCK_NONE = 0, VCK_GOOD = 1, VCK_BROKEN = 2 };                  /* what vck_read found. BROKEN: a damaged record, to be ignored */

typedef struct { uint64_t end, size, gen; uint8_t tail[32]; int db; } VckState;      /* db: 1: a database file */
typedef struct { uint64_t off, len; } VckPlace;
typedef struct {
    int op, pct;
    VckState was;                                                     /* the good state */
    int64_t time;
    uint64_t salt, wal_end;
    char *next;                                                       /* name of the new file, without its folder; NULL: none */
    VckPlace *place; uint32_t nplace;                                 /* MEND: what was damaged */
    uint64_t kept, kept_at;                                           /* the repair bytes in the record: how many, and where */
    uint8_t prefix[VCOL_HDR_PREFIX_LEN];
} Vck;

/* Every function returns VU_OK or a VU_E_ code (< 0) with a message, unless it says something else. The caller has the writers' lock of the file */

char *vck_path(const char *file);                                     /* <file>.ckpt; free() */
/* the state the file is in now, from its last bytes alone: nothing in front of them is checked */
int vck_state(const char *file, VckState *out, char *err, size_t errlen);
int vck_same(const VckState *a, const VckState *b);                   /* 1: the same state. Repair bytes do not matter */

/* writes the record down, on the disk when it returns. next: REWRITE: the path of the new file, made by tmp_name(file, "new"), else NULL.
 * VU_E_CONFLICT: there is one of a change that did not end: recovery first */
int vck_begin(const char *file, int op, const char *next, const VckPlace *place, uint32_t nplace, char *err, size_t errlen);
/* -> VCK_NONE, VCK_GOOD (vck_free it), VCK_BROKEN, or a VU_E_ code: it is there and could not be read */
int vck_read(const char *file, Vck *out, char *err, size_t errlen);
void vck_free(Vck *k);
int vck_done(const char *file, char *err, size_t errlen);             /* the new state is flushed, or the old one is back: the record goes. None there: VU_OK */
/* the repair bytes of the record behind the good state again, where the file ends now. VU_E_CONFLICT: it does not end there. The record stays */
int vck_put_back(const char *file, const Vck *k, char *err, size_t errlen);

/* a database: what waits in its WAL goes into the file, as vdb_checkpoint does for an open handle. Takes the lock itself. A file without a WAL, or a plain one: nothing to do */
int vck_flush(const char *file, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
