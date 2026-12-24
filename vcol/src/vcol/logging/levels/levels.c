/* levels.c */
#include "levels.h"

uint8_t vcol_log_open[VCOL_SUB_MOST];
static const char *const vlog_levels[] = {"unset", "trace", "debug", "info", "warn", "error", "fatal", "off"};
static const char *const vlog_subs[VCOL_SUBS] = {"core", "reader", "writer", "safe", "sign", "seal", "utils", "db", "wal", "sql", "mongo", "redis", "import", "export", "port", "log"};

const char *vcol_log_level_name(int l) { return l < 0 || l > VCOL_LVL_OFF ? "unset" : vlog_levels[l]; }
const char *vcol_log_subsystem_name(int s) { return s < 0 || s >= VCOL_SUBS ? "other" : vlog_subs[s]; }
const char *vcol_log_level_colour(int l) {
    static const char *const c[] = {"", "\x1b[90m", "\x1b[36m", "\x1b[32m", "\x1b[33m", "\x1b[31m", "\x1b[1;31m", ""};
    return l < 0 || l > VCOL_LVL_OFF ? "" : c[l];
}
static int vlog_same(const char *s, size_t n, const char *t) {
    for (size_t k = 0; k < n; k++) { char c = s[k]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (!t[k] || c != t[k]) return 0; }
    return !t[n];
}
int vcol_log_level_from(const char *s, size_t n) {
    for (int k = 1; k <= VCOL_LVL_OFF; k++) if (vlog_same(s, n, vlog_levels[k])) return k;
    return vlog_same(s, n, "warning") ? VCOL_LVL_WARN : 0;
}
int vcol_log_subsystem_from(const char *s, size_t n) {
    for (int k = 0; k < VCOL_SUBS; k++) if (vlog_same(s, n, vlog_subs[k])) return k;
    return -1;
}

void vcol_log_set_level(int sub, int level) {
    if (level < VCOL_LVL_TRACE || level > VCOL_LVL_OFF || sub >= VCOL_SUB_MOST) return;
    uint8_t open = (uint8_t)(VCOL_LVL_OFF - level);
    if (sub >= 0) __atomic_store_n(&vcol_log_open[sub], open, __ATOMIC_RELAXED);
    else for (int k = 0; k < VCOL_SUB_MOST; k++) __atomic_store_n(&vcol_log_open[k], open, __ATOMIC_RELAXED);
}
int vcol_log_get_level(int sub) { return sub < 0 || sub >= VCOL_SUB_MOST ? VCOL_LVL_OFF : VCOL_LVL_OFF - __atomic_load_n(&vcol_log_open[sub], __ATOMIC_RELAXED); }
void vcol_log_all_off(void) { for (int k = 0; k < VCOL_SUB_MOST; k++) __atomic_store_n(&vcol_log_open[k], 0, __ATOMIC_RELAXED); }

/* read whole before anything is changed: a bad text changes nothing */
int vcol_log_levels(const char *text, char *err, size_t errlen) {
    int want[VCOL_SUB_MOST] = {0};
    if (!text) { if (err && errlen) snprintf(err, errlen, "no levels"); return VU_E_ARG; }
    for (const char *p = text; *p;) {
        size_t n = strcspn(p, ","), a = 0, z = n;
        while (a < z && p[a] == ' ') a++;
        while (z > a && p[z - 1] == ' ') z--;
        const char *eq = (const char *)memchr(p + a, '=', z - a);
        int sub = eq ? vcol_log_subsystem_from(p + a, (size_t)(eq - (p + a))) : -1;
        const char *l = eq ? eq + 1 : p + a;
        int level = vcol_log_level_from(l, (size_t)(p + z - l));
        if (!level || (eq && sub < 0)) {
            if (err && errlen) snprintf(err, errlen, "'%.*s' is not a level or subsystem=level", (int)(z - a > 60 ? 60 : z - a), p + a);
            return VU_E_ARG;
        }
        if (sub >= 0) want[sub] = level;
        else for (int k = 0; k < VCOL_SUB_MOST; k++) want[k] = level;
        p += n; if (*p) p++;
    }
    for (int k = 0; k < VCOL_SUB_MOST; k++) if (want[k]) vcol_log_set_level(k, want[k]);
    return 0;
}
