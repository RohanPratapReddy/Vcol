/* data.c */
#include "data.h"
#include "../telemetry/telemetry.h"
#if defined(__linux__)
#include <sys/auxv.h>
#elif defined(__FreeBSD__) || defined(__DragonFly__)
#include <pthread_np.h>
#endif

_Thread_local int vlog_inside;
int vlog_running;

int vcol_hide_names;
static uint8_t vlog_name_key[32];

void vcol_name_key(void) { if (v9_random_bytes(vlog_name_key, 32)) { uint64_t x = (uint64_t)time(NULL) * 0x9E3779B97F4A7C15ull ^ (uint64_t)v9_getpid(); memcpy(vlog_name_key, &x, 8); } }
void vcol_name_hidden(const char *s, char out[20]) {
    uint8_t m[64], d[32];
    memcpy(m, vlog_name_key, 32);
    v9_sha256((const uint8_t *)s, strlen(s), m + 32);
    v9_sha256(m, 64, d);
    out[0] = '#';
    for (int k = 0; k < 8; k++) snprintf(out + 1 + 2 * k, 3, "%02x", d[k]);
}

/* the longest start of s, n bytes at most, that does not end inside a character */
static uint32_t vlog_whole(const char *s, uint32_t len, uint32_t n) {
    if (len <= n) return len;
    uint32_t k = n;
    while (k && n - k < 3 && ((uint8_t)s[k] & 0xC0) == 0x80) k--;
    return ((uint8_t)s[k] & 0xC0) == 0x80 ? n : k;
}
void vcol_fields_put(vcol_log_record *r, const vcol_kv *kv, uint32_t n) {
    char *e = r->text + r->msg_len;
    uint32_t at = r->fields_len, room = (uint32_t)(VCOL_LOG_TEXT - r->msg_len);
    for (uint32_t k = 0; k < n; k++) {
        const vcol_kv *f = &kv[k];
        const char *key = f->key ? f->key : "?", *s = NULL;
        char h[20];
        uint32_t kl = (uint32_t)strlen(key), need, sl = 0;
        uint8_t type = (uint8_t)f->type;
        if (kl > 60) kl = vlog_whole(key, kl, 60);
        switch (f->type) {
        case VCOL_KV_NAME: case VCOL_KV_STR:
            s = f->v.s ? f->v.s : "";
            if (f->type == VCOL_KV_NAME && __atomic_load_n(&vcol_hide_names, __ATOMIC_RELAXED)) { vcol_name_hidden(s, h); s = h; }
            type = VCOL_KV_STR;
            sl = (uint32_t)strnlen(s, VCOL_LOG_TEXT); need = 2 + sl; break;
        case VCOL_KV_I64: case VCOL_KV_U64: case VCOL_KV_F64: need = 8; break;
        case VCOL_KV_BOOL: need = 1; break;
        default: continue;
        }
        if (at + 2 + kl + need > room) {
            r->flags |= VCOL_REC_FIELDS_CUT;
            if (!s || at + 2 + kl + 2 + 8 > room) continue;            /* a start of a text is worth something, half a number is not */
            sl = vlog_whole(s, sl, room - at - 4 - kl);
        }
        e[at++] = (char)type; e[at++] = (char)kl;
        memcpy(e + at, key, kl); at += kl;
        if (s) { uint16_t l = (uint16_t)sl; memcpy(e + at, &l, 2); memcpy(e + at + 2, s, sl); at += 2 + sl; }
        else if (f->type == VCOL_KV_BOOL) e[at++] = f->v.b != 0;
        else {
            if (f->type == VCOL_KV_I64) memcpy(e + at, &f->v.i, 8); else if (f->type == VCOL_KV_U64) memcpy(e + at, &f->v.u, 8); else memcpy(e + at, &f->v.d, 8);
            at += 8;
        }
    }
    r->fields_len = (uint16_t)at;
}
int vcol_fields_next(const vcol_log_record *r, uint32_t *at, vcol_field *o) {
    if ((uint32_t)r->msg_len + r->fields_len > VCOL_LOG_TEXT) return 0;
    const char *e = r->text + r->msg_len;
    uint32_t n = r->fields_len, k = *at;
    memset(o, 0, sizeof *o);
    if (k > n || n - k < 2) return 0;
    o->type = (uint8_t)e[k]; o->key_len = (uint8_t)e[k + 1]; k += 2;
    if (o->key_len > n - k) return 0;
    o->key = e + k; k += o->key_len;
    if (o->type == VCOL_KV_STR) {
        uint16_t l;
        if (n - k < 2) return 0;
        memcpy(&l, e + k, 2); k += 2;
        if (l > n - k) return 0;
        o->s = e + k; o->n = l; k += l;
    } else if (o->type == VCOL_KV_BOOL) {
        if (n - k < 1) return 0;
        o->b = e[k++] != 0;
    } else if (o->type == VCOL_KV_I64 || o->type == VCOL_KV_U64 || o->type == VCOL_KV_F64) {
        if (n - k < 8) return 0;
        if (o->type == VCOL_KV_I64) memcpy(&o->i, e + k, 8); else if (o->type == VCOL_KV_U64) memcpy(&o->u, e + k, 8); else memcpy(&o->d, e + k, 8);
        k += 8;
    } else return 0;
    *at = k;
    return 1;
}
uint64_t vlog_mono_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
uint64_t vlog_wall_ns(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
uint32_t vlog_tid(void) {
#if defined(_WIN32)
    return (uint32_t)GetCurrentThreadId();
#else
    static _Thread_local uint32_t tid; static _Thread_local int pid;
    int p = v9_getpid();
    if (tid && pid == p) return tid;                                   /* the child of a fork has another one */
#if defined(__linux__)
    tid = (uint32_t)syscall(SYS_gettid);
#elif defined(__APPLE__)
    uint64_t t = 0; pthread_threadid_np(NULL, &t); tid = (uint32_t)t;
#elif defined(__FreeBSD__) || defined(__DragonFly__)
    tid = (uint32_t)pthread_getthreadid_np();
#else
    tid = (uint32_t)((uintptr_t)pthread_self() >> 4) | 1u;             /* a number that differs, if not the one of the system */
#endif
    pid = p;
    return tid;
#endif
}
const char *vlog_env(const char *name) {
#if defined(__linux__)
    if (getauxval(AT_SECURE)) return NULL;
#elif !defined(_WIN32)
    if (issetugid()) return NULL;
#endif
    const char *s = getenv(name);
    return s && *s ? s : NULL;
}

void vlog_record_start(vcol_log_record *r, const VlogPlace *at) {
    static uint64_t seq;
    memset(r, 0, offsetof(vcol_log_record, text));
    r->wall_ns = vlog_wall_ns(); r->mono_ns = vlog_mono_ns();
    r->seq = __atomic_add_fetch(&seq, 1, __ATOMIC_RELAXED);
    vlog_trace_get(&r->trace_id, &r->span_id);
    r->pid = (uint32_t)v9_getpid(); r->tid = vlog_tid();
    r->code = at->code; r->sys_errno = at->sys_errno;
    r->file = at->file; r->func = at->func; r->line = at->line;
    r->level = (uint16_t)at->level; r->subsystem = (uint16_t)(at->subsystem >= 0 && at->subsystem < VCOL_SUB_MOST ? at->subsystem : VCOL_SUB_CORE);
}
void vlog_record_text(vcol_log_record *r, const char *format, va_list ap) {
    int n = vsnprintf(r->text, VCOL_LOG_TEXT, format, ap);
    if (n < 0) { memcpy(r->text, "(message lost)", 14); n = 14; }
    if (n >= VCOL_LOG_TEXT) {                                          /* it was cut after VCOL_LOG_TEXT - 1 bytes, maybe inside a character */
        r->flags |= VCOL_REC_CUT;
        uint32_t k = VCOL_LOG_TEXT - 1, back = 0;
        while (back < 3 && ((uint8_t)r->text[k - 1 - back] & 0xC0) == 0x80) back++;
        uint8_t c = (uint8_t)r->text[k - 1 - back];
        uint32_t want = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        n = (int)(want > back ? k - 1 - back : k);
    }
    r->msg_len = (uint16_t)n;
}
void vlog_record_say(vcol_log_record *r, const char *format, ...) { va_list ap; va_start(ap, format); vlog_record_text(r, format, ap); va_end(ap); }

#if defined(VCOL_LOG_LEAKS) || defined(VCOL_LOG_RACE)
void vcol_data_hexdump(int level, int sub, const char *label, const void *p, size_t n) {
    char t[2 * 256 + 1];
    size_t m = n > 256 ? 256 : n;
    if (!VCOL_LOG_ON(sub, level)) return;
    for (size_t k = 0; k < m; k++) snprintf(t + 2 * k, 3, "%02x", ((const uint8_t *)p)[k]);
    t[2 * m] = 0;
    vcol_kv kv[] = {{"bytes", VCOL_KV_U64, {.u = n}}, {"hex", VCOL_KV_STR, {.s = t}}};
    vcol_log_fields(level, sub, label, kv, 2);
}
#endif
