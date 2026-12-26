/* cleanup.h: values that a finished change deleted or replaced leave the file (design: .dmp/design/versioning.md, section 15). Internal, not installed.
 * STATE: written and connected 2026-12-25, never compiled.
 *
 * THE RULE: a value goes only because a finished change says "deleted" or "replaced", never because nothing names it. What a version keeps stays.
 *
 * HOW. The new file is made beside the old one. Then both are read and compared: columns, types, rows, every value, and the same for every version. Only when nothing differs does
 * the new one take the place of the old one, in one step. Else it is removed, the old one stays, and the log says so. A file that is damaged, or in which something is found that
 * nobody knows, is left alone: utils/recovery comes first.
 *
 * WHEN. cln_note after a change: when the file was left alone for a while, by one thread for all plain files of the program, or when the program ends. cln_file: at once: `vcol fold`,
 * and before a file is signed, encrypted or sealed. Of a copy or a backup the copy is cleaned, before it gets its name: whoever may only read the file can copy it, and nobody waits.
 * Database files have their own thread (db/tidy.c), which calls cln_tables. Files of a set are cleaned by the set (vpt_clean, utils/partitions) */
#ifndef VCOL_CLEANUP_H
#define VCOL_CLEANUP_H
#include "../../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* removes them now, from a plain file or from all tables of a database file. Takes the locks itself and waits up to ten seconds for others.
 * VU_OK: nothing waits any more. Else a VU_E_ code, and the file shows what it showed before: BUSY: others use it; FULL: not enough space beside it; CORRUPT: it has to be repaired
 * first; CONFLICT: the new file did not show the same as the old one. Whoever is about to give the file away has to stop then: the old values are still in it */
int cln_file(const char *file, char *err, size_t errlen);
/* before a file is signed, encrypted, sealed or moved: cln_file when old values wait, and of a database what is in its WAL goes into the file. An error: do not give it away */
int cln_before(const char *file, char *err, size_t errlen);
/* for a set, which has seen that old values wait (cln_waits): next, beside the file, becomes the same without them, compared and on the disk. The file is not touched: it is replaced when
 * the lookup file knows the new one. An error: nothing of next is left */
int cln_beside(const char *file, const char *next, char *err, size_t errlen);
int cln_waits(const char *file, char *err, size_t errlen);            /* 1: old values are in it that have to go, 0: none; else a VU_E_ code */

/* the plain files this program has changed */
void cln_note(const char *file);                                      /* a change is done and left old values. Not for files of a set */
void *cln_want(const char *file);                                     /* a writer of this program comes, before it takes the lock: what the clean-up has begun is waited for, and it begins nothing new */
void cln_want_end(void *want);                                        /* it is done. NULL: nothing */
void cln_end(void);                                                   /* the program ends: the task of the workers stops, and what still waits is done now, where nobody else is using the file */

#ifdef __cplusplus
}
#endif
#endif
