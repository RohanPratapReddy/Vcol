/* hex.h: the bytes of any file, to look at and to change. Design: .dmp/design/viewers.md, sections 3 and 4
 *
 * C reads, works out, changes and saves; windows, pages and terminals draw. The bytes are the only truth: everything else is worked out from them, and what cannot be shown says why. Only what is asked for is read, so a
 * file of 100 GB opens as fast as one of 1 KB. Ordinary files only. A file of Vcol can be looked at, not changed. */
#ifndef VCOL_HEX_H
#define VCOL_HEX_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_BYTES_WINDOW (1u << 20)                                  /* the most that is given at once */

typedef struct VcolBytes VcolBytes;                                   /* one file that is open. One thread at a time */
int vcol_bytes_open(const char *path, int change, VcolBytes **out, char *err, size_t errlen);      /* change = 0: only to look at */
void vcol_bytes_close(VcolBytes *v);                                  /* what was not saved is gone: `state` tells before */
/* The characters of Shift-JIS, EUC-KR, GB18030 and Big5 from a file of the format VTAB (viewer/exotic/text/tables.h; tables/characters.vtab is the one that comes along) instead of those in the program; NULL: again those. The file is mapped and stays so until the
 * program ends: nobody may write into it. For tables of one's own making, not for files of others */
int vcol_bytes_tables(const char *path, char *err, size_t errlen);

/* ask: a JSON object -> out: JSON. "do":
 *
 * without a file (v may be NULL), bytes said as "hex", as "text" with "as", or as "value" with "type":
 *   views                              {"encodings":[..],"notations":[..],"numbers":[..],"times":[..]}: the names that are known
 *   make                               {"n","hex"}: the bytes of it. as: an encoding or a notation; type: u8, i16le, u24, u32be, f16, bf16, f32, f64, leb128, uleb128, bits ("01001101") ..,
 *                                      or a time, typed as 2026-12-30 14:05:09: unix32, unix64, unixms, filetime, dos, dosdate, dostime ("14:05:08"), ole. le or be behind the name; le if nothing is said
 *   inspect | texts | write            as below, of these bytes
 *
 * with a file:
 *   state                              {"path","size","change","own","changed","undo","redo","outside"}. own: a file of Vcol. outside: somebody else changed the file
 *   rows     at length as              {"at","n","size","hex","text","kinds","new":[[at,n],..]}: one sign of text and of kinds per byte. as: ascii (default), iso-8859-1, windows-1252, ebcdic-037, ebcdic-1047.
 *                                      kinds: p printable, s blank, z zero, c control, x no character. new: what was changed and not yet saved
 *   chars    at length as              {"at","n","sure","chars":[[n,"text"],[n,null,"why"],[n,"two characters","pair"],..]}: every character of a text has n bytes. at: moved back to the beginning of the character;
 *                                      sure false: in this encoding the beginning cannot be found from here
 *   show     at length as row colour   {"text":".."} for a terminal; row: 8, 16 or 32 bytes
 *   inspect  at                        {"at","numbers":[{"name","type","n","le","be","le_hex","be_hex","le_to","be_to"}..],"times":[{"name","type","n","le","be"}..],"bits","byte","characters":[{"as","n","text","code"}..],"character":{..}}:
 *                                      what may stand here, in both orders at once. null: there are not enough bytes. le_note, be_note: subnormal. n: its bytes, to go on behind it. type: for `change`, which writes another value
 *                                      there. le_to: [place, place]: where the number points to, counted from the beginning and from here; null: outside of the file. leb128, uleb128 have value, hex and value_to instead
 *   texts    at length as              [{"as","text","wrong"}]: in this encoding, or in all. length: 64 if nothing is said
 *   write    at length as              {"text":".."}: these bytes in a notation: hex, hex-small, hex-spaced, c, escaped, base64, base32, base58 (up to 256 bytes), ascii85, base85, percent, html, quoted-printable
 *   find     at back most, and the bytes, or "pattern":"4D ?? 5?"      {"at":place or null,"next":place or null}: looks at most `most` bytes far (64 MB if nothing is said). at null and a next: not finished, ask again
 *                                      from there. back:true: towards the beginning, what begins before `at`
 *   sum      at length most again      {"at","n","done","ready","crc32","adler32","sha256"}: goes `most` bytes further; ask with the same at and length until ready. Whoever does not ask any more has stopped it
 *   entropy  at length most again      {"at","n","done","ready","entropy","most":8,"random","is","warning","note","part","each","parts":[..],"values","often":{"byte","count"}}: how evenly the bytes are used, in bits per byte: 0: always the same
 *                                      one, 8: as in random bytes. In steps, as sum. parts: the same for up to 256 stretches of `each` bytes, for a picture. warning: "Warning: This file might be Encrypted!" (a window writes the last word
 *                                      bold), once the whole file was read and it, or a long part of it (part: {at, n}; 4 KB or more, and a quarter of the file or 1 MB), looks random without being a known packed format, or says itself that it is encrypted; else null. note: why, or why not. is: what the first bytes say it is
 *   change   changes:[{"at","n", bytes}] insert typed      one after the other, undone together. n: the bytes that go; if it is not said, as many as come. insert:true: the length may change. typed:true: what is
 *                                      typed one after the other is undone together
 *   undo | redo                        {"at","n"}: what is to be marked now
 *   check                              {"checked","warnings":[..]}: before saving: no UTF-8 any more, byte order mark, line ends. checked false: too large (64 MB) to be looked at
 *   save     path backup replace links anyway      backup:true: the old file stays as NAME.bak, replace:true: also in place of an older one, and of a file that is there under `path`. links:true: although the file has
 *                                      other names, which then keep the old bytes. anyway:true: although somebody else changed it. path: another name, and that is the file from now on
 * change and save answer with the state after it. Numbers beyond 2^53 and all values are texts, so that a page does not round them; places are numbers */
int vcol_bytes(VcolBytes *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
