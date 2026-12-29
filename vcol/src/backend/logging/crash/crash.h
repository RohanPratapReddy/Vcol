/* crash.h: a report when the process crashes. Only for programs that ask for it. Not in Go programs, and with care where another runtime handles signals itself (Java,
 * .NET, Python's faulthandler): the handler that was there before is called after the report, but a fault that it repairs is then reported too (3 reports at most).
 *
 * The report has the signal and its address, process and thread, the addresses of the call stack with the place where the library was loaded (names: addr2line -e <file>
 * <address - base>), and the messages of the last 32 records of the log.
 *
 * VCOL_CRASH=<file>, or VCOL_CRASH=stderr, does the same as vcol_crash_install at the first call of the library, but only where no signal has a handler yet: a runtime that
 * uses these signals itself (Go, Java, Rust, Python with faulthandler) is left alone, and stderr says so. In a program with the Go package both ways are refused. */
#ifndef VCOL_LOG_CRASH_H
#define VCOL_LOG_CRASH_H
#include "../logging.h"
#ifdef __cplusplus
extern "C" {
#endif
int vcol_crash_install(const char *path /* reports are added to this file; NULL: stderr */, char *err, size_t errlen);      /* VU_E_EXISTS: it is there already. VU_E_UNSUPPORTED: a Go program */
void vcol_crash_remove(void);                                          /* puts the handlers back that were there, where nobody changed them since */
int vcol_crash_thread(void);                                           /* a stack of its own for this thread, so that a stack overflow is reported too. install does it for its thread */
void vcol_crash_thread_end(void);                                      /* frees it, before the thread ends */
#ifdef __cplusplus
}
#endif
#endif
