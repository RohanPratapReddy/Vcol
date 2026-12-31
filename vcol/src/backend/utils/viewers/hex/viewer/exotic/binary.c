/* binary.c: a byte as bits */
static void hx_bits(uint8_t b, WJBuf *o) { char t[11] = "0b"; for (int k = 0; k < 8; k++) t[2 + k] = b >> (7 - k) & 1 ? '1' : '0'; t[10] = 0; vu_s(o, t); }
