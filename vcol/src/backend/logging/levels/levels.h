/* levels.h: names of levels and subsystems, and which of them are on. */
#ifndef VCOL_LOG_LEVELS_H
#define VCOL_LOG_LEVELS_H
#include "../logging.h"
int vcol_log_level_from(const char *s, size_t n);                     /* 0: no such level */
int vcol_log_subsystem_from(const char *s, size_t n);                 /* -1 */
const char *vcol_log_level_colour(int level);                         /* an escape sequence for a terminal */
void vcol_log_all_off(void);                                          /* only stores: also for the child of a fork */
#endif
