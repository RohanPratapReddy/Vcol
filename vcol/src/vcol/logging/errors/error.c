/* error.c */
#include "error.h"
#include "../data/data.h"

#define VLOG_CAUSES 4
int vcol_error_texts;
typedef struct { int code, e; const char *file; uint32_t line; } VlogCause;
static _Thread_local struct { VlogCause c[VLOG_CAUSES]; int n; } vlog_chain;

void vcol_error_push(int code, int e, const char *file, uint32_t line) {
    if (vlog_chain.n < VLOG_CAUSES) vlog_chain.c[vlog_chain.n++] = (VlogCause){code, e, file, line};      /* the first ones say more than the last */
}
void vcol_error_clear(void) { vlog_chain.n = 0; }

const char *vcol_errno_text(int e, char *out, size_t n) {
    if (!n) return "";
    out[0] = 0;
#if defined(_WIN32)
    if (strerror_s(out, n, e)) snprintf(out, n, "error %d", e);
    return out;
#elif defined(__GLIBC__) && defined(_GNU_SOURCE)
    return strerror_r(e, out, n);                                      /* this one may give a text of its own */
#else
    if (strerror_r(e, out, n)) snprintf(out, n, "error %d", e);
    return out;
#endif
}
void vlog_error(int sub, int code, int e, const char *text, const vcol_kv *more, uint32_t nmore, const char *file, uint32_t line, const char *func) {
    static const char *const names[VLOG_CAUSES] = {"cause1", "cause2", "cause3", "cause4"};
    char where[VLOG_CAUSES][96], why[128];
    vcol_kv kv[VLOG_CAUSES + 2 + 4];
    uint32_t n = 0;
    for (; n < nmore && n < 4; n++) kv[n] = more[n];
    if (text && *text && __atomic_load_n(&vcol_error_texts, __ATOMIC_RELAXED)) kv[n++] = (vcol_kv){"text", VCOL_KV_STR, {.s = text}};
    if (e) kv[n++] = (vcol_kv){"system", VCOL_KV_STR, {.s = vcol_errno_text(e, why, sizeof why)}};
    for (int k = 0; k < vlog_chain.n; k++) {
        const VlogCause *c = &vlog_chain.c[k];
        const char *b = c->file ? c->file : "";
        for (const char *p = b; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
        snprintf(where[k], sizeof where[k], "%s at %.40s:%u, errno %d", vu_error_name(c->code), b, (unsigned)c->line, c->e);
        kv[n++] = (vcol_kv){names[k], VCOL_KV_STR, {.s = where[k]}};
    }
    vlog_chain.n = 0;
    VlogPlace at = {VCOL_LVL_ERROR, sub, file, line, func, code, e};
    vlog_write_text(&at, kv, n, "failed: %s", vu_error_name(code));
}
void vcol_log_error(int sub, int code, int e, const char *text, const char *file, uint32_t line, const char *func) { vlog_error(sub, code, e, text, NULL, 0, file, line, func); }
#undef VLOG_CAUSES
