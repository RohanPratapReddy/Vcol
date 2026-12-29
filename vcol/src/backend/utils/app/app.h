/* app.h: the local service of the database app (`vcol app`). Internal, not installed. Pages in a browser on this computer talk to it over a WebSocket (utils/socks/ws.c) with the messages of app.proto.
 * It has no logic of its own: questions go to vdb_exec and vdb_do, and nothing is stored.
 *
 * WHO MAY. Only 127.0.0.1. Host and Origin have to be exactly this service, so no other website reaches it, also not by tricks with names. The first page needs the code from the address, which counts once
 * and for 30 seconds; it then gets a secret for this run. vcol app started again gets a new code from a service that still has work, with a word from a file that only this account can read. Files: only .vcol and .vcolx below the folders that were named at the start, without links and hidden names; commands cannot name files. Exports (work.c) make only
 * .csv, .jsonl, .xlsx, .vcol, .sql and .redis there, and replace one only when the page says so; a .vcol never.
 *
 * THREADS. One for each page. Each open file has three more, made when they are first needed: one reads, one changes, one does long work, each with a handle of its own, so reading never waits for a change. Long work goes on
 * when its page has gone, and the service with it; a page that comes back, or vcol app started again for the same folders, finds it. Everybody sleeps when nothing is asked; only a file that is being looked at is asked twice a second whether somebody has changed it. */
#ifndef VCOL_APP_H
#define VCOL_APP_H
#include "../../vcol.h"
typedef struct {
    const char *const *folder; uint32_t nfolder;
    uint32_t idle_ms;                                                 /* it ends so long after the last page has gone, 0: 30000 */
    const volatile int *stop;
    void (*ready)(void *ctx, const char *address);                    /* http://127.0.0.1:PORT/#CODE, once */
    void (*said)(void *ctx, const char *text);                        /* NULL, or: something for the person at the terminal, such as how long work has ended that no page listens to */
    void *ctx;
} WapServe;
int wap_real(void);                                                    /* 0: built without the pages of the app (vcol/src/frontend/schema-viewer: npm run build), so a bare page to try the service is there */
int wap_serve(const WapServe *o, char *err, size_t errlen);           /* until *stop, or nobody is there any more. At once when a service for these folders still has work: ready then got the address of a page of that one */
#endif
