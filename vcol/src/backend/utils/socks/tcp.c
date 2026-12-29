/* tcp.c: bytes over TCP for secure.c (socks.h). Every socket is non-blocking and waits in poll, so nothing here hangs longer than it was told to; only the look-up of a name takes as long as the
 * system wants. */
#include "socks.h"
#ifdef VCOL_UTILS_INSIDE
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET VsoFd;
#define VSO_NOFD INVALID_SOCKET
#else
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
typedef int VsoFd;
#define VSO_NOFD (-1)
#endif
#ifdef _WIN32
static void vso_fd_stop(VsoFd fd) { shutdown(fd, SD_BOTH); }
#else
static void vso_fd_stop(VsoFd fd) { shutdown(fd, SHUT_RDWR); }      /* whoever reads or writes there finds it closed. fd stays taken until vso_fd_close */
#endif
#define VSO_LISTENS 8                                                 /* addresses that one name may stand for */

static uint64_t vso_left(uint64_t until) { const uint64_t now = sys_mono_ms(); return until > now ? until - now : 0; }

#ifdef _WIN32
static int vso_net_ok;
static void vso_net_first(void) { WSADATA d; vso_net_ok = !WSAStartup(MAKEWORD(2, 2), &d); }
static int vso_net(char *err, size_t errlen) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, vso_net_first);
    return vso_net_ok ? VU_OK : vu_fail(err, errlen, VU_E_UNSUPPORTED, "this system has no network");
}
static void vso_fd_close(VsoFd fd) { closesocket(fd); }
static int vso_again(void) { const int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINTR || e == WSAEINPROGRESS; }
static const char *vso_reason(int e, char t[80]) {
    const char *s = e == WSAECONNREFUSED ? "nobody listens there" : e == WSAETIMEDOUT ? "no answer" : e == WSAEADDRINUSE ? "another program listens there" : e == WSAENETUNREACH || e == WSAEHOSTUNREACH ? "no way there"
                  : e == WSAEACCES ? "not allowed" : NULL;
    if (s) snprintf(t, 80, "%s", s); else snprintf(t, 80, "network error %d", e);
    return t;
}
static int vso_errno(void) { return WSAGetLastError(); }
static int vso_poll(WSAPOLLFD *p, uint32_t n, int ms) { return WSAPoll(p, n, ms); }
typedef WSAPOLLFD VsoPoll;
static int vso_unblock(VsoFd fd) { u_long one = 1; return ioctlsocket(fd, FIONBIO, &one); }
#else
static int vso_net(char *err, size_t errlen) { (void)err; (void)errlen; return VU_OK; }
static void vso_fd_close(VsoFd fd) { close(fd); }
static int vso_again(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
static const char *vso_reason(int e, char t[80]) { snprintf(t, 80, "%s", sys_strerror(e)); return t; }
static int vso_errno(void) { return errno; }
typedef struct pollfd VsoPoll;
static int vso_poll(VsoPoll *p, uint32_t n, int ms) { return poll(p, (nfds_t)n, ms); }
static int vso_unblock(VsoFd fd) { const int f = fcntl(fd, F_GETFL, 0); return f < 0 ? -1 : fcntl(fd, F_SETFL, f | O_NONBLOCK); }
#endif

/* Windows does not wake who waits for a socket when another thread shuts it down (vso_fd_stop): so it looks now and then */
#ifdef _WIN32
#define VSO_LOOKS 200
static int vso_stopped(VsoFd fd, short what) { char c = 0; return (what & POLLOUT ? send(fd, &c, 0, 0) : recv(fd, &c, 1, MSG_PEEK)) == SOCKET_ERROR && WSAGetLastError() == WSAESHUTDOWN; }
#else
#define VSO_LOOKS 1000000
static int vso_stopped(VsoFd fd, short what) { (void)fd; (void)what; return 0; }
#endif

/* 1, 0: not in this time, -1. An error of the socket counts as ready: the next call says which */
static int vso_ready(VsoFd fd, short what, uint64_t until) {
    for (;;) {
        VsoPoll p;
        memset(&p, 0, sizeof p);
        p.fd = fd; p.events = what;
        const uint64_t left = vso_left(until), most = VSO_LOOKS;
        const int r = vso_poll(&p, 1, left > most ? (int)most : (int)left);
        if (r > 0 || (!r && vso_stopped(fd, what))) return 1;
        if (r < 0 && !vso_again()) return -1;
        if (!vso_left(until)) return 0;
    }
}
static void vso_set(VsoFd fd) {                                       /* a connection: small messages go at once, and one that is dead is noticed some day */
    const int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    (void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, (const char *)&one, sizeof one);
#ifndef _WIN32
    sys_quiet(fd);
#endif
}
static VsoFd vso_socket(const struct addrinfo *a) {                   /* children do not inherit it */
#ifdef _WIN32
    VsoFd fd = WSASocketW(a->ai_family, a->ai_socktype, a->ai_protocol, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
#elif defined(SOCK_CLOEXEC)
    VsoFd fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
#else
    VsoFd fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd != VSO_NOFD) fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
    if (fd != VSO_NOFD && vso_unblock(fd)) { vso_fd_close(fd); return VSO_NOFD; }
    return fd;
}
static int vso_look_up(const char *address, int listens, struct addrinfo **out, char *err, size_t errlen) {
    char host[256];
    const char *at = address, *colon = strrchr(at, ':'), *end = colon ? colon : at + strlen(at), *port = colon ? colon + 1 : VSO_PORT;
    struct addrinfo want;
    int rc = vso_net(err, errlen);
    if (rc) return rc;
    if (*at == '[') {
        end = strchr(++at, ']');
        if (!end || (end[1] && end[1] != ':')) return vu_fail(err, errlen, VU_E_ARG, "%s: no address: [IPv6]:port", address);
        port = end[1] ? end + 2 : VSO_PORT;
    } else if (colon && strchr(at, ':') != colon) return vu_fail(err, errlen, VU_E_ARG, "%s: an IPv6 address stands in [ ]", address);
    const size_t n = (size_t)(end - at);
    if (n >= sizeof host || (!n && !listens) || !*port || strspn(port, "0123456789") != strlen(port) || strlen(port) > 5) return vu_fail(err, errlen, VU_E_ARG, "%s: an address is host:port", address);
    memcpy(host, at, n); host[n] = 0;
    memset(&want, 0, sizeof want);
    want.ai_family = AF_UNSPEC; want.ai_socktype = SOCK_STREAM; want.ai_flags = listens ? AI_PASSIVE : 0;
    const int g = getaddrinfo(n ? host : NULL, port, &want, out);
    if (g || !*out) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: %s", address, g ? gai_strerror(g) : "no address");
    return VU_OK;
}
static int vso_here(const struct sockaddr *a) {
    static const uint8_t one[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    if (a->sa_family == AF_INET6) return !memcmp(&((const struct sockaddr_in6 *)(const void *)a)->sin6_addr, one, 16);
    return a->sa_family == AF_INET && ntohl(((const struct sockaddr_in *)(const void *)a)->sin_addr.s_addr) >> 24 == 127;
}
/* every address that the name stands for is tried, one after the other; the time is shared between those that are left */
static int vso_tcp_connect(const char *address, uint64_t until, VsoFd *out, char *err, size_t errlen) {
    struct addrinfo *list = NULL;
    char why[80] = "no answer";
    uint32_t n = 0;
    int rc = vso_look_up(address, 0, &list, err, errlen);
    if (rc) return rc;
    *out = VSO_NOFD;
    for (struct addrinfo *a = list; a; a = a->ai_next) n++;
    for (struct addrinfo *a = list; a && *out == VSO_NOFD && vso_left(until); a = a->ai_next, n--) {
        const VsoFd fd = vso_socket(a);
        const uint64_t most = n > 1 && vso_here(a->ai_addr) ? 300 : UINT64_MAX;      /* localhost is two addresses: this computer answers at once, but Windows asks for 2 seconds where nobody listens */
        if (fd == VSO_NOFD) { vso_reason(vso_errno(), why); continue; }
        int e = connect(fd, a->ai_addr, (socklen_t)a->ai_addrlen) ? vso_errno() : 0;
#ifdef _WIN32
        const int begun = e == WSAEWOULDBLOCK;
#else
        const int begun = e == EINPROGRESS || e == EINTR;
#endif
        if (begun) {
            socklen_t l = sizeof e;
            if (vso_ready(fd, POLLOUT, sys_mono_ms() + (vso_left(until) / n < most ? vso_left(until) / n : most)) != 1) { snprintf(why, sizeof why, "no answer"); vso_fd_close(fd); continue; }
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (char *)&e, &l)) e = vso_errno();
        }
        if (e) { vso_reason(e, why); vso_fd_close(fd); continue; }
        vso_set(fd);
        *out = fd;
    }
    freeaddrinfo(list);
    return *out != VSO_NOFD ? VU_OK : vu_fail(err, errlen, VU_E_IO, "%s: %s", address, why);
}
static int vso_tcp_listen(const char *address, VsoFd fd[VSO_LISTENS], uint32_t *n, char *err, size_t errlen) {
    struct addrinfo *list = NULL;
    char why[80] = "no address";
    int rc = vso_look_up(address, 1, &list, err, errlen);
    *n = 0;
    if (rc) return rc;
    for (struct addrinfo *a = list; a && *n < VSO_LISTENS; a = a->ai_next) {
        const VsoFd s = vso_socket(a);
        const int one = 1;
        if (s == VSO_NOFD) { vso_reason(vso_errno(), why); continue; }      /* a machine without IPv6 */
#ifdef _WIN32
        (void)setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one, sizeof one);      /* or another program could take the port over */
#else
        (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#endif
        if (a->ai_family == AF_INET6) (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&one, sizeof one);
        if (bind(s, a->ai_addr, (socklen_t)a->ai_addrlen) || listen(s, 128)) { vso_reason(vso_errno(), why); vso_fd_close(s); continue; }
        fd[(*n)++] = s;
    }
    freeaddrinfo(list);
    return *n ? VU_OK : vu_fail(err, errlen, VU_E_IO, "%s: %s", address, why);
}
static VsoFd vso_tcp_accept(VsoFd l, char who[80]) {                  /* VSO_NOFD: nobody after all */
    struct sockaddr_storage a;
    socklen_t n = sizeof a;
    char host[64], port[8];
#ifdef __linux__
    const VsoFd fd = accept4(l, (struct sockaddr *)&a, &n, SOCK_CLOEXEC | SOCK_NONBLOCK);
#else
    const VsoFd fd = accept(l, (struct sockaddr *)&a, &n);
#endif
    if (fd == VSO_NOFD) return fd;
#ifdef _WIN32
    SetHandleInformation((HANDLE)fd, HANDLE_FLAG_INHERIT, 0);
#elif !defined(__linux__)
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
#ifndef __linux__
    if (vso_unblock(fd)) { vso_fd_close(fd); return VSO_NOFD; }
#endif
    vso_set(fd);
    if (getnameinfo((struct sockaddr *)&a, n, host, sizeof host, port, sizeof port, NI_NUMERICHOST | NI_NUMERICSERV)) snprintf(who, 80, "somebody"); else snprintf(who, 80, "%s port %s", host, port);
    return fd;
}
/* bytes, VSO_CLOSED, VSO_AGAIN: nothing until then, VSO_FAILED */
static int64_t vso_tcp_read(VsoFd fd, void *p, size_t n, uint64_t until) {
    for (;;) {
        const int64_t k = (int64_t)recv(fd, (char *)p, n > 1u << 30 ? 1 << 30 : (int)n, 0);
        if (k >= 0) return k;
        if (!vso_again()) return VSO_FAILED;
        const int r = vso_ready(fd, POLLIN, until);
        if (r <= 0) return r ? VSO_FAILED : VSO_AGAIN;
    }
}
static int vso_tcp_write(VsoFd fd, const void *p, size_t n, uint32_t ms) {      /* 0: all. ms: so long the other side may take nothing at all */
    const char *q = (const char *)p;
#ifdef _WIN32
    const int flags = 0;
#else
    const int flags = MSG_NOSIGNAL;
#endif
    while (n) {
        const int64_t k = (int64_t)send(fd, q, n > 1u << 30 ? 1 << 30 : (int)n, flags);
        if (k > 0) { q += k; n -= (size_t)k; continue; }
        if (k < 0 && !vso_again()) return -1;
        if (vso_ready(fd, POLLOUT, sys_mono_ms() + ms) != 1) return -1;
    }
    return 0;
}
#endif
