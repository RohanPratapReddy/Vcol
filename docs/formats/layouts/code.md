# Code

How code is stored as data that nothing runs.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

Vcol never runs what is stored here. It is data that can be searched and compared.

## Code

Dtype `0xF0`. One row is a *bundle*: the methods of a class, a function with what is defined inside it, or a module. It says what a program did, for reading, comparing and searching.

**Code in a file is never executed: not by a reader, a writer, a checker, a port or a tool, and not with an option.** There is no byte form of a method, no way back to one, and nothing that imports a module by a name from a file. `tests/forbidden.py` looks for the means in the sources and in the compiled library; `tests/code.c`, part `x`, does all of the work under a filter that ends the process when it starts a program, opens a connection or asks for executable memory.

Element 0, rank 0, no rows of its own, space `P`. The tail is exactly `{"code": 1}`. Children: *valid* (role 1, optional), *about* (62, JSON, optional: one document for each bundle), and five tables that are always there: *methods* (64), *words* (65), *catches* (66), *names* (67), *constants* (68). A table is as in [State machines](trees-and-graphs.md#state-machines): dtype `0xEC`, no tail, no nulls, its own *ends* with a child space. A null bundle has no parts.

| table | role | column |
|---|---|---|
| methods | 19 key | the name, a text without nulls; `Point.move` |
| | 71, 72, 73, 74 | `u1` .. `u8`: where its words, catches, names and constants end, counted inside the bundle. They never fall, and the last ones are all there are |
| | 62 about | JSON, optional: arguments, defaults, notes, flags, .. |
| | 79 source | the source text, optional, nulls allowed |
| words | 69 word | `u8` (`0x53`), always 8 bytes |
| | 70 line | `u1` .. `u8`: line in the source, 0 unknown, optional |
| catches | 75 from, 76 until, 77 handler | words of the method; until is the one behind the last |
| | 78 depth | twice the number of values that stay on the pile, + 1 if the place of the error is put there too |
| names | 19 key | texts without nulls |
| constants | 62 about | JSON; null where *inner* says something |
| | 80 inner | 0, or `k + 1`: the constant is method `k` of this bundle. Optional |

*A word,* from the highest bit: `1F` (8 bits), op (8), kind (8), 0 (8), number (32). A distance as a number: 0, -1, 1, -2, 2 .. are 0, 1, 2, 3, 4 .., counted from the word itself. The numbers mean something only in this table; they are those of no machine. The code works on a pile of values:

| op | name | kinds, from 0 | number | takes / leaves |
|---|---|---|---|---|
| 01 | seal | | 0 | 0 / 0. The first word of every method, and nowhere else |
| 02, 03 | const, int | | constant; the value | 0 / 1 |
| 04 | fixed | nothing, class builder, AssertionError, NotImplementedError, tuple, all, any | 0 | 0 / 1 |
| 10 | get | local, cell, global, name | name | 0 / 1 |
| | | 4 attribute, 5 method | name | 1 / 1, 1 / 2 |
| | | 6 item, 7 slice | 0 | 2 / 1, 3 / 1 |
| | | 8 parent attribute, 9 parent method | name | 3 / 1, 3 / 2 |
| | | 10 special method; 11 locals | < 4; 0 | 1 / 2; 0 / 1 |
| | | 12 table or global, 13 table or cell | name | 1 / 1 |
| 11 | put | local, cell, global, name; 4 attribute; 6 item, 7 slice | name; name; 0 | 1 / 0; 2 / 0; 3 / 0, 4 / 0 |
| 12 | del | local, cell, global, name; 4 attribute; 6 item | name; name; 0 | 0 / 0; 1 / 0; 2 / 0 |
| 13 | take | | name | 0 / 1 |
| 18 | drop | value, iterator, end of loop | 0 | 1 / 0 |
| 19, 1A | copy, swap | | depth n, 1 .. 1000 | n / n + 1, n / n |
| 20 | math | + and // << @ * % or ** >> - / xor | 1: in place | 2 / 1 |
| 21 | one | minus, not, invert, truth | 0 | 1 / 1 |
| 22 | test | < <= == != > >=; is, is not, in, not in | 1: as truth value, only the first six; 0 | 2 / 1 |
| 28 | make | tuple, list, set, map, text, slice, template, piece | n; slice 2, 3; template 0; piece < 16 | n / 1; map 2n / 1; template 2 / 1; piece 2 + (n and 1) / 1 |
| 29 | add | to list, to set, to map, many to list, many to set, many to map, keyword map | depth n, 1 .. 1000 | n + 1 / n; to map n + 2 / n; keyword map n + 3 / n + 2 |
| 2A | split | exact, with rest | n; before + 256 after | 1 / n; 1 / before + after + 1 |
| 2B | text | plain, with format, convert | 0, 0, 1 .. 3 | 1 / 1, 2 / 1, 1 / 1 |
| 30 | call | plain, with names, spread | n, n, 0 | n + 2 / 1, n + 3 / 1, 4 / 1 |
| 31 | func | make, set property | 0; 1, 2, 4, 8 or 16 | 1 / 1, 2 / 1 |
| 32, 33 | cell, free | | name; count | 0 / 0 |
| 34 | inner | one value, two values | < 256 | 1 / 1, 2 / 1 |
| 38 | go | always, if true, if false, if nothing, if not nothing | distance | 0 / 0, else 1 / 0 |
| 39 | next | | distance when there is none left | 1 / 2 on both ways |
| 3A | iter | for loop, yield from, await, async loop, async next | 0; await < 3 | 1 / 1; async next 1 / 2 |
| 3B | wait | send, end, clean up, yield, start | distance, 0, 0, < 2, 0 | 2 / 2, 2 / 1, 3 / 2, 1 / 1, 0 / 1 |
| 40, 41, 42 | return, raise, again | | 0; n < 3; < 3 | 1 / 0, n / 0, 1 / 0 |
| 43 | handler | begin, end, leave with, matches, group matches, end of async loop | 0 | 1 / 2, 1 / 0, 5 / 6, 2 / 2, 2 / 2, 2 / 0 |
| 48 | import | module, name | name | 2 / 1, 1 / 2. The name is looked at and shown, nothing else |
| 50 | match | class, map, sequence, keys, length | n; 0 | 3 / 1, 1 / 2, 1 / 2, 2 / 3, 1 / 2 |

`const` < constants of the method, a name < names of the method; other counts are at most 65,536.

*Rules, checked for every method before it is written and before a word is handed out:*
1. No words, then no catches: only the name, the constants and what is said about the method are known. Otherwise the first word is `seal`, and each word is one of the table with an allowed number. Bits 39 to 32 are 0.
2. A distance leads to a word of the method, not to the seal.
3. Catches stand in order and do not overlap: `from` < `until` <= words; the handler is a word behind the seal; depth <= 1000.
4. Followed on every way, also into the handlers (which begin with depth + 1, or + 2 values), a word never takes more than there is, finds the same number of values on each way to it, and none runs off the end. At most 1000 values. Words that no way reaches are allowed.
5. At most 2^20 words, 65,536 names and constants in a method. An inner method stands behind its own; at most 64 inside each other.

These rules compare heights. They compute no value and say nothing about whether a method is harmless.

*Value for people and JSON* (informative): `{"about": .., "methods": [{"id": .., "about": .., "words": [["seal", 0], ["get local", 0], ["go if false", 7], ..], "lines": [..], "catches": [[from, until, handler, depth, 0 or 1], ..], "names": [..], "constants": [.., {"method": k}], "source": ..}]}`. In a word of `words` a number is the one stored, except for distances: there it is the number of the words, `-6` or `7`. `{"method": k}` is always an inner method, so no document of that form can be a constant.

*From CPython* (informative): `code_of` of the Python package reads methods with `dis`, without calling them, and hands over names of instructions; the C code says them in words. It knows those of CPython 3.14, and checks for each one that it takes and leaves as many values as CPython says. A method with an instruction it does not know keeps its name, its constants and `about.unknown`, the reason. Constants that JSON has no form for are objects with one name: `bytes` and `text` (a string with half characters) in hex, `int` in hex beyond 1024 bits, `float` as text when it is not finite, `complex`, `tuple`, `set`, `slice`, `name` (`Ellipsis`), and `unknown` with the kind.

A safe file holds no code.

---

[Back to the overview](README.md)
