/* media.c: pictures, films and sounds that are files, for the functions of images.c and sounds.c. exec.c includes it.
 * Read as numbers: PNG (also animated), JPEG, GIF, BMP, PPM/PGM; WAV; and by formats.c TIFF, WebP without loss, QOI, TGA, AVI with JPEG pictures; FLAC, AIFF, AU. Written: PNG, BMP, PPM, WAV, and by
 * formats.c JPEG, GIF, WebP, TIFF, QOI, TGA, AVI, FLAC, AIFF, AU. Read by codecs/: camera RAW; films with JPEG pictures; sound as MP3, Vorbis. Of H.264, H.265, AV1, VP8, VP9
 * (also in HEIC and AVIF), AAC and Opus only size, length and tags: others claim patents on them, so no decoder for them is part of Vcol. A film is a list of pictures with their
 * number per second: as a file an animated PNG, which every browser shows. */
#ifndef VCOL_DB_H
typedef int vdb_media_part_of_vcol_c;
#else

enum { XG_NONE, XG_IMAGE, XG_SOUND, XG_VIDEO };
typedef struct {
    const char *format, *codec, *sound; int kind;                    /* sound: the codec of the sound in a film */
    uint32_t w, h, ch, bits, channels; double seconds, fps, rate; uint64_t frames, bytes;
} XgInfo;
enum { XG_MOST = 1 << 28 };                                          /* numbers in one picture or sound: 2 GiB of doubles; before it the memory of the command ends */
static uint32_t xg_b16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t xg_b32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t xg_b64(const uint8_t *p) { return (uint64_t)xg_b32(p) << 32 | xg_b32(p + 4); }
static uint32_t xg_l16(const uint8_t *p) { return (uint32_t)p[1] << 8 | p[0]; }
static uint32_t xg_l32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static int xg_is(const uint8_t *p, uint64_t n, uint64_t at, const char *w) { const size_t k = strlen(w); return at <= n && n - at >= k && !memcmp(p + at, w, k); }

/* formats.c, for the other kinds of files */
static int xfo_info(const uint8_t *p, uint64_t n, XgInfo *o);
static void xfo_webp_film(const uint8_t *p, uint64_t n, XgInfo *o);
static void xfo_avi_info(const uint8_t *p, uint64_t n, XgInfo *o);

/* ---------------------------------------------------------------- what stands in the headers */

static const char *xg_box_codec(const uint8_t *p) {
    static const char *const w[][2] = {{"avc1", "h264"}, {"avc3", "h264"}, {"hvc1", "hevc"}, {"hev1", "hevc"}, {"av01", "av1"}, {"vp09", "vp9"}, {"vp08", "vp8"}, {"mp4v", "mpeg4"}, {"jpeg", "mjpeg"}, {"apcn", "prores"}, {"apch", "prores"}, {"mp4a", "aac"}, {"Opus", "opus"}, {"fLaC", "flac"}, {"ac-3", "ac3"}, {"ec-3", "eac3"}, {"alac", "alac"}, {"sowt", "pcm"}, {"twos", "pcm"}, {"lpcm", "pcm"}, {"in24", "pcm"}, {"in32", "pcm"}, {"fl32", "pcm"}, {"fl64", "pcm"}, {"ulaw", "ulaw"}, {"alaw", "alaw"}, {".mp3", "mp3"}};
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (!memcmp(p, w[k][0], 4)) return w[k][1];
    return "other";
}
/* the boxes of MP4, MOV, HEIC and AVIF in p[0..n) */
static void xg_boxes(const uint8_t *p, uint64_t n, int deep, char kind[4], double *scale, double *length, XgInfo *o) {
    for (uint64_t at = 0; deep < 8 && n - at >= 8;) {
        uint64_t len = xg_b32(p + at), head = 8; const uint8_t *t = p + at + 4;
        if (len == 1) { if (n - at < 16) return; len = xg_b64(p + at + 8); head = 16; } else if (!len) len = n - at;
        if (len < head || len > n - at) return;
        const uint8_t *b = p + at + head; const uint64_t m = len - head;
        if (!memcmp(t, "moov", 4) || !memcmp(t, "trak", 4) || !memcmp(t, "mdia", 4) || !memcmp(t, "minf", 4) || !memcmp(t, "stbl", 4) || !memcmp(t, "iprp", 4) || !memcmp(t, "ipco", 4)) xg_boxes(b, m, deep + 1, kind, scale, length, o);
        else if (!memcmp(t, "meta", 4) && m > 4) xg_boxes(b + 4, m - 4, deep + 1, kind, scale, length, o);
        else if (!memcmp(t, "ispe", 4) && m >= 12) { const uint32_t w = xg_b32(b + 4), h = xg_b32(b + 8); if ((uint64_t)w * h > (uint64_t)o->w * o->h) { o->w = w; o->h = h; } }      /* the picture is larger than its parts and its small copy */
        else if ((!memcmp(t, "mvhd", 4) || !memcmp(t, "mdhd", 4)) && m >= 20) {
            const int wide = b[0] == 1; if (wide && m < 32) return;
            const double s = xg_b32(b + (wide ? 20 : 12)), l = wide ? (double)xg_b64(b + 24) : (double)xg_b32(b + 16);
            if (s > 0) { if (t[1] == 'v') o->seconds = l / s; else { *scale = s; *length = l / s; } }
        }
        else if (!memcmp(t, "hdlr", 4) && m >= 12) { if (memcmp(b + 4, "dhlr", 4)) memcpy(kind, b + 8, 4); }      /* MOV: a second one says where the bytes are, not what */
        else if (!memcmp(t, "stsd", 4) && m >= 16) {
            const uint8_t *e = b + 8; const uint64_t r = m - 8;
            if (!memcmp(kind, "vide", 4) && r >= 36) { o->kind = XG_VIDEO; o->codec = xg_box_codec(e + 4); o->w = xg_b16(e + 32); o->h = xg_b16(e + 34); }
            if (!memcmp(kind, "soun", 4) && r >= 36) { if (!o->kind) o->kind = XG_SOUND; o->sound = xg_box_codec(e + 4); o->channels = xg_b16(e + 24); o->rate = xg_b32(e + 32) / 65536.0; }
        }
        else if (!memcmp(t, "stts", 4) && m >= 8 && !memcmp(kind, "vide", 4)) {
            uint64_t all = 0; const uint64_t k = xg_b32(b + 4); for (uint64_t i = 0; i < k && 8 * (i + 2) <= m; i++) all += xg_b32(b + 8 + 8 * i);
            o->frames = all; if (*length > 0) o->fps = (double)all / *length;
        }
        at += len;
    }
}
/* the elements of WebM and Matroska */
static uint64_t xg_vint(const uint8_t *p, uint64_t n, uint64_t *at, int keep) {
    if (*at >= n || !p[*at]) { *at = n; return UINT64_MAX; }
    const int len = __builtin_clz(p[*at]) - 23; uint64_t v = keep ? p[*at] : p[*at] & (0xFFu >> len);
    if (n - *at < (uint64_t)len) { *at = n; return UINT64_MAX; }
    int all = !keep && v == (0xFFu >> len); for (int k = 1; k < len; k++) { v = v << 8 | p[*at + (uint64_t)k]; all &= p[*at + (uint64_t)k] == 0xFF; }
    *at += (uint64_t)len; return all ? UINT64_MAX : v;               /* UINT64_MAX: goes on to the end */
}
static double xg_ebml_number(const uint8_t *p, uint64_t n, int real) { uint64_t u = 0; for (uint64_t k = 0; k < n && k < 8; k++) u = u << 8 | p[k]; if (!real) return (double)u; if (n == 4) { float f; uint32_t x = (uint32_t)u; memcpy(&f, &x, 4); return f; } double d; memcpy(&d, &u, 8); return n == 8 ? d : 0; }
static void xg_ebml(const uint8_t *p, uint64_t n, int deep, double *unit, int *type, XgInfo *o) {
    for (uint64_t at = 0; at < n && deep < 8;) {
        const uint64_t id = xg_vint(p, n, &at, 1); uint64_t len = xg_vint(p, n, &at, 0); if (id == UINT64_MAX) return;
        if (len > n - at) len = n - at;
        const uint8_t *b = p + at;
        switch (id) {
        case 0x18538067: case 0x1549A966: case 0x1654AE6B: case 0xE0: case 0xE1: xg_ebml(b, len, deep + 1, unit, type, o); break;      /* Segment, Info, Tracks, Video, Audio */
        case 0xAE: *type = 0; xg_ebml(b, len, deep + 1, unit, type, o); break;
        case 0x1F43B675: return;                                     /* the data begin */
        case 0x2AD7B1: *unit = xg_ebml_number(b, len, 0); break;
        case 0x4489: o->seconds = xg_ebml_number(b, len, 1); break;
        case 0x83: *type = len == 1 ? b[0] : 0; if (*type == 1) o->kind = XG_VIDEO; else if (*type == 2 && !o->kind) o->kind = XG_SOUND; break;
        case 0x86: { static const char *const w[][2] = {{"V_VP8", "vp8"}, {"V_VP9", "vp9"}, {"V_AV1", "av1"}, {"V_MPEG4/ISO/AVC", "h264"}, {"V_MPEGH/ISO/HEVC", "hevc"}, {"V_MJPEG", "mjpeg"}, {"V_UNCOMPRESSED", "raw"}, {"A_OPUS", "opus"}, {"A_VORBIS", "vorbis"}, {"A_AAC", "aac"}, {"A_FLAC", "flac"}, {"A_PCM", "pcm"}, {"A_MPEG/L3", "mp3"}};
            const char *c = "other"; for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (xg_is(b, len, 0, w[k][0])) c = w[k][1];
            if (len && b[0] == 'V') o->codec = c; else o->sound = c;
            break; }
        case 0x23E383: { const double ns = xg_ebml_number(b, len, 0); if (ns > 0 && *type != 2) o->fps = 1e9 / ns; break; }
        case 0xB0: o->w = (uint32_t)xg_ebml_number(b, len, 0); break;
        case 0xBA: o->h = (uint32_t)xg_ebml_number(b, len, 0); break;
        case 0xB5: o->rate = xg_ebml_number(b, len, 1); break;
        case 0x9F: o->channels = (uint32_t)xg_ebml_number(b, len, 0); break;
        default: break;
        }
        at += len;
    }
}
static int xg_mp3(const uint8_t *p, uint64_t n, uint64_t at, XgInfo *o) {
    static const uint16_t kbit[2][16] = {{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0}, {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0}}, hz[3] = {44100, 48000, 32000};
    if (n < 4 || at > n - 4 || p[at] != 0xFF || (p[at + 1] & 0xE6) != 0xE2 || (p[at + 1] >> 3 & 3) == 1 || (p[at + 2] >> 2 & 3) == 3) return -1;      /* layer III */
    const int v = p[at + 1] >> 3 & 3, k = kbit[v != 3][p[at + 2] >> 4], side = p[at + 3] >> 6; const double rate = hz[p[at + 2] >> 2 & 3] / (v == 3 ? 1.0 : v == 2 ? 2.0 : 4.0), each = v == 3 ? 1152 : 576;
    if (!k) return -1;
    const uint64_t x = at + 4 + (v == 3 ? side == 3 ? 17 : 32 : side == 3 ? 9 : 17);
    o->format = "mp3"; o->codec = "mp3"; o->kind = XG_SOUND; o->rate = rate; o->channels = side == 3 ? 1 : 2;
    if ((xg_is(p, n, x, "Xing") || xg_is(p, n, x, "Info")) && n - x >= 12 && p[x + 7] & 1) o->seconds = xg_b32(p + x + 8) * each / rate; else o->seconds = (double)(n - at) * 8 / (k * 1000.0);
    return 0;
}
/* -> 0, or -1: none of the kinds that are known */
static int xkr_info(const uint8_t *p, uint64_t n, XgInfo *o);            /* codecs/raw.c */
static int xg_info(const uint8_t *p, uint64_t n, XgInfo *o) {
    memset(o, 0, sizeof *o); o->bytes = n;
    if (xg_is(p, n, 0, "\x89PNG\r\n\x1a\n") && n >= 33) {
        static const uint8_t ch[7] = {1, 0, 3, 3, 2, 0, 4};
        o->format = o->codec = "png"; o->kind = XG_IMAGE; o->w = xg_b32(p + 16); o->h = xg_b32(p + 20); o->bits = p[24]; o->ch = p[25] < 7 ? ch[p[25]] : 0;
        uint64_t ms = 0;
        for (uint64_t at = 8; n - at >= 12;) {
            const uint64_t len = xg_b32(p + at); if (len > n - at - 12) break;
            const uint8_t *b = p + at + 8;
            if (!memcmp(p + at + 4, "acTL", 4) && len == 8 && xg_b32(b) > 1) { o->format = "apng"; o->kind = XG_VIDEO; o->frames = xg_b32(b); }
            if (!memcmp(p + at + 4, "tRNS", 4) && p[25] != 4 && p[25] != 6) o->ch = p[25] == 0 ? 2 : 4;
            if (!memcmp(p + at + 4, "fcTL", 4) && len == 26) { const uint32_t d = xg_b16(b + 22); ms += (uint64_t)llround(xg_b16(b + 20) * 1e6 / (d ? d : 100)); }
            at += len + 12;
        }
        if (o->kind == XG_VIDEO) { o->seconds = (double)ms / 1e6; if (ms) { o->fps = (double)o->frames / o->seconds; if (fabs(o->fps - nearbyint(o->fps)) < 1e-3) o->fps = nearbyint(o->fps); } }
        return 0;
    }
    if (n > 4 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) {
        o->format = o->codec = "jpeg"; o->kind = XG_IMAGE; o->bits = 8;
        for (uint64_t at = 2; n - at >= 10;) { if (p[at] != 0xFF) break; if (p[at + 1] == 0xFF) { at++; continue; } const int m = p[at + 1]; const uint32_t len = xg_b16(p + at + 2); if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) { o->bits = p[at + 4]; o->h = xg_b16(p + at + 5); o->w = xg_b16(p + at + 7); o->ch = p[at + 9]; break; } if (len < 2 || len > n - at - 2) break; at += 2 + len; }
        return 0;
    }
    if ((xg_is(p, n, 0, "GIF87a") || xg_is(p, n, 0, "GIF89a")) && n >= 13) {
        uint64_t at = 13 + (p[10] & 128 ? (uint64_t)3 << ((p[10] & 7) + 1) : 0), cs = 0; int see = 0;
        o->format = o->codec = "gif"; o->kind = XG_IMAGE; o->w = xg_l16(p + 6); o->h = xg_l16(p + 8); o->bits = 8;
        while (at + 1 < n && p[at] != 0x3B) {
            if (p[at] == 0x21) { if (p[at + 1] == 0xF9 && n - at >= 8) { const uint32_t d = xg_l16(p + at + 4); cs += d < 2 ? 10 : d; see |= p[at + 3] & 1; } at += 2; } else if (p[at] == 0x2C && n - at >= 11) { o->frames++; at += 10 + (p[at + 9] & 128 ? (uint64_t)3 << ((p[at + 9] & 7) + 1) : 0) + 1; } else break;
            while (at < n && p[at]) at += p[at] + 1u;
            at++;
        }
        o->ch = see ? 4 : 3; if (o->frames > 1) { o->kind = XG_VIDEO; o->seconds = (double)cs / 100; if (cs) o->fps = (double)o->frames / o->seconds; } else o->frames = 0;
        return 0;
    }
    if (xg_is(p, n, 0, "BM") && n >= 54 && xg_l32(p + 14) >= 40) { o->format = "bmp"; o->codec = "raw"; o->kind = XG_IMAGE; o->w = xg_l32(p + 18); const int32_t h = (int32_t)xg_l32(p + 22); o->h = h < 0 ? 0u - (uint32_t)h : (uint32_t)h; o->bits = 8; o->ch = xg_l16(p + 28) == 32 ? 4 : 3; return 0; }
    if (n > 8 && p[0] == 'P' && (p[1] == '5' || p[1] == '6') && p[2] <= ' ') {
        uint64_t at = 2; uint32_t v[3] = {0};
        for (int k = 0; k < 3; k++) { while (at < n && (p[at] <= ' ' || p[at] == '#')) { if (p[at] == '#') while (at < n && p[at] != '\n') at++; else at++; } while (at < n && p[at] >= '0' && p[at] <= '9' && v[k] < 100000000) v[k] = v[k] * 10 + p[at++] - '0'; }
        if (!v[2] || v[2] > 65535) return -1;
        o->format = "ppm"; o->codec = "raw"; o->kind = XG_IMAGE; o->w = v[0]; o->h = v[1]; o->bits = v[2] > 255 ? 16 : 8; o->ch = p[1] == '5' ? 1 : 3; return 0;
    }
    if (xg_is(p, n, 0, "RIFF") && xg_is(p, n, 8, "WAVE")) {
        uint32_t each = 0; o->format = "wav"; o->kind = XG_SOUND; o->codec = "pcm";
        for (uint64_t at = 12; n - at >= 8;) { uint64_t len = xg_l32(p + at + 4); if (len > n - at - 8) len = n - at - 8; const uint8_t *b = p + at + 8; if (!memcmp(p + at, "fmt ", 4) && len >= 16) { o->channels = xg_l16(b + 2); o->rate = xg_l32(b + 4); each = xg_l16(b + 12); o->bits = xg_l16(b + 14); } if (!memcmp(p + at, "data", 4)) { if (each && o->rate > 0) { o->frames = len / each; o->seconds = (double)o->frames / o->rate; } break; } at += 8 + len + (len & 1); if (at > n) break; }
        return 0;
    }
    if (xg_is(p, n, 0, "RIFF") && xg_is(p, n, 8, "WEBP") && n >= 30) {
        o->format = o->codec = "webp"; o->kind = XG_IMAGE; o->bits = 8; o->ch = 3;
        if (xg_is(p, n, 12, "VP8X")) { o->ch = p[20] & 16 ? 4 : 3; o->w = 1 + (p[24] | (uint32_t)p[25] << 8 | (uint32_t)p[26] << 16); o->h = 1 + (p[27] | (uint32_t)p[28] << 8 | (uint32_t)p[29] << 16); }
        else if (xg_is(p, n, 12, "VP8L")) { const uint32_t v = xg_l32(p + 21); o->w = 1 + (v & 16383); o->h = 1 + (v >> 14 & 16383); o->ch = v >> 28 & 1 ? 4 : 3; }
        else { o->w = xg_l16(p + 26) & 16383; o->h = xg_l16(p + 28) & 16383; }
        if (o->ch && p[15] == 'X' && p[20] & 2) xfo_webp_film(p, n, o);
        return 0;
    }
    if (xg_is(p, n, 0, "RIFF") && xg_is(p, n, 8, "AVI ") && xg_is(p, n, 24, "avih") && n >= 72) { const double us = xg_l32(p + 32); o->format = "avi"; o->codec = "other"; o->kind = XG_VIDEO; o->frames = xg_l32(p + 48); o->w = xg_l32(p + 64); o->h = xg_l32(p + 68); if (us > 0) { o->fps = 1e6 / us; o->seconds = (double)o->frames * us / 1e6; } xfo_avi_info(p, n, o); return 0; }
    if ((xg_is(p, n, 0, "II*\0") || xg_is(p, n, 0, "MM\0*")) && n > 8) {
        const int big = p[0] == 'M';
#define XG_T16(q) (big ? xg_b16(q) : xg_l16(q))
#define XG_T32(q) (big ? xg_b32(q) : xg_l32(q))
        o->format = o->codec = "tiff"; o->kind = XG_IMAGE; o->ch = 1; o->bits = 1; const uint64_t at = XG_T32(p + 4); if (at > n || n - at < 2) return 0;
        const uint32_t k = XG_T16(p + at); for (uint32_t i = 0; i < k && n - at >= 14 + 12 * (uint64_t)i; i++) { const uint8_t *e = p + at + 2 + 12 * (uint64_t)i; const uint32_t tag = XG_T16(e), v = XG_T16(e + 2) == 3 ? XG_T16(e + 8) : XG_T32(e + 8); if (tag == 256) o->w = v; if (tag == 257) o->h = v; if (tag == 258) o->bits = XG_T32(e + 4) == 1 ? v : 8; if (tag == 277) o->ch = v; }
        (void)xkr_info(p, n, o); return 0;                           /* the numbers of a sensor are laid out in the same way */
    }
    if (n > 12 && xg_is(p, n, 4, "ftyp")) {
        char kind[4] = {0}; double scale = 0, len = 0; const int still = xg_is(p, n, 8, "avif") || xg_is(p, n, 8, "avis") || xg_is(p, n, 8, "heic") || xg_is(p, n, 8, "heix") || xg_is(p, n, 8, "heim") || xg_is(p, n, 8, "heis") || xg_is(p, n, 8, "mif1");
        o->format = xg_is(p, n, 8, "avi") ? "avif" : still ? "heic" : xg_is(p, n, 8, "qt") ? "mov" : xg_is(p, n, 8, "M4A") ? "m4a" : "mp4";
        xg_boxes(p, n, 0, kind, &scale, &len, o);
        if (still) { o->kind = XG_IMAGE; o->codec = o->format[0] == 'a' ? "av1" : "hevc"; o->ch = 3; }
        if (o->kind == XG_SOUND) { o->codec = o->sound; o->sound = NULL; }
        return 0;
    }
    if (n > 4 && xg_b32(p) == 0x1A45DFA3) { double unit = 1e6; int type = 0; o->format = "matroska"; for (uint64_t k = 0; k < 64 && k < n; k++) if (xg_is(p, n, k, "webm")) o->format = "webm"; xg_ebml(p, n, 0, &unit, &type, o); o->seconds *= unit / 1e9; if (o->kind == XG_SOUND) { o->codec = o->sound; o->sound = NULL; } return 0; }
    if (xg_is(p, n, 0, "fLaC") && n >= 42) { const uint64_t v = xg_b64(p + 18); o->format = o->codec = "flac"; o->kind = XG_SOUND; o->rate = (double)(v >> 44); o->channels = (uint32_t)(v >> 41 & 7) + 1; o->bits = (uint32_t)(v >> 36 & 31) + 1; o->frames = v & 0xFFFFFFFFFULL; if (o->rate > 0) o->seconds = (double)o->frames / o->rate; return 0; }
    if (xg_is(p, n, 0, "OggS") && n > 60) {
        const uint64_t b = 27 + (uint64_t)p[26]; double pre = 0; o->format = "ogg"; o->kind = XG_SOUND;
        if (xg_is(p, n, b, "OpusHead") && n - b >= 19) { o->codec = "opus"; o->channels = p[b + 9]; pre = xg_l16(p + b + 10); o->rate = 48000; } else if (xg_is(p, n, b, "\001vorbis") && n - b >= 16) { o->codec = "vorbis"; o->channels = p[b + 11]; o->rate = xg_l32(p + b + 12); } else o->codec = "other";
        for (uint64_t at = n - 14; at > 0 && n - at < 70000; at--) if (xg_is(p, n, at, "OggS")) { const double g = xg_l32(p + at + 6) + 4294967296.0 * xg_l32(p + at + 10); if (o->rate > 0 && g > pre) o->seconds = (g - pre) / o->rate; break; }
        return 0;
    }
    if (xg_is(p, n, 0, "ID3") && n > 10) { const uint64_t at = 10 + ((uint64_t)(p[6] & 127) << 21 | (uint64_t)(p[7] & 127) << 14 | (uint64_t)(p[8] & 127) << 7 | (p[9] & 127)); return xg_mp3(p, n, at, o); }
    if (!xfo_info(p, n, o)) return 0;
    if (n > 7 && p[0] == 0xFF && (p[1] & 0xF6) == 0xF0) {            /* AAC as it is sent over the air: a head before every packet */
        static const uint32_t hz[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350}; const uint32_t r = p[2] >> 2 & 15, ch = (p[2] & 1u) << 2 | p[3] >> 6; uint64_t at = 0, many = 0;
        if (r < 13) { while (n - at > 7 && p[at] == 0xFF && (p[at + 1] & 0xF6) == 0xF0) { const uint32_t len = (p[at + 3] & 3u) << 11 | (uint32_t)p[at + 4] << 3 | p[at + 5] >> 5; if (len < 7 || len > n - at) break; at += len; many++; } }
        if (many > 1 || (many && at == n)) { o->format = o->codec = "aac"; o->kind = XG_SOUND; o->rate = hz[r]; o->channels = ch == 7 ? 8 : ch; o->frames = many * 1024; o->seconds = (double)o->frames / o->rate; return 0; }
    }
    return xg_mp3(p, n, 0, o);
}

/* ---------------------------------------------------------------- pictures: from a file */

/* pictures of one size, ch numbers for every place, lines from the top; top: the number for white. frames > 1 or film: a film */
typedef struct { uint32_t w, h, ch, frames; double *v, top, fps; int film, file, flat, whole; } XGim;      /* file: it came as one, and goes out as one; flat: it had no dimension for the channels; whole: whole numbers */
static int xg_new(XCtx *c, const XGim *as, uint32_t w, uint32_t h, uint32_t ch, uint32_t frames, XGim *o) {
    XTen t; const uint32_t s[4] = {frames, h, w, ch};
    if (!w || !h) return x_no(c, VU_E_DATA, "a picture of %u x %u has no places", w, h);
    if ((double)w * h * ch * frames > XG_MOST) return x_no(c, VU_E_LIMIT, "a picture of %u x %u is too large", w, h);
    if (xq_new(c, 4, s, 0, &t)) return -1;
    const XGim keep = *as; *o = keep; o->v = t.v; o->w = w; o->h = h; o->ch = ch; o->frames = frames; if (ch != 1) o->flat = 0;
    return 0;
}
/* zlib data that lie in pieces between p and end (the IDAT or fdAT of one picture) -> n bytes */
typedef struct { const uint8_t *p, *end; int skip; const char *name; } XgPieces;
static int xg_unzip(XgPieces *q, uint8_t *out, uint64_t n) {
    z_stream z; memset(&z, 0, sizeof z); if (inflateInit(&z) != Z_OK) return -1;
    int rc = Z_OK; z.next_out = out; uint64_t left = n;
    for (int have = 0; rc == Z_OK && q->end - q->p >= 12;) {
        const uint64_t len = xg_b32(q->p); if (len > (uint64_t)(q->end - q->p) - 12) break;
        if (memcmp(q->p + 4, q->name, 4)) { if (have) break; q->p += len + 12; continue; }
        have = 1; if (len < (uint64_t)q->skip) break;
        z.next_in = (Bytef *)(uintptr_t)(q->p + 8 + q->skip); z.avail_in = (uInt)(len - (uint64_t)q->skip); q->p += len + 12;
        while (z.avail_in && rc == Z_OK) { const uInt a = left > 1u << 30 ? 1u << 30 : (uInt)left; z.avail_out = a; rc = inflate(&z, Z_NO_FLUSH); left -= a - z.avail_out; if (!left && rc == Z_OK && !z.avail_out) break; }
        if (!left) break;
    }
    inflateEnd(&z);
    return left ? -1 : 0;
}
static int xg_unfilter(uint8_t *d, uint64_t line, uint32_t h, uint32_t bpp) {
    const uint8_t *up = NULL;
    for (uint32_t y = 0; y < h; y++, d += line + 1) {
        uint8_t *x = d + 1; const int f = d[0]; if (f > 4) return -1;
        for (uint64_t k = 0; k < line; k++) {
            const int a = k >= bpp ? x[k - bpp] : 0, b = up ? up[k] : 0, e = up && k >= bpp ? up[k - bpp] : 0; int g = 0;
            if (f == 1) g = a; else if (f == 2) g = b; else if (f == 3) g = (a + b) >> 1; else if (f == 4) { const int p = a + b - e, pa = abs(p - a), pb = abs(p - b), pc = abs(p - e); g = pa <= pb && pa <= pc ? a : pb <= pc ? b : e; }
            x[k] = (uint8_t)(x[k] + g);
        }
        up = x;
    }
    return 0;
}
typedef struct { uint32_t w, h, bits, type, ch, lace; const uint8_t *pal, *trns; uint32_t npal, ntrns; } XgPng;
/* one picture of w x h -> numbers with ch of them each */
static int xg_png_one(const XgPng *g, XgPieces *q, uint32_t w, uint32_t h, double *v) {
    static const uint8_t x0[7] = {0, 4, 0, 2, 0, 1, 0}, y0[7] = {0, 0, 4, 0, 2, 0, 1}, dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
    const uint32_t in = g->type == 2 ? 3 : g->type == 4 ? 2 : g->type == 6 ? 4 : 1, bpp = in * g->bits < 8 ? 1 : in * g->bits / 8, turns = g->lace ? 7 : 1; uint64_t need = 0;
    for (uint32_t k = 0; k < turns; k++) { const uint32_t pw = g->lace ? (w + dx[k] - 1u - x0[k]) / dx[k] : w, ph = g->lace ? (h + dy[k] - 1u - y0[k]) / dy[k] : h; if (pw && ph) need += (((uint64_t)pw * in * g->bits + 7) / 8 + 1) * ph; }
    uint8_t *raw = (uint8_t *)malloc((size_t)need + 1), *at = raw; if (!raw) return -1;
    if (xg_unzip(q, raw, need)) { free(raw); return -1; }
    for (uint32_t k = 0; k < turns; k++) {
        const uint32_t pw = g->lace ? (w + dx[k] - 1u - x0[k]) / dx[k] : w, ph = g->lace ? (h + dy[k] - 1u - y0[k]) / dy[k] : h; const uint64_t line = ((uint64_t)pw * in * g->bits + 7) / 8;
        if (!pw || !ph) continue;
        if (xg_unfilter(at, line, ph, bpp)) { free(raw); return -1; }
        for (uint32_t y = 0; y < ph; y++) for (uint32_t x = 0; x < pw; x++) {
            const uint8_t *r = at + (line + 1) * y + 1; uint32_t s[4] = {0}; double *o = v + ((uint64_t)(g->lace ? y0[k] + y * dy[k] : y) * w + (g->lace ? x0[k] + x * dx[k] : x)) * g->ch;
            for (uint32_t i = 0; i < in; i++) { const uint64_t e = (uint64_t)x * in + i; s[i] = g->bits == 8 ? r[e] : g->bits == 16 ? xg_b16(r + 2 * e) : r[e * g->bits / 8] >> (8 - g->bits - e * g->bits % 8) & ((1u << g->bits) - 1); }
            if (g->type == 3) { if (s[0] >= g->npal) { free(raw); return -1; } for (uint32_t i = 0; i < 3; i++) o[i] = g->pal[3 * s[0] + i]; if (g->ch == 4) o[3] = s[0] < g->ntrns ? g->trns[s[0]] : 255; continue; }
            const double f = g->bits < 8 ? 255.0 / ((1u << g->bits) - 1) : 1;
            for (uint32_t i = 0; i < in; i++) o[i] = s[i] * f;
            if (g->ch > in) { int same = g->ntrns >= 2 * in; for (uint32_t i = 0; same && i < in; i++) same = xg_b16(g->trns + 2 * i) == s[i]; o[in] = same ? 0 : g->bits == 16 ? 65535 : 255; }      /* one colour that is seen through */
        }
        at += (line + 1) * ph;
    }
    free(raw); return 0;
}
static int xg_png(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {
    XgPng g = {0}; const uint8_t *e = p + n, *first = NULL; const XGim as = {.file = 1, .top = 255, .whole = 1};
    static const uint8_t in[7] = {1, 0, 3, 3, 2, 0, 4};
    g.w = xg_b32(p + 16); g.h = xg_b32(p + 20); g.bits = p[24]; g.type = p[25]; g.lace = p[28];
    if (g.type > 6 || !in[g.type] || !g.w || !g.h || p[26] || p[27] || g.lace > 1 || !(g.bits == 8 || (g.bits == 16 && g.type != 3) || ((g.bits == 1 || g.bits == 2 || g.bits == 4) && (g.type == 0 || g.type == 3)))) return -1;
    for (const uint8_t *q = p + 8; e - q >= 12;) { const uint64_t len = xg_b32(q); if (len > (uint64_t)(e - q) - 12) break; if (!memcmp(q + 4, "PLTE", 4)) { g.pal = q + 8; g.npal = (uint32_t)len / 3; } else if (!memcmp(q + 4, "tRNS", 4)) { g.trns = q + 8; g.ntrns = (uint32_t)len; } else if (!first && !memcmp(q + 4, "IDAT", 4)) first = q; q += len + 12; }
    if (!first || (g.type == 3 && !g.pal)) return -1;
    g.ch = in[g.type] + (g.trns && g.type != 4 && g.type != 6);
    const int film = f->kind == XG_VIDEO; const uint32_t many = film ? (uint32_t)f->frames : 1;
    if ((double)g.w * g.h > 1100.0 * (double)n * 8 / (in[g.type] * g.bits) + 1e6) return -1;      /* no zlib data say so much with so few bytes */
    if (xg_new(c, &as, g.w, g.h, g.ch, many, o)) return -2;
    o->top = g.bits == 16 ? 65535 : 255; o->film = film; o->fps = f->fps; if (g.ch == 1) o->flat = 1;
    if (!film) { XgPieces q = {first, e, 0, "IDAT"}; return xg_png_one(&g, &q, g.w, g.h, o->v); }
    const uint64_t each = (uint64_t)g.w * g.h * g.ch; double *canvas = (double *)xm_get(c->mem, each * 8), *old = (double *)xm_get(c->mem, each * 8), *one = (double *)xm_get(c->mem, each * 8); if (!canvas || !old || !one) { x_big(c); return -2; }
    memset(canvas, 0, (size_t)each * 8); uint32_t k = 0;
    for (const uint8_t *q = p + 8; k < many && e - q >= 12;) {
        const uint64_t len = xg_b32(q); if (len > (uint64_t)(e - q) - 12) return -1;
        if (memcmp(q + 4, "fcTL", 4) || len != 26) { q += len + 12; continue; }
        const uint8_t *b = q + 8; const uint32_t w = xg_b32(b + 4), h = xg_b32(b + 8), x = xg_b32(b + 12), y = xg_b32(b + 16); const int drop = b[24], over = b[25];
        if (!w || !h || w > g.w || h > g.h || x > g.w - w || y > g.h - h) return -1;
        q += len + 12; XgPieces z = {q, e, 0, "fdAT"}; z.skip = 4;
        for (const uint8_t *r = q; e - r >= 12;) { const uint64_t m = xg_b32(r); if (m > (uint64_t)(e - r) - 12) return -1; if (!memcmp(r + 4, "IDAT", 4)) { z.name = "IDAT"; z.skip = 0; break; } if (!memcmp(r + 4, "fdAT", 4) || !memcmp(r + 4, "fcTL", 4)) break; r += m + 12; }
        if (xg_png_one(&g, &z, w, h, one)) return -1;
        memcpy(old, canvas, (size_t)each * 8);
        const uint32_t al = g.ch == 2 || g.ch == 4 ? g.ch - 1 : 0;
        for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w; j++) {
            const double *s = one + ((uint64_t)i * w + j) * g.ch; double *d = canvas + ((uint64_t)(y + i) * g.w + x + j) * g.ch;
            if (!over || !al || s[al] == o->top) { memcpy(d, s, g.ch * 8); continue; }
            const double a = s[al] / o->top, u = d[al] / o->top, r = a + u * (1 - a); for (uint32_t l = 0; l < al; l++) d[l] = r > 0 ? nearbyint((s[l] * a + d[l] * u * (1 - a)) / r) : 0; d[al] = nearbyint(r * o->top);
        }
        memcpy(o->v + each * k++, canvas, (size_t)each * 8);
        if (drop == 2) memcpy(canvas, old, (size_t)each * 8); else if (drop == 1) for (uint32_t i = 0; i < h; i++) memset(canvas + ((uint64_t)(y + i) * g.w + x) * g.ch, 0, (size_t)w * g.ch * 8);
    }
    return k == many ? 0 : -1;
}
/* the numbers of one block of a JPEG: 8 x 8, 0 .. 255 */
static void xg_idct(const int16_t *co, const uint16_t *q, uint8_t *out, uint64_t line) {
    static const float C[8][8] = {                                   /* cos((2x + 1) u pi / 16) / 2, and / sqrt 2 for u = 0 */
        {0.35355339f, 0.49039264f, 0.46193977f, 0.41573481f, 0.35355339f, 0.27778512f, 0.19134172f, 0.09754516f}, {0.35355339f, 0.41573481f, 0.19134172f, -0.09754516f, -0.35355339f, -0.49039264f, -0.46193977f, -0.27778512f},
        {0.35355339f, 0.27778512f, -0.19134172f, -0.49039264f, -0.35355339f, 0.09754516f, 0.46193977f, 0.41573481f}, {0.35355339f, 0.09754516f, -0.46193977f, -0.27778512f, 0.35355339f, 0.41573481f, -0.19134172f, -0.49039264f},
        {0.35355339f, -0.09754516f, -0.46193977f, 0.27778512f, 0.35355339f, -0.41573481f, -0.19134172f, 0.49039264f}, {0.35355339f, -0.27778512f, -0.19134172f, 0.49039264f, -0.35355339f, -0.09754516f, 0.46193977f, -0.41573481f},
        {0.35355339f, -0.41573481f, 0.19134172f, 0.09754516f, -0.35355339f, 0.49039264f, -0.46193977f, 0.27778512f}, {0.35355339f, -0.49039264f, 0.46193977f, -0.41573481f, 0.35355339f, -0.27778512f, 0.19134172f, -0.09754516f}};
    float t[8][8] = {{0}};
    for (int v = 0; v < 8; v++) for (int u = 0; u < 8; u++) { if (!co[v * 8 + u]) continue; const float f = (float)co[v * 8 + u] * (float)q[v * 8 + u]; for (int x = 0; x < 8; x++) t[v][x] += f * C[x][u]; }
    for (int y = 0; y < 8; y++) { float s[8] = {0}; for (int v = 0; v < 8; v++) for (int x = 0; x < 8; x++) s[x] += C[y][v] * t[v][x]; for (int x = 0; x < 8; x++) { const float f = s[x] + 128.5f; out[line * (uint64_t)y + (uint64_t)x] = f <= 0 ? 0 : f >= 255 ? 255 : (uint8_t)f; } }
}
static int xg_jpeg(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {
    Jpeg *j = (Jpeg *)calloc(1, sizeof *j); uint8_t *plane[4] = {0}; uint64_t at = 0, from, to; int k, adobe = -1, rc = -1, seen = 0; const XGim as = {.file = 1, .top = 255, .whole = 1};
    if (!j) return -1;
    while ((k = jp_marker(p, n, &at, &from, &to)) > 0 && k != 0xD9) {
        const int had = j->nc;
        if (k == 0xEE && to - from >= 12 && !memcmp(p + from, "Adobe", 5)) adobe = p[from + 11];
        if ((had && k >= 0xC0 && k <= 0xC2) || jp_tables(j, k, p + from, to - from)) goto out;
        if (!had && j->nc && (j->blocks > 4096 + 64 * n || jp_planes(j))) goto out;
        if (k != 0xDA) continue;
        JpScan s; JpIn b = {p + at, p + n, 0, 0, 0};
        if (jp_scan_head(j, p + from, to - from, &s)) goto out;
        const int bad = jp_scan(j, &s, &b); seen = 1;
        if (bad) break;                                              /* cut off or damaged in the data: what there is */
        at = (uint64_t)(b.p - p);
    }
    if (!seen || !j->nc || !f->w || !f->h) goto out;
    for (int i = 0; i < j->nc; i++) {
        const JpComp *m = &j->c[i]; const uint64_t line = (uint64_t)m->w * 8; if (!(plane[i] = (uint8_t *)malloc((size_t)(line * m->rows * 8)))) goto out;
        for (uint32_t y = 0; y < m->rows; y++) for (uint32_t x = 0; x < m->w; x++) xg_idct(m->co + 64 * ((uint64_t)y * m->w + x), j->q[m->tq], plane[i] + line * 8 * y + 8 * (uint64_t)x, line);
    }
    if (xg_new(c, &as, f->w, f->h, j->nc == 1 ? 1 : j->nc == 2 ? 2 : 3, 1, o)) { rc = -2; goto out; }
    o->flat = o->ch == 1;
    {
        const int rgb = j->nc == 3 && (adobe == 0 || (adobe < 0 && j->c[0].id == 'R' && j->c[1].id == 'G' && j->c[2].id == 'B'));
        for (uint32_t y = 0; y < f->h; y++) for (uint32_t x = 0; x < f->w; x++) {
            double s[4] = {0}, *d = o->v + ((uint64_t)y * f->w + x) * o->ch;
            for (int i = 0; i < j->nc; i++) {                        /* a plane with fewer places: between their middles, weighted (as other programs do it: 3 to 1) */
                const JpComp *m = &j->c[i]; const uint8_t *q = plane[i]; const uint64_t line = (uint64_t)m->w * 8;
                if (m->h == j->hm && m->v == j->vm) { s[i] = q[line * y + x]; continue; }
                const double gx = (x + 0.5) * m->h / j->hm - 0.5, gy = (y + 0.5) * m->v / j->vm - 0.5, tx = ceil((double)f->w * m->h / j->hm) - 1, ty = ceil((double)f->h * m->v / j->vm) - 1;
                const double cx = gx < 0 ? 0 : gx > tx ? tx : gx, cy = gy < 0 ? 0 : gy > ty ? ty : gy; const uint64_t x1 = (uint64_t)cx, y1 = (uint64_t)cy, x2 = (double)x1 < tx ? x1 + 1 : x1, y2 = (double)y1 < ty ? y1 + 1 : y1; const double ax = cx - (double)x1, ay = cy - (double)y1;
                s[i] = (q[line * y1 + x1] * (1 - ax) + q[line * y1 + x2] * ax) * (1 - ay) + (q[line * y2 + x1] * (1 - ax) + q[line * y2 + x2] * ax) * ay;
            }
            if (j->nc <= 2 || rgb) { for (uint32_t i = 0; i < o->ch; i++) d[i] = nearbyint(s[i]); continue; }
            double r = s[0], g = s[1], b = s[2];
            if (j->nc == 3 || adobe == 2) { const double cb = s[1] - 128, cr = s[2] - 128; r = s[0] + 1.402 * cr; g = s[0] - 0.344136286 * cb - 0.714136286 * cr; b = s[0] + 1.772 * cb; }
            r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
            if (j->nc == 4) { const double w = s[3] / 255; r *= w; g *= w; b *= w; }      /* printing colours stand the other way round in such files */
            d[0] = nearbyint(r); d[1] = nearbyint(g); d[2] = nearbyint(b);
        }
    }
    rc = 0;
out:
    for (int i = 0; i < 4; i++) free(plane[i]);
    jp_free(j); return rc;
}
static int xg_gif(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {
    const uint32_t W = f->w, H = f->h, many = f->frames > 1 ? (uint32_t)f->frames : 1; const XGim as = {.file = 1, .top = 255, .whole = 1}; uint64_t at = 13; const uint8_t *all = NULL; uint32_t nall = 0, k = 0; int see = -1, drop = 0;
    if (!W || !H || f->frames > n / 12) return -1;
    if (xg_new(c, &as, W, H, f->ch, many, o)) return -2;
    o->film = f->kind == XG_VIDEO; o->fps = f->fps;
    const uint64_t each = (uint64_t)W * H * o->ch; double *canvas = (double *)xm_get(c->mem, each * 8), *old = (double *)xm_get(c->mem, each * 8); uint8_t *ix = (uint8_t *)xm_get(c->mem, (uint64_t)W * H + 1); if (!canvas || !old || !ix) { x_big(c); return -2; }
    memset(canvas, 0, (size_t)each * 8);
    if (p[10] & 128) { nall = 2u << (p[10] & 7); all = p + 13; at += 3 * (uint64_t)nall; }
    while (k < many && at + 1 < n) {
        if (p[at] == 0x21) { if (p[at + 1] == 0xF9 && n - at >= 8) { see = p[at + 3] & 1 ? p[at + 6] : -1; drop = p[at + 3] >> 2 & 7; } at += 2; while (at < n && p[at]) at += p[at] + 1u; at++; continue; }
        if (p[at] != 0x2C || n - at < 11) return -1;
        const uint32_t x = xg_l16(p + at + 1), y = xg_l16(p + at + 3), w = xg_l16(p + at + 5), h = xg_l16(p + at + 7), flags = p[at + 9]; const uint8_t *pal = all; uint32_t npal = nall;
        if (!w || !h || x + w > W || y + h > H) return -1;
        at += 10; if (flags & 128) { npal = 2u << (flags & 7); pal = p + at; at += 3 * (uint64_t)npal; }
        if (at >= n || !pal || (uint64_t)(pal - p) + 3 * (uint64_t)npal > n) return -1;
        {                                                            /* LZW */
            const uint32_t least = p[at++]; if (least < 2 || least > 8) return -1;
            uint16_t link[4096]; uint8_t end[4096], stack[4097]; const uint32_t clear = 1u << least, stop = clear + 1; uint32_t next = clear + 2, bits = least + 1, acc = 0, have = 0, prev = UINT32_MAX, first = 0; uint64_t out = 0, total = (uint64_t)w * h; int fin = 0;
            for (uint32_t i = 0; i < clear; i++) { end[i] = (uint8_t)i; link[i] = 0; }
            memset(ix, 0, (size_t)total);
            while (at < n && p[at]) {
                const uint64_t to = at + 1 + p[at]; if (to > n) break;
                for (at++; at < to; at++) {
                    if (fin) continue;
                    acc |= (uint32_t)p[at] << have; have += 8;
                    while (have >= bits && !fin) {
                        uint32_t code = acc & ((1u << bits) - 1), in = code, d = 0; acc >>= bits; have -= bits;
                        if (code == clear) { next = clear + 2; bits = least + 1; prev = UINT32_MAX; continue; }
                        if (code == stop) { fin = 1; break; }
                        if (prev == UINT32_MAX) { if (code >= clear) return -1; first = code; if (out < total) ix[out++] = (uint8_t)code; prev = code; continue; }
                        if (code > next) return -1;
                        if (code == next) { stack[d++] = (uint8_t)first; code = prev; }
                        while (code >= clear + 2) { stack[d++] = end[code]; code = link[code]; }
                        first = end[code]; stack[d++] = (uint8_t)first;
                        while (d && out < total) ix[out++] = stack[--d];
                        if (next < 4096) { end[next] = (uint8_t)first; link[next++] = (uint16_t)prev; if (next == 1u << bits && bits < 12) bits++; }
                        prev = in;
                    }
                }
                at = to;
            }
            at++;
        }
        if (drop == 3) memcpy(old, canvas, (size_t)each * 8);
        for (uint32_t i = 0; i < h; i++) {
            uint32_t r = i;                                          /* the lines come in four turns */
            if (flags & 64) { const uint32_t a = (h + 7) / 8, b = a + (h + 3) / 8, d = b + (h + 1) / 4; r = i < a ? 8 * i : i < b ? 8 * (i - a) + 4 : i < d ? 4 * (i - b) + 2 : 2 * (i - d) + 1; }
            for (uint32_t q = 0; q < w; q++) { const uint8_t v = ix[(uint64_t)i * w + q]; if ((int)v == see || v >= npal) continue; double *d = canvas + ((uint64_t)(y + r) * W + x + q) * o->ch; for (int z = 0; z < 3; z++) d[z] = pal[3 * v + z]; if (o->ch == 4) d[3] = 255; }
        }
        memcpy(o->v + each * k++, canvas, (size_t)each * 8);
        if (drop == 3) memcpy(canvas, old, (size_t)each * 8); else if (drop == 2) for (uint32_t i = 0; i < h; i++) memset(canvas + ((uint64_t)(y + i) * W + x) * o->ch, 0, (size_t)w * o->ch * 8);
        see = -1; drop = 0;
    }
    return k == many ? 0 : -1;
}
static int xg_plain(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {      /* BMP without packing, PPM, PGM */
    const XGim as = {.file = 1, .top = 255, .whole = 1}; const uint32_t w = f->w, h = f->h;
    if (f->format[0] == 'p') {
        const uint64_t each = (uint64_t)f->ch * (f->bits / 8), need = each * w * h; if (!w || !h || (double)each * w * h > (double)n) return -1;
        const uint8_t *b = p + n - need; uint32_t top = 0;           /* the data are the end of the file; the third number is the one for white */
        uint64_t at = 2; for (int k = 0; k < 3; k++) { top = 0; while (at < n && (p[at] <= ' ' || p[at] == '#')) { if (p[at] == '#') while (at < n && p[at] != '\n') at++; else at++; } while (at < n && p[at] >= '0' && p[at] <= '9') top = top * 10 + p[at++] - '0'; }
        if (at + 1 > n - need) return -1;
        b = p + at + 1;
        if (xg_new(c, &as, w, h, f->ch, 1, o)) return -2;
        o->top = f->bits == 16 ? 65535 : 255; o->flat = f->ch == 1; const double s = o->top / (top ? top : 1);
        for (uint64_t k = 0; k < (uint64_t)w * h * f->ch; k++) o->v[k] = nearbyint((f->bits == 16 ? xg_b16(b + 2 * k) : b[k]) * s);
        return 0;
    }
    const uint32_t bits = xg_l16(p + 28), pack = xg_l32(p + 30), at = xg_l32(p + 10), pal = 14 + xg_l32(p + 14), up = !(p[25] & 128); uint32_t many = xg_l32(p + 46); const uint64_t line = ((uint64_t)w * bits + 31) / 32 * 4;
    if ((pack && !(pack == 3 && bits == 32)) || !(bits == 32 || bits == 24 || bits == 8 || bits == 4 || bits == 1) || !w || !h || at > n || (double)line * h > (double)(n - at)) return -1;
    if (bits <= 8) { if (!many || many > 1u << bits) many = 1u << bits; if (pal > n || n - pal < 4 * (uint64_t)many) return -1; }
    if (xg_new(c, &as, w, h, bits == 32 ? 4 : 3, 1, o)) return -2;
    int clear = 1;
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
        const uint8_t *r = p + at + line * (up ? h - 1 - y : y), *q; double *d = o->v + ((uint64_t)y * w + x) * o->ch;
        if (bits <= 8) { const uint32_t v = r[(uint64_t)x * bits / 8] >> (8 - bits - (uint64_t)x * bits % 8) & ((1u << bits) - 1); if (v >= many) return -1; q = p + pal + 4 * v; } else q = r + (uint64_t)x * bits / 8;
        d[0] = q[2]; d[1] = q[1]; d[2] = q[0]; if (bits == 32) { d[3] = q[3]; clear &= !q[3]; }
    }
    if (bits == 32 && clear) for (uint64_t k = 0; k < (uint64_t)w * h; k++) o->v[4 * k + 3] = 255;      /* most programs leave the fourth byte at 0 and mean nothing by it */
    return 0;
}
static int xfo_picture(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o);      /* formats.c */
static int xg_picture(XCtx *c, const XVal *a, XGim *o) {             /* a file, or numbers: [h][w], [h][w][channels], [frames][h][w][channels] */
    memset(o, 0, sizeof *o);
    if (a->t == XV_BYTES) {
        XgInfo f; if (xg_info(a->v.p, a->n, &f)) return x_no(c, VU_E_DATA, "this file is no picture that is known here");
        const char *t = f.format; const int rc = !strcmp(t, "png") || !strcmp(t, "apng") ? xg_png(c, a->v.p, a->n, &f, o) : !strcmp(t, "jpeg") ? xg_jpeg(c, a->v.p, a->n, &f, o) : !strcmp(t, "gif") ? xg_gif(c, a->v.p, a->n, &f, o) : !strcmp(t, "bmp") || !strcmp(t, "ppm") ? xg_plain(c, a->v.p, a->n, &f, o) : xfo_picture(c, a->v.p, a->n, &f, o);
        if (rc == -3) return x_no(c, VU_E_UNSUPPORTED, "the pictures of this %s file are packed as %s in a way that is not read here; its size and length can be asked for", t, f.codec ? f.codec : "something unknown");
        return !rc ? 0 : rc == -2 ? -1 : x_no(c, VU_E_DATA, "the %s file is damaged, or of a kind that is not read here", t);
    }
    XTen t; if (xq_real(c, a, &t)) return -1;
    if (t.nd < 2 || t.nd > 4 || !t.n) return x_no(c, VU_E_DATA, "a picture was expected: a file, or numbers by line, place and channel");
    const uint32_t *s = t.shape;
    o->film = t.nd == 4; o->frames = o->film ? *s++ : 1; o->h = s[0]; o->w = s[1]; o->ch = t.nd == 2 ? 1 : s[2]; o->flat = t.nd == 2; o->v = t.v; o->fps = 0;
    if (o->ch > 4) return x_no(c, VU_E_DATA, "a picture has 1 to 4 channels, this has %u", o->ch);
    double top = 0; int whole = 1; for (uint64_t k = 0; k < t.n; k++) { if (isnan(t.v[k])) return x_no(c, VU_E_DATA, "the picture has gaps"); if (t.v[k] > top) top = t.v[k]; whole &= t.v[k] == trunc(t.v[k]); }
    o->whole = whole; o->top = !whole && top <= 1 ? 1 : top > 255 ? 65535 : 255;
    return 0;
}

/* ---------------------------------------------------------------- and into one */

static void xg_chunk(WJBuf *b, const char *name, const uint8_t *p, uint64_t n) {
    uint8_t t[8] = {(uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n}; memcpy(t + 4, name, 4);
    wjb_put(b, t, 8); const uint64_t at = b->n - 4; if (n) wjb_put(b, p, n);
    const uint32_t s = (uint32_t)crc32(0, b->p + at, (uInt)(n + 4)); const uint8_t e[4] = {(uint8_t)(s >> 24), (uint8_t)(s >> 16), (uint8_t)(s >> 8), (uint8_t)s}; wjb_put(b, e, 4);
}
static uint32_t xg_byte(const XGim *g, double v, uint32_t top) { v = v * top / g->top; return v <= 0 || isnan(v) ? 0 : v >= top ? top : (uint32_t)(v + 0.5); }
static void xg_put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static int xg_png_out(XCtx *c, const XGim *g, XVal *o) {
    static const uint8_t type[5] = {0, 0, 4, 2, 6}; const uint32_t wide = g->top > 255 ? 2 : 1, bpp = g->ch * wide; const uint64_t line = (uint64_t)g->w * bpp, raw = (line + 1) * g->h; WJBuf b = {0}; uint8_t h[26] = {0}; uint32_t seq = 0;
    if (raw > 1u << 30) return x_no(c, VU_E_LIMIT, "the picture is too large for a file");
    uint8_t *r = (uint8_t *)malloc((size_t)raw), *z = (uint8_t *)malloc((size_t)compressBound((uLong)raw) + 4), *t = (uint8_t *)malloc((size_t)line * 2 + 1); if (!r || !z || !t) { free(r); free(z); free(t); return x_big(c); }
    wjb_put(&b, "\x89PNG\r\n\x1a\n", 8); xg_put32(h, g->w); xg_put32(h + 4, g->h); h[8] = (uint8_t)(8 * wide); h[9] = type[g->ch]; xg_chunk(&b, "IHDR", h, 13);
    if (g->film) { xg_put32(h, g->frames); xg_put32(h + 4, 0); xg_chunk(&b, "acTL", h, 8); }
    for (uint32_t f = 0; f < g->frames; f++) {
        const double *v = g->v + (uint64_t)f * g->w * g->h * g->ch; uint8_t *now = t, *up = t + line; memset(up, 0, (size_t)line);
        for (uint32_t y = 0; y < g->h; y++) {                        /* every line as differences to the left or to the line above: what is smaller */
            for (uint64_t k = 0; k < (uint64_t)g->w * g->ch; k++, v++) { if (wide == 1) now[k] = (uint8_t)xg_byte(g, *v, 255); else { const uint32_t x = xg_byte(g, *v, 65535); now[2 * k] = (uint8_t)(x >> 8); now[2 * k + 1] = (uint8_t)x; } }
            uint64_t a = 0, d = 0; for (uint64_t k = 0; k < line; k++) { a += (uint64_t)abs((int8_t)(now[k] - (k >= bpp ? now[k - bpp] : 0))); d += (uint64_t)abs((int8_t)(now[k] - up[k])); }
            uint8_t *w = r + (line + 1) * y; w[0] = d <= a ? 2 : 1;
            if (d <= a) for (uint64_t k = 0; k < line; k++) w[k + 1] = (uint8_t)(now[k] - up[k]); else for (uint64_t k = 0; k < line; k++) w[k + 1] = (uint8_t)(now[k] - (k >= bpp ? now[k - bpp] : 0));
            uint8_t *q = now; now = up; up = q;
        }
        uLongf zn = compressBound((uLong)raw); if (compress2(z + 4, &zn, r, (uLong)raw, 3) != Z_OK) { free(r); free(z); free(t); free(b.p); return x_big(c); }
        if (g->film) {
            const double fps = g->fps > 0 ? g->fps : 25; uint32_t den = 1000; while (den > 1 && fabs(nearbyint(den / fps) - den / fps) < 1e-9 && den % 10 == 0 && fabs(nearbyint(den / 10 / fps) - den / 10.0 / fps) < 1e-9) den /= 10;
            double num = nearbyint(den / fps); if (fabs(num / den - 1 / fps) > 1e-7 && fps * 1000 < 65535 && fabs(nearbyint(fps * 1000) - fps * 1000) < 1e-6) { num = 1000; den = (uint32_t)nearbyint(fps * 1000); }
            if (num > 65535) { num = nearbyint(1 / fps); den = 1; if (num > 65535) num = 65535; }
            memset(h, 0, sizeof h); xg_put32(h, seq++); xg_put32(h + 4, g->w); xg_put32(h + 8, g->h); h[20] = (uint8_t)((uint32_t)num >> 8); h[21] = (uint8_t)(uint32_t)num; h[22] = (uint8_t)(den >> 8); h[23] = (uint8_t)den; xg_chunk(&b, "fcTL", h, 26);
        }
        if (f) { xg_put32(z, seq++); xg_chunk(&b, "fdAT", z, zn + 4); } else xg_chunk(&b, "IDAT", z + 4, zn);
    }
    xg_chunk(&b, "IEND", NULL, 0); free(r); free(z); free(t);
    return xv_buf(c, XV_BYTES, &b, o);
}
static int xg_plain_out(XCtx *c, const XGim *g, int bmp, XVal *o) {
    WJBuf b = {0}; if (g->frames > 1) return x_no(c, VU_E_DATA, "such a file holds one picture; a film can be apng");
    const uint32_t ch = bmp ? g->ch == 4 || g->ch == 2 ? 4 : 3 : g->ch < 3 ? 1 : 3; const uint64_t line = bmp ? ((uint64_t)g->w * ch + 3) / 4 * 4 : (uint64_t)g->w * ch;
    if (line * g->h > 1u << 30) return x_no(c, VU_E_LIMIT, "the picture is too large for a file");
    uint8_t *r = (uint8_t *)calloc(1, (size_t)line + 4); if (!r) return x_big(c);
    if (bmp) { uint8_t h[54] = {'B', 'M'}; const uint32_t v[] = {(uint32_t)(54 + line * g->h), 0, 54, 40, g->w, g->h, 1 | ch * 8 << 16, 0, (uint32_t)(line * g->h), 2835, 2835, 0, 0}; for (size_t k = 0; k < sizeof v / 4; k++) for (int i = 0; i < 4; i++) h[2 + 4 * k + (size_t)i] = (uint8_t)(v[k] >> 8 * i); wjb_put(&b, h, 54); }
    else { char h[60]; wjb_put(&b, h, (uint64_t)snprintf(h, sizeof h, "P%d\n%u %u\n255\n", ch == 1 ? 5 : 6, g->w, g->h)); }
    for (uint32_t y = 0; y < g->h; y++) {
        const double *v = g->v + (uint64_t)(bmp ? g->h - 1 - y : y) * g->w * g->ch;
        for (uint32_t x = 0; x < g->w; x++, v += g->ch) for (uint32_t k = 0; k < ch; k++) { const uint32_t from = k == 3 ? g->ch - 1 : g->ch < 3 ? 0 : bmp ? 2 - k : k; r[(uint64_t)x * ch + k] = (uint8_t)xg_byte(g, v[from], 255); }
        wjb_put(&b, r, line);
    }
    free(r); return xv_buf(c, XV_BYTES, &b, o);
}
/* the result: a file if one came in, else numbers. Whole numbers stay whole, and between 0 and white */
static int xg_give(XCtx *c, XGim *g, XVal *o) {
    XTen t; memset(&t, 0, sizeof t);
    if (g->file) return xg_png_out(c, g, o);
    t.v = g->v; t.n = (uint64_t)g->frames * g->h * g->w * g->ch;
    if (g->whole) for (uint64_t k = 0; k < t.n; k++) t.v[k] = g->v[k] <= 0 ? 0 : g->v[k] >= g->top ? g->top : floor(g->v[k] + 0.5);
    if (g->film) t.shape[t.nd++] = g->frames;
    t.shape[t.nd++] = g->h; t.shape[t.nd++] = g->w; if (!g->flat || g->ch > 1) t.shape[t.nd++] = g->ch;
    return xq_out(c, &t, o);
}

/* ---------------------------------------------------------------- sounds: samples from -1 to 1, by time and channel */

typedef struct { uint64_t n; uint32_t ch; double *v, rate; int file, flat; } XSnd;
static int xg_wave(XCtx *c, uint64_t n, uint32_t ch, const XSnd *as, XSnd *o) {
    if (!ch || n > XG_MOST / ch) return x_no(c, VU_E_LIMIT, "the sound is too long");
    const XSnd keep = *as; *o = keep; o->n = n; o->ch = ch; if (!(o->v = (double *)xm_get(c->mem, n * ch * 8 + 8))) return x_big(c);
    memset(o->v, 0, (size_t)(n * ch) * 8); return 0;
}
static int xfo_sound(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XSnd *o);      /* formats.c */
static double xfo_ulaw(uint8_t u);
static double xfo_alaw(uint8_t a);
static int xg_sound(XCtx *c, const XVal *a, int need, XSnd *o) {      /* need: the rate must be known */
    memset(o, 0, sizeof *o);
    if (a->t == XV_BYTES) {
        const uint8_t *p = a->v.p, *b = NULL; const uint64_t n = a->n; XgInfo f; uint32_t kind = 0, bits = 0, each = 0; uint64_t len = 0; const XSnd as = {.file = 1};
        if (xg_info(p, n, &f) || (f.kind != XG_SOUND && f.kind != XG_VIDEO)) return x_no(c, VU_E_DATA, "this file is no sound that is known here");
        if (strcmp(f.format, "wav")) {
            const int rc = xfo_sound(c, p, n, &f, o);
            if (rc == -3) return x_no(c, VU_E_UNSUPPORTED, "the sound of this %s file is packed as %s, which is not read here", f.format, f.kind == XG_VIDEO ? f.sound ? f.sound : "something unknown" : f.codec ? f.codec : "something unknown");
            return !rc ? 0 : rc == -2 ? -1 : x_no(c, VU_E_DATA, "the %s file is damaged, or of a kind that is not read here", f.format);
        }
        for (uint64_t at = 12; n - at >= 8;) { uint64_t m = xg_l32(p + at + 4); if (m > n - at - 8) m = n - at - 8; if (!memcmp(p + at, "fmt ", 4) && m >= 16) { kind = xg_l16(p + at + 8); each = xg_l16(p + at + 20); bits = xg_l16(p + at + 22); if (kind == 0xFFFE && m >= 26) kind = xg_l16(p + at + 32); } if (!memcmp(p + at, "data", 4)) { b = p + at + 8; len = m; break; } at += 8 + m + (m & 1); if (at > n) break; }
        const uint32_t w = bits / 8;
        if (!b || !f.channels || each != w * f.channels || !((kind == 1 && w >= 1 && w <= 4) || (kind == 3 && (w == 4 || w == 8)) || ((kind == 6 || kind == 7) && w == 1))) return x_no(c, VU_E_UNSUPPORTED, "this WAV file is damaged, or its samples are packed");
        if (xg_wave(c, len / each, f.channels, &as, o)) return -1;
        o->rate = f.rate;
        for (uint64_t k = 0; k < o->n * o->ch; k++, b += w) { if (kind == 6) o->v[k] = xfo_alaw(b[0]); else if (kind == 7) o->v[k] = xfo_ulaw(b[0]); else if (kind == 3) { if (w == 4) { float x; memcpy(&x, b, 4); o->v[k] = x; } else memcpy(&o->v[k], b, 8); } else if (w == 1) o->v[k] = (b[0] - 128) / 128.0; else { uint32_t u = 0; for (uint32_t i = 0; i < w; i++) u |= (uint32_t)b[i] << (32 - 8 * (w - i)); o->v[k] = (int32_t)u / 2147483648.0; } }
    } else {
        XTen t; if (xq_real(c, a, &t)) return -1;
        if (t.nd != 1 && t.nd != 2) return x_no(c, VU_E_DATA, "a sound was expected: a file, or samples by time (and channel)");
        o->n = t.shape[0]; o->ch = t.nd == 2 ? t.shape[1] : 1; o->flat = t.nd == 1; o->v = t.v;
        for (uint64_t k = 0; k < t.n; k++) if (!isfinite(t.v[k])) return x_no(c, VU_E_DATA, "the sound has gaps");
    }
    if (need && !(o->rate > 0)) return x_no(c, VU_E_DATA, "samples without a rate: make a sound of them first, AUDIO(samples, rate)");
    return !o->n || !o->ch ? x_no(c, VU_E_DATA, "the sound is empty") : 0;
}
static int xg_wav_out(XCtx *c, const XSnd *s, int bits, XVal *o) {   /* 32: floating point, nothing is lost; 8, 16, 24 */
    const uint32_t w = (uint32_t)bits / 8, kind = bits == 32 ? 3 : 1; const uint64_t len = s->n * s->ch * w; WJBuf b = {0}; const uint32_t rate = (uint32_t)nearbyint(s->rate);
    if (len > 0xFFFFFF00u || s->ch > 65535) return x_no(c, VU_E_LIMIT, "the sound is too long for a file");
    uint8_t h[44]; const uint32_t v[] = {(uint32_t)len + 36, 0, 0, 16, kind | s->ch << 16, rate, rate * s->ch * w, s->ch * w | (uint32_t)bits << 16, 0, (uint32_t)len}; memcpy(h, "RIFF", 4);
    for (size_t k = 0; k < sizeof v / 4; k++) for (int i = 0; i < 4; i++) h[4 + 4 * k + (size_t)i] = (uint8_t)(v[k] >> 8 * i);
    memcpy(h + 8, "WAVE", 4); memcpy(h + 12, "fmt ", 4); memcpy(h + 36, "data", 4); wjb_put(&b, h, 44);
    uint8_t *r = (uint8_t *)malloc((size_t)len + 4), *q = r; if (!r) { free(b.p); return x_big(c); }
    for (uint64_t k = 0; k < s->n * s->ch; k++, q += w) { double x = s->v[k]; if (bits == 32) { const float f = (float)x; memcpy(q, &f, 4); continue; } const double m = bits == 8 ? 128 : bits == 16 ? 32768 : 8388608; x = nearbyint(x * m); x = x < -m ? -m : x > m - 1 ? m - 1 : x; const int32_t i = (int32_t)x + (bits == 8 ? 128 : 0); for (uint32_t j = 0; j < w; j++) q[j] = (uint8_t)((uint32_t)i >> 8 * j); }
    wjb_put(&b, r, len); free(r); return xv_buf(c, XV_BYTES, &b, o);
}
static int xg_play(XCtx *c, const XSnd *s, XVal *o) {                /* the result: a file if one came in, else samples */
    XTen t; memset(&t, 0, sizeof t);
    if (s->file) return xg_wav_out(c, s, 32, o);
    if (s->n > UINT32_MAX) return x_big(c);
    t.v = s->v; t.n = s->n * s->ch; t.nd = s->flat && s->ch == 1 ? 1 : 2; t.shape[0] = (uint32_t)s->n; t.shape[1] = s->ch; return xq_out(c, &t, o);
}

/* ---------------------------------------------------------------- the functions */

static int xq_file(XCtx *c, const XVal *a, XTen *t) {                /* a picture, a film, a sound; other bytes: 32-bit numbers */
    XgInfo f; memset(t, 0, sizeof *t);
    if (!xg_info(a->v.p, a->n, &f)) {
        if (f.kind == XG_SOUND) { XSnd s; if (xg_sound(c, a, 0, &s)) return -1; t->v = s.v; t->nd = s.ch == 1 ? 1 : 2; t->shape[0] = (uint32_t)s.n; t->shape[1] = s.ch; t->n = s.n * s.ch; return 0; }
        XGim g; if (xg_picture(c, a, &g)) return -1;
        if (g.film) t->shape[t->nd++] = g.frames;
        t->shape[t->nd++] = g.h; t->shape[t->nd++] = g.w; if (!g.flat) t->shape[t->nd++] = g.ch;
        t->v = g.v; t->n = (uint64_t)g.frames * g.h * g.w * g.ch; return 0;
    }
    if (a->n % 4) return x_no(c, VU_E_DATA, "these bytes are no picture, no sound and no list of numbers");
    if (xq_line(c, a->n / 4, 0, t)) return -1;
    for (uint64_t k = 0; k < t->n; k++) { float x; memcpy(&x, a->v.p + 4 * k, 4); t->v[k] = x; }
    return 0;
}
enum { XG_INFO, XG_WIDTH, XG_HEIGHT, XG_CHANNELS, XG_FPS, XG_SECONDS, XG_FRAMES, XG_RATE, XG_SOUNDS, XG_FORMAT };
static int xg_ask(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XgInfo f; (void)n;
    if (a->t == XV_BYTES) { if (xg_info(a->v.p, a->n, &f)) return x_no(c, VU_E_DATA, "this is no picture, film or sound that is known here"); }
    else {                                                           /* numbers: only their form says something */
        XTen t; if (xq_real(c, a, &t)) return -1; memset(&f, 0, sizeof f); f.format = f.codec = "numbers"; const uint32_t *s = t.shape;
        const int sound = how == XG_RATE || how == XG_SOUNDS || t.nd == 1;
        if (sound) { if (t.nd < 1 || t.nd > 2) return x_no(c, VU_E_DATA, "a sound was expected"); f.kind = XG_SOUND; f.frames = s[0]; f.channels = t.nd == 2 ? s[1] : 1; }
        else { if (t.nd < 2 || t.nd > 4) return x_no(c, VU_E_DATA, "a picture was expected"); f.kind = t.nd == 4 ? XG_VIDEO : XG_IMAGE; if (t.nd == 4) f.frames = *s++; f.h = s[0]; f.w = s[1]; f.ch = t.nd == 2 ? 1 : s[2]; }
    }
    *o = xv_null();
    switch (how) {
    case XG_WIDTH: if (f.w) *o = xv_int(f.w); return 0;
    case XG_HEIGHT: if (f.h) *o = xv_int(f.h); return 0;
    case XG_CHANNELS: if (f.ch) *o = xv_int(f.ch); return 0;
    case XG_SOUNDS: if (f.channels) *o = xv_int(f.channels); return 0;
    case XG_FPS: return f.fps > 0 ? xl_give(c, f.fps, o) : 0;
    case XG_SECONDS: return f.seconds > 0 ? xl_give(c, f.seconds, o) : 0;
    case XG_RATE: return f.rate > 0 ? xl_give(c, f.rate, o) : 0;
    case XG_FRAMES: if (f.kind == XG_VIDEO && f.frames) *o = xv_int((int64_t)f.frames); else if (f.kind == XG_IMAGE) *o = xv_int(1); return 0;
    case XG_FORMAT: return xv_copy(c, XV_TEXT, f.format, strlen(f.format), o);
    default: break;
    }
    WJBuf b = {0}; char t[64]; static const char *const kind[] = {"unknown", "image", "audio", "video"};
#define XG_S(k, v) do { if (v) { vu_s(&b, ",\"" k "\":\""); vu_s(&b, v); vu_s(&b, "\""); } } while (0)
#define XG_N(k, v) do { if ((v) > 0) { vu_s(&b, ",\"" k "\":"); snprintf(t, sizeof t, "%.15g", (double)(v)); vu_s(&b, t); } } while (0)
    vu_s(&b, "{\"kind\":\""); vu_s(&b, kind[f.kind]); vu_s(&b, "\""); XG_S("format", f.format); XG_S("codec", f.codec); XG_N("width", f.w); XG_N("height", f.h); XG_N("channels", f.kind == XG_SOUND ? f.channels : f.ch); XG_N("bits", f.bits); XG_N("frames", f.frames); XG_N("fps", f.fps); XG_N("seconds", f.seconds);
    XG_N("sample_rate", f.rate); if (f.kind == XG_VIDEO) { XG_S("audio_codec", f.sound); XG_N("audio_channels", f.channels); }
    XG_N("bytes", f.bytes); if (f.bytes && f.seconds > 0) XG_N("bit_rate", nearbyint((double)f.bytes * 8 / f.seconds));
    vu_s(&b, "}"); return xv_buf(c, XV_JSON, &b, o);
}
static int xfo_write(XCtx *c, const XVal *a, uint32_t n, const char *q, XVal *o);      /* formats.c */
/* media_convert(x, "png" | "apng" | "bmp" | "ppm" | "wav" | one of formats.c [, bits]), media_tensor(x [, norm]): numbers, from 0 to 1 if norm is true */
static int xg_change(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g; XSnd s; XVal w; XgInfo f;
    if (how == 1) {
        XTen t; if (xq_real(c, a, &t)) return -1;
        XVal b; if (n > 1) { if (x_cast(c, &a[1], XV_BOOL, 0, &b)) return -1; if (b.v.i) { double top = 0; if (a->t == XV_BYTES && !xg_info(a->v.p, a->n, &f) && f.kind != XG_SOUND) top = f.bits == 16 ? 65535 : 255; else { for (uint64_t k = 0; k < t.n; k++) if (t.v[k] > top) top = t.v[k]; top = top <= 1 ? 1 : top <= 255 ? 255 : 65535; } for (uint64_t k = 0; k < t.n; k++) t.v[k] /= top; } }
        return xq_out(c, &t, o);
    }
    if (x_text(c, &a[1], &w)) return -1;
    char q[8] = {0}; for (uint64_t k = 0; k < w.n && k < 7; k++) q[k] = (char)(w.v.p[k] >= 'A' && w.v.p[k] <= 'Z' ? w.v.p[k] + 32 : w.v.p[k]);
    const int other = xfo_write(c, a, n, q, o); if (other < 1) return other;
    int64_t bits = 0; if (n > 2 && xq_int(c, &a[2], 8, 32, &bits)) return -1;
    if (!strcmp(q, "wav")) { if (xg_sound(c, a, 1, &s)) return -1; if (!bits) bits = 16; if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return x_no(c, VU_E_DATA, "a WAV file has 8, 16, 24 or 32 bits"); return xg_wav_out(c, &s, (int)bits, o); }
    if (strcmp(q, "png") && strcmp(q, "apng") && strcmp(q, "bmp") && strcmp(q, "ppm")) return x_no(c, VU_E_UNSUPPORTED, "files can be written as png, apng, jpeg, gif, webp, tiff, bmp, ppm, qoi, tga, avi, wav, flac, aiff and au, not as '%.7s'", q);
    if (xg_picture(c, a, &g)) return -1;
    if (q[0] == 'b' || q[1] == 'p') return q[0] == 'b' ? xg_plain_out(c, &g, 1, o) : q[0] == 'p' ? xg_plain_out(c, &g, 0, o) : (g.film = 1, xg_png_out(c, &g, o));
    if (g.frames > 1) return x_no(c, VU_E_DATA, "a PNG file holds one picture; a film can be apng"); 
    g.film = 0;
    if (bits == 8 && g.top > 255) { for (uint64_t k = 0; k < (uint64_t)g.w * g.h * g.ch; k++) g.v[k] *= 255 / g.top; g.top = 255; }
    if (bits == 16 && g.top <= 255) { for (uint64_t k = 0; k < (uint64_t)g.w * g.h * g.ch; k++) g.v[k] *= 65535 / g.top; g.top = 65535; }
    return xg_png_out(c, &g, o);
}

/* vcol_info(x): what a Vcol file is that is a value: use, bytes, tables with their rows, as a document */
static int xg_vcol(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    WJBuf b = {0}; char why[600] = ""; (void)n; (void)how; if (a->t != XV_BYTES) return x_no(c, VU_E_DATA, "vcol_info() takes a value that is a Vcol file");
    const int rc = ns_info(a->v.p, a->n, &b, why, sizeof why); if (rc) { free(b.p); return x_no(c, rc, "%s", why); }
    return xv_buf(c, XV_JSON, &b, o);
}
#define X_MEDIA_FNS \
    {"vcol_info", 1, 1, 0, 0, xg_vcol}, \
    {"media_info", 1, 1, 0, XG_INFO, xg_ask}, {"media_format", 1, 1, 0, XG_FORMAT, xg_ask}, {"image_width", 1, 1, 0, XG_WIDTH, xg_ask}, {"image_height", 1, 1, 0, XG_HEIGHT, xg_ask}, {"image_channels", 1, 1, 0, XG_CHANNELS, xg_ask}, \
    {"video_fps", 1, 1, 0, XG_FPS, xg_ask}, {"video_duration", 1, 1, 0, XG_SECONDS, xg_ask}, {"video_frame_count", 1, 1, 0, XG_FRAMES, xg_ask}, {"audio_sample_rate", 1, 1, 0, XG_RATE, xg_ask}, {"audio_channels", 1, 1, 0, XG_SOUNDS, xg_ask}, {"audio_duration", 1, 1, 0, XG_SECONDS, xg_ask}, \
    {"media_convert", 2, 3, 0, 0, xg_change}, {"media_tensor", 1, 2, 0, 1, xg_change},
#endif
