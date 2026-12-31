/* images.c: what can be done with a picture, and which formats there are. Part of ../media.c */

/* with: the values. n number, t text, b yes or no, c JSON; ?: may be missing. raw: pictures and samples keep their bytes */
typedef struct { const char *name, *with; int raw; } MdaJob;
static const MdaJob mdi_jobs[] = {
    {"crop", "left:n top:n width:n height:n", 0}, {"resize", "width:n? height:n? method:t?", 0}, {"turn", "degrees:n whole:b?", 0}, {"flip", "way:t", 0}, {"upright", "", 0}, {"grey", "", 0}, {"invert", "", 0}, {"light", "by:n", 0},
    {"contrast", "by:n", 0}, {"colours", "by:n", 0}, {"sharpen", "by:n?", 0}, {"blur", "by:n", 0}, {"line", "x1:n y1:n x2:n y2:n colour:c? thick:n?", 0}, {"box", "x:n y:n width:n height:n colour:c? thick:n?", 0},
    {"ellipse", "x:n y:n across:n down:n colour:c? thick:n?", 0}, {"letters", "x:n y:n text:t colour:c? size:n?", 0}, {NULL, NULL, 0}};
static const MdaJob mda_jobs[] = {{"tags", "set:c", 1}, {"strip", "", 1}, {NULL, NULL, 0}};      /* of all kinds */

/* A browser decodes these with what it or the computer has; Vcol only hands the bytes over */
static const char *mda_type(const char *format) {
    static const struct { const char *format, *type; } t[] = {{"png", "image/png"}, {"apng", "image/apng"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"bmp", "image/bmp"}, {"webp", "image/webp"}, {"avif", "image/avif"}, {"ico", "image/vnd.microsoft.icon"},
        {"wav", "audio/wav"}, {"flac", "audio/flac"}, {"mp3", "audio/mpeg"}, {"ogg", "audio/ogg"}, {"m4a", "audio/mp4"}, {"aac", "audio/aac"}, {"mp4", "video/mp4"}, {"mov", "video/quicktime"}, {"webm", "video/webm"}};
    for (size_t k = 0; k < sizeof t / sizeof *t; k++) if (!strcmp(t[k].format, format)) return t[k].type;
    return NULL;
}
/* 1: neither a browser nor Vcol is likely to show it, so a program of the user is worth asking for (../viewers.c) */
static int mda_foreign(const uint8_t *p, uint64_t n, const XgInfo *f) {
    static const char *const own[] = {"aiff", "au", "caf", "w64", "voc"};
    if (f->kind == XG_IMAGE) return !strcmp(f->format, "heic");
    if (f->kind == XG_VIDEO) return f->codec && !strcmp(f->codec, "hevc") ? 1 : !mda_type(f->format) && !mdf_can(p, n, f);
    if (mda_type(f->format)) return 0;
    for (size_t k = 0; k < sizeof own / sizeof *own; k++) if (!strcmp(own[k], f->format)) return 0;
    return 1;
}
/* pages of a TIFF file that are as large as its first one, which are the pictures of a film */
static uint32_t mdi_pages(const uint8_t *p, uint64_t n) {
    const int big = p[0] == 'M'; XfoTiff t, u; uint64_t at = xfo_32(p + 4, big); uint32_t many = 0; if (xfo_tiff_head(p, n, big, at, &t)) return 0;
    for (uint32_t k = 0; at && k < 65536 && !xfo_tiff_head(p, n, big, at, &u); k++) {
        many += u.w == t.w && u.h == t.h && u.ch == t.ch && u.bits == t.bits && u.sf == t.sf;
        const uint64_t next = at + 2 + 12 * (uint64_t)xfo_16(p + at, big); if (next > n || n - next < 4) break;
        at = xfo_32(p + next, big);
    }
    return many;
}
/* what a file is: 0 and f, or -1 */
static int mda_look(const uint8_t *p, uint64_t n, XgInfo *f) {
    if (!mdi_know(p, n, f) || !mds_know(p, n, f) || !mdf_know(p, n, f)) return 0;
    if (xg_info(p, n, f) || !f->format || !f->kind) return -1;
    if (f->kind == XG_IMAGE && !strcmp(f->format, "tiff")) { const uint32_t k = mdi_pages(p, n); if (k > 1) { f->kind = XG_VIDEO; f->frames = k; f->fps = 1; f->seconds = k; } }
    return 0;
}
/* the name of a format by the ending of a file. film: more than one picture. NULL: not written here */
static const char *mda_writer(const char *end, int kind, int film) {
    static const struct { const char *ends, *as; int kind; } w[] = {{"jpg jpeg jpe jfif", "jpeg", 0}, {"bmp dib", "bmp", 0}, {"ppm pgm pnm", "ppm", 0}, {"pam", "pam", 0}, {"ff", "farbfeld", 0}, {"qoi", "qoi", 0}, {"tga", "tga", 0}, {"apng", "apng", 2}, {"gif", "gif", 2}, {"webp", "webp", 2}, {"tif tiff", "tiff", 2},
        {"avi", "avi", 3}, {"mov qt", "mov", 3}, {"y4m", "y4m", 3}, {"wav", "wav", 1}, {"flac", "flac", 1}, {"mp3", "mp3", 1}, {"aiff aif", "aiff", 1}, {"au snd", "au", 1}, {"caf", "caf", 1}};
    if (kind != XG_SOUND && lkn_in("png", end)) return film ? "apng" : "png";
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (lkn_in(w[k].ends, end)) return (w[k].kind == 1) != (kind == XG_SOUND) || (film && !w[k].kind) || (!film && w[k].kind == 3) ? NULL : !film && !strcmp(w[k].as, "apng") ? "png" : w[k].as;
    return NULL;
}
