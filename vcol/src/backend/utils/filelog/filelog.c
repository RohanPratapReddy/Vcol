/* filelog.c: filelog.h says what it is for. logging/hooks.h calls flg_saw at the end of each call of a program that names a file */
#include "filelog.h"
#define FLG_NAMES " do path limit level from to "
enum { FLG_BLOCK = 80, FLG_RECORD = 16, FLG_OFF = 464, FLG_PIECE = 64 << 10, FLG_ROOM = 1 << 20, FLG_FILES = 256 };
#define FLG_MOST ((uint64_t)sys_setting_num("fileLog.maxMb", 16) << 20)
#define FLG_LEFT (FLG_MOST / 4 * 3)                                        /* so much stays when it was larger than that */
#define FLG_READ (32ull << 20)
#define FLG_DAYS (uint64_t)sys_setting_num("fileLog.keepDays", 30)
#define FLG_WAIT 5.0
enum { FLG_INFO = 1, FLG_WARN = 2, FLG_ERROR = 3 };
static const char *const flg_level[] = {"", "info", "warning", "error"};
/* what waits for one file. All under flg_mu, which is never held while a file is touched */
typedef struct FlgFile { struct FlgFile *next; char *path; int on, busy; double looked, due; WJBuf b; uint32_t n; uint8_t levels; int64_t first, last; } FlgFile;
static FlgFile *flg_all; static uint32_t flg_nall;
static pthread_mutex_t flg_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t flg_cv = PTHREAD_COND_INITIALIZER;
static uint32_t flg_change;                                           /* one more whenever this program switches a log on: what threads remember is over then */
static WkTask *flg_task; static int flg_state;                        /* 1: the task is there */
static _Thread_local int flg_inside;                                  /* nothing in here is an event */

static char *flg_name(const char *path) { return vu_join(path, ".log"); }
static void flg_seal(uint8_t *b, const uint8_t before[32], uint32_t n) {      /* b: a block, n stored bytes */
    Sha s; sha_init_big(&s); sha_update(&s, before, 32); sha_update(&s, b, 48); sha_update(&s, b + FLG_BLOCK, n); sha_final(&s, b + 48);
}
static int flg_header(uint8_t h[VCOL_HDR_SIDE], const char *path, uint64_t rev, int off) {      /* h: zeros, or the one before: its uid stays */
    HdrOf of; memset(&of, 0, sizeof of); (void)hdr_of_path(path, &of);
    uint8_t own[VCOL_UID_LEN]; memcpy(own, h + VCOL_OFF_UID, sizeof own); memset(h, 0, VCOL_HDR_SIDE);
    memcpy(h, VCOL_HDR_MAGIC, VCOL_HDR_MAGIC_LEN); memcpy(h + VCOL_HDR_MAGIC_LEN, VCOL_HDR_VERSION, VCOL_HDR_VERSION_LEN);
    h[VCOL_OFF_FLAGS] = VCOL_F_LOG; h[VCOL_OFF_STATE] = VCOL_S_NEW | VCOL_S_GROWS | VCOL_S_IDENT; h[VCOL_OFF_MAY] = VCOL_MAY_ALL; h[VCOL_OFF_SORT] = VCOL_SORT_LOG;
    memcpy(h + VCOL_OFF_UID, own, sizeof own); memcpy(h + VCOL_OFF_OF, of.uid, VCOL_UID_LEN);
    hdr_p64(h + VCOL_OFF_SIDE, rev); hdr_p64(h + VCOL_OFF_SIDE + 8, (uint64_t)vu_now_ms()); h[FLG_OFF] = off ? 1 : 0;
    if (vcf_no_uid(own) && hdr_uid_make(h, VCOL_HDR_SIDE)) return -1;
    hdr_digest(h, VCOL_HDR_SIDE, h + VCOL_OFF_HDR_SHA); return 0;
}
/* all of it, looked at. 0: *b with n bytes, free(); 1: there is none */
static int flg_read(const char *log, uint8_t **b, uint64_t *n, VcolSafeLog *l, char *err, size_t errlen) {
    V9Stat st; char why[300] = ""; *b = NULL; memset(l, 0, sizeof *l); if (v9_stat(log, &st)) return errno == ENOENT ? 1 : VU_SYS(log);
    if (!(*b = vd_slurp(log, FLG_READ, n, err, errlen))) return vu_classify(0, err);
    if (!vcol_safe_filelog(*b, (size_t)*n, l, why, sizeof why)) return VU_OK;
    free(*b); *b = NULL; return vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s", log, why);
}
/* The log anew: the good blocks of b from `from` on, behind a new header. add: one more, or NULL */
static int flg_write(const char *path, const char *log, const uint8_t *b, const VcolSafeLog *l, uint64_t from, int off, const WJBuf *add, char *err, size_t errlen) {
    uint8_t h[VCOL_HDR_SIDE] = {0}; WJBuf w = {0}; uint8_t last[32]; int rc = VU_OK; if (b) memcpy(h, b, sizeof h);
    if (flg_header(h, path, b ? hdr_g64(b + VCOL_OFF_SIDE) + 1 : 1, off)) return vu_fail(err, errlen, VU_E_IO, "no random bytes for a uid");
    wjb_put(&w, h, sizeof h); memcpy(last, h + VCOL_OFF_HDR_SHA, 32); if (b && l->end > from) wjb_put(&w, b + from, (size_t)(l->end - from));
    if (add) wjb_put(&w, add->p, add->n);
    for (uint64_t at = VCOL_HDR_SIDE; at < w.n;) { const uint32_t n = box_g32(w.p + at + 36); flg_seal(w.p + at, last, n); memcpy(last, w.p + at + 48, 32); at += FLG_BLOCK + (((uint64_t)n + 7) & ~7ull); }
    VcolSafeLog is; char why[300] = ""; if (vcol_safe_filelog(w.p, (size_t)w.n, &is, why, sizeof why) || !is.whole) rc = vu_fail(err, errlen, VU_E_DATA, "%s: this log cannot be written: %s", log, *why ? why : "a block is wrong");
    char *tmp = rc ? NULL : tmp_name(log, "stage"); if (!rc && !tmp) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if (!rc) {
        const int fd = v9_open(tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644); if (fd < 0 || wall(fd, w.p, w.n, 0) || v9_fsync(fd)) rc = VU_SYS(tmp);
        if (fd >= 0) v9_close_fd(fd);
        if (!rc && v9_rename_replace(tmp, log)) rc = VU_SYS(log);
        if (rc) v9_unlink(tmp);
    }
    free(tmp); free(w.p); return rc;
}
/* records -> a block, but for the digest of the one before it */
static void flg_block(const uint8_t *p, uint64_t n, uint32_t count, uint64_t number, int64_t first, int64_t last, uint8_t levels, WJBuf *o) {
    static const uint8_t zero[8]; const size_t room = ZSTD_compressBound((size_t)n); uint8_t *z = (uint8_t *)edit_xmalloc(room), h[FLG_BLOCK] = {0}; size_t m = ZSTD_compress(z, room, p, (size_t)n, 3); const int packed = !ZSTD_isError(m) && m < n; if (!packed) m = (size_t)n;
    memcpy(h, "VLG1", 4); p32(h + 4, count); hdr_p64(h + 8, number); hdr_p64(h + 16, (uint64_t)first); hdr_p64(h + 24, (uint64_t)last); p32(h + 32, (uint32_t)n); p32(h + 36, (uint32_t)m); h[40] = levels;
    wjb_put(o, h, sizeof h); wjb_put(o, packed ? z : p, m); wjb_put(o, zero, (8 - m % 8) % 8); free(z);
}
static uint64_t flg_from(const uint8_t *b, const VcolSafeLog *l) {   /* where what stays begins: not older than FLG_DAYS, and not more than FLG_LEFT when there is too much */
    const uint64_t old = (uint64_t)vu_now_ms() - FLG_DAYS * 86400000ull; const int much = l->end > FLG_MOST; uint64_t at = VCOL_HDR_SIDE;
    while (at < l->end && (hdr_g64(b + at + 24) < old || (much && l->end - at > FLG_LEFT))) at += FLG_BLOCK + (((uint64_t)box_g32(b + at + 36) + 7) & ~7ull);
    return at;
}
static int flg_append(const char *path, const WJBuf *rec, uint32_t n, int64_t first, int64_t last, uint8_t levels, char *err, size_t errlen) {
    char *log = flg_name(path); W5Lock k = {-1, -1}; uint8_t *b = NULL; uint64_t size = 0; VcolSafeLog l; WJBuf one = {0};
    int rc = lock_name(log, &k, err, errlen) ? vu_classify(0, err) : flg_read(log, &b, &size, &l, err, errlen);
    if (rc == 1) rc = VU_OK;                                          /* it was discarded meanwhile */
    else if (!rc && !l.off) {
        flg_block(rec->p, rec->n, n, l.next, first, last, levels, &one); const uint64_t from = flg_from(b, &l);
        if (!l.whole || from > VCOL_HDR_SIDE) rc = flg_write(path, log, b, &l, from, 0, &one, err, errlen);      /* damaged: what stands before that goes on */
        else {
            flg_seal(one.p, l.last, box_g32(one.p + 36)); const int fd = v9_open(log, (O_RDWR | O_CLOEXEC) | O_BINARY);
            if (fd < 0 || wall(fd, one.p, one.n, l.end) || v9_fsync(fd)) rc = VU_SYS(log);
            if (fd >= 0) v9_close_fd(fd);
        }
    }
    w5box_unlock(&k); free(b); free(one.p); free(log); return rc;
}

/* ---- what waits */
static FlgFile *flg_find(const char *path) { FlgFile *f = flg_all; while (f && strcmp(f->path, path)) f = f->next; return f; }
static void flg_out(FlgFile *f) {                                     /* flg_mu is held, and let go in between */
    WJBuf b = f->b; const uint32_t n = f->n; const int64_t first = f->first, last = f->last; const uint8_t levels = f->levels; char e[400] = "";
    memset(&f->b, 0, sizeof f->b); f->n = 0; f->levels = 0; f->busy = 1; VCOL_UNLOCK(&flg_mu);
    const int no = errno, code = vt_code, in = vlog_inside; flg_inside++; vlog_inside = 1; const int rc = flg_append(f->path, &b, n, first, last, levels, e, sizeof e); vlog_inside = in; flg_inside--; vt_code = code; errno = no;
    if (rc) VCOL_LOG_WARN(VCOL_SUB_DB, "log of a file: %s", e);
    free(b.p); VCOL_LOCK(&flg_mu, "file log"); f->busy = 0; pthread_cond_broadcast(&flg_cv);
}
static FlgFile *flg_next(int all) { const double now = mono_now(); for (FlgFile *f = flg_all; f; f = f->next) if (f->n && !f->busy && (all || f->due <= now)) return f; return NULL; }
static int64_t flg_step(void *none, char *err, size_t errlen) {
    (void)none; (void)err; (void)errlen; if (wk_stopped()) return 0;
    VCOL_LOCK(&flg_mu, "file log"); FlgFile *f = flg_next(0); int64_t rc = WK_AGAIN;
    if (f) flg_out(f);
    else { double left = 3600; const double now = mono_now(); for (f = flg_all; f; f = f->next) if (f->n && f->due - now < left) left = f->due - now; rc = wk_later(left < 0.001 ? 1 : (uint32_t)(left * 1000) + 1); }
    VCOL_UNLOCK(&flg_mu); return rc;
}
static void flg_all_out(const char *path) {                           /* path NULL: of all files. Also what the task is just writing */
    VCOL_LOCK(&flg_mu, "file log");
    for (;;) {
        FlgFile *f = path ? flg_find(path) : NULL; int busy = 0;
        if (path) { busy = f && f->busy; if (f && (busy || !f->n)) f = NULL; } else { for (f = flg_all; f; f = f->next) busy |= f->busy; f = flg_next(1); }
        if (f) flg_out(f); else if (busy) VCOL_COND_WAIT(&flg_cv, &flg_mu); else break;
    }
    VCOL_UNLOCK(&flg_mu);
}
static void flg_end(void) { if (__atomic_load_n(&flg_state, __ATOMIC_RELAXED)) flg_all_out(NULL); }
#ifndef _WIN32
static void flg_forked(void) { pthread_mutex_init(&flg_mu, NULL); pthread_cond_init(&flg_cv, NULL); flg_all = NULL; flg_nall = 0; flg_task = NULL; flg_state = 0; }      /* what waits is the business of the parent */
#endif
static void flg_watch(void) {
    uint8_t d[32]; Sha s; sha_init_big(&s); sha_final(&s, d);         /* as in cln_watch: libcrypto ends after this */
#ifndef _WIN32
    pthread_atfork(NULL, NULL, flg_forked);
#endif
    vos_at_end(flg_end);
}
static int flg_is_on(const char *path) {                              /* does its log exist, and is it not switched off? Only the first bytes: the one who writes looks at all of it */
    char *log = flg_name(path); uint8_t h[VCOL_HDR_SIDE]; const int fd = v9_open(log, (O_RDONLY | O_CLOEXEC) | O_BINARY); int on = 0; free(log);
    if (fd >= 0) { on = !hdr_rd(fd, h, sizeof h, 0) && vcol_hdr_magic_ok(h) && h[VCOL_OFF_SORT] == VCOL_SORT_LOG && !h[FLG_OFF]; v9_close_fd(fd); }
    return on;
}
static void flg_tell(const char *path, int on) {                      /* this program knows it at once; others within a second */
    if (on) __atomic_add_fetch(&flg_change, 1, __ATOMIC_RELEASE);
    VCOL_LOCK(&flg_mu, "file log"); FlgFile *f = flg_find(path); if (f) { f->on = on; f->looked = mono_now(); if (!on && !f->busy) { free(f->b.p); memset(&f->b, 0, sizeof f->b); f->n = 0; } } VCOL_UNLOCK(&flg_mu);
}
/* The entry of a file whose log is on, with flg_mu held; else NULL, and it is not held */
static FlgFile *flg_get(const char *path) {
    static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, flg_watch);
    VCOL_LOCK(&flg_mu, "file log"); FlgFile *f = flg_find(path);
    if (!f || mono_now() - f->looked > 1) {
        VCOL_UNLOCK(&flg_mu); flg_inside++; const int in = vlog_inside; vlog_inside = 1; const int on = flg_is_on(path); vlog_inside = in; flg_inside--; VCOL_LOCK(&flg_mu, "file log");
        if (!(f = flg_find(path))) {
            for (FlgFile **p = &flg_all; flg_nall >= FLG_FILES && *p;) { FlgFile *x = *p; if (x->n || x->busy) { p = &x->next; continue; } *p = x->next; free(x->path); free(x->b.p); free(x); flg_nall--; }
            f = (FlgFile *)edit_xcalloc(sizeof *f); f->path = v9_strdup(path); f->next = flg_all; flg_all = f; flg_nall++;
        }
        f->on = on; f->looked = mono_now();
    }
    if (f->on) return f;
    VCOL_UNLOCK(&flg_mu); return NULL;
}
/* One call of a program is over. rc: 0 and more: it went well. ns 0: nobody took the time */
static void flg_saw(int op, const char *func, const char *path, int rc, uint64_t rows, uint64_t ns, const char *err) {
    static const char *const did[] = {"opened", "opened", "read", "saved", "saved", "saved", "saved", "saved", "saved", "folded", "command", "imported", "exported"};
    static _Thread_local struct { double until; uint32_t change; char path[240]; } off;      /* the file that this thread was last at, and that has no log */
    const int slow = ns > 1000000000ull; const size_t len = strlen(path);
    if (flg_inside || vlog_inside || (op == VCOL_OP_READ && rc >= 0 && !slow)) return;
    const uint32_t change = __atomic_load_n(&flg_change, __ATOMIC_ACQUIRE);
    if (len < sizeof off.path && off.change == change && !strcmp(off.path, path) && mono_now() < off.until) return;
    if (vt_is(path) || vos_is_temp(path) || len < 6) return;
    const int no = errno, code = vt_code; char full[PATH_MAX]; FlgFile *f = NULL;
    if (v9_realpath(path, full)) f = flg_get(full);
    if (!f) { if (len < sizeof off.path) { memcpy(off.path, path, len + 1); off.until = mono_now() + 1; off.change = change; } errno = no; vt_code = code; return; }
    const int why = rc >= 0 ? 0 : rc < -1 ? rc : vu_classify(0, err), kind = why == VU_E_PERM || why == VU_E_BUSY || why == VU_E_CONFLICT || why == VU_E_ARG || why == VU_E_EXISTS || why == VU_E_NOTFOUND, level = !why ? slow ? FLG_WARN : FLG_INFO : kind ? FLG_WARN : FLG_ERROR;
    const char *what = why ? kind ? "refused" : "failed" : slow ? "slow" : op >= 0 && op < (int)(sizeof did / sizeof *did) ? did[op] : strstr(func, "repair") ? "repaired" : "done";
    const int64_t now = vu_now_ms(); WJBuf t = {0}; uint8_t h[FLG_RECORD] = {0}; vu_s(&t, "{\"event\":"); vu_q(&t, what); vu_s(&t, ",\"call\":"); vu_q(&t, func);
    if (why) { vu_s(&t, ",\"error\":"); vu_q(&t, vu_error_name(why)); }
    if (rows && !why) vu_f(&t, ",\"rows\":%llu", VU_U(rows));
    if (ns) vu_f(&t, ",\"ms\":%.3f", (double)ns / 1e6);
    vu_s(&t, "}"); p32(h, (uint32_t)(FLG_RECORD + t.n)); h[4] = (uint8_t)level; h[6] = (uint8_t)why; h[7] = (uint8_t)((unsigned)why >> 8); hdr_p64(h + 8, (uint64_t)now);
    if (f->b.n + FLG_RECORD + t.n <= FLG_ROOM) {                       /* more than 1 MiB waits only when it cannot be written: then the newest are lost */
        if (!f->n) { f->first = now; f->due = mono_now() + FLG_WAIT; }
        wjb_put(&f->b, h, sizeof h); wjb_put(&f->b, t.p, t.n); f->n++; f->last = now > f->first ? now : f->first; f->levels |= (uint8_t)(1u << level);
    }
    const int soon = level == FLG_ERROR || f->b.n >= FLG_PIECE; if (soon) f->due = 0;
    if (!flg_state) { char e[200]; const WkJob j = {.fn = flg_step, .flags = WK_WAITS | WK_BACK}; flg_state = 1; if (wk_go(&j, &flg_task, e, sizeof e)) flg_task = NULL; }      /* no thread to be had: the end of the program writes it */
    else if (flg_task && (soon || f->n == 1)) wk_kick(flg_task);
    VCOL_UNLOCK(&flg_mu); free(t.p); errno = no; vt_code = code;
}

/* ---- as commands */
static int flg_state_out(const char *log, WJBuf *out, char *err, size_t errlen) {
    uint8_t *b; uint64_t n = 0; VcolSafeLog l; const int rc = flg_read(log, &b, &n, &l, err, errlen); if (rc < 0) return rc;
    if (rc) { vu_s(out, "{\"on\":false,\"exists\":false}"); return VU_OK; }
    vu_f(out, "{\"on\":%s,\"exists\":true,\"records\":%llu,\"blocks\":%llu,\"bytes\":%llu", l.off ? "false" : "true", VU_U(l.records), VU_U(l.blocks), VU_U(n)); uint64_t last = 0;
    for (uint64_t at = VCOL_HDR_SIDE; at < l.end; at += FLG_BLOCK + (((uint64_t)box_g32(b + at + 36) + 7) & ~7ull)) last = hdr_g64(b + at + 24);
    if (l.blocks) vu_f(out, ",\"first\":%llu,\"last\":%llu", VU_U(hdr_g64(b + VCOL_HDR_SIDE + 16)), VU_U(last)); else vu_s(out, ",\"first\":null,\"last\":null");
    vu_f(out, ",\"whole\":%s}", l.whole ? "true" : "false"); free(b); return VU_OK;
}
/* the records of the block at `at`: raw bytes, free(). NULL: they are not what its head says */
static uint8_t *flg_open(const uint8_t *b, uint64_t at) {
    const uint32_t raw = box_g32(b + at + 32), n = box_g32(b + at + 36); uint8_t *o = (uint8_t *)edit_xmalloc(raw + 1u);
    if (n == raw) memcpy(o, b + at + FLG_BLOCK, raw); else if (ZSTD_decompress(o, raw, b + at + FLG_BLOCK, n) != raw) { free(o); return NULL; }
    const uint32_t many = box_g32(b + at + 4); uint64_t to = 0; uint32_t k = 0;
    for (; k < many && to + FLG_RECORD <= raw; k++) {
        const uint32_t len = box_g32(o + to); if (len < FLG_RECORD + 2 || len > raw - to || !o[to + 4] || o[to + 4] > FLG_ERROR) break;
        WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o + to + FLG_RECORD, len - FLG_RECORD); const int ok = x >= 0 && j.node[x].t == WJ_OBJ; wj_free(&j); if (!ok) break;
        to += len;
    }
    if (k == many && to == raw) return o;
    free(o); return NULL;
}
static int flg_list(LpOpt *o, const char *log, WJBuf *out, char *err, size_t errlen) {
    const char *lv = lp_text(o, "level"); const uint64_t most = (uint64_t)lp_in(o, o->x, "limit", 100, 1, 10000); const int64_t from = lp_in(o, o->x, "from", 0, 0, INT64_MAX), to = lp_in(o, o->x, "to", INT64_MAX, 0, INT64_MAX); int least = 1; if (o->rc) return o->rc;
    if (lv) { least = 0; for (int k = 1; k < 4; k++) if (!strcmp(lv, flg_level[k])) least = k; if (!least) return lp_bad(o, "level", "info, warning or error"); }
    uint8_t *b; uint64_t n = 0, left = most; VcolSafeLog l; const int rc = flg_read(log, &b, &n, &l, err, errlen); if (rc < 0) return rc;
    if (rc) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: this file has no log", log);
    uint64_t *at = (uint64_t *)edit_xmalloc((size_t)(l.blocks + 1) * sizeof *at), m = 0; int whole = l.whole, some = 0;
    for (uint64_t p = VCOL_HDR_SIDE; p < l.end; p += FLG_BLOCK + (((uint64_t)box_g32(b + p + 36) + 7) & ~7ull)) at[m++] = p;
    vu_s(out, "{\"records\":[");
    while (m && left) {
        const uint64_t p = at[--m]; if (hdr_g64(b + p + 16) > (uint64_t)to || hdr_g64(b + p + 24) < (uint64_t)from || !(b[p + 40] >> least)) continue;
        uint8_t *r = flg_open(b, p); if (!r) { whole = 0; continue; }
        const uint32_t many = box_g32(b + p + 4); uint32_t *place = (uint32_t *)edit_xmalloc((many + 1ull) * sizeof *place), z = 0; for (uint32_t k = 0; k < many; k++) { place[k] = z; z += box_g32(r + z); }
        for (uint32_t k = many; k-- && left;) {
            const uint8_t *q = r + place[k]; const uint32_t len = box_g32(q); const uint64_t t = hdr_g64(q + 8); if (q[4] < least || t < (uint64_t)from || t > (uint64_t)to) continue;
            vu_f(out, "%s{\"number\":%llu,\"time\":%llu,\"level\":\"%s\",\"code\":%d,", some++ ? "," : "", VU_U(hdr_g64(b + p + 8) + k), VU_U(t), flg_level[q[4]], (int)(int16_t)(q[6] | q[7] << 8)); wjb_put(out, q + FLG_RECORD + 1, len - FLG_RECORD - 1); left--;
        }
        free(place); free(r);
    }
    vu_f(out, "],\"whole\":%s}", whole ? "true" : "false"); free(at); free(b); return VU_OK;
}
static int flg_check(const char *log, char *err, size_t errlen) {     /* for vcol config check */
    uint8_t *b; uint64_t n = 0; VcolSafeLog l; int rc = flg_read(log, &b, &n, &l, err, errlen); if (rc) return rc < 0 ? rc : VU_OK;
    if (!l.whole) rc = vu_fail(err, errlen, VU_E_CORRUPT, "damaged from byte %llu on: what stands before that can be read", VU_U(l.end));
    for (uint64_t p = VCOL_HDR_SIDE; p < l.end && !rc; p += FLG_BLOCK + (((uint64_t)box_g32(b + p + 36) + 7) & ~7ull)) { uint8_t *r = flg_open(b, p); if (!r) rc = vu_fail(err, errlen, VU_E_CORRUPT, "the block at %llu is damaged", VU_U(p)); free(r); }
    free(b); return rc;
}
static int flg_switch(const char *path, const char *log, int off, char *err, size_t errlen) {
    W5Lock k; uint8_t *b = NULL; uint64_t n = 0; VcolSafeLog l; if (lock_name(log, &k, err, errlen)) return vu_classify(0, err);
    int rc = flg_read(log, &b, &n, &l, err, errlen);
    if (rc == 1) rc = off ? VU_OK : flg_write(path, log, NULL, NULL, 0, 0, NULL, err, errlen);
    else if (!rc && l.off != off) rc = flg_write(path, log, b, &l, VCOL_HDR_SIDE, off, NULL, err, errlen);
    w5box_unlock(&k); free(b); return rc;
}
static int flg_do(LpOpt *o, WJBuf *out, char *err, size_t errlen) {
    const char *what = lp_text(o, "do"), *path = lp_text(o, "path"); char full[PATH_MAX], *log; VHead h; int rc = o->rc; if (rc) return rc;
    if (!path || !*path || vt_is(path)) return lp_bad(o, "path", "the path of a file");
    if (!what) what = "state";
    const int on = !strcmp(what, "on"), off = !strcmp(what, "off"), gone = !strcmp(what, "discard"), change = on || off || gone;
    if (!change && strcmp(what, "state") && strcmp(what, "list") && strcmp(what, "flush")) return lp_bad(o, "do", "state, on, off, list, flush or discard");
    if (!v9_realpath(path, full)) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no such file", path);
    if (hdr_head(full, &h) <= 0 || h.history || strlen(full) < 6 || strcmp(full + strlen(full) - 5, ".vcol")) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: only a file NAME.vcol with data has a log", path);
    if (change && vt_tx) return vu_fail(err, errlen, VU_E_ARG, "a change of a file is open in this thread");
    if (on && vfi_protected(full, NULL) == 1) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is encrypted, and a log beside it would not be", path);
    if (change && may_go(full, VCOL_MAY_WRITE, err, errlen)) return VU_E_PERM;
    log = flg_name(full); const int in = vlog_inside; flg_inside++; vlog_inside = 1;
    if (!gone) flg_all_out(full);
    if (on || off) { if (!(rc = flg_switch(full, log, off, err, errlen))) flg_tell(full, on); }
    else if (gone) {
        W5Lock k; flg_tell(full, 0); V9Stat st;
        if (lock_name(log, &k, err, errlen)) rc = vu_classify(0, err);
        else { if (!v9_stat(log, &st)) { if (v9_unlink(log)) rc = VU_SYS(log); else if (vcf_forget(full, 2000) && errno != EBUSY) rc = VU_SYS(log); } w5box_unlock(&k); }
        flg_tell(full, 0);
    }
    if (!rc) rc = !strcmp(what, "list") ? flg_list(o, log, out, err, errlen) : flg_state_out(log, out, err, errlen);
    vlog_inside = in; flg_inside--; free(log); return rc;
}
int vcol_filelog(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    LpOpt o; const uint64_t was = out->n; int rc = lp_open(&o, ask, n, FLG_NAMES, err, errlen); if (!rc) rc = flg_do(&o, out, err, errlen);
    if (rc) out->n = was;
    lp_close(&o); return rc;
}
