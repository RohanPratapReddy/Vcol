/* autosave.h: when changes that only wait in memory are saved. There are such changes where a file system is mounted (fs/mount), and in a page or program that keeps what is typed until it is saved.
 *
 * Two times, and each can be switched off: `after` the last change so long, and `every` so long also while the work goes on. What a commit or fsync has confirmed is on the disk in any case; an open
 * transaction (BEGIN without COMMIT) is never committed by it; when nothing waits, nothing is written.
 *
 * The times of a file go with it: they lie as NAME.vcol.save in the Config.vcol of its folder, and so go into packages, backups and copies. The default for all others is one of this account
 * (autosave.json among its settings), and so are the times of a file that this account may not change. */
#ifndef VCOL_AUTOSAVE_H
#define VCOL_AUTOSAVE_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_AUTOSAVE_LEAST 1000u                                     /* ms: nobody makes a commit of every key press */
#define VCOL_AUTOSAVE_MOST 86400000u
typedef struct { int on, own; uint32_t after_ms, every_ms; } VcolAutosave;      /* 0 ms: this one is off. own: the file has times of its own */
/* how `path` is saved (NULL: the default). What cannot be read counts as not there */
void vcol_autosave_of(const char *path, VcolAutosave *out);
/* options: {"do":"show|on|off|set|reset", "path", "after_ms", "every_ms"}: without path the default; reset: the file has no times of its own any more; set and on take the times that are given, the others
 * stay. out: {"on","after_ms","every_ms","own","kept":"file|account|default","path"} as it is then */
int vcol_autosave(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
