/* tags.c: what is said about a picture, a sound or a film inside its file: EXIF, ID3, Vorbis comments, the lists of MP4, WAV and PNG; and the streams and packets of films. exec.c includes it behind formats.c.
 * Written from the public descriptions of the formats. */
#ifndef VCOL_EXEC_H
typedef int vdb_tags_part_of_vcol_c;
#else

/* a text as JSON; bytes that are no UTF-8 are taken as Latin 1 */
static void xta_quote(WJBuf *b, const uint8_t *p, uint64_t n) {
    const uint64_t was = b->n; if (!wj_quote(p, n, 0, b)) return;
    WJBuf t = {0}; b->n = was;
    for (uint64_t k = 0; k < n; k++) { const uint8_t u[2] = {(uint8_t)(0xC0 | p[k] >> 6), (uint8_t)(0x80 | (p[k] & 63))}; if (p[k] < 128) wjb_put(&t, p + k, 1); else wjb_put(&t, u, 2); }
    if (wj_quote(t.p, t.n, 0, b)) { b->n = was; vu_s(b, "\"\""); }
    free(t.p);
}
static void xta_float(WJBuf *b, double f) { char t[40]; wjb_put(b, t, (uint64_t)(xq_put(t, f) - t)); }
static void xta_key(WJBuf *b, const char *k) { if (b->n && b->p[b->n - 1] != '{') vu_s(b, ","); vu_s(b, "\""); vu_s(b, k); vu_s(b, "\":"); }
static void xta_num(WJBuf *b, const char *k, double f) { xta_key(b, k); xta_float(b, f); }
static void xta_str(WJBuf *b, const char *k, const char *v) { if (v) { xta_key(b, k); xta_quote(b, (const uint8_t *)v, strlen(v)); } }

/* ---------------------------------------------------------------- EXIF */

/* the TIFF directory with the EXIF of a file; NULL: none */
static const uint8_t *xta_exif(const uint8_t *p, uint64_t n, uint64_t *len) {
    const uint8_t *q = NULL; uint64_t m = 0;
    if (xg_is(p, n, 0, "II*\0") || xg_is(p, n, 0, "MM\0*")) { q = p; m = n; }
    else if (n > 4 && p[0] == 0xFF && p[1] == 0xD8) { uint64_t at = 0, from, to; int k; while ((k = jp_marker(p, n, &at, &from, &to)) > 0 && k != 0xDA && k != 0xD9) if (k == 0xE1 && to - from > 6 && !memcmp(p + from, "Exif\0", 6)) { q = p + from; m = to - from; break; } }
    else if (xg_is(p, n, 0, "\x89PNG\r\n\x1a\n")) { for (uint64_t at = 8; at < n && n - at >= 12;) { const uint64_t l = xg_b32(p + at); if (l > n - at - 12) break; if (!memcmp(p + at + 4, "eXIf", 4)) { q = p + at + 8; m = l; break; } at += l + 12; } }
    else if (xg_is(p, n, 0, "RIFF") && xg_is(p, n, 8, "WEBP")) { uint64_t at = 12, b, l; const uint8_t *name; while (xfo_chunk(p, n, &at, &name, &b, &l)) if (!memcmp(name, "EXIF", 4)) { q = p + b; m = l; break; } }
    if (q && m > 6 && !memcmp(q, "Exif\0", 6)) { q += 6; m -= 6; }
    if (!q || m < 14 || !((q[0] == 'I' && q[1] == 'I' && q[2] == 42 && !q[3]) || (q[0] == 'M' && q[1] == 'M' && !q[2] && q[3] == 42))) return NULL;
    *len = m; return q;
}
static double xta_value(const uint8_t *q, uint32_t type, uint32_t k, int big) {
    q += (uint64_t)k * xfo_size[type];
    switch (type) {
    case 3: return xfo_16(q, big); case 4: case 13: return xfo_32(q, big); case 6: return (int8_t)q[0]; case 8: return (int16_t)xfo_16(q, big); case 9: return (int32_t)xfo_32(q, big);
    case 5: { const uint32_t d = xfo_32(q + 4, big); return d ? (double)xfo_32(q, big) / d : NAN; }
    case 10: { const int32_t d = (int32_t)xfo_32(q + 4, big); return d ? (double)(int32_t)xfo_32(q, big) / d : NAN; }
    case 11: { const uint32_t u = xfo_32(q, big); float f; memcpy(&f, &u, 4); return f; }
    case 12: { const uint64_t u = big ? xg_b64(q) : (uint64_t)xg_l32(q + 4) << 32 | xg_l32(q); double f; memcpy(&f, &u, 8); return f; }
    default: return q[0];
    }
}
typedef struct { uint16_t tag; const char *name; } XtaName;
static const XtaName xta_main[] = {
    {254, "SubfileType"}, {256, "ImageWidth"}, {257, "ImageLength"}, {258, "BitsPerSample"}, {259, "Compression"}, {262, "PhotometricInterpretation"}, {269, "DocumentName"}, {270, "ImageDescription"}, {271, "Make"}, {272, "Model"}, {274, "Orientation"}, {277, "SamplesPerPixel"},
    {282, "XResolution"}, {283, "YResolution"}, {284, "PlanarConfiguration"}, {296, "ResolutionUnit"}, {305, "Software"}, {306, "DateTime"}, {315, "Artist"}, {316, "HostComputer"}, {318, "WhitePoint"}, {319, "PrimaryChromaticities"}, {529, "YCbCrCoefficients"}, {530, "YCbCrSubSampling"},
    {531, "YCbCrPositioning"}, {532, "ReferenceBlackWhite"}, {18246, "Rating"}, {33432, "Copyright"}, {33434, "ExposureTime"}, {33437, "FNumber"}, {34850, "ExposureProgram"}, {34852, "SpectralSensitivity"}, {34855, "ISOSpeedRatings"}, {34864, "SensitivityType"}, {36864, "ExifVersion"},
    {36867, "DateTimeOriginal"}, {36868, "DateTimeDigitized"}, {36880, "OffsetTime"}, {36881, "OffsetTimeOriginal"}, {36882, "OffsetTimeDigitized"}, {37121, "ComponentsConfiguration"}, {37122, "CompressedBitsPerPixel"}, {37377, "ShutterSpeedValue"}, {37378, "ApertureValue"}, {37379, "BrightnessValue"},
    {37380, "ExposureBiasValue"}, {37381, "MaxApertureValue"}, {37382, "SubjectDistance"}, {37383, "MeteringMode"}, {37384, "LightSource"}, {37385, "Flash"}, {37386, "FocalLength"}, {37396, "SubjectArea"}, {37500, "MakerNote"}, {37510, "UserComment"}, {37520, "SubsecTime"}, {37521, "SubsecTimeOriginal"},
    {37522, "SubsecTimeDigitized"}, {40960, "FlashpixVersion"}, {40961, "ColorSpace"}, {40962, "PixelXDimension"}, {40963, "PixelYDimension"}, {40964, "RelatedSoundFile"}, {41486, "FocalPlaneXResolution"}, {41487, "FocalPlaneYResolution"}, {41488, "FocalPlaneResolutionUnit"}, {41492, "SubjectLocation"},
    {41493, "ExposureIndex"}, {41495, "SensingMethod"}, {41728, "FileSource"}, {41729, "SceneType"}, {41985, "CustomRendered"}, {41986, "ExposureMode"}, {41987, "WhiteBalance"}, {41988, "DigitalZoomRatio"}, {41989, "FocalLengthIn35mmFilm"}, {41990, "SceneCaptureType"}, {41991, "GainControl"},
    {41992, "Contrast"}, {41993, "Saturation"}, {41994, "Sharpness"}, {41996, "SubjectDistanceRange"}, {42016, "ImageUniqueID"}, {42032, "CameraOwnerName"}, {42033, "BodySerialNumber"}, {42034, "LensSpecification"}, {42035, "LensMake"}, {42036, "LensModel"}, {42037, "LensSerialNumber"}, {0, NULL}};
static const XtaName xta_place[] = {
    {0, "GPSVersionID"}, {1, "GPSLatitudeRef"}, {2, "GPSLatitude"}, {3, "GPSLongitudeRef"}, {4, "GPSLongitude"}, {5, "GPSAltitudeRef"}, {6, "GPSAltitude"}, {7, "GPSTimeStamp"}, {8, "GPSSatellites"}, {9, "GPSStatus"}, {10, "GPSMeasureMode"}, {11, "GPSDOP"}, {12, "GPSSpeedRef"}, {13, "GPSSpeed"},
    {14, "GPSTrackRef"}, {15, "GPSTrack"}, {16, "GPSImgDirectionRef"}, {17, "GPSImgDirection"}, {18, "GPSMapDatum"}, {19, "GPSDestLatitudeRef"}, {20, "GPSDestLatitude"}, {21, "GPSDestLongitudeRef"}, {22, "GPSDestLongitude"}, {23, "GPSDestBearingRef"}, {24, "GPSDestBearing"}, {25, "GPSDestDistanceRef"},
    {26, "GPSDestDistance"}, {27, "GPSProcessingMethod"}, {28, "GPSAreaInformation"}, {29, "GPSDateStamp"}, {30, "GPSDifferential"}, {31, "GPSHPositioningError"}, {0, NULL}};
static void xta_say_dir(const uint8_t *p, uint64_t n, int big, uint64_t ifd, const XtaName *names, WJBuf *b) {
    if (ifd > n || n - ifd < 2) return;
    const uint32_t many = xfo_16(p + ifd, big);
    for (uint32_t k = 0; k < many && n - ifd >= 14 + 12 * (uint64_t)k; k++) {
        const uint32_t tag = xfo_16(p + ifd + 2 + 12 * (uint64_t)k, big); uint32_t type = 0, m = 0; char own[24]; const char *name = NULL;
        if (tag == 0x8769 || tag == 0x8825 || tag == 0xA005 || (tag >= 273 && tag <= 279 && tag != 274 && tag != 277) || (tag >= 320 && tag <= 330)) continue;      /* where the picture lies says nothing */
        const uint8_t *q = xfo_tag(p, n, big, ifd, tag, &type, &m); if (!q) continue;
        for (const XtaName *t = names; t->name; t++) if (t->tag == tag) name = t->name;
        if (!name) { snprintf(own, sizeof own, "Tag%u", tag); name = own; }
        if (type == 7 && m > 64 && tag != 37510 && tag != 27) continue;
        xta_key(b, name);
        const int text = type == 2 || tag == 36864 || tag == 40960 || ((tag == 37510 || tag == 27 || tag == 28) && type == 7 && m > 8);
        if (text) {
            if (type == 7 && m > 8 && (tag == 37510 || tag == 27 || tag == 28)) { q += 8; m -= 8; }      /* the first 8 bytes name the letters */
            while (m && (!q[m - 1] || q[m - 1] == ' ')) m--;
            uint32_t z = 0; while (z < m && q[z]) z++;
            xta_quote(b, q, z); continue;
        }
        if (m == 1) { xta_float(b, xta_value(q, type, 0, big)); continue; }
        vu_s(b, "[");
        for (uint32_t i = 0; i < m && i < 1024; i++) { if (i) vu_s(b, ","); xta_float(b, xta_value(q, type, i, big)); }
        vu_s(b, "]");
    }
}
static double xta_angle(const uint8_t *p, uint64_t n, int big, uint64_t dir, uint32_t tag, char minus) {      /* degrees, minutes, seconds */
    uint32_t t = 0, m = 0; const uint8_t *q = xfo_tag(p, n, big, dir, tag + 1, &t, &m); double s = 0, by = 1;
    if (!q || t != 5 || !m) return NAN;
    for (uint32_t k = 0; k < m && k < 3; k++, by /= 60) { const double v = xta_value(q, t, k, big); if (isfinite(v)) s += v * by; else if (!k) return NAN; }
    q = xfo_tag(p, n, big, dir, tag, &t, &m); return q && q[0] == minus ? -s : s;
}

/* ---------------------------------------------------------------- tags: a list of names and texts */

enum { XTA_MOST = 256 };
typedef struct { char name[64]; WJBuf v; } XtaTag;
typedef struct { XtaTag t[XTA_MOST]; uint32_t n; const uint8_t *cover; uint64_t ncover; uint8_t *room; } XtaTags;      /* cover: a picture file; room: the memory it lies in, if it had to be put together */
static void xta_free(XtaTags *t) { if (!t) return; for (uint32_t k = 0; k < t->n; k++) free(t->t[k].v.p); free(t->room); free(t); }
static XtaTag *xta_named(XtaTags *t, const char *name, uint64_t nn) { for (uint32_t k = 0; k < t->n; k++) if (strlen(t->t[k].name) == nn && !memcmp(t->t[k].name, name, nn)) return &t->t[k]; return NULL; }
/* one more; the same name again: behind a "; ", unless it says the same */
static void xta_add(XtaTags *t, const char *name, uint64_t nn, const uint8_t *p, uint64_t n) {
    while (n && (!p[n - 1] || p[n - 1] == ' ')) n--;
    if (nn > 63) nn = 63;
    if (!n || !nn) return;
    XtaTag *q = xta_named(t, name, nn);
    if (q) { if (q->v.n == n && !memcmp(q->v.p, p, (size_t)n)) return; wjb_put(&q->v, "; ", 2); wjb_put(&q->v, p, n); return; }
    if (t->n == XTA_MOST) return;
    q = &t->t[t->n++]; memcpy(q->name, name, (size_t)nn); q->name[nn] = 0; wjb_put(&q->v, p, n);
}
static void xta_letter(WJBuf *b, uint32_t u) {                       /* one character as UTF-8 */
    uint8_t t[4]; int n = 0;
    if (u < 0x80) t[n++] = (uint8_t)u;
    else if (u < 0x800) { t[n++] = (uint8_t)(0xC0 | u >> 6); t[n++] = (uint8_t)(0x80 | (u & 63)); }
    else if (u < 0x10000) { t[n++] = (uint8_t)(0xE0 | u >> 12); t[n++] = (uint8_t)(0x80 | (u >> 6 & 63)); t[n++] = (uint8_t)(0x80 | (u & 63)); }
    else { t[n++] = (uint8_t)(0xF0 | u >> 18); t[n++] = (uint8_t)(0x80 | (u >> 12 & 63)); t[n++] = (uint8_t)(0x80 | (u >> 6 & 63)); t[n++] = (uint8_t)(0x80 | (u & 63)); }
    wjb_put(b, t, (uint64_t)n);
}
/* a text of ID3 up to its end or a zero -> UTF-8; how many bytes it took. way: 0 Latin 1, 1 UTF-16 with a mark, 2 UTF-16 without, 3 UTF-8 */
static uint64_t xta_id3_text(const uint8_t *p, uint64_t n, int way, WJBuf *b) {
    uint64_t k = 0;
    if (way == 0 || way == 3) { for (; k < n && p[k]; k++) { if (way) wjb_put(b, p + k, 1); else xta_letter(b, p[k]); } return k < n ? k + 1 : n; }
    int big = 1; if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) { big = 0; k = 2; } else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) k = 2;
    for (; n - k >= 2; k += 2) {
        uint32_t u = xfo_16(p + k, big); if (!u) return k + 2;
        if (u >= 0xD800 && u < 0xDC00 && n - k >= 4) { const uint32_t z = xfo_16(p + k + 2, big); if (z >= 0xDC00 && z < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (z - 0xDC00); k += 2; } }
        xta_letter(b, u >= 0xD800 && u < 0xE000 ? 0xFFFD : u);
    }
    return n;
}
static const char *const xta_id3[][3] = {
    {"TIT2", "TT2", "title"}, {"TPE1", "TP1", "artist"}, {"TALB", "TAL", "album"}, {"TPE2", "TP2", "album_artist"}, {"TCON", "TCO", "genre"}, {"TRCK", "TRK", "track"}, {"TPOS", "TPA", "disc"}, {"TDRC", "TYE", "date"}, {"TYER", "TYE", "date"}, {"TCOM", "TCM", "composer"}, {"COMM", "COM", "comment"},
    {"TCOP", "TCR", "copyright"}, {"TBPM", "TBP", "bpm"}, {"TSSE", "TSS", "encoder"}, {"TENC", "TEN", "encoded_by"}, {"USLT", "ULT", "lyrics"}, {"TPUB", "TPB", "publisher"}, {"TLAN", "TLA", "language"}, {"TSRC", "TRC", "isrc"}, {"TIT1", "TT1", "grouping"}, {"TIT3", "TT3", "subtitle"}, {"TPE3", "TP3", "conductor"},
    {"TKEY", "TKE", "key"}, {"TDOR", "TOR", "original_date"}};
enum { XTA_ID3 = sizeof xta_id3 / sizeof *xta_id3 };
static const char *const xta_genres[80] = {"Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop", "Jazz", "Metal", "New Age", "Oldies", "Other", "Pop", "R&B", "Rap", "Reggae", "Rock", "Techno", "Industrial", "Alternative", "Ska", "Death Metal", "Pranks", "Soundtrack", "Euro-Techno",
    "Ambient", "Trip-Hop", "Vocal", "Jazz+Funk", "Fusion", "Trance", "Classical", "Instrumental", "Acid", "House", "Game", "Sound Clip", "Gospel", "Noise", "Alternative Rock", "Bass", "Soul", "Punk", "Space", "Meditative", "Instrumental Pop", "Instrumental Rock", "Ethnic", "Gothic", "Darkwave", "Techno-Industrial",
    "Electronic", "Pop-Folk", "Eurodance", "Dream", "Southern Rock", "Comedy", "Cult", "Gangsta", "Top 40", "Christian Rap", "Pop/Funk", "Jungle", "Native American", "Cabaret", "New Wave", "Psychedelic", "Rave", "Showtunes", "Trailer", "Lo-Fi", "Tribal", "Acid Punk", "Acid Jazz", "Polka", "Retro", "Musical", "Rock & Roll", "Hard Rock"};
static void xta_genre(XtaTags *t, const uint8_t *p, uint64_t n) {    /* a number, (number), or a name */
    uint64_t k = n && p[0] == '(', v = 0; const uint64_t from = k; while (k < n && k < from + 3 && p[k] >= '0' && p[k] <= '9') v = v * 10 + p[k++] - '0';
    if (k > from && v < 80 && (k == n || (from && p[k] == ')' && k + 1 == n))) xta_add(t, "genre", 5, (const uint8_t *)xta_genres[v], strlen(xta_genres[v])); else xta_add(t, "genre", 5, p, n);
}
static uint64_t xta_seven(const uint8_t *p) { return (uint64_t)(p[0] & 127) << 21 | (uint64_t)(p[1] & 127) << 14 | (uint64_t)(p[2] & 127) << 7 | (p[3] & 127); }
static uint64_t xta_joined(uint8_t *p, uint64_t n) { uint64_t m = 0; for (uint64_t k = 0; k < n; k++) { p[m++] = p[k]; if (p[k] == 0xFF && k + 1 < n && !p[k + 1]) k++; } return m; }      /* a zero after FF was put in for old players */
static uint64_t xta_id3_size(const uint8_t *p, uint64_t n) { if (n < 10 || memcmp(p, "ID3", 3)) return 0; const uint64_t s = 10 + xta_seven(p + 6) + (p[5] & 16 && p[3] == 4 ? 10 : 0); return s < n ? s : n; }
static void xta_read_id3(const uint8_t *p, uint64_t n, XtaTags *t) {
    const uint64_t size = xta_id3_size(p, n); const int v = size ? p[3] : 0;
    if (v >= 2 && v <= 4 && size > 10) {
        uint64_t m = size - 10, at = 0; free(t->room); t->cover = NULL; uint8_t *d = t->room = (uint8_t *)malloc((size_t)m + 1); if (!d) return;
        memcpy(d, p + 10, (size_t)m); if (p[5] & 128 && v < 4) m = xta_joined(d, m);
        if (p[5] & 64 && v > 2 && m > 4) at = v == 3 ? 4 + (uint64_t)xg_b32(d) : xta_seven(d);
        const uint64_t head = v == 2 ? 6 : 10;
        while (at < m && m - at > head && d[at]) {
            const uint8_t *id = d + at; uint64_t len = v == 2 ? (uint64_t)id[3] << 16 | (uint64_t)id[4] << 8 | id[5] : v == 3 ? xg_b32(id + 4) : xta_seven(id + 4); const uint32_t flags = v == 2 ? 0 : id[9]; uint8_t *b = d + at + head;
            if (len > m - at - head) break;
            at += head + len;
            if (v == 4 && flags & 2) len = xta_joined(b, len);
            if (v == 4 && flags & 1 && len > 4) { b += 4; len -= 4; }
            if (len < 2 || (v == 4 ? flags & 12 : v == 3 ? flags & 192 : 0)) continue;      /* packed or encrypted */
            const char *name = NULL; for (int k = 0; k < XTA_ID3; k++) if (!memcmp(id, xta_id3[k][v == 2], v == 2 ? 3 : 4)) { name = xta_id3[k][2]; break; }
            WJBuf w = {0}, x = {0}; const int way = b[0];
            if (!memcmp(id, "APIC", 4) || (v == 2 && !memcmp(id, "PIC", 3))) {      /* kind of file, which picture, a text, the file */
                uint64_t k = 1; if (v == 2) k += 3; else { while (k < len && b[k]) k++; k++; }
                if (k + 1 < len) { k++; k += xta_id3_text(b + k, len - k, way, &w); if (k < len && !t->cover) { t->cover = b + k; t->ncover = len - k; } }
            } else if (name && (!strcmp(name, "comment") || !strcmp(name, "lyrics"))) {      /* language, a short text, the text */
                if (len > 4) { const uint64_t k = 4 + xta_id3_text(b + 4, len - 4, way, &x); if (k < len) (void)xta_id3_text(b + k, len - k, way, &w); if (!x.n) xta_add(t, name, strlen(name), w.p, w.n); }
            } else if (!memcmp(id, "TXXX", 4) || (v == 2 && !memcmp(id, "TXX", 3))) {
                const uint64_t k = 1 + xta_id3_text(b + 1, len - 1, way, &x); if (k < len) (void)xta_id3_text(b + k, len - k, way, &w);
                xta_add(t, (const char *)x.p, x.n, w.p, w.n);
            } else if (id[0] == 'T') {
                for (uint64_t k = 1; k < len;) { w.n = 0; k += xta_id3_text(b + k, len - k, way, &w); if (name && !strcmp(name, "genre")) xta_genre(t, w.p, w.n); else if (name) xta_add(t, name, strlen(name), w.p, w.n); else xta_add(t, (const char *)id, v == 2 ? 3 : 4, w.p, w.n); }
            }
            free(w.p); free(x.p);
        }
    }
    if (n >= 128 && !memcmp(p + n - 128, "TAG", 3)) {                /* the old form at the end: only what was not said yet */
        static const struct { const char *name; uint8_t at, n; } f[5] = {{"title", 3, 30}, {"artist", 33, 30}, {"album", 63, 30}, {"date", 93, 4}, {"comment", 97, 30}}; const uint8_t *q = p + n - 128; char num[8];
        for (int k = 0; k < 5; k++) if (!xta_named(t, f[k].name, strlen(f[k].name))) { WJBuf w = {0}; (void)xta_id3_text(q + f[k].at, f[k].n, 0, &w); xta_add(t, f[k].name, strlen(f[k].name), w.p, w.n); free(w.p); }
        if (!q[125] && q[126] && !xta_named(t, "track", 5)) { snprintf(num, sizeof num, "%u", q[126]); xta_add(t, "track", 5, (const uint8_t *)num, strlen(num)); }
        if (q[127] < 80 && !xta_named(t, "genre", 5)) xta_add(t, "genre", 5, (const uint8_t *)xta_genres[q[127]], strlen(xta_genres[q[127]]));
    }
}
static const char *const xta_vorbis[][2] = {{"tracknumber", "track"}, {"discnumber", "disc"}, {"albumartist", "album_artist"}, {"description", "comment"}, {"organization", "publisher"}};
static void xta_read_vorbis(const uint8_t *p, uint64_t n, XtaTags *t) {
    if (n < 8) return;
    uint64_t at = 4 + (uint64_t)xg_l32(p); if (at > n - 4) return;
    const uint32_t many = xg_l32(p + at); at += 4;
    for (uint32_t k = 0; k < many && n - at >= 4; k++) {
        const uint64_t len = xg_l32(p + at); at += 4; if (len > n - at) return;
        const uint8_t *q = p + at, *e = (const uint8_t *)memchr(q, '=', (size_t)len); at += len; if (!e || e - q > 63) continue;
        char name[64]; uint64_t nn = (uint64_t)(e - q); for (uint64_t i = 0; i < nn; i++) name[i] = (char)(q[i] >= 'A' && q[i] <= 'Z' ? q[i] + 32 : q[i]);
        name[nn] = 0; if (!strcmp(name, "metadata_block_picture")) continue;
        const char *use = name; for (size_t i = 0; i < sizeof xta_vorbis / sizeof *xta_vorbis; i++) if (!strcmp(name, xta_vorbis[i][0])) use = xta_vorbis[i][1];
        xta_add(t, use, strlen(use), e + 1, len - nn - 1);
    }
}
static void xta_read_flac(const uint8_t *p, uint64_t n, XtaTags *t) {
    uint64_t at = 4;
    for (int last = 0; !last && at < n && n - at >= 4;) {
        const uint64_t len = xg_b32(p + at) & 0xFFFFFF; const int kind = p[at] & 127; last = p[at] >> 7; at += 4; if (len > n - at) return;
        const uint8_t *b = p + at; at += len;
        if (kind == 4) xta_read_vorbis(b, len, t);
        if (kind == 6 && len >= 32 && !t->cover) { uint64_t k = 8 + (uint64_t)xg_b32(b + 4); if (k > len - 4) continue; k += 4 + (uint64_t)xg_b32(b + k) + 16; if (k > len - 4) continue; const uint64_t m = xg_b32(b + k); k += 4; if (m && m <= len - k) { t->cover = b + k; t->ncover = m; } }
    }
}
static void xta_read_ogg(const uint8_t *p, uint64_t n, XtaTags *t) {      /* the second packet of the first stream, put together from its pages */
    WJBuf b = {0}; uint32_t packet = 0, serial = 0;
    for (uint64_t at = 0; at < n && n - at >= 27 && packet < 2 && b.n < 1u << 26;) {
        if (memcmp(p + at, "OggS", 4)) break;
        const uint32_t segs = p[at + 26], own = xg_l32(p + at + 14); uint64_t d = at + 27 + segs; if (d > n) break;
        if (!at) serial = own;
        for (uint32_t k = 0; k < segs; k++) { const uint32_t m = p[at + 27 + k]; if (m > n - d) { d = n; packet = 2; break; } if (own == serial && packet == 1) wjb_put(&b, p + d, m); d += m; if (own == serial && m < 255 && ++packet == 2) break; }
        if (packet < 2) at = d;
    }
    if (b.n > 7 && !memcmp(b.p, "\3vorbis", 7)) xta_read_vorbis(b.p + 7, b.n - 7, t);
    else if (b.n > 8 && !memcmp(b.p, "OpusTags", 8)) xta_read_vorbis(b.p + 8, b.n - 8, t);
    free(b.p);
}
/* the boxes of MP4: the next one of p[*at .. n) */
static int xta_box(const uint8_t *p, uint64_t n, uint64_t *at, const uint8_t **name, const uint8_t **b, uint64_t *m) {
    if (*at >= n || n - *at < 8) return 0;
    uint64_t len = xg_b32(p + *at), head = 8; if (len == 1) { if (n - *at < 16) return 0; len = xg_b64(p + *at + 8); head = 16; } else if (!len) len = n - *at;
    if (len < head || len > n - *at) return 0;
    *name = p + *at + 4; *b = p + *at + head; *m = len - head; *at += len; return 1;
}
static const uint8_t *xta_inside(const uint8_t *p, uint64_t n, const char *want, uint64_t *m) { uint64_t at = 0; const uint8_t *name, *b; while (xta_box(p, n, &at, &name, &b, m)) if (!memcmp(name, want, 4)) return b; return NULL; }
static const char *const xta_atoms[][2] = {{"\251nam", "title"}, {"\251ART", "artist"}, {"\251alb", "album"}, {"aART", "album_artist"}, {"\251gen", "genre"}, {"\251day", "date"}, {"\251wrt", "composer"}, {"\251cmt", "comment"}, {"cprt", "copyright"}, {"\251too", "encoder"}, {"\251lyr", "lyrics"}, {"desc", "description"}, {"\251grp", "grouping"}, {"tvsh", "show"}};
/* the name of an item with a name of its own whose value is a text; NULL: it is something else, and stays as it is */
static const uint8_t *xta_mp4_own(const uint8_t *b, uint64_t m, uint64_t *len) {
    uint64_t k = 0, z = 0; const uint8_t *d = xta_inside(b, m, "data", &k), *own = xta_inside(b, m, "name", &z);
    if (!d || k < 8 || xg_b32(d) != 1 || !own || z < 5 || z > 67) return NULL;
    *len = z - 4; return own + 4;
}
static void xta_read_mp4(const uint8_t *p, uint64_t n, XtaTags *t) {
    uint64_t m = 0, at = 0, k; const uint8_t *b = xta_inside(p, n, "moov", &m), *name, *d; char num[32];
    if (b) b = xta_inside(b, m, "udta", &m);
    if (b) b = xta_inside(b, m, "meta", &m);
    if (!b || m < 4) return;
    const uint64_t skip = m >= 8 && !memcmp(b + 4, "hdlr", 4) ? 0 : 4;      /* QuickTime writes this box without a version */
    b = xta_inside(b + skip, m - skip, "ilst", &m); if (!b) return;
    const uint8_t *list = b; const uint64_t all = m;
    while (xta_box(list, all, &at, &name, &b, &m)) {
        d = xta_inside(b, m, "data", &k); if (!d || k < 8) continue;
        d += 8; k -= 8;
        if (!memcmp(name, "----", 4)) {                              /* a name of somebody's own */
            uint64_t z; const uint8_t *own = xta_mp4_own(b, m, &z); if (!own) continue;
            char low[64]; for (uint64_t i = 0; i < z; i++) low[i] = (char)(own[i] >= 'A' && own[i] <= 'Z' ? own[i] + 32 : own[i]);
            xta_add(t, low, z, d, k); continue;
        }
        if (!memcmp(name, "covr", 4)) { if (!t->cover) { t->cover = d; t->ncover = k; } }
        else if (!memcmp(name, "trkn", 4) || !memcmp(name, "disk", 4)) { if (k < 6) continue; const uint32_t x = xg_b16(d + 2), y = xg_b16(d + 4); snprintf(num, sizeof num, y ? "%u/%u" : "%u", x, y); xta_add(t, name[0] == 't' ? "track" : "disc", name[0] == 't' ? 5 : 4, (const uint8_t *)num, strlen(num)); }
        else if (!memcmp(name, "tmpo", 4) && k >= 2) { snprintf(num, sizeof num, "%u", xg_b16(d)); xta_add(t, "bpm", 3, (const uint8_t *)num, strlen(num)); }
        else if (!memcmp(name, "gnre", 4) && k >= 2) { const uint32_t g = xg_b16(d); if (g && g <= 80) xta_add(t, "genre", 5, (const uint8_t *)xta_genres[g - 1], strlen(xta_genres[g - 1])); }
        else for (size_t i = 0; i < sizeof xta_atoms / sizeof *xta_atoms; i++) if (!memcmp(name, xta_atoms[i][0], 4)) xta_add(t, xta_atoms[i][1], strlen(xta_atoms[i][1]), d, k);
    }
}
static const char *const xta_info[][2] = {{"INAM", "title"}, {"IART", "artist"}, {"IPRD", "album"}, {"IGNR", "genre"}, {"ICRD", "date"}, {"ICMT", "comment"}, {"ICOP", "copyright"}, {"ISFT", "encoder"}, {"ITRK", "track"}, {"IMUS", "composer"}, {"ISBJ", "subject"}, {"IKEY", "keywords"}};
static void xta_read_riff(const uint8_t *p, uint64_t n, XtaTags *t) {
    uint64_t at = 12, b, len; const uint8_t *name;
    while (xfo_chunk(p, n, &at, &name, &b, &len)) {
        if (!memcmp(name, "id3 ", 4) || !memcmp(name, "ID3 ", 4)) { xta_read_id3(p + b, len, t); continue; }
        if (memcmp(name, "LIST", 4) || len < 4 || memcmp(p + b, "INFO", 4)) continue;
        uint64_t in = b + 4, d, m; while (xfo_chunk(p, b + len, &in, &name, &d, &m)) for (size_t k = 0; k < sizeof xta_info / sizeof *xta_info; k++) if (!memcmp(name, xta_info[k][0], 4)) xta_add(t, xta_info[k][1], strlen(xta_info[k][1]), p + d, m);
    }
}
static int xta_png_text(const uint8_t *q) { return !memcmp(q, "tEXt", 4) || !memcmp(q, "zTXt", 4) || !memcmp(q, "iTXt", 4); }
static void xta_read_png(const uint8_t *p, uint64_t n, XtaTags *t) {
    for (uint64_t at = 8; at < n && n - at >= 12;) {
        const uint64_t len = xg_b32(p + at); if (len > n - at - 12) return;
        const uint8_t *q = p + at + 4, *b = p + at + 8; at += len + 12; if (!xta_png_text(q)) continue;
        const uint8_t *z = (const uint8_t *)memchr(b, 0, (size_t)len); if (!z || z == b || z - b > 63) continue;
        char name[64]; const uint64_t nn = (uint64_t)(z - b); for (uint64_t k = 0; k < nn; k++) name[k] = (char)(b[k] >= 'A' && b[k] <= 'Z' ? b[k] + 32 : b[k]);
        uint64_t k = nn + 1; WJBuf w = {0}; int packed = q[0] == 'z';
        if (q[0] == 'z') k++;
        if (q[0] == 'i') { if (len - k < 2) continue; packed = b[k]; k += 2; for (int i = 0; i < 2 && k < len; i++) { while (k < len && b[k]) k++; k++; } }      /* language and the name in it */
        if (k > len) continue;
        const uint8_t *d = b + k; uint64_t m = len - k; uint8_t *room = NULL;
        if (packed) { const uint64_t cap = m * 32 + 1024 < 1u << 24 ? m * 32 + 1024 : 1u << 24; if (!(room = (uint8_t *)malloc((size_t)cap))) return; m = xfo_zlib(d, m, room, cap); d = room; }
        if (q[0] == 'i') wjb_put(&w, d, m); else for (uint64_t i = 0; i < m; i++) xta_letter(&w, d[i]);
        xta_add(t, name, nn, w.p, w.n); free(w.p); free(room);
    }
}
static int xad_tags(XCtx *c, const uint8_t *p, uint64_t n, XVal *o);      /* utils/addons/media.c: -3 when there is no add-on for it */
static XtaTags *xta_read(XCtx *c, const uint8_t *p, uint64_t n) {    /* free with xta_free */
    XtaTags *t = (XtaTags *)calloc(1, sizeof *t); if (!t) { x_big(c); return NULL; }
    if (xg_is(p, n, 0, "fLaC")) xta_read_flac(p, n, t);
    else if (xg_is(p, n, 0, "OggS")) xta_read_ogg(p, n, t);
    else if (n > 12 && xg_is(p, n, 4, "ftyp")) xta_read_mp4(p, n, t);
    else if (xg_is(p, n, 0, "RIFF")) xta_read_riff(p, n, t);
    else if (xg_is(p, n, 0, "\x89PNG\r\n\x1a\n")) xta_read_png(p, n, t);
    else xta_read_id3(p, n, t);
    return t;
}

/* ---------------------------------------------------------------- tags, written */

static void xta_put_seven(WJBuf *b, uint64_t v) { const uint8_t t[4] = {(uint8_t)(v >> 21 & 127), (uint8_t)(v >> 14 & 127), (uint8_t)(v >> 7 & 127), (uint8_t)(v & 127)}; wjb_put(b, t, 4); }
static const char *xta_kind(const uint8_t *p, uint64_t n) { return n > 3 && p[0] == 0x89 ? "image/png" : n > 3 && p[0] == 'G' ? "image/gif" : n > 3 && p[0] == 'R' ? "image/webp" : "image/jpeg"; }
static void xta_make_id3(const XtaTags *t, WJBuf *o) {               /* version 2.4, all texts as UTF-8 */
    WJBuf b = {0};
    for (uint32_t k = 0; k < t->n; k++) {
        const XtaTag *q = &t->t[k]; const char *id = "TXXX"; for (int i = 0; i < XTA_ID3; i++) if (!strcmp(q->name, xta_id3[i][2])) { id = xta_id3[i][0]; break; }
        const int own = !strcmp(id, "TXXX"), said = !strcmp(id, "COMM") || !strcmp(id, "USLT"); const uint64_t nn = own ? strlen(q->name) + 1 : 0;
        wjb_put(&b, id, 4); xta_put_seven(&b, 1 + (said ? 4 : 0) + nn + q->v.n); xfo_put(&b, 0, 2, 1); xfo_put(&b, 3, 1, 1);
        if (said) wjb_put(&b, "eng", 4);
        if (own) wjb_put(&b, q->name, nn);
        wjb_put(&b, q->v.p, q->v.n);
    }
    if (t->cover && t->ncover < 1u << 27) { const char *kind = xta_kind(t->cover, t->ncover); wjb_put(&b, "APIC", 4); xta_put_seven(&b, 1 + strlen(kind) + 1 + 2 + t->ncover); xfo_put(&b, 0, 2, 1); xfo_put(&b, 3, 1, 1); wjb_put(&b, kind, strlen(kind) + 1); xfo_put(&b, 3, 1, 1); xfo_put(&b, 0, 1, 1); wjb_put(&b, t->cover, t->ncover); }
    if (b.n) { wjb_put(o, "ID3\4\0\0", 6); xta_put_seven(o, b.n); wjb_put(o, b.p, b.n); }
    free(b.p);
}
static void xta_make_vorbis(const XtaTags *t, WJBuf *b) {
    xfo_put(b, 4, 4, 0); wjb_put(b, "vcol", 4); xfo_put(b, t->n, 4, 0);
    for (uint32_t k = 0; k < t->n; k++) {
        const char *name = t->t[k].name; for (size_t i = 0; i < sizeof xta_vorbis / sizeof *xta_vorbis; i++) if (!strcmp(name, xta_vorbis[i][1])) name = xta_vorbis[i][0];
        char up[64] = {0}; for (int i = 0; name[i] && i < 63; i++) up[i] = (char)(name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i] == '=' ? '_' : name[i]);
        xfo_put(b, strlen(up) + 1 + t->t[k].v.n, 4, 0); wjb_put(b, up, strlen(up)); wjb_put(b, "=", 1); wjb_put(b, t->t[k].v.p, t->t[k].v.n);
    }
}
/* ---- into Ogg: the packet with the comments is put in place of the old one, the pages behind it get new numbers */
static void xta_ogg_sum(uint8_t *p, uint64_t n, const uint32_t *t) { memset(p + 22, 0, 4); uint32_t r = 0; for (uint64_t k = 0; k < n; k++) r = r << 8 ^ t[(r >> 24) ^ p[k]]; for (int k = 0; k < 4; k++) p[22 + k] = (uint8_t)(r >> 8 * k); }
/* packets w[0 .. many) on pages of their own -> the number of the next page */
static uint32_t xta_ogg_pages(WJBuf *b, const WJBuf *w, int many, uint32_t serial, uint32_t seq, const uint32_t *t) {
    int k = 0, more = 0; uint64_t at = 0;                            /* at: how much of packet k was written; more: it goes on from the page before */
    while (k < many) {
        const uint64_t head = b->n; uint8_t segs[255]; uint32_t ns = 0; int done = 0; const int from = k, on = more; const uint64_t was = at;
        while (k < many && ns < 255) { const uint64_t left = w[k].n - at; segs[ns++] = (uint8_t)(left < 255 ? left : 255); if (left < 255) { k++; at = 0; done = 1; } else at += 255; }
        more = k < many && at > 0;
        wjb_put(b, "OggS", 4); xfo_put(b, 0, 1, 0); xfo_put(b, on ? 1 : 0, 1, 0); xfo_put(b, done ? 0 : UINT64_MAX, 8, 0); xfo_put(b, serial, 4, 0); xfo_put(b, seq++, 4, 0); xfo_put(b, 0, 4, 0); xfo_put(b, ns, 1, 0); wjb_put(b, segs, ns);
        uint64_t q = was; for (int j = from; j < many && (j < k || (j == k && at)); j++, q = 0) { const uint64_t end = j < k ? w[j].n : at; if (end > q) wjb_put(b, w[j].p + q, end - q); }
        xta_ogg_sum(b->p + head, b->n - head, t);
    }
    return seq;
}
static int xta_write_ogg(XCtx *c, const uint8_t *p, uint64_t n, const XtaTags *t, XVal *o) {
    uint32_t crc[256]; for (uint32_t k = 0; k < 256; k++) { uint32_t r = k << 24; for (int i = 0; i < 8; i++) r = r & 0x80000000u ? r << 1 ^ 0x04C11DB7u : r << 1; crc[k] = r; }
    WJBuf b = {0}, w[3] = {{0}, {0}, {0}}, body = {0}; uint32_t serial = 0, seq = 0, packets = 0, want = 0; int rc = 0, moved = 0; const char *wrong = "the Ogg file is damaged";
    for (uint64_t at = 0; at < n && !rc;) {
        if (n - at < 27 || memcmp(p + at, "OggS", 4) || n - at < 27 + (uint64_t)p[at + 26]) { if (packets < want || !want) { rc = -1; break; } wjb_put(&b, p + at, n - at); break; }      /* something else behind the last page stays */
        const uint32_t segs = p[at + 26], own = xg_l32(p + at + 14); uint64_t size = 27 + segs; for (uint32_t k = 0; k < segs; k++) size += p[at + 27 + k];
        if (size > n - at) { if (!want || packets < want) { rc = -1; break; } size = n - at; wjb_put(&b, p + at, size); break; }
        const uint8_t *q = p + at; at += size;
        if (!want) {                                                 /* the first page says what it is */
            const uint8_t *d = q + 27 + segs; const uint64_t m = size - 27 - segs; serial = own; want = m > 7 && !memcmp(d, "\1vorbis", 7) ? 3 : m > 8 && !memcmp(d, "OpusHead", 8) ? 2 : 0;
            if (!want) { rc = -1; wrong = "tags can be written into Ogg files with Vorbis or Opus sound"; break; }
            wjb_put(&b, q, size); packets = 1; continue;
        }
        if (own != serial) { wjb_put(&b, q, size); continue; }
        if (packets < want) {
            const uint8_t *d = q + 27 + segs; uint32_t k = 0;
            for (; k < segs && packets < want; k++) { wjb_put(&w[packets], d, q[27 + k]); d += q[27 + k]; if (q[27 + k] < 255) packets++; }
            if (w[1].n > 1u << 28 || w[2].n > 1u << 28) { rc = -1; break; }
            if (packets < want) continue;
            if (k < segs) { rc = -1; wrong = "this Ogg file has sound on the page of its head"; break; }
            const int vorbis = want == 3; const uint64_t head = vorbis ? 7 : 8; if (w[1].n < head + 8 || memcmp(w[1].p, vorbis ? "\3vorbis" : "OpusTags", (size_t)head)) { rc = -1; break; }
            wjb_put(&body, w[1].p, head); static const XtaTags none = {0}; xta_make_vorbis(t ? t : &none, &body); uint32_t many = t ? t->n : 0;
            if (t) {                                                 /* the picture of the album stays */
                const uint8_t *e = w[1].p + head; const uint64_t m = w[1].n - head; uint64_t z = 4 + (uint64_t)xg_l32(e); static const char pic[] = "METADATA_BLOCK_PICTURE=";
                if (z <= m - 4) { uint32_t left = xg_l32(e + z); z += 4; for (; left && m - z >= 4; left--) { const uint64_t len = xg_l32(e + z); if (len > m - z - 4) break; int same = len > sizeof pic; for (size_t i = 0; same && i < sizeof pic - 1; i++) { const uint8_t u = e[z + 4 + i]; same = (u >= 'a' && u <= 'z' ? u - 32 : u) == (uint8_t)pic[i]; } if (same) { wjb_put(&body, e + z, 4 + len); many++; } z += 4 + len; } }
            }
            xfo_patch(&body, head + 8, many); if (vorbis) xfo_put(&body, 1, 1, 0);
            WJBuf two[2] = {body, w[2]}; const uint32_t next = xta_ogg_pages(&b, two, vorbis ? 2 : 1, serial, 1, crc); moved = next != xg_l32(q + 18) + 1; seq = next; continue;
        }
        const uint64_t was = b.n; wjb_put(&b, q, size); if (moved) { xfo_patch(&b, was + 18, seq++); xta_ogg_sum(b.p + was, size, crc); }
    }
    free(w[1].p); free(w[2].p); free(body.p); if (rc || !want || packets < want) { free(b.p); return x_no(c, VU_E_DATA, "%s", wrong); }
    return xv_buf(c, XV_BYTES, &b, o);
}

/* ---- into MP4: moov/udta/meta/ilst is written anew; what is not read here (the cover, the age ..) is copied */
static uint64_t xta_box_open(WJBuf *b, const char *name) { const uint64_t at = b->n; xfo_put(b, 0, 4, 1); wjb_put(b, name, 4); return at; }
static void xta_box_shut(WJBuf *b, uint64_t at) { const uint32_t v = (uint32_t)(b->n - at); for (int k = 0; k < 4; k++) b->p[at + (uint64_t)k] = (uint8_t)(v >> (24 - 8 * k)); }
static void xta_mp4_item(WJBuf *b, const char *name, uint32_t kind, const uint8_t *p, uint64_t n) { const uint64_t at = xta_box_open(b, name), d = xta_box_open(b, "data"); xfo_put(b, kind, 4, 1); xfo_put(b, 0, 4, 1); wjb_put(b, p, n); xta_box_shut(b, d); xta_box_shut(b, at); }
static uint32_t xta_digits(const uint8_t *p, uint64_t n, uint64_t *at) { uint32_t v = 0; while (*at < n && p[*at] >= '0' && p[*at] <= '9' && v < 100000) v = v * 10 + p[(*at)++] - '0'; return v; }
static void xta_make_ilst(const XtaTags *t, const uint8_t *old, uint64_t nold, WJBuf *b) {
    for (uint32_t k = 0; k < t->n; k++) {
        const XtaTag *q = &t->t[k]; const uint8_t *v = q->v.p; const uint64_t n = q->v.n; uint64_t at = 0; const char *name = NULL;
        if (!strcmp(q->name, "track") || !strcmp(q->name, "disc")) { const uint32_t x = xta_digits(v, n, &at); uint32_t y = 0; if (at < n && v[at] == '/') { at++; y = xta_digits(v, n, &at); } if (at == n && x < 65536 && y < 65536) { const uint8_t w[8] = {0, 0, (uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(y >> 8), (uint8_t)y, 0, 0}; xta_mp4_item(b, q->name[0] == 't' ? "trkn" : "disk", 0, w, q->name[0] == 't' ? 8 : 6); continue; } }
        if (!strcmp(q->name, "bpm")) { const uint32_t x = xta_digits(v, n, &at); if (at == n && x < 65536) { const uint8_t w[2] = {(uint8_t)(x >> 8), (uint8_t)x}; xta_mp4_item(b, "tmpo", 21, w, 2); continue; } }
        for (size_t i = 0; i < sizeof xta_atoms / sizeof *xta_atoms; i++) if (!strcmp(q->name, xta_atoms[i][1])) { name = xta_atoms[i][0]; break; }
        if (name) { xta_mp4_item(b, name, 1, v, n); continue; }
        const uint64_t own = xta_box_open(b, "----"); uint64_t in = xta_box_open(b, "mean"); xfo_put(b, 0, 4, 1); wjb_put(b, "com.apple.iTunes", 16); xta_box_shut(b, in);
        
        const uint64_t nn = strlen(q->name); const uint8_t *say = (const uint8_t *)q->name, *kind, *d; uint64_t p = 0, m, z;      /* spelled as it was: programs look for iTunSMPB */
        while (old && xta_box(old, nold, &p, &kind, &d, &m)) { const uint8_t *own = memcmp(kind, "----", 4) ? NULL : xta_mp4_own(d, m, &z); if (!own || z != nn) continue; uint64_t i = 0; while (i < z && (own[i] >= 'A' && own[i] <= 'Z' ? own[i] + 32 : own[i]) == (uint8_t)q->name[i]) i++; if (i == z) { say = own; break; } }
        in = xta_box_open(b, "name"); xfo_put(b, 0, 4, 1); wjb_put(b, say, nn); xta_box_shut(b, in); in = xta_box_open(b, "data"); xfo_put(b, 1, 4, 1); xfo_put(b, 0, 4, 1); wjb_put(b, v, n); xta_box_shut(b, in); xta_box_shut(b, own);
    }
}
static int xta_mp4_known(const uint8_t *name, const uint8_t *b, uint64_t m) {        /* is this item one of those that xta_read_mp4 reads */
    uint64_t k; if (!memcmp(name, "----", 4)) return xta_mp4_own(b, m, &k) != NULL;
    if (!memcmp(name, "trkn", 4) || !memcmp(name, "disk", 4) || !memcmp(name, "tmpo", 4) || !memcmp(name, "gnre", 4)) return 1;
    for (size_t i = 0; i < sizeof xta_atoms / sizeof *xta_atoms; i++) if (!memcmp(name, xta_atoms[i][0], 4)) return 1;
    return 0;
}
/* the boxes of p without the one called skip */
static void xta_others(WJBuf *b, const uint8_t *p, uint64_t n, const char *skip, const char *skip2) { uint64_t at = 0, was = 0, m; const uint8_t *name, *d; while (xta_box(p, n, &at, &name, &d, &m)) { if (memcmp(name, skip, 4) && memcmp(name, skip2, 4)) wjb_put(b, p + was, at - was); was = at; } }
static int xta_shift(uint8_t *p, uint64_t n, uint64_t from, int64_t by, int deep) {  /* the places of the packets behind `from` move. -1: a place does not fit any more */
    static const char *const way[4] = {"trak", "mdia", "minf", "stbl"}; uint64_t at = 0, m; const uint8_t *name, *d;
    while (xta_box(p, n, &at, &name, &d, &m)) {
        uint8_t *q = p + (d - p);
        if (deep < 4) { if (!memcmp(name, way[deep], 4) && xta_shift(q, m, from, by, deep + 1)) return -1; continue; }
        const int wide = !memcmp(name, "co64", 4); if ((!wide && memcmp(name, "stco", 4)) || m < 8) continue;
        const uint64_t size = wide ? 8 : 4, many = xg_b32(d + 4) < (m - 8) / size ? xg_b32(d + 4) : (m - 8) / size;
        for (uint64_t k = 0; k < many; k++) { uint8_t *e = q + 8 + k * size; const uint64_t v = wide ? xg_b64(e) : xg_b32(e); if (v < from) continue; const uint64_t u = v + (uint64_t)by; if (!wide && u >> 32) return -1; for (uint64_t i = 0; i < size; i++) e[i] = (uint8_t)(u >> (8 * (size - 1 - i))); }
    }
    return 0;
}
static int xta_write_mp4(XCtx *c, const uint8_t *p, uint64_t n, const XtaTags *t, XVal *o) {
    uint64_t at = 0, was = 0, m = 0, from = 0, end = 0, nm = 0, k; const uint8_t *name, *d, *moov = NULL; int parts = 0;
    while (xta_box(p, n, &at, &name, &d, &m)) { if (!memcmp(name, "moov", 4) && !moov) { moov = d; nm = m; from = was; end = at; } if (!memcmp(name, "moof", 4)) parts = 1; was = at; }
    if (!moov) return x_no(c, VU_E_UNSUPPORTED, "tags can be written into MP4 files with sound or a film");
    WJBuf b = {0}; const uint64_t box = xta_box_open(&b, "moov"); xta_others(&b, moov, nm, "udta", t ? "udta" : "meta"); uint64_t nu = 0; const uint8_t *udta = xta_inside(moov, nm, "udta", &nu);
    if (t) {
        uint64_t nt = 0, ni = 0; const uint8_t *meta = udta ? xta_inside(udta, nu, "meta", &nt) : NULL, *ilst; if (nt < 4) meta = NULL;
        const uint64_t v = meta && nt >= 8 && !memcmp(meta + 4, "hdlr", 4) ? 0 : 4;      /* without a version, as QuickTime has it */
        const uint64_t u = xta_box_open(&b, "udta"); if (udta) xta_others(&b, udta, nu, "meta", "meta");
        const uint64_t e = xta_box_open(&b, "meta"); if (v) xfo_put(&b, 0, 4, 1);
        if (!meta || !xta_inside(meta + v, nt - v, "hdlr", &k)) { const uint64_t h = xta_box_open(&b, "hdlr"); xfo_put(&b, 0, 8, 1); wjb_put(&b, "mdirappl", 8); xfo_put(&b, 0, 8, 1); xfo_put(&b, 0, 1, 1); xta_box_shut(&b, h); }
        if (meta) xta_others(&b, meta + v, nt - v, "ilst", "ilst");
        ilst = meta ? xta_inside(meta + v, nt - v, "ilst", &ni) : NULL; const uint64_t l = xta_box_open(&b, "ilst"); xta_make_ilst(t, ilst, ni, &b);
        if (ilst) { at = was = 0; while (xta_box(ilst, ni, &at, &name, &d, &m)) { if (!xta_mp4_known(name, d, m)) wjb_put(&b, ilst + was, at - was); was = at; } }
        xta_box_shut(&b, l); xta_box_shut(&b, e); xta_box_shut(&b, u);
    }
    if (b.n > 0xFFFFFFF0u) { free(b.p); return x_no(c, VU_E_LIMIT, "the tags are too long"); }
    xta_box_shut(&b, box); uint64_t room = end; at = end;             /* empty boxes behind moov can be used up */
    while (xta_box(p, n, &at, &name, &d, &m) && (!memcmp(name, "free", 4) || !memcmp(name, "skip", 4))) room = at;
    const uint64_t have = room - from; uint64_t pad = have >= b.n ? have - b.n : 0;
    if (have < b.n || (pad && pad < 8) || pad >> 32) {               /* it does not fit: everything behind it moves */
        pad = 0; if (parts) { free(b.p); return x_no(c, VU_E_UNSUPPORTED, "this MP4 file comes in fragments and has no room for the tags"); }
        if (xta_shift(b.p + 8, b.n - 8, room, (int64_t)b.n - (int64_t)have, 0)) { free(b.p); return x_no(c, VU_E_LIMIT, "the MP4 file would grow over 4 GiB"); }
    }
    WJBuf all = {0}; wjb_put(&all, p, from); wjb_put(&all, b.p, b.n); free(b.p);
    if (pad) { xfo_put(&all, pad, 4, 1); wjb_put(&all, "free", 4); static const uint8_t nil[256] = {0}; for (uint64_t left = pad - 8; left;) { const uint64_t q = left < 256 ? left : 256; wjb_put(&all, nil, q); left -= q; } }
    wjb_put(&all, p + room, n - room); return xv_buf(c, XV_BYTES, &all, o);
}

/* ---- EXIF. The old block stays as it is and the changed directories are put behind it: what the maker of the camera noted holds places inside the block */
enum { XTA_FIELDS = 400 };
typedef struct { uint16_t tag, type; uint32_t n; uint8_t raw[4]; WJBuf v; int own; } XtaField;      /* raw: value or place, as it stands there; v: a new value */
typedef struct { XtaField f[XTA_FIELDS]; uint32_t n, next; int new_one; } XtaDir;
static int xta_dir_read(XtaDir *d, const uint8_t *p, uint64_t n, int big, uint64_t at) {
    if (at > n || n - at < 2) return -1;
    const uint32_t many = xfo_16(p + at, big); if (many > XTA_FIELDS - 100 || n - at < 2 + 12 * (uint64_t)many) return -1;
    for (uint32_t k = 0; k < many; k++) { const uint8_t *e = p + at + 2 + 12 * (uint64_t)k; XtaField *f = &d->f[d->n++]; f->tag = (uint16_t)xfo_16(e, big); f->type = (uint16_t)xfo_16(e + 2, big); f->n = xfo_32(e + 4, big); memcpy(f->raw, e + 8, 4); }
    const uint64_t end = at + 2 + 12 * (uint64_t)many; d->next = n - end >= 4 ? xfo_32(p + end, big) : 0; return 0;
}
static void xta_dir_out(XtaDir *d, uint32_t tag) { for (uint32_t k = 0; k < d->n; k++) if (d->f[k].tag == tag) { free(d->f[k].v.p); d->f[k] = d->f[--d->n]; memset(&d->f[d->n], 0, sizeof d->f[0]); d->new_one = 1; k--; } }
static XtaField *xta_dir_set(XtaDir *d, uint32_t tag, uint32_t type, uint32_t n) {   /* its value is put into v; NULL: too many */
    xta_dir_out(d, tag); if (d->n == XTA_FIELDS) return NULL;
    XtaField *f = &d->f[d->n++]; f->tag = (uint16_t)tag; f->type = (uint16_t)type; f->n = n; f->own = 1; d->new_one = 1; return f;
}
static uint32_t xta_dir_put(XtaDir *d, WJBuf *b, int big) {          /* the directory behind b -> where it begins */
    for (uint32_t i = 1; i < d->n; i++) { const XtaField f = d->f[i]; uint32_t j = i; for (; j && d->f[j - 1].tag > f.tag; j--) d->f[j] = d->f[j - 1]; d->f[j] = f; }
    for (uint32_t k = 0; k < d->n; k++) { XtaField *f = &d->f[k]; if (!f->own) continue; memset(f->raw, 0, 4); if (f->v.n <= 4) { memcpy(f->raw, f->v.p, (size_t)f->v.n); continue; } if (b->n & 1) xfo_put(b, 0, 1, 0); const uint32_t at = (uint32_t)b->n; for (int i = 0; i < 4; i++) f->raw[big ? 3 - i : i] = (uint8_t)(at >> 8 * i); wjb_put(b, f->v.p, f->v.n); }
    if (b->n & 1) xfo_put(b, 0, 1, 0);
    const uint32_t at = (uint32_t)b->n; xfo_put(b, d->n, 2, big); for (uint32_t k = 0; k < d->n; k++) { const XtaField *f = &d->f[k]; xfo_put(b, f->tag, 2, big); xfo_put(b, f->type, 2, big); xfo_put(b, f->n, 4, big); wjb_put(b, f->raw, 4); }
    xfo_put(b, d->next, 4, big); return at;
}
static void xta_ratio(double v, uint32_t most, uint32_t *a, uint32_t *b) {      /* the simplest fraction close to v >= 0 */
    double x = v; uint64_t p0 = 0, q0 = 1, p1 = 1, q1 = 0;
    for (int k = 0; k < 40; k++) { const double w = floor(x); if (w > most) break; const uint64_t i = (uint64_t)w, p = i * p1 + p0, q = i * q1 + q0; if (p > most || q > most) break; p0 = p1; q0 = q1; p1 = p; q1 = q; if (fabs((double)p / (double)q - v) <= v * 1e-9 || x - w < 1e-12) break; x = 1 / (x - w); }
    if (!q1) { p1 = most; q1 = 1; }
    *a = (uint32_t)p1; *b = (uint32_t)q1;
}
static uint32_t xta_type_of(uint32_t tag, int place) {               /* how the standard writes it: 1 byte, 2 text, 3, 4 whole numbers, 5, 10 fractions, 7 bytes */
    static const uint16_t part[] = {282, 283, 318, 319, 529, 532, 33434, 33437, 37122, 37378, 37381, 37382, 37386, 41486, 41487, 41493, 41988, 42034}, part2[] = {37377, 37379, 37380}, large[] = {254, 256, 257, 34866, 40962, 40963}, text[] = {269, 270, 271, 272, 305, 306, 315, 316, 33432, 34852, 36867, 36868, 36880, 36881, 36882, 37520, 37521, 37522, 40964, 42016, 42032, 42033, 42035, 42036, 42037}, bytes[] = {36864, 37121, 37500, 37510, 40960, 41728, 41729};
    if (place) return tag == 0 || tag == 5 ? 1 : tag == 30 ? 3 : tag == 27 || tag == 28 ? 7 : tag == 2 || tag == 4 || tag == 6 || tag == 7 || tag == 11 || tag == 13 || tag == 15 || tag == 17 || tag == 20 || tag == 22 || tag == 24 || tag == 26 || tag == 31 ? 5 : 2;
    for (size_t k = 0; k < sizeof part / sizeof *part; k++) if (part[k] == tag) return 5;
    for (size_t k = 0; k < sizeof part2 / sizeof *part2; k++) if (part2[k] == tag) return 10;
    for (size_t k = 0; k < sizeof large / sizeof *large; k++) if (large[k] == tag) return 4;
    for (size_t k = 0; k < sizeof text / sizeof *text; k++) if (text[k] == tag) return 2;
    for (size_t k = 0; k < sizeof bytes / sizeof *bytes; k++) if (bytes[k] == tag) return 7;
    return 3;
}
/* one value of the object into a directory. 0, or -1 with a message */
static int xta_field(XCtx *c, XtaDir *d, uint32_t tag, int place, const WJDoc *j, uint64_t x, int big, const char *name) {
    const WJNode *w = &j->node[x]; const uint32_t type = xta_type_of(tag, place);
    if (w->t == WJ_STR) {
        if (type != 2 && type != 7) return x_no(c, VU_E_DATA, "%s is a number", name);
        const uint8_t *p = j->text + w->v.s.a; const uint64_t n = w->v.s.b; if (n > 60000) return x_no(c, VU_E_LIMIT, "%s is too long", name);
        if (tag == 41728 || tag == 41729 || tag == 37121 || tag == 37500) return x_no(c, VU_E_DATA, "%s cannot be a text", name);
        const int note = type == 7 && (tag == 37510 || place); XtaField *f = xta_dir_set(d, tag, type, (uint32_t)(n + (type == 2) + (note ? 8 : 0))); if (!f) return x_no(c, VU_E_LIMIT, "there are too many entries");
        if (note) { int plain = 1; for (uint64_t k = 0; k < n; k++) plain &= p[k] < 128; wjb_put(&f->v, plain ? "ASCII\0\0\0" : "\0\0\0\0\0\0\0\0", 8); }
        wjb_put(&f->v, p, n); if (type == 2) xfo_put(&f->v, 0, 1, 0);
        return 0;
    }
    const uint32_t many = w->t == WJ_ARR ? w->n : 1; uint64_t at = w->t == WJ_ARR ? x + 1 : x; if (!many || many > 1024 || type == 2) return x_no(c, VU_E_DATA, type == 2 ? "%s is a text" : "%s has to be a number or a list of numbers", name);
    XtaField *f = xta_dir_set(d, tag, type, many); if (!f) return x_no(c, VU_E_LIMIT, "there are too many entries");
    for (uint32_t k = 0; k < many; k++, at = wj_next(j, at)) {
        const WJNode *e = &j->node[at]; const double v = e->t == WJ_INT ? (double)e->v.i : e->t == WJ_FLOAT ? e->v.f : NAN; if (!isfinite(v)) return x_no(c, VU_E_DATA, "%s has to be a number or a list of numbers", name);
        if (type == 5 || type == 10) { uint32_t a, b; if (v < 0 && type == 5) return x_no(c, VU_E_DATA, "%s cannot be negative", name); xta_ratio(fabs(v), type == 5 ? 0xFFFFFFFFu : 0x7FFFFFFFu, &a, &b); xfo_put(&f->v, v < 0 ? 0u - a : a, 4, big); xfo_put(&f->v, b, 4, big); }
        else { const double top = type == 4 ? 4294967295.0 : type == 3 ? 65535 : 255; if (v < 0 || v > top || v != floor(v)) return x_no(c, VU_E_DATA, "%s has to be a whole number of 0 to %.0f", name, top); xfo_put(&f->v, (uint64_t)v, type == 4 ? 4 : type == 3 ? 2 : 1, big); }
    }
    return 0;
}
static int xta_degrees(XtaDir *d, uint32_t tag, double v, char plus, char minus, int big) {
    const uint64_t s = (uint64_t)floor(fabs(v) * 36000000 + 0.5); XtaField *f = xta_dir_set(d, tag, 2, 2); if (!f) return -1;
    const char w[2] = {v < 0 ? minus : plus, 0}; wjb_put(&f->v, w, 2); f = xta_dir_set(d, tag + 1, 5, 3); if (!f) return -1;
    const uint64_t t[6] = {s / 36000000, 1, s / 600000 % 60, 1, s % 600000, 10000}; for (int k = 0; k < 6; k++) xfo_put(&f->v, t[k], 4, big);
    return 0;
}
/* the block with the changes of the object: names as MEDIA.EXIF gives them, null takes one out; and latitude, longitude, altitude */
static int xta_new_exif(XCtx *c, const uint8_t *e, uint64_t m, const WJDoc *j, uint64_t x, WJBuf *b) {
    XtaDir *d = (XtaDir *)calloc(3, sizeof *d); if (!d) return x_big(c);
    int rc = 0, big = 0; uint64_t *keys = NULL, *vals = NULL; const uint32_t many = wj_items(j, x, &keys, &vals);
    if (e) {
        big = e[0] == 'M'; wjb_put(b, e, m); const uint64_t dir = xfo_32(e + 4, big); if (xta_dir_read(&d[0], e, m, big, dir)) rc = x_no(c, VU_E_DATA, "the EXIF of this file is damaged");
        for (int k = 1; k < 3 && !rc; k++) { const uint64_t at = xfo_first(e, m, big, dir, k == 1 ? 0x8769 : 0x8825, 0); if (at && xta_dir_read(&d[k], e, m, big, at)) rc = x_no(c, VU_E_DATA, "the EXIF of this file is damaged"); }
    } else wjb_put(b, "II*\0\0\0\0\0", 8);
    for (uint32_t q = 0; q < many && !rc; q++) {
        const WJNode *key = &j->node[keys[q]], *val = &j->node[vals[q]]; char name[64]; const uint64_t nn = key->v.s.b; if (!nn || nn > 63) { rc = x_no(c, VU_E_DATA, "an entry has a name of 1 to 63 bytes"); break; }
        memcpy(name, j->text + key->v.s.a, (size_t)nn); name[nn] = 0; const int none = val->t == WJ_NULL; const double v = val->t == WJ_INT ? (double)val->v.i : val->t == WJ_FLOAT ? val->v.f : NAN;
        const int lat = !strcmp(name, "latitude"), lon = !strcmp(name, "longitude");
        if (lat || lon) { if (none) { xta_dir_out(&d[2], lat ? 1 : 3); xta_dir_out(&d[2], lat ? 2 : 4); } else if (!(fabs(v) <= (lat ? 90 : 180))) rc = x_no(c, VU_E_DATA, "%s has to be a number of degrees", name); else if (xta_degrees(&d[2], lat ? 1 : 3, v, lat ? 'N' : 'E', lat ? 'S' : 'W', big)) rc = x_no(c, VU_E_LIMIT, "there are too many entries"); continue; }
        if (!strcmp(name, "altitude")) {
            if (none) { xta_dir_out(&d[2], 5); xta_dir_out(&d[2], 6); continue; }
            if (!(fabs(v) < 1e8)) { rc = x_no(c, VU_E_DATA, "altitude has to be a number of metres"); break; }
            XtaField *f = xta_dir_set(&d[2], 5, 1, 1); if (f) { xfo_put(&f->v, v < 0, 1, big); f = xta_dir_set(&d[2], 6, 5, 1); } if (!f) { rc = x_no(c, VU_E_LIMIT, "there are too many entries"); break; }
            uint32_t a, z; xta_ratio(fabs(v), 0xFFFFFFFFu, &a, &z); xfo_put(&f->v, a, 4, big); xfo_put(&f->v, z, 4, big); continue;
        }
        const XtaName *t = xta_main; int place = 0; while (t->name && strcmp(t->name, name)) t++;
        if (!t->name) { place = 1; t = xta_place; while (t->name && strcmp(t->name, name)) t++; }
        if (!t->name) { rc = x_no(c, VU_E_DATA, "%s is no entry of EXIF that is known here", name); break; }
        if (!place && (t->tag == 254 || (t->tag >= 256 && t->tag <= 262) || t->tag == 277 || t->tag == 284 || t->tag == 530)) { rc = x_no(c, VU_E_DATA, "%s follows from the picture and cannot be set", name); break; }
        XtaDir *in = place ? &d[2] : t->tag < 33434 ? &d[0] : &d[1]; if (!place) xta_dir_out(in == d ? &d[1] : &d[0], t->tag);
        if (none) xta_dir_out(in, t->tag); else rc = xta_field(c, in, t->tag, place, j, vals[q], big, name);
    }
    if (!rc) {
        if (d[2].n && d[2].new_one) { int has = 0; for (uint32_t k = 0; k < d[2].n; k++) has |= !d[2].f[k].tag; if (!has) { XtaField *f = xta_dir_set(&d[2], 0, 1, 4); if (f) wjb_put(&f->v, "\2\3\0\0", 4); } }
        if (d[1].n && d[1].new_one) { int has = 0; for (uint32_t k = 0; k < d[1].n; k++) has |= d[1].f[k].tag == 36864; if (!has) { XtaField *f = xta_dir_set(&d[1], 36864, 7, 4); if (f) wjb_put(&f->v, "0232", 4); } }
        for (int k = 1; k < 3; k++) if (d[k].new_one) {
            const uint32_t tag = k == 1 ? 0x8769 : 0x8825; if (!d[k].n) { xta_dir_out(&d[0], tag); continue; }
            const uint32_t at = xta_dir_put(&d[k], b, big); XtaField *f = xta_dir_set(&d[0], tag, 4, 1); if (!f) { rc = x_no(c, VU_E_LIMIT, "there are too many entries"); break; } xfo_put(&f->v, at, 4, big);
        }
        const uint32_t at = xta_dir_put(&d[0], b, big); for (int i = 0; i < 4; i++) b->p[4 + (big ? 3 - i : i)] = (uint8_t)(at >> 8 * i);
    }
    for (int k = 0; k < 3; k++) for (uint32_t q = 0; q < d[k].n; q++) free(d[k].f[q].v.p);
    free(keys); free(vals); free(d); return rc;
}
static int xta_set_exif(XCtx *c, const uint8_t *p, uint64_t n, const XVal *what, XVal *o) {
    WJDoc j; int64_t x; if (xj_open(c, what, &j, &x)) return -1;
    if (j.node[x].t != WJ_OBJ) { wj_free(&j); return x_no(c, VU_E_DATA, "EXIF is an object: {\"Artist\": \"..\"}"); }
    XgInfo f; const char *kind = xg_info(p, n, &f) ? "" : f.format; const int jpg = !strcmp(kind, "jpeg"), png = !strcmp(kind, "png") || !strcmp(kind, "apng"), web = !strcmp(kind, "webp"); if (!jpg && !png && !web) { wj_free(&j); return x_no(c, VU_E_UNSUPPORTED, "EXIF can be written into jpeg, png and webp files"); }
    WJBuf e = {0}, b = {0}; uint64_t m = 0; const uint8_t *was = xta_exif(p, n, &m); int rc = xta_new_exif(c, was, m, &j, (uint64_t)x, &e); wj_free(&j);
    if (!rc && e.n > (jpg ? 65527u : 0x7FFFFFFFu)) rc = x_no(c, VU_E_LIMIT, "the EXIF would be larger than the file can hold");
    if (rc) { free(e.p); return rc; }
    if (jpg) {                                                       /* behind the first APP0, if there is one */
        uint64_t at = 0, from, to, last = 0; int k, put = 0;
        while ((k = jp_marker(p, n, &at, &from, &to)) > 0) {
            if (k != 0xD8 && k != 0xE0 && !put) { put = 1; wjb_put(&b, "\xFF\xE1", 2); xfo_put(&b, e.n + 8, 2, 1); wjb_put(&b, "Exif\0\0", 6); wjb_put(&b, e.p, e.n); }
            if (k == 0xDA || k == 0xD9) { wjb_put(&b, p + last, n - last); break; }
            if (!(k == 0xE1 && to - from > 6 && !memcmp(p + from, "Exif\0", 6))) wjb_put(&b, p + last, at - last);
            last = at;
        }
        if (k <= 0) { free(b.p); free(e.p); return x_no(c, VU_E_DATA, "the JPEG file is damaged"); }
    } else if (png) {
        wjb_put(&b, p, 8);
        for (uint64_t at = 8; at < n && n - at >= 12;) { const uint64_t len = xg_b32(p + at); if (len > n - at - 12) break; if (memcmp(p + at + 4, "eXIf", 4)) wjb_put(&b, p + at, len + 12); if (!memcmp(p + at + 4, "IHDR", 4)) xg_chunk(&b, "eXIf", e.p, e.n); at += len + 12; }
    } else {
        uint64_t at = 12, d, len; const uint8_t *name; int big = 0, put = 0, clear = 0;
        while (xfo_chunk(p, n, &at, &name, &d, &len)) { big |= !memcmp(name, "VP8X", 4); if (!memcmp(name, "VP8L", 4) && len > 4) clear = p[d + 4] >> 4 & 1; }
        wjb_put(&b, p, 12); if (!big) { wjb_put(&b, "VP8X", 4); xfo_put(&b, 10, 4, 0); xfo_put(&b, 8 | (clear ? 16 : 0), 4, 0); xfo_put(&b, f.w - 1, 3, 0); xfo_put(&b, f.h - 1, 3, 0); }
        for (at = 12;;) {
            const int more = xfo_chunk(p, n, &at, &name, &d, &len); if (!put && (!more || !memcmp(name, "XMP ", 4))) { put = 1; wjb_put(&b, "EXIF", 4); xfo_put(&b, e.n, 4, 0); wjb_put(&b, e.p, e.n); if (e.n & 1) xfo_put(&b, 0, 1, 0); }
            if (!more) break;
            if (!memcmp(name, "EXIF", 4)) continue;
            const uint64_t at2 = b.n; wjb_put(&b, name, 4); xfo_put(&b, len, 4, 0); wjb_put(&b, p + d, len); if (len & 1) xfo_put(&b, 0, 1, 0);
            if (!memcmp(name, "VP8X", 4) && len) b.p[at2 + 8] |= 8;
        }
        xfo_patch(&b, 4, (uint32_t)(b.n - 8));
    }
    free(e.p); return xv_buf(c, XV_BYTES, &b, o);
}
/* the file with t instead of what was said in it; t NULL: with nothing said about it */
static int xta_write(XCtx *c, const uint8_t *p, uint64_t n, const XtaTags *t, XVal *o) {
    WJBuf b = {0}; XgInfo f; const int known = !xg_info(p, n, &f); const char *k = known ? f.format : "";
    if (!strcmp(k, "mp3")) {
        const uint64_t from = xta_id3_size(p, n), to = n - from >= 128 && !memcmp(p + n - 128, "TAG", 3) ? n - 128 : n;
        if (t) xta_make_id3(t, &b);
        wjb_put(&b, p + from, to - from); return xv_buf(c, XV_BYTES, &b, o);
    }
    if (!strcmp(k, "flac")) {
        uint64_t at = 4, tag = 4; wjb_put(&b, "fLaC", 4);
        for (int last = 0, first = 1; !last; first = 0) {
            if (at >= n || n - at < 4) { free(b.p); return x_no(c, VU_E_DATA, "the FLAC file is damaged"); }
            const uint64_t len = xg_b32(p + at) & 0xFFFFFF; const int kind = p[at] & 127; last = p[at] >> 7; if (len > n - at - 4) { free(b.p); return x_no(c, VU_E_DATA, "the FLAC file is damaged"); }
            if (kind != 4 && kind != 1 && !(kind == 6 && !t)) { tag = b.n; wjb_put(&b, p + at, 4 + len); b.p[tag] &= 127; }
            if (first && t) { tag = b.n; WJBuf w = {0}; xta_make_vorbis(t, &w); if (w.n > 0xFFFFFF) { free(w.p); free(b.p); return x_no(c, VU_E_LIMIT, "the tags are too long"); } xfo_put(&b, 4u << 24 | w.n, 4, 1); wjb_put(&b, w.p, w.n); free(w.p); }
            at += 4 + len;
        }
        b.p[tag] |= 128; wjb_put(&b, p + at, n - at); return xv_buf(c, XV_BYTES, &b, o);
    }
    if (!strcmp(k, "wav") || !strcmp(k, "webp")) {
        const int wav = k[1] == 'a'; uint64_t at = 12, d, len; const uint8_t *name; if (!wav && t) return x_no(c, VU_E_UNSUPPORTED, "tags can be written into mp3, flac, ogg, mp4, wav and png files; MEDIA.SET_EXIF writes into jpeg, png and webp files");
        wjb_put(&b, p, 12);
        while (xfo_chunk(p, n, &at, &name, &d, &len)) {
            if (wav ? (!memcmp(name, "LIST", 4) && len >= 4 && !memcmp(p + d, "INFO", 4)) || !memcmp(name, "id3 ", 4) || !memcmp(name, "ID3 ", 4) : !memcmp(name, "EXIF", 4) || !memcmp(name, "XMP ", 4)) continue;
            const uint64_t was = b.n; wjb_put(&b, name, 4); xfo_put(&b, len, 4, 0); wjb_put(&b, p + d, len); if (len & 1) xfo_put(&b, 0, 1, 0);
            if (!wav && !memcmp(name, "VP8X", 4) && len) b.p[was + 8] &= (uint8_t)~12;      /* no EXIF, no XMP */
        }
        if (t && t->n) {
            wjb_put(&b, "LIST", 4); const uint64_t size = b.n; xfo_put(&b, 0, 4, 0); wjb_put(&b, "INFO", 4);
            for (uint32_t q = 0; q < t->n; q++) for (size_t i = 0; i < sizeof xta_info / sizeof *xta_info; i++) if (!strcmp(t->t[q].name, xta_info[i][1])) { const uint64_t m = t->t[q].v.n + 1; wjb_put(&b, xta_info[i][0], 4); xfo_put(&b, m, 4, 0); wjb_put(&b, t->t[q].v.p, m - 1); xfo_put(&b, 0, m & 1 ? 2 : 1, 0); }
            xfo_patch(&b, size, (uint32_t)(b.n - size - 4));
        }
        xfo_patch(&b, 4, (uint32_t)(b.n - 8)); return xv_buf(c, XV_BYTES, &b, o);
    }
    if (!strcmp(k, "png") || !strcmp(k, "apng")) {
        wjb_put(&b, p, 8);
        for (uint64_t at = 8; at < n && n - at >= 12;) {
            const uint64_t len = xg_b32(p + at); if (len > n - at - 12) break;
            const uint8_t *q = p + at + 4; if (!xta_png_text(q) && (t || (memcmp(q, "eXIf", 4) && memcmp(q, "tIME", 4)))) wjb_put(&b, p + at, len + 12);
            if (t && !memcmp(q, "IHDR", 4)) for (uint32_t i = 0; i < t->n; i++) { WJBuf w = {0}; wjb_put(&w, t->t[i].name, strlen(t->t[i].name)); wjb_put(&w, "\0\0\0\0\0", 5); wjb_put(&w, t->t[i].v.p, t->t[i].v.n); xg_chunk(&b, "iTXt", w.p, w.n); free(w.p); }
            at += len + 12;
        }
        return xv_buf(c, XV_BYTES, &b, o);
    }
    if (xg_is(p, n, 0, "OggS")) return xta_write_ogg(c, p, n, t, o);
    if (xg_is(p, n, 4, "ftyp")) return xta_write_mp4(c, p, n, t, o);
    if (!strcmp(k, "jpeg") && !t) {                                  /* what programs need to show the colours (APP0, APP2, APP14) stays */
        uint64_t at = 0, from, to; int m;
        for (uint64_t was = 0; (m = jp_marker(p, n, &at, &from, &to)) > 0; was = at) {
            if ((m >= 0xE1 && m <= 0xEF && m != 0xE2 && m != 0xEE) || m == 0xFE) continue;
            if (m == 0xDA || m == 0xD9) { wjb_put(&b, p + was, n - was); return xv_buf(c, XV_BYTES, &b, o); }
            wjb_put(&b, p + was, at - was);
        }
        free(b.p); return x_no(c, VU_E_DATA, "the JPEG file is damaged");
    }
    return t ? x_no(c, VU_E_UNSUPPORTED, "tags can be written into mp3, flac, ogg, mp4, wav and png files; MEDIA.SET_EXIF writes into jpeg, png and webp files") : x_no(c, VU_E_UNSUPPORTED, "tags can be taken out of jpeg, png, webp, mp3, flac, ogg, mp4 and wav files");
}

/* ---------------------------------------------------------------- streams and packets */

typedef struct { uint32_t id, type, w, h, ch, bits; double rate, unit, length, fps; const char *codec; char lang[4]; const uint8_t *stts, *ctts, *stsc, *stsz, *stco, *stss; uint64_t nstts, nctts, nstsc, nstsz, nstco, nstss; int wide; const uint8_t *entry, *conf; uint64_t nentry, nconf; double start, lasts; } XtaTrack;      /* start: the second of the track at which it begins to count (edit list, codec delay); lasts: for how long, 0 unknown;  type 1 pictures, 2 sound, 3 something else; unit: ticks in a second; entry: how MP4 describes the packing; conf: what the decoder has to know first */
enum { XTA_TRACKS = 64 };
/* one entry of MP4's list of descriptions: the box with the settings of the decoder. For sound in the way of ES descriptors: what is inside */
static void xta_settings(XtaTrack *r) {
    static const char *const w[] = {"avcC", "hvcC", "av1C", "vpcC", "dOps", "dfLa"}; const uint8_t *e = r->entry; const uint64_t n = r->nentry; uint64_t from = r->type == 1 ? 86 : 36, m = 0;
    if (r->type == 2 && n >= 36) { const uint32_t v = xg_b16(e + 16); from += v == 1 ? 16 : v == 2 ? 36 : 0; }
    if (from >= n) return;
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) { const uint8_t *b = xta_inside(e + from, n - from, w[k], &m); if (b) { r->conf = b; r->nconf = m; return; } }
    const uint8_t *b = xta_inside(e + from, n - from, "esds", &m); if (!b) { uint64_t q = 0; const uint8_t *in = xta_inside(e + from, n - from, "wave", &q); if (in) b = xta_inside(in, q, "esds", &m); }
    if (!b || m < 4) return;
    for (uint64_t at = 4; m - at >= 2;) {
        const uint32_t tag = b[at++]; uint64_t len = 0; for (int k = 0; k < 4 && at < m; k++) { const uint32_t v = b[at++]; len = len << 7 | (v & 127); if (!(v & 128)) break; }
        if (len > m - at) len = m - at;
        if (tag == 3) { if (m - at < 3) return; const uint32_t f = b[at + 2]; at += 3; if (f & 128) at += 2; if (f & 64 && at < m) at += 1 + (uint64_t)b[at]; if (f & 32) at += 2; if (at >= m) return; }
        else if (tag == 4) { if (m - at < 13) return; if (b[at] == 0x69 || b[at] == 0x6B) r->codec = "mp3"; else if (b[at] != 0x40 && (b[at] < 0x66 || b[at] > 0x68) && r->type == 2) r->codec = "other"; at += 13; }
        else if (tag == 5) { r->conf = b + at; r->nconf = len; return; }
        else at += len;
    }
}
static uint32_t xta_mp4_tracks(const uint8_t *p, uint64_t n, XtaTrack *t) {
    uint64_t m = 0, at = 0, k, q, z; const uint8_t *moov = xta_inside(p, n, "moov", &m), *name, *b, *d; uint32_t many = 0; if (!moov) return 0;
    const uint64_t all = m; const uint8_t *mv = xta_inside(moov, all, "mvhd", &k); const double ticks = mv && k >= 24 ? xg_b32(mv + (mv[0] == 1 ? 20 : 12)) : 0;
    while (many < XTA_TRACKS && xta_box(moov, all, &at, &name, &b, &m)) {
        if (memcmp(name, "trak", 4)) continue;
        XtaTrack *r = &t[many]; memset(r, 0, sizeof *r); r->type = 3; r->codec = "other"; r->unit = 1; r->id = many;
        const uint8_t *el = xta_inside(b, m, "edts", &k); if (el) el = xta_inside(el, k, "elst", &k); int64_t begins = 0; double shown = 0;
        if (el && k >= 8) {                                          /* what of the track is shown: the first part that is no gap. Films in several parts are read from there to their end */
            const int wide = el[0] == 1; const uint64_t w = wide ? 20 : 12, parts = xg_b32(el + 4) < (k - 8) / w ? xg_b32(el + 4) : (k - 8) / w; uint64_t e = 0;
            #define XTA_FROM(e) (wide ? (int64_t)xg_b64(el + 16 + w * (e)) : (int64_t)(int32_t)xg_b32(el + 12 + w * (e)))
            while (e < parts && XTA_FROM(e) < 0) e++;
            if (e < parts) { begins = XTA_FROM(e); if (e + 1 == parts && ticks > 0) shown = (wide ? (double)xg_b64(el + 8 + w * e) : (double)xg_b32(el + 8 + w * e)) / ticks; }
            #undef XTA_FROM
        }
        if (!(b = xta_inside(b, m, "mdia", &m))) continue;
        if ((d = xta_inside(b, m, "mdhd", &k)) && k >= 24) {
            const int wide = d[0] == 1; if (wide && k < 36) continue;
            r->unit = xg_b32(d + (wide ? 20 : 12)); r->length = wide ? (double)xg_b64(d + 24) : (double)xg_b32(d + 16); const uint32_t l = xg_b16(d + (wide ? 32 : 20));
            if (!(r->unit > 0)) r->unit = 1;
            r->start = (double)begins / r->unit; r->lasts = shown;
            for (int i = 0; i < 3; i++) r->lang[i] = (char)(96 + (l >> (10 - 5 * i) & 31));
            for (int i = 0; i < 3; i++) if (r->lang[i] < 'a' || r->lang[i] > 'z') r->lang[0] = 0;
        }
        if ((d = xta_inside(b, m, "hdlr", &k)) && k >= 12) r->type = !memcmp(d + 8, "vide", 4) ? 1 : !memcmp(d + 8, "soun", 4) ? 2 : 3;
        if (!(b = xta_inside(b, m, "minf", &m)) || !(b = xta_inside(b, m, "stbl", &m))) continue;
        if ((d = xta_inside(b, m, "stsd", &k)) && k >= 16) {
            const uint8_t *e = d + 8; q = k - 8; if (xg_b32(e) >= 16 && xg_b32(e) < q) q = xg_b32(e); r->entry = e; r->nentry = q; r->codec = xg_box_codec(e + 4);
            if (r->type == 1 && q >= 36) { r->w = xg_b16(e + 32); r->h = xg_b16(e + 34); }
            if (r->type == 2 && q >= 36) { r->ch = xg_b16(e + 24); r->bits = xg_b16(e + 26); r->rate = xg_b32(e + 32) / 65536.0; }
            xta_settings(r);
        }
        for (z = 0; xta_box(b, m, &z, &name, &d, &k);) {             /* the tables; each begins with 4 bytes of flags */
            if (k < 8) continue;
            if (!memcmp(name, "stts", 4)) { r->stts = d + 8; r->nstts = xg_b32(d + 4) < (k - 8) / 8 ? xg_b32(d + 4) : (k - 8) / 8; }
            if (!memcmp(name, "ctts", 4)) { r->ctts = d + 8; r->nctts = xg_b32(d + 4) < (k - 8) / 8 ? xg_b32(d + 4) : (k - 8) / 8; }
            if (!memcmp(name, "stsc", 4)) { r->stsc = d + 8; r->nstsc = xg_b32(d + 4) < (k - 8) / 12 ? xg_b32(d + 4) : (k - 8) / 12; }
            if (!memcmp(name, "stss", 4)) { r->stss = d + 8; r->nstss = xg_b32(d + 4) < (k - 8) / 4 ? xg_b32(d + 4) : (k - 8) / 4; }
            if (!memcmp(name, "stsz", 4) && k >= 12) { r->stsz = d + 4; const uint64_t have = xg_b32(d + 4) ? n : (k - 12) / 4; r->nstsz = xg_b32(d + 8) < have ? xg_b32(d + 8) : have; }
            if (!memcmp(name, "stco", 4) || !memcmp(name, "co64", 4)) { r->wide = name[0] == 'c'; const uint64_t w = r->wide ? 8 : 4; r->stco = d + 8; r->nstco = xg_b32(d + 4) < (k - 8) / w ? xg_b32(d + 4) : (k - 8) / w; }
        }
        if (r->type == 1 && r->length > 0) r->fps = (double)r->nstsz * r->unit / r->length;
        many++;
    }
    return many;
}
typedef struct { double pts, dts, len; uint64_t at, size; int key; } XtaPacket;
typedef struct { XtaPacket *v; uint64_t n, cap, most; double surplus; } XtaPackets;      /* surplus: seconds that the encoder has added at the end */
static int xta_packet(XtaPackets *k, const XtaPacket *q) {           /* 1: enough */
    if (k->n == k->most) return 1;
    if (k->n == k->cap) { const uint64_t cap = k->cap * 2 + 1024; XtaPacket *v = (XtaPacket *)realloc(k->v, (size_t)cap * sizeof *v); if (!v) return 1; k->v = v; k->cap = cap; }
    k->v[k->n++] = *q; return 0;
}
static void xta_mp4_packets(const uint8_t *p, uint64_t n, const XtaTrack *r, XtaPackets *k) {
    (void)p; if (!r->stsz || !r->stco || !r->stsc || !r->nstsc) return;
    uint64_t chunk = 0, in = 0, off = 0, sc = 0, tt = 0, ct = 0, key = 0, time = 0; uint32_t left = r->nstts ? xg_b32(r->stts) : 0, cleft = r->nctts ? xg_b32(r->ctts) : 0; const uint32_t all = xg_b32(r->stsz);
    for (uint64_t s = 0; s < r->nstsz; s++) {
        while (sc + 1 < r->nstsc && chunk + 1 >= xg_b32(r->stsc + 12 * (sc + 1))) sc++;
        if (in && in >= xg_b32(r->stsc + 12 * sc + 4)) { chunk++; in = 0; while (sc + 1 < r->nstsc && chunk + 1 >= xg_b32(r->stsc + 12 * (sc + 1))) sc++; }      /* the next heap of samples */
        if (chunk >= r->nstco) return;
        if (!in) off = r->wide ? xg_b64(r->stco + 8 * chunk) : xg_b32(r->stco + 4 * chunk);
        while (!left && tt + 1 < r->nstts) { tt++; left = xg_b32(r->stts + 8 * tt); }
        while (!cleft && ct + 1 < r->nctts) { ct++; cleft = xg_b32(r->ctts + 8 * ct); }
        while (key < r->nstss && xg_b32(r->stss + 4 * key) < s + 1) key++;
        const uint32_t size = all ? all : xg_b32(r->stsz + 8 + 4 * s), len = r->nstts ? xg_b32(r->stts + 8 * tt + 4) : 0; const int32_t late = r->nctts ? (int32_t)xg_b32(r->ctts + 8 * ct + 4) : 0;
        const XtaPacket q = {(double)((int64_t)time + late) / r->unit, (double)time / r->unit, len / r->unit, off, size, !r->stss || (key < r->nstss && xg_b32(r->stss + 4 * key) == s + 1)};
        if (off > n || xta_packet(k, &q)) return;
        off += size; time += len; in++;
        if (left) left--;
        if (cleft) cleft--;
    }
}
/* WebM, Matroska: the tracks, and if k is given the packets of track want (its number in the file) */
static uint32_t xta_mkv(const uint8_t *p, uint64_t n, XtaTrack *t, uint32_t want, XtaPackets *k) {
    uint32_t many = 0; double unit = 1e6, cluster = 0, last = -1; uint64_t group = 0; memset(t, 0, XTA_TRACKS * sizeof *t);
    for (uint64_t at = 0; at < n;) {                                 /* everything in one row: what holds others is only stepped into */
        const uint64_t id = xg_vint(p, n, &at, 1); uint64_t len = xg_vint(p, n, &at, 0); if (id == UINT64_MAX || at >= n) break;
        if (len > n - at) len = n - at;
        const uint8_t *b = p + at; XtaTrack *r = many ? &t[many - 1] : &t[0];
        switch (id) {
        case 0x18538067: case 0x1549A966: case 0x1654AE6B: case 0xE0: case 0xE1: continue;
        case 0x1F43B675: if (!k) return many; continue;
        case 0xA0: group = k ? k->n + 1 : 0; continue;
        case 0xAE: if (many == XTA_TRACKS) return many; r = &t[many++]; r->type = 3; r->codec = "other"; continue;
        case 0x2AD7B1: unit = xg_ebml_number(b, len, 0); break;
        case 0xD7: r->id = (uint32_t)xg_ebml_number(b, len, 0); break;
        case 0x83: { const double v = xg_ebml_number(b, len, 0); r->type = v == 1 ? 1 : v == 2 ? 2 : 3; break; }
        case 0x86: { static const char *const w[][2] = {{"V_VP8", "vp8"}, {"V_VP9", "vp9"}, {"V_AV1", "av1"}, {"V_MPEG4/ISO/AVC", "h264"}, {"V_MPEGH/ISO/HEVC", "hevc"}, {"V_MJPEG", "mjpeg"}, {"V_UNCOMPRESSED", "raw"}, {"A_OPUS", "opus"}, {"A_VORBIS", "vorbis"}, {"A_AAC", "aac"}, {"A_FLAC", "flac"}, {"A_PCM", "pcm"}, {"A_AC3", "ac3"}, {"A_MPEG/L3", "mp3"}, {"S_TEXT", "text"}}; for (size_t i = 0; i < sizeof w / sizeof *w; i++) if (xg_is(b, len, 0, w[i][0])) r->codec = w[i][1]; break; }
        case 0x22B59C: memcpy(r->lang, b, (size_t)(len < 3 ? len : 3)); break;
        case 0x23E383: { const double ns = xg_ebml_number(b, len, 0); if (ns > 0 && r->type == 1) r->fps = 1e9 / ns; break; }
        case 0x63A2: r->conf = b; r->nconf = len; break;
        case 0x56AA: r->start = xg_ebml_number(b, len, 0) / 1e9; break;      /* what the decoder gives before the sound begins */
        case 0xB0: r->w = (uint32_t)xg_ebml_number(b, len, 0); break;
        case 0xBA: r->h = (uint32_t)xg_ebml_number(b, len, 0); break;
        case 0xB5: r->rate = xg_ebml_number(b, len, 1); break;
        case 0x9F: r->ch = (uint32_t)xg_ebml_number(b, len, 0); break;
        case 0xE7: cluster = xg_ebml_number(b, len, 0); break;
        case 0xFB: if (group && k && k->n >= group) k->v[k->n - 1].key = 0; break;      /* it needs another picture */
        case 0x75A2: if (group && k && k->n >= group && len && len <= 8) { int64_t v = b[0] & 128 ? -1 : 0; for (uint64_t z = 0; z < len; z++) v = (int64_t)((uint64_t)v << 8 | b[z]); k->surplus = v > 0 ? (double)v / 1e9 : 0; } break;
        case 0x9B: if (group && k && k->n >= group) k->v[k->n - 1].len = xg_ebml_number(b, len, 0) * unit / 1e9; break;
        case 0xA3: case 0xA1: {
            uint64_t z = 0; const uint64_t no = xg_vint(b, len, &z, 0); if (!k || no != want || len - z < 3) break;
            const double pts = (cluster + (int16_t)xg_b16(b + z)) * unit / 1e9; if (last >= 0 && k->n && k->v[k->n - 1].len == 0 && pts > last) k->v[k->n - 1].len = pts - last;
            XtaPacket q = {pts, pts, 0, at + z + 3, len - z - 3, id == 0xA1 || b[z + 2] >> 7}; const uint32_t lace = b[z + 2] >> 1 & 3;
            if (lace && q.size) {                                    /* several packets in one block: their sizes come first */
                const uint32_t all = b[z + 3] + 1u; uint64_t size[256], y = z + 4, sum = 0; uint32_t i = 0;
                if (lace == 2) for (; i < all; i++) size[i] = (len - y) / all;
                else for (; i + 1 < all && y < len; i++) {
                    if (lace == 1) { size[i] = 0; while (y < len) { size[i] += b[y]; if (b[y++] != 255) break; } }
                    else { const uint64_t was = y, v = xg_vint(b, len, &y, 0); if (v == UINT64_MAX && y >= len) break; const int64_t half = ((int64_t)1 << (7 * (y - was) - 1)) - 1; size[i] = i ? (uint64_t)((int64_t)size[i - 1] + (int64_t)(v == UINT64_MAX ? (uint64_t)half * 2 + 1 : v) - half) : v; }
                    if (size[i] > len) break;
                    sum += size[i];
                }
                if (lace != 2) { if (i + 1 != all || y > len || sum > len - y) break; size[i++] = len - y - sum; }
                for (uint32_t j = 0; j < i; j++) { q.at = at + y; q.size = size[j]; y += size[j]; if (xta_packet(k, &q)) return many; }
            } else if (xta_packet(k, &q)) return many;
            last = pts; break;
        }
        default: break;
        }
        at += len;
    }
    return many;
}

/* ---------------------------------------------------------------- the functions */

enum { XTA_EXIF, XTA_GPS, XTA_ORIENT, XTA_TAGS, XTA_SET, XTA_STRIP, XTA_COVER, XTA_SMALL, XTA_STREAMS, XTA_PACKETS, XTA_KEYS, XTA_SET_EXIF };
static int xta_ask(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    WJBuf b = {0}; XEA_NULL(o)
    if (how != XTA_ORIENT && a->t != XV_BYTES) return x_no(c, VU_E_DATA, "a file was expected");
    const uint8_t *p = a->v.p, *e; uint64_t m = 0; const uint64_t N = a->n; int64_t i = 0; uint32_t ty = 0, k = 0; *o = xv_null();
    switch (how) {
    case XTA_EXIF: case XTA_GPS: case XTA_SMALL: {
        if (!(e = xta_exif(p, N, &m))) return 0;
        const int big = e[0] == 'M'; const uint64_t dir = xfo_32(e + 4, big), photo = xfo_first(e, m, big, dir, 0x8769, 0), place = xfo_first(e, m, big, dir, 0x8825, 0);
        if (how == XTA_SMALL) {                                      /* the second directory has a small JPEG */
            if (dir > m || m - dir < 2) return 0;
            const uint64_t next = dir + 2 + 12 * (uint64_t)xfo_16(e + dir, big); if (next > m || m - next < 4) return 0;
            const uint64_t two = xfo_32(e + next, big), at = two ? xfo_first(e, m, big, two, 513, 0) : 0, len = two ? xfo_first(e, m, big, two, 514, 0) : 0;
            return !at || !len || at > m || len > m - at ? 0 : xv_copy(c, XV_BYTES, e + at, len, o);
        }
        if (how == XTA_GPS) {
            if (!place) return 0;
            const double lat = xta_angle(e, m, big, place, 1, 'S'), lon = xta_angle(e, m, big, place, 3, 'W'); if (isnan(lat) || isnan(lon)) return 0;
            vu_s(&b, "{"); xta_num(&b, "latitude", lat); xta_num(&b, "longitude", lon);
            const uint8_t *q = xfo_tag(e, m, big, place, 6, &ty, &k); if (q && ty == 5) { double h = xta_value(q, ty, 0, big); const uint8_t *w = xfo_tag(e, m, big, place, 5, &ty, &k); if (w && w[0] == 1) h = -h; if (isfinite(h)) xta_num(&b, "altitude", h); }
            vu_s(&b, "}"); return xv_buf(c, XV_JSON, &b, o);
        }
        vu_s(&b, "{"); xta_say_dir(e, m, big, dir, xta_main, &b); if (photo) xta_say_dir(e, m, big, photo, xta_main, &b);
        if (place) xta_say_dir(e, m, big, place, xta_place, &b);
        vu_s(&b, "}"); return xv_buf(c, XV_JSON, &b, o);
    }
    case XTA_ORIENT: {
        XGim g = {0}, r = {0}; if (xea_whole(c, a, n, 1, 0, 1, 8, &i)) return -1;
        if (!i) { i = 1; if (a->t == XV_BYTES && !xg_is(p, N, 4, "ftyp") && (e = xta_exif(p, N, &m))) { const int big = e[0] == 'M'; const uint32_t v = xfo_first(e, m, big, xfo_32(e + 4, big), 274, 1); if (v >= 1 && v <= 8) i = v; } }
        if (xg_picture(c, a, &g)) return -1;
        const int turned = i > 4; if (xg_new(c, &g, turned ? g.h : g.w, turned ? g.w : g.h, g.ch, g.frames, &r)) return -1;
        r.film = g.film;
        for (uint32_t f = 0; f < g.frames; f++) for (int64_t y = 0; y < r.h; y++) for (int64_t x = 0; x < r.w; x++) {
            const int64_t W = g.w, H = g.h; int64_t sy = turned ? x : y, sx = turned ? y : x;
            if (i == 2 || i == 3 || i == 7 || i == 8) sx = W - 1 - sx;
            if (i == 3 || i == 4 || i == 6 || i == 7) sy = H - 1 - sy;
            memcpy(xi_at(&r, f, y, x), xi_at(&g, f, sy, sx), g.ch * 8);
        }
        return xg_give(c, &r, o);
    }
    case XTA_TAGS: case XTA_COVER: {
        XtaTags *t = xta_read(c, p, N); if (!t) return -1;
        if (how == XTA_TAGS && !t->n) { const int rc = xad_tags(c, p, N, o); if (rc != -3) { xta_free(t); return rc ? -1 : 0; } }
        if (how == XTA_COVER) { const int rc = t->cover ? xv_copy(c, XV_BYTES, t->cover, t->ncover, o) : 0; xta_free(t); return rc; }
        vu_s(&b, "{"); for (uint32_t q = 0; q < t->n; q++) { if (q) vu_s(&b, ","); xta_quote(&b, (const uint8_t *)t->t[q].name, strlen(t->t[q].name)); vu_s(&b, ":"); xta_quote(&b, t->t[q].v.p, t->t[q].v.n); }
        vu_s(&b, "}"); xta_free(t); return xv_buf(c, XV_JSON, &b, o);
    }
    case XTA_SET: {                                                  /* {"title": "..", "album": null}: null takes one out, the others stay */
        WJDoc d; int64_t x; uint64_t *keys = NULL, *vals = NULL; if (xj_open(c, &a[1], &d, &x)) return -1;
        if (d.node[x].t != WJ_OBJ) { wj_free(&d); return x_no(c, VU_E_DATA, "tags are an object: {\"title\": \"..\"}"); }
        XtaTags *t = xta_read(c, p, N); if (!t) { wj_free(&d); return -1; }
        const uint32_t many = wj_items(&d, (uint64_t)x, &keys, &vals); int rc = 0;
        for (uint32_t q = 0; q < many && !rc; q++) {
            const WJNode *key = &d.node[keys[q]], *val = &d.node[vals[q]]; const char *name = (const char *)d.text + key->v.s.a; const uint64_t nn = key->v.s.b; if (!nn || nn > 63 || memchr(name, 0, (size_t)nn)) { rc = x_no(c, VU_E_DATA, "a tag has a name of 1 to 63 bytes"); break; }
            XtaTag *was = xta_named(t, name, nn); if (was) { free(was->v.p); *was = t->t[--t->n]; memset(&t->t[t->n], 0, sizeof t->t[0]); }
            if (val->t == WJ_NULL) continue;
            if (val->t == WJ_STR) xta_add(t, name, nn, d.text + val->v.s.a, val->v.s.b);
            else { WJBuf w = {0}; if (wj_dump(&d, vals[q], 0, &w)) rc = x_no(c, VU_E_DATA, "this tag cannot be written"); else xta_add(t, name, nn, w.p, w.n); free(w.p); }
        }
        free(keys); free(vals); wj_free(&d); if (!rc) rc = xta_write(c, p, N, t, o);
        xta_free(t); return rc;
    }
    case XTA_STRIP: return xta_write(c, p, N, NULL, o);
    case XTA_SET_EXIF: return xta_set_exif(c, p, N, &a[1], o);
    default: break;
    }
    XtaTrack *t = (XtaTrack *)xm_get(c->mem, XTA_TRACKS * sizeof *t); if (!t) return x_big(c);
    const int mkv = N > 4 && xg_b32(p) == 0x1A45DFA3, mp4 = xg_is(p, N, 4, "ftyp"); uint32_t many = mkv ? xta_mkv(p, N, t, 0, NULL) : mp4 ? xta_mp4_tracks(p, N, t) : 0;
    if (how == XTA_STREAMS) {
        if (!many) {                                                 /* other files have one stream, or a film and its sound */
            XgInfo f; if (xg_info(p, N, &f)) return x_no(c, VU_E_DATA, "this is no picture, film or sound that is known here");
            memset(t, 0, 2 * sizeof *t); t[0].type = f.kind == XG_SOUND ? 2 : 1; t[0].codec = f.codec; t[0].w = f.w; t[0].h = f.h; t[0].fps = f.fps; t[0].unit = 1; t[0].length = f.seconds; many = 1; if (f.kind == XG_SOUND) { t[0].ch = f.channels; t[0].rate = f.rate; t[0].bits = f.bits; }
            if (f.kind == XG_VIDEO && f.sound) { t[1].type = 2; t[1].codec = f.sound; t[1].ch = f.channels; t[1].rate = f.rate; t[1].unit = 1; t[1].length = f.seconds; many = 2; }
        }
        vu_s(&b, "[");
        for (uint32_t q = 0; q < many; q++) {
            const XtaTrack *r = &t[q]; vu_s(&b, q ? ",{" : "{"); xta_num(&b, "stream", q); xta_str(&b, "type", r->type == 1 ? "video" : r->type == 2 ? "audio" : "data"); xta_str(&b, "codec", r->codec);
            if (r->w) { xta_num(&b, "width", r->w); xta_num(&b, "height", r->h); }
            if (r->fps > 0) xta_num(&b, "fps", r->fps);
            if (r->ch) xta_num(&b, "channels", r->ch);
            if (r->rate > 0) xta_num(&b, "sample_rate", r->rate);
            if (r->unit > 0 && r->length > 0) xta_num(&b, "seconds", r->length / r->unit);
            if (r->nstsz) xta_num(&b, "packets", (double)r->nstsz);
            if (r->lang[0] && strcmp(r->lang, "und")) xta_str(&b, "language", r->lang);
            vu_s(&b, "}");
        }
        vu_s(&b, "]"); return xv_buf(c, XV_JSON, &b, o);
    }
    int64_t most = how == XTA_KEYS ? 1 << 26 : 100000; if (!many) return x_no(c, VU_E_UNSUPPORTED, "packets can be listed for mp4, mov, webm and matroska files");
    uint32_t first = 0; while (first < many && t[first].type != 1) first++;
    if (first == many) first = 0;
    if (xea_whole(c, a, n, 1, first, 0, many - 1, &i) || (how == XTA_PACKETS && xea_whole(c, a, n, 2, most, 1, 10000000, &most))) return -1;
    XtaPackets q = {0}; q.most = (uint64_t)most;
    if (mkv) { const uint32_t want = t[i].id; XtaTrack *spare = (XtaTrack *)xm_get(c->mem, XTA_TRACKS * sizeof *t); if (!spare) return x_big(c); (void)xta_mkv(p, N, spare, want, &q); } else xta_mp4_packets(p, N, &t[i], &q);
    vu_s(&b, "["); uint64_t said = 0;
    for (uint64_t z = 0; z < q.n; z++) {
        const XtaPacket *r = &q.v[z];
        if (how == XTA_KEYS) { if (r->key) { if (said++) vu_s(&b, ","); xta_float(&b, r->pts); } continue; }
        vu_s(&b, z ? ",{" : "{"); xta_num(&b, "pts", r->pts); xta_num(&b, "dts", r->dts); xta_num(&b, "seconds", r->len); xta_num(&b, "offset", (double)r->at); xta_num(&b, "size", (double)r->size); vu_s(&b, r->key ? ",\"key\":true}" : ",\"key\":false}");
    }
    vu_s(&b, "]"); free(q.v); return xv_buf(c, XV_JSON, &b, o);
}

#define X_TAG_FNS \
    {"media_exif", 1, 1, 1, XTA_EXIF, xta_ask}, {"media_gps", 1, 1, 1, XTA_GPS, xta_ask}, {"media_thumbnail", 1, 1, 1, XTA_SMALL, xta_ask}, {"image_orient", 1, 2, 1, XTA_ORIENT, xta_ask}, {"media_tags", 1, 1, 1, XTA_TAGS, xta_ask}, {"media_set_tags", 2, 2, 0, XTA_SET, xta_ask}, {"media_strip", 1, 1, 1, XTA_STRIP, xta_ask}, {"media_set_exif", 2, 2, 0, XTA_SET_EXIF, xta_ask}, \
    {"media_cover", 1, 1, 1, XTA_COVER, xta_ask}, {"media_streams", 1, 1, 1, XTA_STREAMS, xta_ask}, {"media_packets", 1, 3, 1, XTA_PACKETS, xta_ask}, {"media_keyframes", 1, 2, 1, XTA_KEYS, xta_ask},
#endif
