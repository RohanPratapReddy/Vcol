/* wire.h: the first look at every message from outside, in Rust (_safe/wire). Nothing here reads a message before it. What the messages look like stands in app.proto and, once more, in
 * _safe/wire/src/table.rs; a test there compares the two. The functions stand by hand in _safe/wire/src/ffi.rs: change both together. */
#ifndef VCOL_APP_WIRE_H
#define VCOL_APP_WIRE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* one Ask. from: 0 a page before its Hello, 1 a page, 2 another computer. 0: good. 1: refused, *id is its number and err says why (only names of fields, never what stood there); 2: nobody here knows
 * this kind of question; -1: noise, the connection has to end */
int vcol_safe_wire_ask(const uint8_t *p, uint64_t n, int from, uint64_t *id, char *err, size_t errlen);
/* one Say of another computer. 0, -1 */
int vcol_safe_wire_say(const uint8_t *p, uint64_t n, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
