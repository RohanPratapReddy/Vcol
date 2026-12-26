/* sink.c: the list of outputs, and all of them except the database (db/). */
#include "sink.h"
#include "../data/data.h"
#include "../format/format.h"
#include "../retention/retention.h"
#include "../telemetry/telemetry.h"
#ifndef _WIN32
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <syslog.h>
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#define VLOG_BUF 65536u

int vlog_say(char *err, size_t errlen, int code, const char *format, ...) {
    if (err && errlen) { va_list ap; va_start(ap, format); vsnprintf(err, errlen, format, ap); va_end(ap); }
    return code;
}

/* ================================================================ 1. the list */

VlogSink *vlog_sink_new(const char *name, int level, int format, void *ctx) {
    VlogSink *s = (VlogSink *)calloc(1, sizeof *s);
    if (!s) return NULL;
    snprintf(s->name, sizeof s->name, "%s", name);
    s->level = level; s->format = format; s->ctx = ctx;
    return s;
}
void vlog_sink_free(VlogSink *s) { if (!s) return; if (s->close) s->close(s); free(s); }

int vlog_sinks_add(VlogSinks *l, VlogSink *s, char *err, size_t errlen) {
    int rc = 0;
    pthread_mutex_lock(&l->lock);
    for (uint32_t k = 0; !rc && k < l->n; k++) if (!strcmp(l->s[k]->name, s->name)) rc = vlog_say(err, errlen, VU_E_EXISTS, "there is an output '%s' already", s->name);
    if (!rc && l->n == VLOG_SINKS) rc = vlog_say(err, errlen, VU_E_LIMIT, "a log has at most %d outputs", VLOG_SINKS);
    if (!rc) l->s[l->n++] = s;
    pthread_mutex_unlock(&l->lock);
    if (rc) vlog_sink_free(s);
    return rc;
}
int vlog_sinks_remove(VlogSinks *l, const char *name) {
    VlogSink *s = NULL;
    pthread_mutex_lock(&l->lock);
    for (uint32_t k = 0; k < l->n; k++) if (!strcmp(l->s[k]->name, name)) {
        s = l->s[k];
        memmove(&l->s[k], &l->s[k + 1], (l->n - k - 1) * sizeof l->s[0]);
        l->n--;
        break;
    }
    pthread_mutex_unlock(&l->lock);
    if (!s) return VU_E_NOTFOUND;
    if (s->flush) s->flush(s);
    vlog_sink_free(s);
    return 0;
}
static void vlog_sink_result(VlogSink *s, int failed, uint32_t n) {
    if (!failed) { s->failures = 0; s->told = 0; s->rest_ns = 0; VLOG_ADD(written, n); return; }
    VLOG_ADD(sink_errors, 1); VLOG_ADD(lost, n);
    if (++s->failures < 10) return;
    s->rest_ns = !s->rest_ns ? 1000000000ull : s->rest_ns >= 30000000000ull ? 60000000000ull : s->rest_ns * 2;
    s->rest_until = vlog_mono_ns() + s->rest_ns;
}
static void vlog_sink_give(VlogSink *s, const vcol_log_record *const *r, uint32_t n) {
    const vcol_log_record *mine[VLOG_BATCH];
    uint32_t m = 0;
    for (uint32_t k = 0; k < n; k++) if (r[k]->level >= s->level) mine[m++] = r[k];
    if (!m) return;
    if (s->rest_until && vlog_mono_ns() < s->rest_until) { VLOG_ADD(lost, m); return; }
    s->rest_until = 0;
    vlog_sink_result(s, s->write(s, mine, m), m);
}
void vlog_sinks_write(VlogSinks *l, const vcol_log_record *const *r, uint32_t n) {
    pthread_mutex_lock(&l->lock);
    for (; n; ) {
        uint32_t m = n < VLOG_BATCH ? n : VLOG_BATCH;
        for (uint32_t k = 0; k < l->n; k++) vlog_sink_give(l->s[k], r, m);
        r += m; n -= m;
    }
    for (uint32_t k = 0; k < l->n; k++) {
        VlogSink *s = l->s[k];
        if (s->failures < 10 || s->told) continue;
        s->told = 1;                                                   /* once, until it works again */
        VlogPlace at = {VCOL_LVL_ERROR, VCOL_SUB_LOG, __FILE__, __LINE__, __func__, VU_E_IO, 0};
        vcol_log_record *x = (vcol_log_record *)malloc(sizeof *x);
        if (!x) break;
        vlog_record_start(x, &at);
        vlog_record_say(x, "the output '%s' failed 10 times and rests", s->name);
        const vcol_log_record *one = x;
        for (uint32_t q = 0; q < l->n; q++) if (q != k && !l->s[q]->rest_until) vlog_sink_give(l->s[q], &one, 1);
        free(x);
    }
    pthread_mutex_unlock(&l->lock);
}
int vlog_sinks_flush(VlogSinks *l) {
    int rc = 0;
    pthread_mutex_lock(&l->lock);
    for (uint32_t k = 0; k < l->n; k++) if (l->s[k]->flush && l->s[k]->flush(l->s[k])) { rc = -1; VLOG_ADD(sink_errors, 1); }
    pthread_mutex_unlock(&l->lock);
    return rc;
}
void vlog_sinks_tick(VlogSinks *l) {
    uint64_t now = vlog_mono_ns();
    pthread_mutex_lock(&l->lock);
    if (now - l->ticked >= 1000000000ull) {
        l->ticked = now;
        for (uint32_t k = 0; k < l->n; k++) if (l->s[k]->tick) l->s[k]->tick(l->s[k], now);
    }
    pthread_mutex_unlock(&l->lock);
}
void vlog_sinks_close(VlogSinks *l) {
    pthread_mutex_lock(&l->lock);
    for (uint32_t k = 0; k < l->n; k++) { if (l->s[k]->flush) l->s[k]->flush(l->s[k]); vlog_sink_free(l->s[k]); }
    l->n = 0;
    pthread_mutex_unlock(&l->lock);
}

/* ================================================================ 2. bytes into a file descriptor */

static int vlog_put_all(int fd, const char *p, size_t n) {
    for (int waits = 0; n;) {
        int64_t w = v9_write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && waits++ < 100) { v9_sleep_ms(1); continue; }      /* the program made it non-blocking */
        if (w <= 0) return -1;
        p += w; n -= (size_t)w;
    }
    return 0;
}
/* A pipe whose reader is gone raises SIGPIPE, which ends most programs. The signal is held back for this thread and taken away, unless it waited there before */
static int vlog_put_quiet(int fd, const char *p, size_t n) {
#ifdef _WIN32
    return vlog_put_all(fd, p, n);
#else
    sigset_t set, old, wait;
    sigemptyset(&set); sigaddset(&set, SIGPIPE);
    sigemptyset(&wait); sigpending(&wait);
    int was = sigismember(&wait, SIGPIPE) == 1;
    pthread_sigmask(SIG_BLOCK, &set, &old);
    int rc = vlog_put_all(fd, p, n), e = errno;
    if (rc && e == EPIPE && !was) {
        sigemptyset(&wait); sigpending(&wait);
        if (sigismember(&wait, SIGPIPE) == 1) { int sig; sigwait(&set, &sig); }
    }
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    errno = e;
    return rc;
#endif
}

/* ================================================================ 3. console */

typedef struct { int fd, colour; uint32_t n; char buf[VLOG_BUF]; } VlogConsole;
static int vlog_console_write(VlogSink *s, const vcol_log_record *const *r, uint32_t n) {
    VlogConsole *c = (VlogConsole *)s->ctx;
    int rc = 0;
    c->n = 0;
    for (uint32_t k = 0; k <= n && !rc; k++) {
        if (c->n && (k == n || VLOG_BUF - c->n < VCOL_LINE_MOST)) { rc = vlog_put_quiet(c->fd, c->buf, c->n); if (!rc) VLOG_ADD(bytes, c->n); c->n = 0; }
        if (k == n) break;
        int64_t len = vcol_log_format(r[k], s->format, c->colour, c->buf + c->n, VLOG_BUF - c->n);
        if (len > 0) c->n += (uint32_t)len;
    }
    return rc;
}
static void vlog_ctx_free(VlogSink *s) { free(s->ctx); }
static int vlog_bad_choice(int level, int format, char *err, size_t errlen) {
    if (level < 0 || level > VCOL_LVL_OFF) return vlog_say(err, errlen, VU_E_ARG, "%d is not a level", level);
    if (format < 0 || format > VCOL_FMT_LOGFMT) return vlog_say(err, errlen, VU_E_ARG, "%d is not a format", format);
    return 0;
}
static int vlog_no_memory(char *err, size_t errlen) { return vlog_say(err, errlen, VU_E_OTHER, "out of memory"); }
int vcol_log_to_console(int use_stdout, int level, int format, char *err, size_t errlen) {
    if (vlog_bad_choice(level, format, err, errlen)) return VU_E_ARG;
    VlogConsole *c = (VlogConsole *)calloc(1, sizeof *c);
    VlogSink *s = c ? vlog_sink_new("console", level, format ? format : VCOL_FMT_TEXT, c) : NULL;
    if (!s) { free(c); return vlog_no_memory(err, errlen); }
    c->fd = use_stdout ? 1 : 2;
#ifndef _WIN32                                                          /* a console of Windows shows the escape sequences as they are unless it is told not to */
    const char *no = getenv("NO_COLOR");
    c->colour = s->format == VCOL_FMT_TEXT && !(no && *no) && isatty(c->fd) == 1;
#endif
    s->write = vlog_console_write; s->close = vlog_ctx_free;
    return vlog_attach(s, err, errlen);
}

/* ================================================================ 4. files */

typedef struct { char dir[PATH_MAX], app[33], name[VLOG_NAME_MOST]; int fd; uint64_t size, day, cleaned; uint32_t n; char buf[VLOG_BUF]; } VlogDir;

static int vlog_dir_open(VlogDir *f) {
    char path[PATH_MAX];
    uint64_t now = vlog_wall_ns();
    for (int k = 0; k < 100; k++) {                                    /* two in one millisecond: the next one has another name */
        vlog_file_name(f->name, f->app, now + (uint64_t)k * 1000000, v9_getpid());
        if (snprintf(path, sizeof path, "%s/%s", f->dir, f->name) >= (int)sizeof path) { errno = ENAMETOOLONG; break; }
        f->fd = v9_open(path, O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_NOFOLLOW | O_CLOEXEC | O_BINARY, 0600);
        if (f->fd >= 0) { f->size = 0; f->day = now / 86400000000000ull; v9_fsync_dir(f->dir); return 0; }
        if (errno != EEXIST) break;
    }
    f->name[0] = 0;
    return -1;
}
static int vlog_dir_shut(VlogDir *f) {
    if (f->fd < 0) return 0;
    int rc = v9_fsync(f->fd);
    v9_close_fd(f->fd);
    f->fd = -1; f->name[0] = 0;
    return rc ? -1 : 0;
}
static int vlog_dir_emit(VlogDir *f) {                                  /* what waits in buf */
    uint32_t n = f->n;
    f->n = 0;
    if (!n) return 0;
    if (f->fd < 0 && vlog_dir_open(f)) return -1;
    if (vlog_put_all(f->fd, f->buf, n)) {
        int e = errno;
        (void)!v9_ftruncate(f->fd, f->size);                           /* no half line stays; nobody else writes this file */
        errno = e;
        return -1;
    }
    f->size += n;
    VLOG_ADD(bytes, n);
    return 0;
}
static int vlog_dir_write(VlogSink *s, const vcol_log_record *const *r, uint32_t n) {
    VlogDir *f = (VlogDir *)s->ctx;
    vcol_log_limits_t l;
    int rc = 0, turned = 0;
    vlog_limits_now(&l);
    f->n = 0;
    if (f->fd >= 0 && f->size && vlog_wall_ns() / 86400000000000ull != f->day) { vlog_dir_shut(f); turned = 1; }
    for (uint32_t k = 0; k < n && !rc; k++) {
        if (VLOG_BUF - f->n < VCOL_LINE_MOST) rc = vlog_dir_emit(f);
        if (rc) break;
        int64_t len = vcol_log_format(r[k], s->format, 0, f->buf + f->n, VLOG_BUF - f->n);
        if (len <= 0) continue;
        uint64_t have = (f->fd < 0 ? 0 : f->size) + f->n;
        if (l.max_file_bytes > 0 && have && have + (uint64_t)len > (uint64_t)l.max_file_bytes) {
            uint32_t from = f->n;
            rc = vlog_dir_emit(f);                                     /* leaves the new line where it is */
            if (rc) break;
            vlog_dir_shut(f); turned = 1;
            memmove(f->buf, f->buf + from, (size_t)len);
        }
        f->n += (uint32_t)len;
    }
    if (!rc) rc = vlog_dir_emit(f);
    if (turned) { vlog_retention(f->dir, f->app, f->fd < 0 ? NULL : f->name); f->cleaned = vlog_mono_ns(); }
    return rc;
}
static int vlog_dir_flush(VlogSink *s) { VlogDir *f = (VlogDir *)s->ctx; return f->fd >= 0 && v9_fsync(f->fd) ? -1 : 0; }
static void vlog_dir_tick(VlogSink *s, uint64_t mono) {
    VlogDir *f = (VlogDir *)s->ctx;
    int turned = 0;
    if (f->fd >= 0) {
#ifndef _WIN32
        V9Stat st;
        if (!v9_fstat(f->fd, &st) && !st.st_nlink) vlog_dir_shut(f);   /* somebody deleted it: the next record begins a new one */
#endif
        if (f->fd >= 0 && f->size && vlog_wall_ns() / 86400000000000ull != f->day) { vlog_dir_shut(f); turned = 1; }
    }
    if (turned || !f->cleaned || mono - f->cleaned >= 3600000000000ull) { vlog_retention(f->dir, f->app, f->fd < 0 ? NULL : f->name); f->cleaned = mono; }
}
static void vlog_dir_close(VlogSink *s) { vlog_dir_shut((VlogDir *)s->ctx); free(s->ctx); }
int vcol_log_to_dir(const char *dir, int level, int format, char *err, size_t errlen) {
    V9Stat st;
    if (vlog_bad_choice(level, format, err, errlen)) return VU_E_ARG;
    if (!dir || !*dir) return vlog_say(err, errlen, VU_E_ARG, "no folder for the log files");
#ifdef _WIN32
    int made = v9_mkdir(dir);
#else
    int made = mkdir(dir, 0700);
#endif
    if (made && errno != EEXIST) { int e = errno; return vlog_say(err, errlen, vu_classify(e, NULL), "%s: %s", dir, strerror(e)); }
    if (v9_stat(dir, &st) || !V9_ISDIR(st.st_mode)) return vlog_say(err, errlen, VU_E_ARG, "%s is not a folder", dir);
    VlogDir *f = (VlogDir *)calloc(1, sizeof *f);
    VlogSink *s = f ? vlog_sink_new("file", level, format ? format : VCOL_FMT_JSON, f) : NULL;
    if (!s) { free(f); return vlog_no_memory(err, errlen); }
    f->fd = -1;
    memcpy(f->app, vlog_app, sizeof f->app);
    s->write = vlog_dir_write; s->flush = vlog_dir_flush; s->tick = vlog_dir_tick; s->close = vlog_dir_close;
    if (!v9_realpath(dir, f->dir) || vlog_dir_open(f)) {                /* the whole path: the program may change its folder. A folder that cannot be written is found here, not later */
        int e = errno;
        vlog_sink_free(s);
        return vlog_say(err, errlen, vu_classify(e, NULL), "no log file in %s: %s", dir, strerror(e));
    }
    return vlog_attach(s, err, errlen);
}

/* ================================================================ 5. a function of the program */

typedef struct { vcol_log_fn fn; void (*done)(void *); void *ctx; } VlogCall;
static int vlog_call_write(VlogSink *s, const vcol_log_record *const *r, uint32_t n) { VlogCall *c = (VlogCall *)s->ctx; return c->fn(c->ctx, r, n) ? -1 : 0; }
static void vlog_call_close(VlogSink *s) { VlogCall *c = (VlogCall *)s->ctx; if (c->done) c->done(c->ctx); free(c); }
int vcol_log_to_callback(const char *name, vcol_log_fn fn, void (*done)(void *ctx), void *ctx, int level, char *err, size_t errlen) {
    if (vlog_bad_choice(level, 0, err, errlen)) return VU_E_ARG;
    if (!fn || !name || !*name || strlen(name) > 31) return vlog_say(err, errlen, VU_E_ARG, "an output needs a function and a name of 1 to 31 bytes");
    VlogCall *c = (VlogCall *)calloc(1, sizeof *c);
    VlogSink *s = c ? vlog_sink_new(name, level, 0, c) : NULL;
    if (!s) { free(c); return vlog_no_memory(err, errlen); }
    c->fn = fn; c->done = done; c->ctx = ctx;
    s->write = vlog_call_write; s->close = vlog_call_close;
    return vlog_attach(s, err, errlen);
}

/* ================================================================ 6. syslog and sockets */

#ifdef _WIN32
int vcol_log_to_syslog(int level, char *err, size_t errlen) { (void)level; return vlog_say(err, errlen, VU_E_UNSUPPORTED, "Windows has no syslog"); }
int vcol_log_to_socket(const char *host, uint16_t port, int tcp, int level, int format, char *err, size_t errlen) {
    (void)host; (void)port; (void)tcp; (void)level; (void)format;
    return vlog_say(err, errlen, VU_E_UNSUPPORTED, "log records over a socket are not supported on Windows");
}
#else
/* openlog belongs to the program, so it is not called: the name in the lines is the one that the program chose, or its file name */
static int vlog_syslog_write(VlogSink *s, const vcol_log_record *const *r, uint32_t n) {
    static const int to[] = {LOG_DEBUG, LOG_DEBUG, LOG_DEBUG, LOG_INFO, LOG_WARNING, LOG_ERR, LOG_CRIT, LOG_CRIT};
    char *line = (char *)s->ctx;
    for (uint32_t k = 0; k < n; k++) {
        int64_t len = vcol_log_format(r[k], s->format, 0, line, VCOL_LINE_MOST);
        if (len > 0) { line[len - 1] = 0; syslog(LOG_USER | to[r[k]->level & 7], "%s", line); VLOG_ADD(bytes, len); }
    }
    return 0;
}
int vcol_log_to_syslog(int level, char *err, size_t errlen) {
    if (vlog_bad_choice(level, 0, err, errlen)) return VU_E_ARG;
    char *line = (char *)malloc(VCOL_LINE_MOST);
    VlogSink *s = line ? vlog_sink_new("syslog", level, VCOL_FMT_LOGFMT, line) : NULL;
    if (!s) { free(line); return vlog_no_memory(err, errlen); }
    s->write = vlog_syslog_write; s->close = vlog_ctx_free;
    return vlog_attach(s, err, errlen);
}

typedef struct { int fd, tcp, connecting; struct sockaddr_storage to; socklen_t tolen; uint32_t n; char buf[VLOG_BUF], line[VCOL_LINE_MOST]; } VlogSocket;
static void vlog_socket_shut(VlogSocket *c) { if (c->fd >= 0) close(c->fd); c->fd = -1; c->connecting = 0; c->n = 0; }      /* what waited may be half a line: it goes with the connection */
static int vlog_socket_connect(VlogSocket *c) {
#ifdef SOCK_CLOEXEC
    const int kind = SOCK_CLOEXEC;                                     /* at once: another thread may start a program just now */
#else
    const int kind = 0;
#endif
    if ((c->fd = socket(c->to.ss_family, (c->tcp ? SOCK_STREAM : SOCK_DGRAM) | kind, 0)) < 0) return -1;
    int fl = fcntl(c->fd, F_GETFL, 0);
    fcntl(c->fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int one = 1; setsockopt(c->fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    if (fl < 0 || fcntl(c->fd, F_SETFL, fl | O_NONBLOCK) < 0) { vlog_socket_shut(c); return -1; }
    c->connecting = 0;
    if (connect(c->fd, (const struct sockaddr *)&c->to, c->tolen)) {
        if (errno != EINPROGRESS) { vlog_socket_shut(c); return -1; }
        c->connecting = 1;
    }
    return 0;
}
/* as much as goes without waiting (ms: or for so long). 0: fine, also when something is left */
static int vlog_socket_push(VlogSocket *c, int ms) {
    if (c->fd < 0) return -1;
    if (c->connecting) {
        struct pollfd p = {c->fd, POLLOUT, 0};
        int e = 0; socklen_t l = sizeof e;
        if (poll(&p, 1, ms) <= 0) return 0;
        if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &e, &l) || e) { vlog_socket_shut(c); errno = e; return -1; }
        c->connecting = 0;
    }
#ifdef MSG_NOSIGNAL
    const int how = MSG_NOSIGNAL;
#else
    const int how = 0;                                                  /* SO_NOSIGPIPE above */
#endif
    for (uint32_t at = 0; c->n;) {
        ssize_t w = send(c->fd, c->buf + at, c->n - at, how);
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = {c->fd, POLLOUT, 0};
            if (ms > 0 && poll(&p, 1, ms) > 0) { ms /= 2; continue; }
            memmove(c->buf, c->buf + at, c->n - at); c->n -= at;
            return 0;
        }
        if (w <= 0) { vlog_socket_shut(c); return -1; }
        at += (uint32_t)w;
        VLOG_ADD(bytes, w);
        if (at == c->n) c->n = 0;
    }
    return 0;
}
static int vlog_socket_write(VlogSink *s, const vcol_log_record *const *r, uint32_t n) {
    VlogSocket *c = (VlogSocket *)s->ctx;
    if (c->fd < 0 && vlog_socket_connect(c)) return -1;
    for (uint32_t k = 0; k < n; k++) {
        int64_t len = vcol_log_format(r[k], s->format, 0, c->line, VCOL_LINE_MOST);
        if (len <= 0) continue;
        if (!c->tcp) {                                                  /* a record is a datagram */
#ifdef MSG_NOSIGNAL
            ssize_t w = send(c->fd, c->line, (size_t)len, MSG_NOSIGNAL);
#else
            ssize_t w = send(c->fd, c->line, (size_t)len, 0);
#endif
            if (w == (ssize_t)len) VLOG_ADD(bytes, len);
            else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR && errno != ENOBUFS && errno != EMSGSIZE) return -1;
            else VLOG_ADD(lost, 1);
            continue;
        }
        if (VLOG_BUF - c->n < (uint32_t)len && vlog_socket_push(c, 0)) return -1;
        if (VLOG_BUF - c->n < (uint32_t)len) { VLOG_ADD(lost, 1); continue; }
        memcpy(c->buf + c->n, c->line, (size_t)len); c->n += (uint32_t)len;
    }
    return c->tcp ? vlog_socket_push(c, 0) : 0;
}
static int vlog_socket_flush(VlogSink *s) { VlogSocket *c = (VlogSocket *)s->ctx; if (!c->tcp || !c->n) return 0; return vlog_socket_push(c, 500) || c->n ? -1 : 0; }
static void vlog_socket_tick(VlogSink *s, uint64_t mono) { VlogSocket *c = (VlogSocket *)s->ctx; (void)mono; if (c->tcp && c->n && vlog_socket_push(c, 0)) VLOG_ADD(sink_errors, 1); }
static void vlog_socket_close(VlogSink *s) { vlog_socket_shut((VlogSocket *)s->ctx); free(s->ctx); }
int vcol_log_to_socket(const char *host, uint16_t port, int tcp, int level, int format, char *err, size_t errlen) {
    if (vlog_bad_choice(level, format, err, errlen)) return VU_E_ARG;
    if (!host || !*host || !port) return vlog_say(err, errlen, VU_E_ARG, "a socket needs a host and a port");
    struct addrinfo want, *a = NULL;
    char num[8];
    memset(&want, 0, sizeof want);
    want.ai_family = AF_UNSPEC; want.ai_socktype = tcp ? SOCK_STREAM : SOCK_DGRAM;
    snprintf(num, sizeof num, "%u", (unsigned)port);
    int g = getaddrinfo(host, num, &want, &a);                         /* the name is looked up here once, never while records are written */
    if (g || !a) return vlog_say(err, errlen, VU_E_NOTFOUND, "%s: %s", host, g ? gai_strerror(g) : "no address");
    VlogSocket *c = (VlogSocket *)calloc(1, sizeof *c);
    VlogSink *s = c ? vlog_sink_new("socket", level, format ? format : VCOL_FMT_TEXT, c) : NULL;
    if (!s) { free(c); freeaddrinfo(a); return vlog_no_memory(err, errlen); }
    c->fd = -1; c->tcp = !!tcp;
    memcpy(&c->to, a->ai_addr, a->ai_addrlen); c->tolen = a->ai_addrlen;
    freeaddrinfo(a);
    s->write = vlog_socket_write; s->flush = vlog_socket_flush; s->tick = vlog_socket_tick; s->close = vlog_socket_close;
    return vlog_attach(s, err, errlen);
}
#endif
#undef VLOG_BUF
