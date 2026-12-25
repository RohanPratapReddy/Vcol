/* codec/card.h: chunks whose last steps are done by a graphics card. Part of vcol.c.
 *
 * run() in program.c decodes a chunk step by step. When a card is to have the result, card_plan looks at the program from its end: which of the last steps can be left to the card,
 * and do fewer bytes travel then? The steps before are done as always, card_take checks what they gave and puts it into the stage, which goes up as one piece.
 * What cannot be left to the card, and every chunk with something wrong in it, is decoded by the processor as if there were no card: then the errors are the same, too. */
#ifndef VCOL_CODEC_CARD_H
#define VCOL_CODEC_CARD_H
enum { CARD_TABLES = 8, CARD_CELLS = 512, CARD_NO = 1 };
typedef struct {
    uint8_t *p; uint64_t cap, used, list;                  /* bytes for the card, and where they will lie there. list: kept free for the list of chunks */
    uint64_t at;
    uint64_t out;                                          /* where the first row of the next chunk belongs */
    CardCell cell[CARD_CELLS]; uint32_t ncells, groups;
    struct { uint32_t model; uint64_t at; } table[CARD_TABLES]; uint32_t ntables;
    int on, took;                                          /* on: the chunk goes to `out` as a whole. took: it is in the stage */
} CardStage;
/* the steps that are left to the card; reg: registers they start from */
typedef struct { uint8_t steps, kind, planes, bits, sw, w, sums, dw, zig, scale, add; uint8_t reg, len, first, plus; uint32_t table; } CardPlan;
#endif
