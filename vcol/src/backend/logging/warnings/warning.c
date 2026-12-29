/* warning.c */
#include "warning.h"
#include "../data/data.h"

int vlog_warn_pass(vcol_warn_site *w, uint64_t now, uint32_t *left_out) {
    uint64_t start = __atomic_load_n(&w->start_ns, __ATOMIC_RELAXED);
    *left_out = 0;
    if ((!start || now - start > VLOG_WARN_NS) && now >= start && __atomic_compare_exchange_n(&w->start_ns, &start, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        __atomic_store_n(&w->count, 1, __ATOMIC_RELAXED);              /* one thread opens the new ten seconds; its warning is the first in them */
        *left_out = __atomic_exchange_n(&w->left_out, 0, __ATOMIC_RELAXED);
        return 1;
    }
    if (__atomic_load_n(&w->count, __ATOMIC_RELAXED) < VLOG_WARN_MOST && __atomic_add_fetch(&w->count, 1, __ATOMIC_RELAXED) <= VLOG_WARN_MOST) return 1;
    __atomic_fetch_add(&w->left_out, 1, __ATOMIC_RELAXED);
    return 0;
}
void vcol_log_warn_at(vcol_warn_site *w, int sub, const char *file, uint32_t line, const char *func, const char *format, ...) {
    uint32_t left = 0;
    if (!VCOL_LOG_ON(sub, VCOL_LVL_WARN) || (w && !vlog_warn_pass(w, vlog_mono_ns(), &left))) return;
    vcol_kv kv = {"left_out", VCOL_KV_U64, {.u = left}};
    VlogPlace at = {VCOL_LVL_WARN, sub, file, line, func, 0, 0};
    va_list ap;
    va_start(ap, format);
    vlog_write_va(&at, &kv, left ? 1 : 0, format, ap);
    va_end(ap);
}
void vcol_warn_deprecated(const char *name, const char *instead) {
    static uint64_t said[128];                                         /* hashes of names; more than 128 different ones are not said */
    uint64_t h = 14695981039346656037ull;
    if (!name || !VCOL_LOG_ON(VCOL_SUB_CORE, VCOL_LVL_WARN)) return;
    for (const char *p = name; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
    if (!h) h = 1;
    for (int k = 0; k < 128; k++) {
        uint64_t was = 0;
        if (__atomic_compare_exchange_n(&said[k], &was, h, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) break;
        if (was == h) return;
        if (k == 127) return;
    }
    VlogPlace at = {VCOL_LVL_WARN, VCOL_SUB_CORE, __FILE__, __LINE__, __func__, 0, 0};
    vlog_write_text(&at, NULL, 0, "%s is out of date%s%s", name, instead ? ": use " : "", instead ? instead : "");
}
