/* docker.c: the program vcol-docker, main process of a container (docker.h says what it does). It calls the public functions of the library only; Linux only, as containers are.
 *
 *     cc -std=gnu11 -O2 docker.c -lvcol -o vcol-docker          make -f vcol/Makefile vcol-docker
 * */
#ifndef __linux__
#error "vcol-docker runs inside of containers, and those are Linux"
#endif
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../../vcol.h"
#include "../../workers/workport.h"
#include "docker.h"

enum { DX_OK = 0, DX_NONE = 1, DX_USAGE = 2, DX_FAIL = 3 };          /* as CX_ in cmd/cmd.h */

static void dk_note(const char *form, ...) __attribute__((format(printf, 1, 2)));
static void dk_note(const char *form, ...) {
    char t[1024];
    va_list a;
    va_start(a, form); vsnprintf(t, sizeof t, form, a); va_end(a);
    fprintf(stderr, "vcol-docker: %s\n", t);
}
static int64_t dk_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

/* ================================================================ 1. process 1 */

/* The system sends process 1 no signal it has no handler for, and gives it every process whose parent has ended. So the work is done in a child, and this one only passes signals on and
 * collects. It is not done in the service itself: waiting for any process would take the results of those the library starts (safe/box.c). Returns in the child only */
static void dk_init(void) {
    sigset_t all, was;
    if (getpid() != 1) return;
    sigfillset(&all);
    sigprocmask(SIG_BLOCK, &all, &was);
    const pid_t child = fork();
    if (child < 0) { dk_note("no process: %s", strerror(errno)); exit(DX_FAIL); }
    if (!child) { sigprocmask(SIG_SETMASK, &was, NULL); return; }
    for (;;) {
        siginfo_t s;
        const int sig = sigwaitinfo(&all, &s);
        if (sig < 0) continue;
        if (sig != SIGCHLD) {
            /* Ctrl+C in a terminal went to the child as well, from the system itself; one of docker kill came here only */
            if (s.si_code != SI_KERNEL && sig != SIGTTIN && sig != SIGTTOU) kill(child, sig);
            continue;
        }
        int st;
        for (pid_t p; (p = waitpid(-1, &st, WNOHANG)) > 0;) if (p == child && (WIFEXITED(st) || WIFSIGNALED(st))) _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st));
    }
}

/* ================================================================ 2. any command of vcol */

static char dk_vcol[PATH_MAX];                                       /* the program vcol: the one beside this one */
static void dk_find(void) {
    const ssize_t n = readlink("/proc/self/exe", dk_vcol, sizeof dk_vcol - 8);
    char *at = NULL;
    if (n > 0) { dk_vcol[n] = 0; at = strrchr(dk_vcol, '/'); }
    if (at) memcpy(at + 1, "vcol", 5);
    if (!at || access(dk_vcol, X_OK)) dk_vcol[0] = 0;
}
static int dk_command(char **argv) {                                 /* argv[0] is replaced */
    argv[0] = (char *)(uintptr_t)"vcol";
    if (dk_vcol[0]) execv(dk_vcol, argv); else execvp("vcol", argv);
    dk_note("the program vcol cannot be started: %s", strerror(errno));
    return DX_FAIL;
}

/* ================================================================ 3. the service */

typedef struct { const char *socket, *listen, *token_file, *jobs, *grace; } DkOpt;

static volatile int dk_flag;                                         /* set by a signal, in any thread */
static void dk_on_stop(int s) { (void)s; __atomic_store_n(&dk_flag, 1, __ATOMIC_RELEASE); }
static int dk_ends(void) { return v9_told(&dk_flag); }
static char dk_token[514];                                           /* empty: nobody is asked */
static size_t dk_ntoken;
static struct { pthread_mutex_t lock; pthread_cond_t some; int fd[DK_MANY], busy[DK_MANY], n; int64_t since[DK_MANY]; } dk = {.lock = PTHREAD_MUTEX_INITIALIZER, .some = PTHREAD_COND_INITIALIZER};      /* fd: + 1, 0: a free place */

typedef struct {
    int fd, place;
    char in[DK_HEAD + 1]; size_t n;                                  /* what has come and is not used yet */
    /* the request */
    char *method, *path; size_t head; uint64_t body; int last /* close after the answer */, more /* it waits for "go on" */, allowed;
} DkConn;

static int dk_wait(int fd, short what, int64_t until) {              /* 1: ready, 0: the time is over */
    for (;;) {
        const int64_t left = until - dk_now();
        struct pollfd p = {fd, what, 0};
        if (left <= 0) return 0;
        const int r = poll(&p, 1, (int)left);
        if (r > 0) return 1;
        if (r < 0 && errno != EINTR) return 0;
    }
}
static int dk_send(int fd, const void *p, size_t n) {
    const char *q = (const char *)p;
    while (n) {
        const ssize_t k = send(fd, q, n, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (k > 0) { q += k; n -= (size_t)k; continue; }
        if (k < 0 && errno == EINTR) continue;
        if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK) || !dk_wait(fd, POLLOUT, dk_now() + DK_IDLE_MS)) return -1;
    }
    return 0;
}
static ssize_t dk_recv(int fd, void *p, size_t n, int64_t until) {
    for (;;) {
        const ssize_t k = recv(fd, p, n, MSG_DONTWAIT);
        if (k >= 0) return k;
        if (errno == EINTR) continue;
        if ((errno != EAGAIN && errno != EWOULDBLOCK) || !dk_wait(fd, POLLIN, until)) return -1;
    }
}
static int dk_answer(DkConn *c, int status, const char *p, size_t n) {
    static const struct { int status; const char *name; } names[] = {{200, "OK"}, {400, "Bad Request"}, {401, "Unauthorized"}, {403, "Forbidden"}, {404, "Not Found"}, {405, "Method Not Allowed"},
        {409, "Conflict"}, {411, "Length Required"}, {413, "Content Too Large"}, {422, "Unprocessable Content"}, {431, "Request Header Fields Too Large"}, {500, "Internal Server Error"},
        {501, "Not Implemented"}, {503, "Service Unavailable"}, {507, "Insufficient Storage"}};
    const char *name = "Error";
    char h[320];
    for (size_t k = 0; k < sizeof names / sizeof *names; k++) if (names[k].status == status) name = names[k].name;
    if (dk_ends()) c->last = 1;
    const int m = snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n%s%s%s\r\n", status, name, n,
        status == 401 ? "WWW-Authenticate: Bearer\r\n" : "", status == 503 ? "Retry-After: 1\r\n" : "", c->last ? "Connection: close\r\n" : "");
    return dk_send(c->fd, h, (size_t)m) || dk_send(c->fd, p, n) ? -1 : 0;
}
static int dk_status(int code) {
    switch (code) {
    case VU_E_ARG: return 400;
    case VU_E_PERM: return 403;
    case VU_E_NOTFOUND: return 404;
    case VU_E_EXISTS: case VU_E_CONFLICT: case VU_E_FENCED: return 409;
    case VU_E_LIMIT: return 413;
    case VU_E_SCHEMA: case VU_E_DATA: case VU_E_CORRUPT: return 422;
    case VU_E_UNSUPPORTED: return 501;
    case VU_E_BUSY: return 503;
    case VU_E_FULL: return 507;
    default: return 500;
    }
}
static int dk_no(DkConn *c, int status, int code, const char *text) {      /* an answer of this program, in the form of a task that failed */
    WJBuf b = {NULL, 0, 0};
    char t[80];
    int n = snprintf(t, sizeof t, "{\"ok\":false,\"code\":%d,\"name\":", code);
    wjb_put(&b, t, (uint64_t)n);
    const char *name = vu_error_name(code);
    wj_quote((const uint8_t *)name, strlen(name), 0, &b);
    wjb_put(&b, ",\"error\":", 9);
    wj_quote((const uint8_t *)text, strlen(text), 0, &b);
    wjb_put(&b, "}", 1);
    n = dk_answer(c, status, (const char *)b.p, (size_t)b.n);
    free(b.p);
    return n;
}
static int dk_same(const char *p, size_t n) {                        /* takes the same time wherever the first difference is */
    unsigned char d = n != dk_ntoken;
    for (size_t k = 0; k < dk_ntoken; k++) d |= (unsigned char)((k < n ? p[k] : 0) ^ dk_token[k]);
    return !d;
}

/* one request without its body -> 1; 0: the other side has gone or says nothing; -1: it was answered with an error, and nothing more can be understood */
static int dk_head(DkConn *c) {
    const int64_t until = dk_now() + DK_IDLE_MS;
    char *end;
    while (c->in[c->n] = 0, !(end = (char *)memmem(c->in, c->n, "\r\n\r\n", 4))) {
        c->last = 1;
        if (c->n == DK_HEAD) return dk_no(c, 431, VU_E_LIMIT, "the head of the request is too long"), -1;
        const ssize_t k = dk_recv(c->fd, c->in + c->n, DK_HEAD - c->n, until);
        if (k <= 0) return 0;
        c->n += (size_t)k;
    }
    pthread_mutex_lock(&dk.lock);
    dk.busy[c->place] = 1;                                           /* from here on the end of the service waits for it */
    pthread_mutex_unlock(&dk.lock);
    c->head = (size_t)(end - c->in) + 4;
    end[2] = 0;                                                      /* behind the last line */
    c->last = 1; c->more = 0; c->body = 0; c->allowed = !dk_ntoken;
    if (memchr(c->in, 0, (size_t)(end - c->in))) return dk_no(c, 400, VU_E_ARG, "this is no HTTP"), -1;
    char *line = c->in, *next = strstr(line, "\r\n");
    *next = 0;
    c->method = line;
    char *a = strchr(line, ' '), *b = a ? strchr(a + 1, ' ') : NULL;
    if (!b || strncmp(b + 1, "HTTP/1.", 7)) return dk_no(c, 400, VU_E_ARG, "this is no HTTP/1.1"), -1;
    *a = *b = 0; c->path = a + 1;
    int keep = strcmp(b + 1, "HTTP/1.0") != 0, sized = 0;
    for (line = next + 2; *line; line = next + 2) {
        next = strstr(line, "\r\n");
        *next = 0;
        char *v = strchr(line, ':');
        if (!v || v == line || v[-1] == ' ' || v[-1] == '\t' || *line == ' ' || *line == '\t') return dk_no(c, 400, VU_E_ARG, "a line of the head is wrong"), -1;
        *v++ = 0;
        v += strspn(v, " \t");
        size_t n = strlen(v);
        while (n && (v[n - 1] == ' ' || v[n - 1] == '\t')) v[--n] = 0;
        if (!strcasecmp(line, "content-length")) {                   /* two of them, or one that is no number, could mean two different ends */
            if (sized || !n || n > 18 || strspn(v, "0123456789") != n) return dk_no(c, 400, VU_E_ARG, "Content-Length is wrong"), -1;
            sized = 1; c->body = strtoull(v, NULL, 10);
        } else if (!strcasecmp(line, "transfer-encoding")) return dk_no(c, 411, VU_E_UNSUPPORTED, "send the length of the body (Content-Length), not pieces"), -1;
        else if (!strcasecmp(line, "connection")) { if (strcasestr(v, "close")) keep = 0; }
        else if (!strcasecmp(line, "expect")) c->more = !strcasecmp(v, "100-continue");
        else if (!strcasecmp(line, "authorization") && dk_ntoken) {
            if (!strncasecmp(v, "bearer ", 7)) { v += 7; v += strspn(v, " "); c->allowed = dk_same(v, strlen(v)); }
        }
    }
    c->last = !keep;
    /* the texts above stay where they are; what came behind the head is moved when the answer is out */
    return 1;
}
static void dk_used(DkConn *c, size_t head) { memmove(c->in, c->in + head, c->n - head); c->n -= head; }

static int dk_work(DkConn *c, char *body, size_t n) {                /* body has room for 16 bytes more */
    char err[512] = "", o[48];
    WJBuf b = {NULL, 0, 0};
    size_t from = 0;
    while (from < n && strchr(" \t\r\n", body[from]) && body[from]) from++;
    while (n > from && strchr(" \t\r\n", body[n - 1]) && body[n - 1]) n--;
    if (n - from < 2 || body[from] != '{' || body[n - 1] != '}') return dk_no(c, 400, VU_E_ARG, "the body has to be one task as a JSON object");
    /* the last one of two with the same name counts: the result comes here, whatever the task says */
    size_t in = from + 1;
    while (strchr(" \t\r\n", body[in]) && body[in]) in++;
    const char *tail = in == n - 1 ? "\"next\":false}" : ",\"next\":false}";
    memcpy(body + n - 1, tail, strlen(tail));
    n += strlen(tail) - 1;
    int rc = vcol_port_work(VCOL_WORK_START, body + from, n - from, &b, err, sizeof err);
    if (!rc) {
        unsigned long long id = 0;
        wjb_put(&b, "", 1);
        sscanf((const char *)b.p, "{\"task\":%llu", &id);
        b.n = 0;
        const int m = snprintf(o, sizeof o, "{\"task\":%llu}", id);
        rc = vcol_port_work(VCOL_WORK_WAIT, o, (uint64_t)m, &b, err, sizeof err);
    }
    int r;
    if (rc) r = dk_no(c, dk_status(rc), rc, err);
    else {
        wjb_put(&b, "", 1);
        b.n--;
        const char *ok = strstr((const char *)b.p, "\"ok\":");       /* it stands before every text of the user */
        const int code = ok && !strncmp(ok, "\"ok\":false,\"code\":", 18) ? atoi(ok + 18) : 0;
        r = dk_answer(c, code ? dk_status(code) : 200, (const char *)b.p, (size_t)b.n);
    }
    free(b.p);
    return r;
}
static int dk_one(DkConn *c) {                                       /* a request and its answer -> 1: the next one may come */
    const int got = dk_head(c);
    if (got <= 0) return 0;
    const size_t head = c->head;
    const int work = !strcmp(c->path, "/work"), state = !strcmp(c->path, "/state"), health = !strcmp(c->path, "/health");
    int r;
    /* an answer before the body has come: what follows cannot be told from the next request */
    if (c->body && (!work || !c->allowed || c->body > DK_BODY)) c->last = 1;
    if (!work && !state && !health) r = dk_no(c, 404, VU_E_NOTFOUND, "there is /work, /state and /health");
    else if (strcmp(c->method, work ? "POST" : "GET")) { c->last = 1; r = dk_no(c, 405, VU_E_ARG, work ? "a task is sent with POST" : "this is asked with GET"); }
    else if (health) r = dk_ends() ? dk_no(c, 503, VU_E_BUSY, "it ends") : dk_answer(c, 200, "{\"ok\":true}", 11);
    else if (!c->allowed) r = dk_no(c, 401, VU_E_PERM, "the token is missing or wrong");
    else if (state) {
        char err[512] = "";
        WJBuf b = {NULL, 0, 0};
        const int rc = vcol_port_work(VCOL_WORK_STATE, NULL, 0, &b, err, sizeof err);
        r = rc ? dk_no(c, dk_status(rc), rc, err) : dk_answer(c, 200, (const char *)b.p, (size_t)b.n);
        free(b.p);
    } else if (c->body > DK_BODY) r = dk_no(c, 413, VU_E_LIMIT, "the task is too long: put the rows into a file and name it with \"from\"");
    else if (dk_ends()) { c->last = 1; r = dk_no(c, 503, VU_E_BUSY, "it ends"); }
    else {
        const size_t n = (size_t)c->body;
        char *body = NULL;
        size_t have = c->n - head < n ? c->n - head : n, room = 0;
        r = c->more && have < n ? dk_send(c->fd, "HTTP/1.1 100 Continue\r\n\r\n", 25) : 0;
        for (int first = 1; !r && (first || have < n); first = 0) {  /* memory comes with the bytes, not with the number in the head */
            if (first || have == room) {
                const size_t want = first ? (n < 65536 ? n : 65536) : n - room < room ? n : 2 * room;
                char *q = (char *)realloc(body, want + 16);
                if (!q) { c->last = 1; free(body); return dk_no(c, 503, VU_E_BUSY, "no memory for the task now"), 0; }
                body = q; room = want;
                if (first) { memcpy(body, c->in + head, have); if (have == n) break; }
            }
            const ssize_t k = dk_recv(c->fd, body + have, room - have, dk_now() + DK_IDLE_MS);
            if (k <= 0) r = -1; else have += (size_t)k;
        }
        const size_t used = c->n - head < n ? c->n - head : n;
        dk_used(c, head + used);
        if (!r) r = dk_work(c, body, n);
        free(body);
        return !r && !c->last;
    }
    if (!r && !c->last) dk_used(c, head);
    return !r && !c->last;
}
static void *dk_talk(void *x) {
    DkConn *c = (DkConn *)x;
    int go = 1;
    while (go) {
        go = dk_one(c);
        pthread_mutex_lock(&dk.lock);
        dk.busy[c->place] = 0; dk.since[c->place] = dk_now();
        if (dk_ends()) go = 0;
        pthread_mutex_unlock(&dk.lock);
    }
    shutdown(c->fd, SHUT_WR);                                        /* so that the last answer arrives even when the other side is still sending */
    char skip[4096];
    for (const int64_t until = dk_now() + 1000; dk_recv(c->fd, skip, sizeof skip, until) > 0 && dk_now() < until;) {}
    pthread_mutex_lock(&dk.lock);
    dk.fd[c->place] = 0; dk.n--;
    close(c->fd);
    pthread_cond_broadcast(&dk.some);
    pthread_mutex_unlock(&dk.lock);
    free(c);
    return NULL;
}
/* all places are taken, the lock is held: whoever has asked nothing for the longest time has to go, so that silent strangers keep nobody out. One whose request has come stays */
static void dk_make_room(void) {
    int old = -1;
    for (int k = 0; k < DK_MANY; k++) if (dk.fd[k] && !dk.busy[k] && dk.since[k] != INT64_MAX && (old < 0 || dk.since[k] < dk.since[old])) old = k;
    if (old < 0) return;
    dk.since[old] = INT64_MAX;                                       /* told once */
    shutdown(dk.fd[old] - 1, SHUT_RDWR);
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += 200000000;
    if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
    while (dk.n == DK_MANY && !pthread_cond_timedwait(&dk.some, &dk.lock, &t)) {}
}
static void dk_come(int listener) {
    const int fd = accept4(listener, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0) { if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM) poll(NULL, 0, 100); return; }
    const int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);      /* fails on a socket file, and does not matter there */
    (void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
    DkConn *c = (DkConn *)calloc(1, sizeof *c);
    pthread_t t;
    int bad = !c;
    pthread_mutex_lock(&dk.lock);
    if (!bad) {
        if (dk.n == DK_MANY) dk_make_room();
        while (c->place < DK_MANY && dk.fd[c->place]) c->place++;
        if (c->place == DK_MANY) bad = 1; else { c->fd = fd; dk.fd[c->place] = fd + 1; dk.busy[c->place] = 0; dk.since[c->place] = dk_now(); dk.n++; }
    }
    if (!bad && pthread_create(&t, NULL, dk_talk, c)) { dk.fd[c->place] = 0; dk.n--; bad = 1; }
    pthread_mutex_unlock(&dk.lock);
    if (!bad) { pthread_detach(t); return; }
    static const char full[] = "HTTP/1.1 503 Service Unavailable\r\nRetry-After: 1\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    (void)!send(fd, full, sizeof full - 1, MSG_NOSIGNAL | MSG_DONTWAIT);
    close(fd); free(c);
}

/* ---- where it listens */
static int dk_addr(const char *path, struct sockaddr_un *a) {
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    if (!*path || strlen(path) >= sizeof a->sun_path) { dk_note("%s: the path of the socket is empty or longer than %zu bytes", path, sizeof a->sun_path - 1); return -1; }
    memcpy(a->sun_path, path, strlen(path));
    return 0;
}
static int dk_listen_file(const char *path) {
    struct sockaddr_un a;
    struct stat st;
    if (dk_addr(path, &a)) return -1;
    if (!lstat(path, &st)) {                                         /* one that a dead container left is replaced */
        const int t = S_ISSOCK(st.st_mode) ? socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0) : -1;
        const int dead = t >= 0 && connect(t, (const struct sockaddr *)&a, sizeof a) && errno == ECONNREFUSED;
        if (t >= 0) close(t);
        if (!dead) { dk_note(S_ISSOCK(st.st_mode) ? "%s: another process listens there, or it belongs to somebody else" : "%s: there is a file, and it is no socket", path); return -1; }
        unlink(path);
    }
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const mode_t was = umask(0177);
    const int bad = fd < 0 || bind(fd, (const struct sockaddr *)&a, sizeof a) || listen(fd, DK_MANY);
    const int e = errno;
    umask(was);
    if (bad) { dk_note("%s: %s", path, strerror(e)); if (fd >= 0) close(fd); return -1; }
    return fd;
}
static int dk_listen_port(const char *where) {                       /* ADDRESS, ADDRESS:PORT, :PORT, [ADDRESS]:PORT */
    char host[256] = "";
    const char *port = strrchr(where, ':'), *end = port ? port : where + strlen(where);
    if (*where == '[') { where++; end = strchr(where, ']'); if (!end) { dk_note("--listen: a ']' is missing"); return -1; } port = end[1] == ':' ? end + 1 : NULL; }
    if ((size_t)(end - where) >= sizeof host || (port && !port[1])) { dk_note("--listen takes [ADDRESS][:PORT]"); return -1; }
    memcpy(host, where, (size_t)(end - where));
    struct addrinfo want = {.ai_flags = AI_PASSIVE, .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *list = NULL;
    const int g = getaddrinfo(host[0] ? host : "0.0.0.0", port ? port + 1 : DK_PORT, &want, &list);
    if (g) { dk_note("--listen %s: %s", where, gai_strerror(g)); return -1; }
    int fd = -1, e = 0;
    const int one = 1;
    for (struct addrinfo *x = list; x && fd < 0; x = x->ai_next) {
        if ((fd = socket(x->ai_family, x->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, x->ai_protocol)) < 0) { e = errno; continue; }
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(fd, x->ai_addr, x->ai_addrlen) || listen(fd, DK_MANY)) { e = errno; close(fd); fd = -1; }
    }
    freeaddrinfo(list);
    if (fd < 0) dk_note("--listen %s: %s", where, strerror(e));
    return fd;
}
static int dk_read_token(const char *path) {
    FILE *f = fopen(path, "re");
    if (!f) { dk_note("%s: %s", path, strerror(errno)); return -1; }
    size_t n = fread(dk_token, 1, sizeof dk_token - 1, f);
    fclose(f);
    while (n && (dk_token[n - 1] == '\n' || dk_token[n - 1] == '\r')) n--;
    dk_token[n] = 0;
    for (size_t k = 0; k < n; k++) if (dk_token[k] <= ' ' || dk_token[k] > '~') { dk_note("%s: a token has no spaces and only signs of ASCII", path); return -1; }
    if (n < 16 || n > 512) { dk_note("%s: a token has 16 to 512 characters", path); return -1; }
    dk_ntoken = n;
    return 0;
}
static int dk_number(const char *t, long most, const char *name, long *v) {
    char *e;
    errno = 0;
    *v = strtol(t, &e, 10);
    if (!*t || *e || errno || *v < 1 || *v > most) { dk_note("%s is a number from 1 to %ld", name, most); return -1; }
    return 0;
}
static int dk_serve(const DkOpt *w) {
    char err[512] = "", o[96];
    long grace = DK_GRACE, jobs = 0;
    int l[2] = {-1, -1}, n;
    if ((w->grace && dk_number(w->grace, 86400, "--grace", &grace)) || (w->jobs && dk_number(w->jobs, 64, "--jobs", &jobs))) return DX_USAGE;
    if (w->listen && !w->token_file) { dk_note("--listen needs --token-file: whoever reaches the port could read and write all files"); return DX_USAGE; }
    if (w->token_file && dk_read_token(w->token_file)) return DX_USAGE;
    if (jobs) {
        n = snprintf(o, sizeof o, "{\"calculate\":%ld,\"wait\":%ld}", jobs, jobs);
        if (vcol_port_work(VCOL_WORK_LIMITS, o, (uint64_t)n, NULL, err, sizeof err)) { dk_note("%s", err); return DX_FAIL; }
    }
    if (dk_vcol[0]) vcol_box_program(dk_vcol);                       /* files from strangers are unpacked by it, locked in */
    struct sigaction s;
    memset(&s, 0, sizeof s);
    s.sa_handler = dk_on_stop; sigemptyset(&s.sa_mask);
    sigaction(SIGTERM, &s, NULL); sigaction(SIGINT, &s, NULL); sigaction(SIGHUP, &s, NULL);
    signal(SIGPIPE, SIG_IGN);
    if ((l[0] = dk_listen_file(w->socket)) < 0) return DX_FAIL;
    if (w->listen && (l[1] = dk_listen_port(w->listen)) < 0) { close(l[0]); unlink(w->socket); return DX_FAIL; }
    dk_note("ready: %s%s%s", w->socket, w->listen ? " and " : "", w->listen ? w->listen : "");
    while (!dk_ends()) {
        struct pollfd p[2] = {{l[0], POLLIN, 0}, {l[1], POLLIN, 0}};      /* -1 is skipped */
        if (poll(p, 2, 500) <= 0) continue;
        for (int k = 0; k < 2; k++) if (p[k].revents) dk_come(l[k]);
    }

    /* nobody new; those that say nothing go now, the others when they have their answer */
    const int64_t until = dk_now() + grace * 1000;
    unlink(w->socket);
    for (int k = 0; k < 2; k++) if (l[k] >= 0) close(l[k]);
    dk_note("it ends: at most %ld seconds for what has begun", grace);
    pthread_mutex_lock(&dk.lock);
    for (int k = 0; k < DK_MANY; k++) if (dk.fd[k] && !dk.busy[k]) shutdown(dk.fd[k] - 1, SHUT_RD);
    while (dk.n && dk_now() < until) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        t.tv_nsec += 200000000;
        if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
        pthread_cond_timedwait(&dk.some, &dk.lock, &t);
    }
    const int left = dk.n;
    pthread_mutex_unlock(&dk.lock);
    const int64_t ms = until - dk_now();
    n = snprintf(o, sizeof o, "{\"end_ms\":%lld}", (long long)(ms < 500 ? 500 : ms));      /* changes that have begun are not broken off; one that is killed leaves the old state */
    (void)vcol_port_work(VCOL_WORK_LIMITS, o, (uint64_t)n, NULL, err, sizeof err);
    (void)vcol_port_work(VCOL_WORK_END, NULL, 0, NULL, err, sizeof err);
    if (left) dk_note("%d connections did not get their answer in time (--grace)", left);
    return left ? DX_FAIL : DX_OK;
}

/* ================================================================ 4. is it well? For HEALTHCHECK */

static int dk_health(const char *path) {
    static const char ask[] = "GET /health HTTP/1.1\r\nHost: vcol\r\nConnection: close\r\n\r\n";
    struct sockaddr_un a;
    struct timeval t = {5, 0};
    char b[16] = "";
    size_t n = 0;
    if (dk_addr(path, &a)) return DX_USAGE;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0) setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);      /* for connect as well */
    if (fd < 0 || connect(fd, (const struct sockaddr *)&a, sizeof a)) { dk_note("%s: %s", path, strerror(errno)); if (fd >= 0) close(fd); return DX_NONE; }
    if (!dk_send(fd, ask, sizeof ask - 1)) for (const int64_t until = dk_now() + 5000; n < 12;) {
        const ssize_t k = dk_recv(fd, b + n, 12 - n, until);
        if (k <= 0) break;
        n += (size_t)k;
    }
    close(fd);
    if (n == 12 && !memcmp(b, "HTTP/1.1 200", 12)) return DX_OK;
    dk_note("%s: it does not answer, or it ends", path);
    return DX_NONE;
}

/* ================================================================ 5. main */

static const char dk_help[] =
    "vcol in a container\n\n"
    "  COMMAND ..   any command of vcol: head sales.vcol. \"help\" shows them all\n"
    "  serve        tasks as JSON over HTTP: POST /work, GET /state, GET /health\n"
    "  health       ends with 0 when serve is well\n\n"
    "Options of serve, and the variables that say the same:\n"
    "  --socket PATH           VCOL_SOCKET      the socket file (" DK_SOCKET "); health knows it too\n"
    "  --listen [ADDR][:PORT]  VCOL_LISTEN      a port as well (" DK_PORT "); only with a token, and without TLS\n"
    "  --token-file FILE       VCOL_TOKEN_FILE  Authorization: Bearer .. has to say what is in it\n"
    "  --jobs N                VCOL_JOBS        at most N tasks at once; else as many as there is room for\n"
    "  --grace SECONDS         VCOL_GRACE       at the end, for what has begun (8); docker stop kills after 10\n";

static const char *dk_env(const char *name) { const char *t = getenv(name); return t && *t ? t : NULL; }
int main(int argc, char **argv) {
    dk_init();
    dk_find();
    const char *what = argc > 1 ? argv[1] : "";
    const int serve = !strcmp(what, "serve"), health = !strcmp(what, "health");
    if (argc < 2) { fputs(dk_help, stderr); return DX_USAGE; }
    if (!serve && !health) return dk_command(argv);
    DkOpt w = {dk_env("VCOL_SOCKET"), dk_env("VCOL_LISTEN"), dk_env("VCOL_TOKEN_FILE"), dk_env("VCOL_JOBS"), dk_env("VCOL_GRACE")};
    const struct { const char *name; const char **to; } opts[] = {{"--socket", &w.socket}, {"--listen", &w.listen}, {"--token-file", &w.token_file}, {"--jobs", &w.jobs}, {"--grace", &w.grace}};
    for (int k = 2; k < argc; k++) {
        size_t j = 0;
        if (!strcmp(argv[k], "--help")) { fputs(dk_help, stdout); return DX_OK; }
        for (; j < sizeof opts / sizeof *opts; j++) {
            const size_t n = strlen(opts[j].name);
            if (strncmp(argv[k], opts[j].name, n) || (argv[k][n] && argv[k][n] != '=')) continue;
            if (argv[k][n]) *opts[j].to = argv[k] + n + 1;
            else if (k + 1 < argc) *opts[j].to = argv[++k];
            else { dk_note("%s needs a value", opts[j].name); return DX_USAGE; }
            break;
        }
        if (j == sizeof opts / sizeof *opts) { dk_note("%s is no option of %s (--help)", argv[k], what); return DX_USAGE; }
    }
    if (!w.socket) w.socket = DK_SOCKET;
    return health ? dk_health(w.socket) : dk_serve(&w);
}
