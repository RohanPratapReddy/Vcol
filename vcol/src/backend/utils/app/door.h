/* door.h: the port of the local service, the requests of the browser and its WebSockets, in Rust (_safe/door). The C code gets whole messages and gives whole answers, and never sees the socket.
 * The structs and functions stand by hand in _safe/door/src/ffi.rs: change both together. */
#ifndef VCOL_APP_DOOR_H
#define VCOL_APP_DOOR_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct VcolDoor VcolDoor;
typedef struct VcolDoorLine VcolDoorLine;                             /* the way of answers to one page */
/* kind and body stay where they are as long as the program runs. body NULL: text is sent */
typedef struct { const char *kind; const uint8_t *body; uint64_t n; int gzip; char text[64]; } VcolDoorPage;
/* called by several threads at once, those with a guest one after the other for each guest and all on the same thread, which is only for this guest */
typedef struct {
    void *ctx;
    int (*get)(void *ctx, const char *path, int origin, VcolDoorPage *out);      /* every path but /ws -> 200, 400, 403 or 404. origin: the request said where it comes from */
    void *(*come)(void *ctx, const VcolDoorLine *line);               /* a page has opened its WebSocket: the guest, or NULL: no room. line is good until gone comes back */
    int (*ask)(void *guest, uint8_t *p, uint64_t n);                  /* one message; the bytes may be written over. 0, or the number the connection ends with. Until the first 0 only 4096 bytes and 10 s */
    void (*wait)(void *guest);                                        /* nothing was asked for 30 s */
    void (*gone)(void *guest);                                        /* it has ended; this is the last call */
} VcolDoorHouse;
/* fd: a socket that listens; it belongs to the door from here on, also when this fails. host: 127.0.0.1:PORT, the only one that Host and Origin may name. most: bytes of a message. NULL: err says why */
VcolDoor *vcol_door_open(int64_t fd, const char *host, uint64_t most, const VcolDoorHouse *house, char *err, size_t errlen);
void vcol_door_close(VcolDoor *d);                                    /* everybody is gone when it comes back; what was being asked is finished first */
int vcol_door_say(const VcolDoorLine *l, const uint8_t *p, uint64_t n);      /* comes back when it has gone out. 0, -1: the page is not there any more. From every thread */
#ifdef __cplusplus
}
#endif
#endif
