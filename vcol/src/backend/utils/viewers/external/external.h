/* external.h: LibreOffice and ffmpeg that the user has installed: libreoffice/libreoffice.h and ffmpeg/ffmpeg.h say what they are asked, libreoffice/extern.c how they are run, cli.c is their part of the program vcol */
#ifndef VCOL_EXTERNAL_H
#define VCOL_EXTERNAL_H
#include "libreoffice/libreoffice.h"
#include "ffmpeg/ffmpeg.h"
#ifdef __cplusplus
extern "C" {
#endif
/* For the calls of this thread that follow: *stop not 0 ends the program that runs, with all it has started. tell: how far it is, about ten times a second (ffmpeg: milliseconds; total 0: not known). Both NULL: over.
 * Without it Ctrl+C would end only Vcol, and the other program would work on. stop and ctx have to stay until then */
void vcol_external_watch(const volatile int *stop, void (*tell)(void *ctx, uint64_t done, uint64_t total), void *ctx);
#ifdef __cplusplus
}
#endif
#endif
