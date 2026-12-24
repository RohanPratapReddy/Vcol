/* error.h: errors in the log. The codes are the VU_E_ of utils.h; there is no second list. A function that fails because another one failed pushes its place;
 * the record of the error then names up to 4 of them, the first cause first. */
#ifndef VCOL_LOG_ERROR_H
#define VCOL_LOG_ERROR_H
#include "../logging.h"
void vcol_error_push(int code, int sys_errno, const char *file, uint32_t line);
void vcol_error_clear(void);                                          /* the error was dealt with */
const char *vcol_errno_text(int e, char *out, size_t n);              /* strerror for several threads */
void vlog_error(int sub, int code, int sys_errno, const char *text, const vcol_kv *more, uint32_t nmore /* at most 4 */, const char *file, uint32_t line, const char *func);
extern int vcol_error_texts;                                          /* with_error_text */
#define VCOL_ERROR_PUSH(code, e) do { if (VCOL_LOG_ON(VCOL_SUB_LOG, VCOL_LVL_ERROR)) vcol_error_push(code, e, __FILE__, __LINE__); } while (0)
#endif
