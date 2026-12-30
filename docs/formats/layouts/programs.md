# Programs and encodings

How the bytes of a chunk become the values of a column.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

A program is a short list of steps out of a fixed set. It has no loops, no jumps and no access to anything but the chunk and the models of the file. An unknown step is refused.

## Diagram

```text
streams of a chunk -> LOAD -> steps (ZSTD, DICT, DELTA, ..) -> EMIT -> column
                         registers, each written once
```

## Programs

Number of instructions u8, streams u8, groups u8, `lw` u8 (1, 2, 4), first stream of each group u8 each, padding to 8, instructions of 8 bytes: op u8, output register u8, input `a` u8, second input `b` u8, argument u32. They run in order. A register is written once, before it is read. Every column of the partition is given by exactly one `EMIT`. For one column a reader runs only the instructions that lead to its `EMIT`.

| op | name | output |
|---|---|---|
| 00 | LOAD | the next stream |
| 01 | ZSTD | unpacked `a`; argument 0, or 1 + number of a zstd dictionary model |
| 02 | PLANES | numbers of `b` bytes (2..8) whose byte `k` comes from register `a + k` |
| 03 | ADD | `a` + the one number in register `b`, width = argument, modulo 2^bits |
| 04 | DELTA | the number in `a`, then running sums with the differences in `b`; argument = width, difference width << 8, zigzag << 16 |
| 05 | DICT | value table model (argument) at the indices in `a`, which have `b` bytes |
| 06 | CONST | the byte in the argument, repeated |
| 07 | SPLAT | register `a`, repeated |
| 08 | RUNS | each value of `a` repeated as often as `b` says; argument = value width, length width << 8 |
| 09 | BITS | numbers of `b` bits, lowest bit first, as numbers of argument bytes; the first byte is the number of unused bits at the end |
| 0A | SPARSE | zeros, a value, zeros, a value, .., zeros: values in `a`, the number of zeros before each value and after the last in `b`; argument = value width, width of `b` << 8 |
| 0B | COPY | literals and copies of earlier output, from registers `a .. a + 3`: literals, literal lengths, match lengths, distance codes; argument = widths of the last three, 8 bits each |
| 0C | HUFFMAN | size u32, 256 code lengths of 4 bits (low half first, 0 .. 11), sizes of the first three parts u32 each, four parts of `ceil(size / 4)` symbols |
| 0D | ANS | size u32, bitmap of the used bytes (32), their frequencies u16 (sum 4096), four u32 states, u16 words: rANS, states used in turn, lower limit 2^16 |
| 0E | MARKOV | size u32, states and words as above; the frequencies are the row of the context model (argument) chosen by the byte before, 0 at the start |
| 0F | RANGE | size u32, then an adaptive binary range coder; argument = distance of the context byte, 0 for none |
| 10 | PREDICT | adds the guess from earlier output; `b` = mode (1 left, 2 up, 3 Paeth, 4 median) \| near << 4; argument = width \| far << 8 |
| 11 | GSRVQ | argument 0: a tensor archive with its own tables; else 1 + number of a tensor head model, and `a` holds block lengths u32 and block payloads |
| 12 | ATOMS | f32 rows: sum of the atoms in `a` times the weights (f32) in `b`; argument = atom model |
| 13 | PATCH | `a` + step x `b` modulo 2^bits, `b` signed; argument = width, width of `b` << 8, step << 16 |
| 14 | WAVE | pictures or sound from the i16 coefficients in `a`; argument = wave model |
| 15 | PATCHIN | `a` with the values of register `b + 1` at the rising positions (u32) in register `b`; argument = width |
| 16 | SCALE | i64 / 10^`b` as f64, rounded to a float of argument bytes |
| 17 | JOIN | `a`, then `b` |
| 18 | MOTION | frames from `a` (the first frame, then differences) and the vectors in `b`; argument = width \| height << 13 \| (channels - 1) << 26 \| (bytes per value - 1) << 28 \| (blocks of 16 instead of 8) << 29 |
| 19 | TOKENS | the texts of the vocabulary entries (model: argument) with the numbers in `a`, which have `b` bytes (1, 2), one after the other |
| 1A | SYMBOLS | count u32, then four u64 states and u32 words: u16 entry numbers, with the chances of the vocabulary (argument), each entry given the one before ([Models, programs, master table, footer](footer.md#models-programs-master-table-footer)) |
| 1B | SIZES | count u32, then four u32 states and u16 words: differences of 1 or 2 bytes, the chances of each chosen by the size of the differences around it; argument = model of kind 11 ([Models, programs, master table, footer](footer.md#models-programs-master-table-footer)) |
| 1C | FILTER | sound: differences u16 (`a`) + a guess from the samples before, with the weights i16 in `b`; argument = order (1..32) \| channels << 8 (1..15) \| shift << 16 (1..15) \| log2 of the block << 24 (8..20) |
| 1D | GREEN | adds channel 1 to channels 0 and 2 and takes off half the range, modulo 2^bits; argument = width (1, 2) \| channels << 8 (3, 4) |
| 1E | TIMES | `a` x `b` modulo 2^bits, `b` signed; argument = width \| width of `b` << 8 (not above the width). With PATCH (step 1) a column can follow from others in its partition |
| 1F | FIRST | numbers given in the order in which they first appear. `b` = the next new number (width bytes), then nothing or one bit per row, lowest bit first. Without bits: 0 in `a` is the next new number (which then rises by 1, modulo 2^bits), any other value stands for itself - 1. With bits: a row whose bit is set is the next new number and `a` has the values of the other rows as they are; rows behind the last byte of bits come from `a`; the last byte is not 0 and its highest set bit belongs to a row. Argument = width |
| 20 | LZMA | size u32, then an LZMA stream of that many bytes (below); argument = log2 of the dictionary (12 to 26) \| lc << 8 \| lp << 12 \| pb << 16, lc + lp <= 4, pb <= 4 |
| 21 | TEXT | size u32, then the coded bits (*Text model* below); argument = log2 of the slots of a table (12 to 21) |
| 22 | RADIX | numbers below a base, several in one word (*Digits* below); argument = width of the output |
| FF | EMIT | register `a` is the column with the number in the argument |

CONST and SPLAT give a repeated value: PLANES, ADD, DICT and SCALE keep it repeated, EMIT fills the chunk with it, and the other instructions refuse it. Every unknown instruction is refused. PREDICT: `near` is the distance to the left neighbour in elements, `far` to the one above or in the frame before; a missing neighbour is 0; Paeth works modulo 2^bits. Median, with left `a`, up `b` and upper left `d`: the smaller of a and b if `d >= max(a, b)`, the larger one if `d <= min(a, b)`, else `a + b - d`. A decoded chunk has at most 16 MiB.

*COPY.* Each entry gives its literals, then its match; literals that are left over come last. Distance code 0, 1, 2 is one of the three last distances, which moves to the front; code `c >= 3` is distance `c - 2` and goes to the front. The list starts as 1, 4, 8. A match may overlap itself.

*HUFFMAN.* Canonical codes in the order (length, symbol). The lengths MUST fill the code space exactly. A code is written from its highest bit, into bytes from their lowest bit.

*RANGE.* First byte 0, then 4 bytes of the code, highest first; the chance of a 0 bit (11 bits) starts at 1024 and moves 1/16 of the way after each bit; one tree of 255 chances per value of the context byte, highest bit first; below 2^24 the range is shifted by 8 bits. The context is the byte that many places before, 0 if there is none. All bytes MUST be used and the code MUST end as 0.

*LZMA.* The range coded stream of LZMA (as in the `.lzma` format after its 13 byte header): first byte 0, then 4 bytes of the code; chances of 11 bits that start at 1024 and move 1/32 of the way; 12 states; literals by the `lc` high bits of the byte before and the `lp` low bits of the position, coded against the byte at the last distance after a match; lengths 2 to 273 by choice bits, 3 + 3 + 8 bit trees per `pb` low bits of the position; distances by 6 bit slot per length class (2, 3, 4, 5 and more), reverse trees below 128, direct bits and 4 aligned bits above; four repeated distances and the short repeat. There is no end mark: the stream ends with the given size, every byte of it is used and the code is 0 at the end. A distance MUST be below the position and below the dictionary. The library has its own coder; it uses no LZMA library.

*MOTION.* Every later frame is cut into blocks in reading order, cut off at the right and lower edge. A block is its differences + the block of the finished frame before that lies `dy` lower and `dx` further right, modulo 2^bits; where that leaves the frame, the nearest pixel of the frame stands in. `b` holds dy (i8) for all blocks of all later frames, then dx likewise. Both registers MUST have exactly the size that the argument asks for.

*GSRVQ.* An archive of one step. Unpacked tables have at most 2^24 numbers. A block with a spectrum needs tiles of at most 256 numbers that are rows (at most 64) x columns of the spectrum.

*ATOMS.* Sums run in f64 in the stored order and are then rounded to f32; every NaN becomes `7FC00000`.

*WAVE.* Coefficients are ordered by channel, place in the block (pictures: by diagonals `row + column`, the row rising within one), block. Whole numbers only. Coefficient x step MUST NOT exceed 2^24 in size. Picture: blocks of `n x n` (the writer uses 8), basis `round(8192 c_k cos(pi (2x + 1) k / 2n))`, columns first with rounding shift 10, then rows with rounding shift 19. Sound: `h / n + 1` blocks per row of coefficients, basis `round(8192 sqrt(2/n) sin(pi (2x + 1) / 4n) cos(pi (2x + 1 + n)(2k + 1) / 4n))`, each output is the second half of a block plus the first half of the next, rounding shift 16. Colour 1 turns Y, Co, Cg back into R, G, B: `t = Y - (Cg >> 1)`, `G = Cg + t`, `B = t - (Co >> 1)`, `R = B + Co`. Then the middle of unsigned types is added and the value is cut to the type.

*Text model (TEXT).* A binary range coder over a mix of guesses, bit by bit from the highest bit of each byte. Whole numbers only; `/` cuts towards 0; hashes are u32 and wrap. Tables: 7 of 2^argument slots, each a chance of a 1 (22 bits, starts at 2^21) and a count (starts at 0).
- *Contexts* before byte `i`, with `c4` = the last 4 bytes (the last one lowest) and `c6` = the 2 before them, `M` = 2654435761: h0 = 0; h1, h2, h3 = (the last 1, 2, 3 bytes of c4) M + 1, 2, 3; h4 = c4 M + 4; h5 = ((c4 M) xor (c6 2246822519)) 3266489917 + 5; h6 = (word + last byte) M + 6. `word`: 0 after a byte that is no ASCII letter, digit or byte >= 128, else (word + (byte or 32) + 1) 789269575. The slot for a bit: x = h + part 739982445, x ^= x >> 15, x *= 695872825, x ^= x >> 15, low bits; `part` = the bits of this byte so far after a 1.
- *Inputs* (17): for each slot with chance p (upper 12 bits) and count n > 0: stretch(p) and (p - 2048) min(n, 30) / 32, else 0, 0. For a match: stretch(q) and (q - 2048) / 2 where q is the chance of the cell [min(length, 63)][expected bit]; 0, 0 without one. Then 256.
- *Match.* A table of 2^18 positions by the hash of the last 6 bytes (newest first: h = h 789269575 + byte + 1; h ^= h >> 15; low 18 bits). From 6 bytes on, after every byte: without a match, take the position there (0: none), count how many bytes before it agree (at most 400, and never past the start) and use it from 6 on; then store the present position. A match grows with every byte and ends at the first wrong bit. Cells start at 4096 / (length / 2 + 3) for bit 0 and 4095 minus that for bit 1 (times 1024).
- *Mix.* Two sets of weights: by part and match (none, below 16, else), and by the last byte. Each gives x = sum(input weight) / 65536, held in -2047 .. 2047. Weights start at 14000 for the stretch inputs of the 7 tables and 4000 for the rest. squash(x) is linear between 33 knots 128 apart (1, 2, 3, 6, 10, 16, 27, 45, 73, 120, 194, 310, 488, 747, 1101, 1546, 2047, 2549, 2994, 3348, 3607, 3785, 3901, 3975, 4022, 4050, 4068, 4079, 4085, 4089, 4092, 4093, 4094; + 64, / 128), 0 below -2047 and 4095 above 2047; stretch(p) is the first x with squash(x) >= p.
- *Correction.* m = (x1 + x2 + 4096) / 2; a table by last byte, part and 33 steps, starting at 16 squash(128 (k - 16)); c = (t[m / 128] (128 - m mod 128) + t[m / 128 + 1] (m mod 128)) / 2048. The chance is (squash(m - 2048) + 3 c + 2) / 4, held in 1 .. 4094.
- *Coder.* low = 0, high = 2^32 - 1, code = the first 4 bytes, highest first. split = low + (high - low) / 4096 chance; the bit is 1 when code <= split. Equal top bytes are shifted out. After the last byte exactly all bytes are used, where the decoder has read 4 ahead: a stream that is shorter or longer is refused.
- *Learning.* Weights: + (input (4096 bit - squash(x)) 12, rounded to nearest / 16384), each set with its own x. Slots and match cells: + (2^22 bit - p) (655360 / (10 min(n, 255) + 16)) / 65536, at most 2^22 - 1; counts stop at 60 (slots) and 1023 (match). The nearer of the two correction steps moves 1/64 of the way to 65535 or 0.
- A writer uses it only where the asked `read_speed` makes up for decoding (about 2000 ns for a byte), also with `optimize`.

*Digits (RADIX).* base u32 (2 .. 2^31), count u32, `each` u8 (2 .. 63), then ceil(count / `each`) words, each of as many bits as base^`each` - 1 has (at most 63), one behind the other, lowest bit first, zeros up to the last byte. A word is v0 + v1 x base + v2 x base^2 + ..: the first number is the lowest digit; digits that the last word does not need are 0. A reader MUST refuse a word that is not below base^`each`, a number that does not fit the width, a length that is not 9 + ceil(words x bits / 8) and bits behind the last word. So 100000 different values take 16.67 bits each, not 17.

**Profiles,** chosen by the caller: 0 allows LOAD, PLANES, CONST, SPLAT, JOIN, EMIT and unpacked models; 1 adds ZSTD, ADD, DELTA, DICT, RUNS, BITS, PREDICT, SCALE, SPARSE, COPY, PATCH, PATCHIN, MOTION, TOKENS, FILTER, GREEN, TIMES, FIRST, RADIX; 2 adds HUFFMAN, ANS, MARKOV, RANGE, LZMA, GSRVQ, ATOMS, WAVE, SYMBOLS, SIZES.

---

[Back to the overview](README.md)
