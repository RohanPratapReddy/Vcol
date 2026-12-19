/* Entropy coding of byte streams (entropy.c). Blobs carry their method and raw length. */
#ifndef VCOL_ENTROPY_H
#define VCOL_ENTROPY_H
#include <stddef.h>
#include <stdint.h>

enum { VENT_AUTO = 0, VENT_STORED = 1, VENT_ZSTD = 2, VENT_HUFFMAN = 3, VENT_MARKOV1 = 4, VENT_MARKOV2 = 5, VENT_PALETTE = 6 };
enum { VENT_OK = 0, VENT_ARG = -1, VENT_MEM = -2, VENT_FORMAT = -3 };

void vent_free(void *p);
/* *out is malloc'd. A forced method that does not make the data smaller still yields a stored blob. */
int vent_compress(const uint8_t *src, size_t n, int method, int level, uint8_t **out, size_t *out_len);
int vent_size(const uint8_t *blob, size_t len, uint64_t *raw);
/* content defined cut points (gear hash): fills ends[] with the end offset of each chunk and returns their number.
 * ends needs n / min_size + 1 entries. */
size_t vent_cut(const uint8_t *src, size_t n, size_t min_size, size_t avg_size, size_t max_size, uint64_t *ends);
int vent_decompress(const uint8_t *blob, size_t len, uint8_t *out, size_t out_len);
#endif
