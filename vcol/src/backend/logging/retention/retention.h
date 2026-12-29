/* retention.h: log files: their names, the limits, and what may be deleted. */
#ifndef VCOL_LOG_RETENTION_H
#define VCOL_LOG_RETENTION_H
#include "../logging.h"
#define VLOG_NAME_MOST 96
/* <app>-20261224T100000123Z-<pid>.log */
void vlog_file_name(char out[VLOG_NAME_MOST], const char *app, uint64_t wall_ns, int pid);
int vlog_file_parse(const char *name, const char *app, uint64_t *ms, long *pid, int *packed);      /* 1: the whole name is one of this app; packed: .log.zst */
/* what the program said (0: nothing), then the environment unless env is 0, then 30 days, 100 files, 1 GB, 50 MB, 1 day. Returns the name of a variable that made no sense, or NULL */
const char *vlog_limits_start(const vcol_log_limits_t *l, int env);
void vlog_limits_now(vcol_log_limits_t *out);                          /* -1: none */
/* packs and deletes old files in dir. writing: the name of the file that this process writes, or NULL. Another process that does the same just now: nothing happens */
void vlog_retention(const char *dir, const char *app, const char *writing);
#endif
