/* hash.c: checksums over any length, piece by piece: whoever asks decides after each piece whether it goes on */
typedef struct { uint64_t at, n, done; uint32_t crc, adler; Sha sha; uint8_t out[32]; int on, ready; } HxSum;
static void hx_sum_end(HxSum *s) { uint8_t no[32]; if (s->on && !s->ready) sha_final(&s->sha, no); memset(s, 0, sizeof *s); }      /* also in the middle: it holds memory of OpenSSL */
static void hx_sum_begin(HxSum *s, uint64_t at, uint64_t n) { hx_sum_end(s); s->at = at; s->n = n; s->crc = (uint32_t)crc32(0, NULL, 0); s->adler = (uint32_t)adler32(0, NULL, 0); sha_init_big(&s->sha); s->on = 1; }
static void hx_sum_more(HxSum *s, const uint8_t *p, uint64_t n) {     /* at most 1 GB at once */
    if (n) { s->crc = (uint32_t)crc32(s->crc, (const Bytef *)p, (uInt)n); s->adler = (uint32_t)adler32(s->adler, (const Bytef *)p, (uInt)n); sha_update(&s->sha, p, n); s->done += n; }
    if (s->done == s->n && !s->ready) { sha_final(&s->sha, s->out); s->ready = 1; }
}
static void hx_sum_json(const HxSum *s, WJBuf *o) {
    vu_f(o, "{\"at\":%llu,\"n\":%llu,\"done\":%llu,\"ready\":%s", VU_U(s->at), VU_U(s->n), VU_U(s->done), s->ready ? "true" : "false");
    if (s->ready) { vu_f(o, ",\"crc32\":\"%08x\",\"adler32\":\"%08x\",\"sha256\":\"", s->crc, s->adler); for (int k = 0; k < 32; k++) vu_f(o, "%02x", s->out[k]); vu_s(o, "\""); }
    vu_s(o, "}");
}
