/* desk.h: the service of app.h inside the program that shows the pages, for the desktop app (vcol/src/frontend/schema-viewer/src-tauri). Internal, not installed.
 * There is no port, no address and no code: the page hands its questions (app.proto) to vdk_ask, and the answers come to say. Other programs cannot reach it.
 * What app.h says about files, users and rights is the same here. Only the folders are not named at the start: a folder is there from when the person has chosen it, or a file in it, in a window of the system.
 * They are remembered for the next time, in the state folder of this account. */
#ifndef VCOL_DESK_H
#define VCOL_DESK_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct VdkDesk VdkDesk;
/* *locked: this account has a file of users, and its password is missing or wrong; then there is nothing to be closed. password: NULL: none was asked for yet */
int vdk_open(VdkDesk **d, const char *password, int *locked, char *err, size_t errlen);
/* a page begins, the one before it ends: long work of that one goes on. say is called by several threads, one at a time, and shall come back soon; p is only good until then. p NULL: this page gets no more answers */
int vdk_page(VdkDesk *d, void (*say)(void *ctx, const uint8_t *p, uint64_t n), void *ctx, char *err, size_t errlen);
int vdk_ask(VdkDesk *d, const uint8_t *p, uint64_t n);                 /* one Ask of app.proto. Comes back at once; in this order. -1: there is no page */
int vdk_folder(VdkDesk *d, const char *path, uint32_t *no, char *err, size_t errlen);      /* a folder, or a file: then the one it is in. *no: its number for the page */
int vdk_name(const VdkDesk *d, uint32_t no, char *name, size_t room);  /* of that folder, without where it is. -1: there is none */
void vdk_close(VdkDesk *d);                                            /* what has begun to change a file is finished; long work ends */
#ifdef __cplusplus
}
#endif
#endif
