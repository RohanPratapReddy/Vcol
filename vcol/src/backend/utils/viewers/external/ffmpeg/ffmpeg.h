/* ffmpeg.h: pictures, sound and film that Vcol does not read itself, through an ffmpeg that the user has downloaded and switched on
 *
 * Vcol does not come with ffmpeg, does not link to its libraries, load or fetch it. Without {"do":"on"} by the user nothing here starts anything; `state` says where one was found. See ../libreoffice/extern.c. Which formats
 * it knows, under which licence it stands and which patents count for it (H.264, H.265, AAC ..) depends on the ffmpeg that the user has chosen; that choice, and what is done with it, is the user's.
 *
 * Only files are read, one at a time: lists that name other files or addresses (m3u8, concat, dash, sdp) are refused, and nothing goes over the network. */
#ifndef VCOL_FFMPEG_H
#define VCOL_FFMPEG_H
#include "../../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Times are in milliseconds. ask: a JSON object -> out: JSON. "do":
 *   state | on path | off              as in ../libreoffice/libreoffice.h. The program ffprobe has to lie beside ffmpeg
 *   codecs                             {"video":[{"name","about"}],"audio":[..]}: what this ffmpeg can write, for `video` and `audio` below
 *   info    path                       {"format","about","ms","bytes","rate","tags":{..},"streams":[{"index","kind":"video|audio|subtitle|data","codec","profile","w","h","pixels","fps","sound","channels","layout","bits","rate",
 *                                      "cover","tags":{..}}],"chapters":[{"from","to","title"}]}. rate: bits per second; what the file does not say is not there
 *   frame   path at_ms width           {"id","path","to":"png"}: one picture of a film, the cover of a piece of music, or a picture that browsers cannot show (.heic, .tiff, .psd, .exr, .jxl ..), as a private copy
 *   wave    path columns               {"ms","peaks":[[low,high],..]}: how loud it is, for a drawing; -32768..32767. columns: 1000 if nothing is said, up to 20000
 *   view    path                       {"id","path","to"}: a private copy that every browser plays: .webm (VP9 and Opus, at most 1280 wide), of sound a .flac, of a picture a .png. Long films take long: `info` first, and
 *                                      play the file itself when the browser can
 *   convert path out to replace, and   out: the new file; its ending says the format, or `to`. from_ms, length_ms: only this part. video, audio: names from `codecs`, or "copy": the same bytes; without them ffmpeg chooses.
 *           ..                         width, height, fps; quality: 0..63, less is better (what it means is up to the codec); video_k, audio_k: kbit per second; sound: samples per second; channels: 1..8;
 *                                      silent:true: without sound; no_tags:true: without title, place and other notes. {"path","to"}
 *   close   id                         a private copy goes. What nobody closes goes after a week
 * limit_s: at most so long (120; view and convert: 86400). It tells how far it is, in ms, and can be stopped like all long work */
int vcol_ffmpeg(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
