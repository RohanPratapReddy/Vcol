/* warning.h: warnings that do not flood. The state of a place is a static struct in the macro VCOL_LOG_WARN, changed with atomics only. */
#ifndef VCOL_LOG_WARNING_H
#define VCOL_LOG_WARNING_H
#include "../logging.h"
#define VLOG_WARN_MOST 5
#define VLOG_WARN_NS 10000000000ull
int vlog_warn_pass(vcol_warn_site *w, uint64_t now, uint32_t *left_out);      /* 1: say it. *left_out: how many were not said since the last time */
#endif
