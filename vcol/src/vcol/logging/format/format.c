/* format.c */
#include "format.h"
#include "../data/data.h"
#include "../levels/levels.h"

typedef struct { char *p; size_t n, cap; int full; } FmtOut;
static void fo_put(FmtOut *o, const char *s, size_t n) {
    if (o->full || n > o->cap - o->n) { o->full = 1; return; }
    memcpy(o->p + o->n, s, n); o->n += n;
}
static void fo_text(FmtOut *o, const char *s) { fo_put(o, s, strlen(s)); }
static void fo_u64(FmtOut *o, uint64_t v) { char t[24]; int n = snprintf(t, sizeof t, "%llu", (unsigned long long)v); fo_put(o, t, (size_t)n); }
static void fo_i64(FmtOut *o, int64_t v) { char t[24]; int n = snprintf(t, sizeof t, "%lld", (long long)v); fo_put(o, t, (size_t)n); }

void vcol_civil(int64_t z, int *y, unsigned *m, unsigned *d) {        /* the Gregorian calendar, in eras of 400 years that begin in March */
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1; *m = mp < 10 ? mp + 3 : mp - 9; *y = (int)(yoe + era * 400) + (*m <= 2);
}
int64_t vcol_days(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400), doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
void vcol_time_text(uint64_t ns, char out[28]) {
    int y; unsigned m, d;
    uint64_t us = ns / 1000, s = us / 1000000, t = s % 86400;
    char b[64];
    vcol_civil((int64_t)(s / 86400), &y, &m, &d);
    snprintf(b, sizeof b, "%04d-%02u-%02uT%02u:%02u:%02u.%06uZ", y % 10000, m, d, (unsigned)(t / 3600), (unsigned)(t / 60 % 60), (unsigned)(t % 60), (unsigned)(us % 1000000));
    memcpy(out, b, 27); out[27] = 0;
}

/* length of the character at p, its code in *c; 0: not UTF-8 */
static uint32_t fo_char(const uint8_t *p, size_t n, uint32_t *c) {
    uint32_t x = p[0], l = x < 0x80 ? 1 : x >= 0xC2 && x < 0xE0 ? 2 : (x & 0xF0) == 0xE0 ? 3 : x >= 0xF0 && x < 0xF5 ? 4 : 0;
    if (!l || l > n) return 0;
    uint32_t v = l == 1 ? x : x & (0x7Fu >> l);
    for (uint32_t k = 1; k < l; k++) { if ((p[k] & 0xC0) != 0x80) return 0; v = v << 6 | (p[k] & 0x3F); }
    if ((l == 3 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) || (l == 4 && (v < 0x10000 || v > 0x10FFFF))) return 0;
    *c = v;
    return l;
}
/* control characters, line ends of Unicode, and signs that change the order in which text is shown */
static int fo_unsafe(uint32_t c) { return c < 32 || (c >= 0x7F && c < 0xA0) || c == 0x200E || c == 0x200F || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF || c == 0x061C; }
/* quote: 0: as it stands in a line of text; 1: between " in logfmt; 2: in a JSON string */
static void fo_escaped(FmtOut *o, const char *s, size_t n, int quote) {
    const uint8_t *p = (const uint8_t *)s;
    size_t from = 0;
    char t[16];
    for (size_t k = 0; k < n;) {
        uint32_t c = 0, l = fo_char(p + k, n - k, &c);
        if (l && !fo_unsafe(c) && c != '\\' && !(quote && c == '"')) { k += l; continue; }
        fo_put(o, s + from, k - from);
        if (!l) { if (quote == 2) fo_text(o, "\\ufffd"); else { snprintf(t, sizeof t, "\\x%02x", p[k]); fo_text(o, t); } l = 1; }
        else if (c == '\\' || c == '"') { t[0] = '\\'; t[1] = (char)c; fo_put(o, t, 2); }
        else if (c == '\n') fo_text(o, "\\n");
        else if (c == '\t') fo_text(o, "\\t");
        else if (c == '\r') fo_text(o, "\\r");
        else { snprintf(t, sizeof t, "\\u%04x", (unsigned)(c & 0xFFFF)); fo_text(o, t); }      /* none of them is above U+FFFF */
        k += l; from = k;
    }
    fo_put(o, s + from, n - from);
}
static void fo_json(FmtOut *o, const char *s, size_t n) { fo_put(o, "\"", 1); fo_escaped(o, s, n, 2); fo_put(o, "\"", 1); }
static void fo_value(FmtOut *o, const char *s, size_t n) {              /* logfmt, and the fields in text */
    size_t k = 0;
    while (k < n && ((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'A' && s[k] <= 'Z') || (s[k] >= 'a' && s[k] <= 'z') || (s[k] && strchr("._:/+-#@%,", s[k])))) k++;
    if (n && k == n) { fo_put(o, s, n); return; }
    fo_put(o, "\"", 1); fo_escaped(o, s, n, 1); fo_put(o, "\"", 1);
}
static void fo_number(FmtOut *o, const vcol_field *f, int json) {
    if (f->type == VCOL_KV_I64) fo_i64(o, f->i);
    else if (f->type == VCOL_KV_U64) fo_u64(o, f->u);
    else if (f->type == VCOL_KV_BOOL) fo_text(o, f->b ? "true" : "false");
    else if (f->d != f->d || f->d > 1.7976931348623157e308 || f->d < -1.7976931348623157e308) fo_text(o, json ? "null" : f->d != f->d ? "nan" : f->d > 0 ? "inf" : "-inf");
    else { char t[40]; int n = snprintf(t, sizeof t, "%.17g", f->d); for (int k = 0; k < n; k++) if (t[k] == ',') t[k] = '.'; fo_put(o, t, (size_t)n); }      /* a locale may write a comma */
}
static const char *fo_base(const char *path) { const char *b = path ? path : ""; for (const char *p = b; *p; p++) if (*p == '/' || *p == '\\') b = p + 1; return b; }
static void fo_id(FmtOut *o, uint64_t v) { char t[20]; snprintf(t, sizeof t, "%016llx", (unsigned long long)v); fo_put(o, t, 16); }

static void fo_as_text(FmtOut *o, const vcol_log_record *r, int colour, int logfmt) {
    char t[28];
    vcol_field f;
    uint32_t at = 0;
    vcol_time_text(r->wall_ns, t);
    if (logfmt) {
        fo_text(o, "time="); fo_text(o, t); fo_text(o, " level="); fo_text(o, vcol_log_level_name(r->level)); fo_text(o, " sub="); fo_text(o, vcol_log_subsystem_name(r->subsystem));
        fo_text(o, " seq="); fo_u64(o, r->seq); fo_text(o, " msg="); fo_value(o, r->text, r->msg_len);
    } else {
        fo_text(o, t); fo_put(o, " ", 1);
        if (colour) fo_text(o, vcol_log_level_colour(r->level));
        char l[24]; snprintf(l, sizeof l, "%-5s", vcol_log_level_name(r->level)); fo_text(o, l);
        if (colour) fo_text(o, "\x1b[0m");
        snprintf(l, sizeof l, " %-7s", vcol_log_subsystem_name(r->subsystem)); fo_text(o, l);
        fo_escaped(o, r->text, r->msg_len, 0);
        if (r->flags & VCOL_REC_CUT) fo_text(o, "...");
        if (r->fields_len) fo_put(o, " ", 1);
    }
    while (vcol_fields_next(r, &at, &f)) {
        fo_put(o, " ", 1);
        for (uint32_t k = 0; k < f.key_len; k++) { char c = f.key[k]; if ((uint8_t)c <= 32 || c == '=' || c == '"' || c == 127 || (uint8_t)c >= 128) c = '_'; fo_put(o, &c, 1); }
        fo_put(o, "=", 1);
        if (f.type == VCOL_KV_STR) fo_value(o, f.s, f.n); else fo_number(o, &f, 0);
    }
    if (r->code) { fo_text(o, " code="); fo_value(o, vu_error_name(r->code), strlen(vu_error_name(r->code))); }
    if (r->sys_errno) { fo_text(o, " errno="); fo_i64(o, r->sys_errno); }
    if (r->trace_id) { fo_text(o, " trace="); fo_id(o, r->trace_id); fo_text(o, " span="); fo_id(o, r->span_id); }
    if (r->file && (logfmt || r->level >= VCOL_LVL_WARN || r->level <= VCOL_LVL_DEBUG)) { fo_text(o, " at="); fo_value(o, fo_base(r->file), strlen(fo_base(r->file))); fo_put(o, ":", 1); fo_u64(o, r->line); }
    if (r->flags) fo_text(o, " cut=true");
}
static void fo_fields(FmtOut *o, const vcol_log_record *r) {
    vcol_field f;
    uint32_t at = 0;
    fo_put(o, "{", 1);
    for (int first = 1; vcol_fields_next(r, &at, &f); first = 0) {
        if (!first) fo_put(o, ",", 1);
        fo_json(o, f.key, f.key_len); fo_put(o, ":", 1);
        if (f.type == VCOL_KV_STR) fo_json(o, f.s, f.n); else fo_number(o, &f, 1);
    }
    fo_put(o, "}", 1);
}
static void fo_as_json(FmtOut *o, const vcol_log_record *r) {
    char t[28];
    vcol_field f;
    uint32_t at = 0;
    vcol_time_text(r->wall_ns, t);
    fo_text(o, "{\"time\":\""); fo_text(o, t); fo_text(o, "\",\"seq\":"); fo_u64(o, r->seq);
    fo_text(o, ",\"level\":\""); fo_text(o, vcol_log_level_name(r->level)); fo_text(o, "\",\"sub\":\""); fo_text(o, vcol_log_subsystem_name(r->subsystem));
    fo_text(o, "\",\"msg\":"); fo_json(o, r->text, r->msg_len);
    if (r->code) { fo_text(o, ",\"code\":\""); fo_text(o, vu_error_name(r->code)); fo_text(o, "\""); }
    if (r->sys_errno) { fo_text(o, ",\"errno\":"); fo_i64(o, r->sys_errno); }
    if (r->file) { fo_text(o, ",\"file\":"); fo_json(o, fo_base(r->file), strlen(fo_base(r->file))); fo_text(o, ",\"line\":"); fo_u64(o, r->line); }
    if (r->func) { fo_text(o, ",\"func\":"); fo_json(o, r->func, strlen(r->func)); }
    fo_text(o, ",\"pid\":"); fo_u64(o, r->pid); fo_text(o, ",\"tid\":"); fo_u64(o, r->tid);
    if (r->trace_id) { fo_text(o, ",\"trace\":\""); fo_id(o, r->trace_id); fo_text(o, "\",\"span\":\""); fo_id(o, r->span_id); fo_text(o, "\""); }
    if (r->flags) fo_text(o, ",\"cut\":true");
    if (vcol_fields_next(r, &at, &f)) { fo_text(o, ",\"fields\":"); fo_fields(o, r); }
    fo_put(o, "}", 1);
}
size_t vlog_fields_json(const vcol_log_record *r, char *out, size_t cap) {
    FmtOut o = {out, 0, cap, 0};
    if ((uint32_t)r->msg_len + r->fields_len > VCOL_LOG_TEXT) return 0;
    fo_fields(&o, r);
    return o.full ? 0 : o.n;
}
int64_t vcol_log_format(const vcol_log_record *r, int format, int colour, char *out, size_t cap) {
    if (!r || !out || cap < 2 || (uint32_t)r->msg_len + r->fields_len > VCOL_LOG_TEXT) return VU_E_ARG;
    FmtOut o = {out, 0, cap - 2, 0};                                   /* room for the line end and the zero */
    if (format == VCOL_FMT_JSON) fo_as_json(&o, r); else fo_as_text(&o, r, colour, format == VCOL_FMT_LOGFMT);
    if (o.full) { out[0] = 0; return VU_E_LIMIT; }
    out[o.n++] = '\n'; out[o.n] = 0;
    return (int64_t)o.n;
}
size_t vlog_json_quote(const char *s, size_t n, char *out, size_t cap) {
    FmtOut o = {out, 0, cap, 0};
    fo_json(&o, s, n);
    return o.full ? 0 : o.n;
}
