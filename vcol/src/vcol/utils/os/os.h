/* os.h: how and where Vcol stores things (design: .dmp/design/os-sys-replication.md, section 5). Internal, not installed.
 *
 * os.c also has, from vcol.c: the writers' lock (w5box_lock, lock_wait, lock_name, rename_held), tmp_name, mapping of whole files, wall (writes all of it).
 * STATE: never compiled. Stages, leases and listings are still the vu_ functions of utils.c. */
#ifndef VCOL_OS_H
#define VCOL_OS_H
#include "../sys/sys.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- folders, for programs that ask: the server, the tools, the logging. The library itself never invents a place for data.
 * From VCOL_DATA_DIR, VCOL_STATE_DIR, VCOL_CACHE_DIR, VCOL_CONFIG_DIR, VCOL_RUN_DIR, VCOL_LOG_DIR, VCOL_TMP_DIR (absolute, ignored in setuid programs), else as the system does it */
enum { VOS_DATA, VOS_STATE, VOS_CACHE, VOS_CONFIG, VOS_RUN, VOS_LOGS, VOS_TMP, VOS_DIRS };
/* *out: malloc'ed. make = 1: it is made, with mode 0700. RUN must belong to this user and be closed to all others, or it is refused. VU_OK or VU_E_ */
int vos_dir(int kind, int make, char **out, char *err, size_t errlen);

/* ---- the mark before a commit: where the file ended, and its generation, so that a cut-off commit can be told from a file that was cut short.
 * 32 bytes "VNT5" in path.lock; on Windows, where the lock on that file keeps everybody from writing it, in path.commit */
int vos_mark_put(const char *file, uint64_t size, uint64_t generation);      /* on the disk when it returns 0; -1 with errno */
int vos_mark_get(const char *file, uint64_t *size, uint64_t *generation);    /* 1, or 0: none that is whole */

/* f is called when the program ends with exit() or the end of main, while its threads are still there; the last one first. Also from a DLL on Windows */
void vos_at_end(void (*f)(void));

/* 1: a temporary name of this library, with its .lock, .wal and .readers. All kinds that tmp_name is called with: a name that is missing here is never cleaned up */
int vos_is_temp(const char *path);

#ifdef __cplusplus
}
#endif
#endif
