/* entropy.c: how evenly the 256 values of a byte are used, as bits per byte (Shannon): 0: always the same one, 8: all equally often. Piece by piece, as hash.c
 *
 * n bytes that are really random do not reach 8 but lie about 255 / (2 n ln 2) below it, and 2 n ln 2 (8 - H) is spread like chi-square with 255 degrees of freedom: 255 on average, above 400 practically never. So it can be
 * said how well a file fits to random bytes, whatever its length. Whether random bytes are encrypted or only packed very well nobody can see from them; what a file says at its beginning helps. */
#define HXN_PARTS 256u                                                /* stretches of the file, for a picture of it */
#define HXN_LEAST 1024u                                               /* shorter ones say nothing */
static const char hxn_warning[] = "Warning: This file might be Encrypted!";
typedef struct { uint64_t at, n, done, each, count[256]; uint32_t part[HXN_PARTS][256]; uint8_t head[64]; uint32_t nhead; } HxEntropy;
static HxEntropy *hxn_begin(uint64_t at, uint64_t n) { HxEntropy *s = (HxEntropy *)edit_xcalloc(sizeof *s); s->at = at; s->n = n; s->each = n / HXN_PARTS + (n % HXN_PARTS != 0); if (s->each < 256) s->each = 256; return s; }
static uint64_t hxn_room(const HxEntropy *s) { const uint64_t in = s->done % s->each; return s->each - in; }
static void hxn_more(HxEntropy *s, const uint8_t *p, uint64_t n) {
    if (s->nhead < sizeof s->head && s->done == s->nhead) { const uint64_t k = sizeof s->head - s->nhead < n ? sizeof s->head - s->nhead : n; if (k) memcpy(s->head + s->nhead, p, (size_t)k); s->nhead += (uint32_t)k; }
    while (n) {
        uint64_t k = hxn_room(s); if (k > n) k = n; if (k > 1u << 30) k = 1u << 30;
        uint32_t c[4][256]; memset(c, 0, sizeof c); uint64_t i = 0;      /* four counters: the same byte twice in a row does not wait for itself */
        for (; i + 4 <= k; i += 4) { c[0][p[i]]++; c[1][p[i + 1]]++; c[2][p[i + 2]]++; c[3][p[i + 3]]++; }
        for (; i < k; i++) c[0][p[i]]++;
        uint32_t *part = s->part[s->done / s->each]; for (int b = 0; b < 256; b++) { const uint32_t a = c[0][b] + c[1][b] + c[2][b] + c[3][b]; s->count[b] += a; part[b] = part[b] > UINT32_MAX - a ? UINT32_MAX : part[b] + a; }
        s->done += k; p += k; n -= k;
    }
}
static double hxn_bits(const uint64_t c[256]) { uint64_t n = 0; double h = 0; for (int b = 0; b < 256; b++) n += c[b]; if (!n) return 0; for (int b = 0; b < 256; b++) if (c[b]) { const double p = (double)c[b] / (double)n; h -= p * log2(p); } return h < 0 ? 0 : h > 8 ? 8 : h; }
/* what the file says it is. locked 1: encrypted, 0: only packed; NULL: it says nothing */
static const char *hxn_known(const uint8_t *p, uint32_t n, int *locked) {
    static const struct { uint8_t at, n, locked; const char *sign, *name; } known[] = {
        {0, 8, 1, "Salted__", "encrypted by OpenSSL"}, {0, 21, 1, "age-encryption.org/v1", "encrypted by age"}, {0, 6, 1, "LUKS\xBA\xBE", "an encrypted disk (LUKS)"}, {3, 8, 1, "-FVE-FS-", "an encrypted disk (BitLocker)"}, {0, 27, 1, "-----BEGIN PGP MESSAGE-----", "encrypted by PGP"},
        {0, 2, 0, "\x1F\x8B", "gzip"}, {0, 4, 0, "\x28\xB5\x2F\xFD", "Zstandard"}, {0, 6, 0, "\xFD""7zXZ\0", "xz"}, {0, 3, 0, "BZh", "bzip2"}, {0, 6, 0, "7z\xBC\xAF\x27\x1C", "7-Zip"}, {0, 6, 0, "Rar!\x1A\x07", "RAR"}, {0, 4, 0, "\x04\x22\x4D\x18", "LZ4"},
        {0, 8, 0, "\x89PNG\r\n\x1A\n", "PNG"}, {0, 3, 0, "\xFF\xD8\xFF", "JPEG"}, {0, 4, 0, "GIF8", "GIF"}, {8, 4, 0, "WEBP", "WebP"}, {4, 4, 0, "ftyp", "MP4"}, {0, 4, 0, "\x1A\x45\xDF\xA3", "Matroska or WebM"}, {0, 4, 0, "OggS", "Ogg"}, {0, 4, 0, "fLaC", "FLAC"}, {0, 3, 0, "ID3", "MP3"}, {0, 4, 0, "PAR1", "Parquet"}, {0, 5, 0, "%PDF-", "PDF"}};
    if (n >= 8 && !memcmp(p, "PK\3\4", 4)) { *locked = p[6] & 1; return *locked ? "a ZIP archive with a password" : "ZIP"; }
    if (n > VCOL_OFF_FLAGS && n >= VCOL_HDR_MAGIC_LEN && vcol_hdr_magic_ok(p)) { *locked = (p[VCOL_OFF_FLAGS] & VCOL_F_ENC) != 0; return *locked ? "an encrypted Vcol file" : "Vcol"; }
    for (size_t k = 0; k < sizeof known / sizeof *known; k++) if (n >= (uint32_t)known[k].at + known[k].n && !memcmp(p + known[k].at, known[k].sign, known[k].n)) { *locked = known[k].locked; return known[k].name; }
    return NULL;
}
/* Pearson's test: how far the 256 counts are from being equal. Unlike the entropy it is 255 on average for random bytes at any length, so it also holds for a stretch of 256 bytes */
static double hxn_chi(const uint64_t c[256]) { uint64_t n = 0; double x = 0; for (int b = 0; b < 256; b++) n += c[b]; if (!n) return 1e30; const double e = (double)n / 256; for (int b = 0; b < 256; b++) x += ((double)c[b] - e) * ((double)c[b] - e) / e; return x; }
/* the longest part of the file that looks random, made of whole stretches: a readable beginning hides it from the value of the whole file. -> its bytes */
static uint64_t hxn_part(const HxEntropy *s, uint64_t *at) {
    uint64_t best = 0, sum[256]; uint32_t from = 0; memset(sum, 0, sizeof sum); *at = 0;
    for (uint32_t k = 0; k < HXN_PARTS && k * s->each < s->done; k++) {
        const uint64_t end = (k + 1) * s->each < s->done ? (k + 1) * s->each : s->done; uint64_t c[256]; int fits; for (int b = 0; b < 256; b++) c[b] = s->part[k][b];
        fits = end - k * s->each >= 256 && (hxn_chi(c) < 400 || hxn_bits(c) >= 7.999);      /* the last one may be too short to say anything: then the part ends before it */
        if (!fits) { from = k + 1; memset(sum, 0, sizeof sum); continue; }
        for (int b = 0; b < 256; b++) sum[b] += c[b];
        if (hxn_chi(sum) >= 400 && hxn_bits(sum) < 7.999) { from = k; memcpy(sum, c, sizeof sum); }      /* each looks random, but all of them lean the same way */
        if (end - from * s->each > best) { best = end - from * s->each; *at = from * s->each; }
    }
    return best;
}
static void hxn_json(const HxEntropy *s, uint64_t size, WJBuf *o) {
    const double h = hxn_bits(s->count), off = 2 * (double)s->done * 0.69314718055994531 * (8 - h); const int ready = s->done == s->n; int locked = 0; const char *is = s->at ? NULL : hxn_known(s->head, s->nhead, &locked);
    uint64_t where = 0; const uint64_t run = hxn_part(s, &where); const int part = run >= 4096 && (run >= s->done / 4 || run >= 1u << 20);      /* long enough to matter: a quarter of the file, or 1 MB */
    const int random = s->done >= HXN_LEAST && (off < 400 || h >= 7.999); uint32_t many = 0, top = 0;      /* large files are also taken when they are not perfectly even: a readable beginning may stand before the rest */
    vu_f(o, "{\"at\":%llu,\"n\":%llu,\"done\":%llu,\"ready\":%s,\"entropy\":%.4f,\"most\":8,\"random\":%s,\"is\":", VU_U(s->at), VU_U(s->n), VU_U(s->done), ready ? "true" : "false", h, random ? "true" : "false"); if (is) vu_q(o, is); else vu_s(o, "null");
    vu_s(o, ",\"warning\":"); if (ready && !s->at && s->n == size && (locked || ((random || part) && !is))) vu_q(o, hxn_warning); else vu_s(o, "null");      /* of the whole file only */
    vu_s(o, ",\"note\":"); if (locked) { WJBuf t = {NULL, 0, 0}; vu_s(&t, "It says so itself: "); vu_s(&t, is); wj_quote(t.p, t.n, 0, o); free(t.p); } else if (random && is) vu_q(o, "It is packed, and packed bytes look random as well."); else if (random) vu_q(o, "Its bytes look random. Bytes that are packed very well look the same."); else if (part && !is) vu_q(o, "A long part of it looks random, see 'part'. Bytes that are packed very well look the same."); else vu_s(o, "null");
    if (part) vu_f(o, ",\"part\":{\"at\":%llu,\"n\":%llu}", VU_U(s->at + where), VU_U(run)); else vu_s(o, ",\"part\":null");
    vu_f(o, ",\"each\":%llu,\"parts\":[", VU_U(s->each));
    for (uint32_t k = 0; k < HXN_PARTS && k * s->each < s->done; k++) { uint64_t c[256]; for (int b = 0; b < 256; b++) c[b] = s->part[k][b]; vu_f(o, k ? ",%.3f" : "%.3f", hxn_bits(c)); }
    for (int b = 0; b < 256; b++) { many += s->count[b] != 0; if (s->count[b] > s->count[top]) top = (uint32_t)b; }
    vu_f(o, "],\"values\":%u,\"often\":", many); if (s->done) vu_f(o, "{\"byte\":\"%02X\",\"count\":%llu}}", top, VU_U(s->count[top])); else vu_s(o, "null}");
}
