/* media.h: pictures, sound and film, to look at and for small changes. Design: .dmp/design/viewers.md, section 19
 *
 * Vcol decodes and writes only formats that are open and free of patents that are still in force; no program of the user is needed for them, and files may be of any size.
 * Pictures  read: PNG, JPEG, GIF, BMP, TIFF, WebP without loss, QOI, TGA, PBM PGM PPM PAM PFM, farbfeld, PCX, SGI, Sun raster, Radiance HDR, ICO. Written: PNG, JPEG (baseline), WebP without loss, GIF, TIFF, BMP, PPM, PAM, farbfeld, QOI, TGA.
 *           Camera data (EXIF), the profile of the colours (ICC) and XMP go along into PNG, JPEG, WebP and TIFF.
 * Sound     read: WAV, RF64, W64, AIFF, AU, CAF, VOC, FLAC, MP3, Vorbis. Written: WAV, FLAC, MP3, AIFF, AU, CAF.
 * Film      read: films of JPEG pictures (AVI, MOV, MP4, Matroska), AVI without packing, Y4M, APNG, GIF, WebP without loss, TIFF with pages. Written: MOV and AVI (JPEG pictures, with the sound), Y4M, APNG, GIF, WebP, TIFF.
 * What is packed in another way (H.264, HEVC, AV1, VP9, AAC, Opus ..) is not decoded. The page hands it to the browser as it is; and what can be done without decoding is done here, without any loss (state: "copied":true): in MP4, MOV, M4A,
 * Matroska and WebM a part of it, taking the sound out or alone, and in MP4 turning by quarters and tags. All the rest is done by a program of the user: ../viewers.h. */
#ifndef VCOL_MEDIA_H
#define VCOL_MEDIA_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_MEDIA_PIECE (4u << 20)                                   /* the most that `bytes` gives at once */

typedef struct VcolMedia VcolMedia;                                   /* one file that is open. One thread at a time */
int vcol_media_is(const char *path);                                  /* 1: a picture, sound or film that is known here */
/* VU_E_UNSUPPORTED: it is none */
int vcol_media_open(const char *path, int change, VcolMedia **out, char *err, size_t errlen);
void vcol_media_close(VcolMedia *v);                                  /* what was not saved is gone: `state` tells before */

/* ask: a JSON object -> out: JSON. "do":
 *   state                              {"path","kind":"picture|sound|film","format","codec","sound","w","h","bits","ms","fps","frames","rate","channels","size","type","copied","change","why","changed","undo","redo","outside","lost","writes":[..]}
 *                                      type: as which a browser shows it, null: it does not, then `show` makes something that it does. copied: it cannot be decoded, only cut. lost: notes had no place in the file that was saved last. writes: endings for `save`
 *   show     part:"sound"              {"type","size","made"}: what `bytes` gives from now on, until something changes. made:true: another form of it (PNG, WAV). part: of a film only what is heard, as WAV; its pictures come from `frame`
 *   bytes    at length                 {"at","size","data"}: Base64, at most 4 MB at once
 *   frame    at_ms width x y across down   {"type","w","h","data"}: one picture of a film, or the picture itself; width: smaller; x y across down: only this rectangle of it, for very large ones
 *   wave     columns from_ms to_ms     {"ms","peaks":[[low,high],..]}: how loud it is, -32768..32767. columns: 1000 if nothing is said, up to 20000
 *   notes                              {"tags":{..},"exif":{..}|null,"place":{..}|null}
 *   cover                              {"type","data"}: the picture in a piece of music; null: there is none
 *
 *   of a picture (and of every picture of a film); places in points from the upper left corner:
 *   crop     left top width height     resize   width height method        turn     degrees whole        flip     way:"h"|"v"       upright (as the camera was held)
 *   grey     invert                    light    by                         contrast by                   colours  by                sharpen by          blur by
 *   line     x1 y1 x2 y2 colour thick  box      x y width height colour thick                            ellipse  x y across down colour thick          letters  x y text colour size
 *                                      colour: [r,g,b]. thick 0: filled. turn: against the clock; whole:false: the picture keeps its size
 *   of a sound; times in seconds:
 *   keep     from to                   cut      from to: that part goes    fade     in out               gain     by (decibel)      level    to (LUFS)
 *   mono     backwards                 rate     to                          speed    by (as high as before)
 *   of a film: those of a picture, and these, which change the sound in the same way:
 *   part     from to                   speed    by                         backwards                     fps      to                       mute
 *   of all, and the pictures and samples keep their bytes:
 *   tags     set:{"title":"..",..}     null takes one out                  strip      all that is written about it goes, also the place
 *
 *   undo | redo                        after a save neither is possible
 *   save     path backup replace links anyway quality loss      the first five as in ../md/md.h. The ending says the format; one for sound takes that out of a film. quality: 1..100 for JPEG, MOV and AVI, 92 if nothing is said; for MP3 64..320 kbit
 *                                      in a second, 256 (one channel: 128). loss: a film may lose its sound, if the format has no place for it
 * What changes something answers with the state. A part of a film that is only copied begins in MP4 where it was asked for; in Matroska and WebM at the last picture before that which needs no other one */
int vcol_media(VcolMedia *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
