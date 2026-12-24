/* data.h: the fields of a record. In vcol_log_record.text, behind the message, one after the other: u8 type, u8 length of the key, the key, then
 * STR, NAME: u16 length and bytes; I64, U64, F64: 8 bytes; BOOL: 1 byte. A NAME that is hidden is stored as its hash, so what is not to be seen is not in memory either. */
#ifndef VCOL_LOG_DATA_H
#define VCOL_LOG_DATA_H
#include <stdarg.h>
#include "../logging.h"
typedef struct { int type; const char *key; uint32_t key_len; const char *s; uint32_t n; int64_t i; uint64_t u; double d; int b; } vcol_field;      /* one that was read; key and s are not ended by a zero */
void vcol_fields_put(vcol_log_record *r, const vcol_kv *kv, uint32_t n);           /* behind those that are there; sets VCOL_REC_FIELDS_CUT */
int vcol_fields_next(const vcol_log_record *r, uint32_t *at, vcol_field *out);     /* *at: 0 for the first. 1: a field, 0: no more */
void vcol_name_key(void);                                                          /* a new random key for hidden names */
void vcol_name_hidden(const char *s, char out[20]);                                /* "#" and 16 hex digits */
extern int vcol_hide_names;

/* ---- what the parts of logging/ share */
typedef struct { int level, subsystem; const char *file; uint32_t line; const char *func; int code, sys_errno; } VlogPlace;
void vlog_write_va(const VlogPlace *at, const vcol_kv *kv, uint32_t n, const char *format, va_list ap);      /* to the outputs; the level was looked at by the caller */
void vlog_write_text(const VlogPlace *at, const vcol_kv *kv, uint32_t n, const char *format, ...) VCOL_LOG_PRINTF(4, 5);
void vlog_record_start(vcol_log_record *r, const VlogPlace *at);      /* times, numbers and the trace of this thread; no text */
void vlog_record_text(vcol_log_record *r, const char *format, va_list ap);
void vlog_record_say(vcol_log_record *r, const char *format, ...) VCOL_LOG_PRINTF(2, 3);
uint64_t vlog_mono_ns(void);
uint64_t vlog_wall_ns(void);
uint32_t vlog_tid(void);
const char *vlog_env(const char *name);                               /* NULL: not set, or the program runs with more rights than its user */
extern _Thread_local int vlog_inside;                                 /* this thread is in the logging code: what is logged now is dropped */
#if defined(VCOL_LOG_LEAKS) || defined(VCOL_LOG_RACE)
void vcol_data_hexdump(int level, int subsystem, const char *label, const void *p, size_t n);      /* test builds only; at most 256 bytes */
#endif
#endif
