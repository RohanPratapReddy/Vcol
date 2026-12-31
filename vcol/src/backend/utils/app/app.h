/* app.h: the local service of the database app (`vcol app`). Internal, not installed. Pages in a browser on this computer talk to it over a WebSocket with the messages of app.proto. The port and the WebSocket are in Rust (door.h), and so is the first look at every message (wire.h).
 * It has no logic of its own: questions go to vdb_exec and vdb_do, and nothing is stored but the names of what was open the last time (last.c).
 *
 * WHO MAY. Only 127.0.0.1. Host and Origin have to be exactly this service, so no other website reaches it, also not by tricks with names. The first page needs the code from the address, which counts once
 * and for 30 seconds; it then gets a secret for this run. vcol app started again gets a new code from a service that still has work, with a word from a file that only this account can read. Files: only .vcol and .vcolx below the folders that were named at the start, without links and hidden names; commands cannot name files. Exports (work.c) make only
 * .csv, .jsonl, .xlsx, .vcol, .sql and .redis there, and replace one only when the page says so; a .vcol never.
 *
 * SIGNING IN. With users (utils/users/ucred.h) a page that has shown the code or the secret can do nothing before somebody signs in there, and then only what this user may: the rights are looked up at
 * every question and are an upper limit for each handle (Vdb.cap), above which nothing in a file can lift them. Another connection signs in again, also with the secret. This binds who uses the page.
 * The account of the computer that started the service can read ordinary files with any program; those that are protected (vcol users protect) it cannot, without the password of the file of users.
 * Rights may be given for single files, databases and tables; names of others are not told. Who does nothing for some time is signed out (policy idle_minutes), and whoever has the right users changes the
 * others here, also while the service runs. A provider (vcol users provider) can sign in too: utils/users/oauth.h. Its page sends the browser back to http://127.0.0.1:PORT/oauth.
 *
 * What came later than users: long work belongs to who began it, and nobody else hears of it. It ends when the rights of that user change. Files that it writes need the right to create at their place (and to drop,
 * when something is there). A copy of a protected database is protected too. Servers are for who has the right users only: the keys to them are those of this account, and no permission here reaches over there.
 *
 * THREADS. One waits for all connections (the door), one for each page. Each open file has three more, made when they are first needed: one reads, one changes, one does long work, each with a handle of its own, so reading never waits for a change. Long work goes on
 * when its page has gone, and the service with it; a page that comes back, or vcol app started again for the same folders, finds it. Everybody sleeps when nothing is asked; only a file that is being looked at is asked twice a second whether somebody has changed it. */
#ifndef VCOL_APP_H
#define VCOL_APP_H
#include "../../vcol.h"
#include "../users/ucred.h"
typedef struct {
    const char *const *folder; uint32_t nfolder;
    const char *of;                                                   /* whose pages: "hub", "archive", "files", "versions", "dataset"; NULL: the databases */
    uint32_t idle_ms;                                                 /* it ends so long after the last page has gone, 0: 30000 */
    uint16_t port;                                                    /* 0: any that is free. A provider may want to know it before */
    VucStore *users;                                                  /* NULL: nobody has to sign in. Stays the caller's */
    const volatile int *stop;
    void (*ready)(void *ctx, const char *address);                    /* http://127.0.0.1:PORT/#CODE, once */
    void (*said)(void *ctx, const char *text);                        /* NULL, or: something for the person at the terminal, such as how long work has ended that no page listens to */
    void *ctx;
} WapServe;
int wap_real(const char *of);                                                    /* 0: built without the pages of the app (vcol/src/frontend/schema-viewer: npm run build), so a bare page to try the service is there */
int wap_serve(const WapServe *o, char *err, size_t errlen);           /* until *stop, or nobody is there any more. At once when a service for these folders still has work: ready then got the address of a page of that one */
#endif
