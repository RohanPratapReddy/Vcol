/* format.h: a record as text, JSON or logfmt. Whatever comes from outside is escaped: no line end, no escape sequence of a terminal, no sign that turns the direction of
 * writing and no broken UTF-8 gets through, so nothing can look like another record. */
#ifndef VCOL_LOG_FORMAT_H
#define VCOL_LOG_FORMAT_H
#include "../logging.h"
#define VCOL_LINE_MOST 8192                                           /* 896 bytes of message and fields grow to 6 times that at most */
void vcol_time_text(uint64_t wall_ns, char out[28]);                  /* 2026-12-24T10:00:00.123456Z */
void vcol_civil(int64_t days, int *y, unsigned *m, unsigned *d);      /* of days since 1970-01-01 */
int64_t vcol_days(int y, unsigned m, unsigned d);
size_t vlog_json_quote(const char *s, size_t n, char *out, size_t cap);        /* a JSON string with its quotes, also from bytes that are not UTF-8. 0: no room; 6 * n + 2 always fit */
size_t vlog_fields_json(const vcol_log_record *r, char *out, size_t cap);      /* {"key":value,..}, {} without fields. 0: no room */
#endif
