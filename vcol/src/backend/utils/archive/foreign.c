/* foreign.c: archives of other programs (.zip, .tar, .tar.gz, .tar.zst) as the source of one of ours. Part of archive.c.
 *
 * The file may come from anybody. It is unpacked into a new folder of our own beside the new archive, which is packed like any other folder then, and goes again. Nothing is written outside of that folder: names
 * that lead out are left out and told, no link is there before all files are written, and none that leads out ever is. Every size and offset is checked, and what is damaged is told and left out.
 * Written from the formats: APPNOTE.TXT of PKWARE for ZIP, POSIX.1-2001 (pax) and the manual of GNU tar */
#define VAF_FILES 5000000u
#define VAF_FREE (1ull << 30)                                         /* so much of the disk stays free */
enum { VAF_NONE, VAF_ZIP, VAF_TAR };
typedef struct { char *path, *to; int hard; int64_t time; } VafLink;
typedef struct { char *path; uint32_t mode; int64_t time; } VafDir;
typedef struct {
    const char *src; char *dir; VacReport *r; const VacPack *o; uint64_t done, most, files; char *err; size_t errlen;
    VafLink *link; uint64_t nlink, clink; VafDir *d; uint64_t nd, cd;
} Vaf;

/* what is it? From its bytes alone. A tar has a magic number in its first block, behind gzip and zstd too */
static int vaf_tarred(const uint8_t *b) {
    uint64_t sum = 0, said = 0; int any = 0;
    for (int k = 0; k < 512; k++) sum += k >= 148 && k < 156 ? ' ' : b[k];
    for (int k = 148; k < 156; k++) { if (b[k] >= '0' && b[k] <= '7') { said = said * 8 + b[k] - '0'; any = 1; } else if (any) break; }
    return any && said == sum && b[0];
}
static int vaf_read(CvIn *s, void *out, uint64_t n) {                 /* 1: all of it, 0: it ends */
    uint8_t *o = (uint8_t *)out;
    while (n) {
        if (s->at >= s->n && !cv_fill(s)) return 0;
        const uint64_t k = s->n - s->at < n ? s->n - s->at : n;
        if (o) { memcpy(o, s->p + s->at, (size_t)k); o += k; }
        s->at += k; s->total += k; n -= k;
    }
    return 1;
}
static int vaf_kind(const char *path) {
    uint8_t b[512]; char e[300]; CvIn in; int is = VAF_NONE; FILE *f = v9_fopen(path, "rb"); if (!f) return VAF_NONE;
    const size_t n = fread(b, 1, sizeof b, f); fclose(f);
    if (n >= 22 && (!memcmp(b, "PK\3\4", 4) || !memcmp(b, "PK\5\6", 4))) return VAF_ZIP;
    if (cv_open(&in, path, e, sizeof e)) return VAF_NONE;
    if (vaf_read(&in, b, 512) && vaf_tarred(b)) is = VAF_TAR;
    cv_close(&in); return is;
}

/* ---- the folder in which it is unpacked */
static char *vaf_name(Vaf *v, const char *raw, uint64_t n, int *root) {      /* a name as it is written there -> below the folder. NULL: told. *root: the folder itself */
    char *s = (char *)edit_xmalloc((size_t)n + 1), *o = (char *)edit_xmalloc((size_t)n + 1); uint64_t m = 0; int bad = !n || n > 4000 || memchr(raw, 0, (size_t)n) != NULL; *root = 0;
    memcpy(s, raw, (size_t)n); s[n] = 0;
    if (!bad && *s == '/') { vac_note(v->r, s, VU_E_PERM, "a name that begins at the root of a disk was left out"); free(s); free(o); return NULL; }
    for (const char *p = s; !bad && *p;) {
        const size_t k = strcspn(p, "/");
        if (k == 1 && *p == '.') {} else if (k) { if (!vax_name_ok(p, k) || !vax_name_here(p, k)) bad = 1; else { if (m) o[m++] = '/'; memcpy(o + m, p, k); m += k; } }
        p += k; while (*p == '/') p++;
    }
    o[m] = 0; if (!bad && !m) *root = 1;
    if (bad) { if (!vk()->utf8((const uint8_t *)s, strlen(s))) for (char *p = s; *p; p++) if ((uint8_t)*p >= 0x80) *p = '?'; vac_note(v->r, s, VU_E_PERM, "a name that leads out of its folder, or cannot be kept, was left out"); }
    free(s); if (bad || !m) { free(o); return NULL; }
    return o;
}
/* the folders above a file. Everything in this folder was made here, and there are no links in it yet: so nothing leads out of it. 0, or it was told */
static int vaf_dirs(Vaf *v, const char *rel, int self) {
    char *p = vac_join(v->dir, rel); int bad = 0; V9Stat st;
    for (char *c = p + strlen(v->dir) + 1; !bad; c++) {
        c = strchr(c, '/'); if (!c && !self) break;
        if (c) *c = 0;
        if (v9_mkdir_own(p) && (errno != EEXIST || vak_lstat(p, &st) || !V9_ISDIR(st.st_mode))) bad = 1;
        if (!c) break;
        *c = '/';
    }
    if (bad) vac_note(v->r, rel, VU_E_EXISTS, "a file has the name of a folder above it");
    free(p); return bad;
}
static int vaf_file(Vaf *v, const char *rel, FILE **f, char **path) {      /* 0; 1: it was told; < 0 */
    char *const err = v->err; const size_t errlen = v->errlen; V9Stat st; *f = NULL; *path = NULL;
    if (++v->files > VAF_FILES) return vu_fail(err, errlen, VU_E_LIMIT, "%s: more than %u files", v->src, VAF_FILES);
    if (vaf_dirs(v, rel, 0)) return 1;
    char *p = vac_join(v->dir, rel); int fd;
    if (!vak_lstat(p, &st)) { if (!V9_ISREG(st.st_mode)) { vac_note(v->r, rel, VU_E_EXISTS, "a file and a folder have this name"); free(p); return 1; } (void)v9_unlink(p); }      /* written twice: the last one counts, as everywhere */
    if ((fd = v9_open(p, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600)) < 0) { const int e = errno; if (e == ENOSPC) { free(p); return vu_fail(err, errlen, VU_E_FULL, "the disk is full"); } vac_note(v->r, rel, sys_classify(e), "it cannot be written: %s", strerror(e)); free(p); return 1; }
    if (!(*f = fdopen(fd, "wb"))) { v9_close_fd(fd); free(p); return vu_fail(err, errlen, VU_E_FULL, "out of memory"); }
    *path = p; return 0;
}
static int vaf_put(Vaf *v, FILE *f, const uint8_t *p, uint64_t n) {
    if (n > v->most - v->done) return vu_fail(v->err, v->errlen, VU_E_LIMIT, "%s: it unpacks to more than %llu MB, which is the limit, or all the room on the disk", v->src, VU_U(v->most >> 20));
    if (n && fwrite(p, 1, (size_t)n, f) != n) return vu_fail(v->err, v->errlen, VU_E_FULL, "it cannot be unpacked: is the disk full?");
    v->done += n; return v->o && v->o->go && v->o->go(v->o->who, v->done, 0) ? vu_fail(v->err, v->errlen, VU_E_OTHER, "stopped") : VU_OK;
}
static int vaf_shut(Vaf *v, FILE *f, char *path, uint32_t mode, int64_t time, int rc) {      /* rc: 0; 1: damaged, it goes again; < 0 */
    if (fclose(f) && !rc) rc = vu_fail(v->err, v->errlen, VU_E_FULL, "it cannot be unpacked: is the disk full?");
    if (rc) (void)v9_unlink(path); else { (void)chmod(path, (mode & 0777) | 0600); vat_times(path, time, 0); }
    free(path); return rc < 0 ? rc : VU_OK;
}
static void vaf_dir(Vaf *v, const char *rel, uint32_t mode, int64_t time) { if (!vaf_dirs(v, rel, 1)) VAC_PUSH(v->d, v->nd, v->cd, ((VafDir){vac_join(v->dir, rel), mode, time})); }
static void vaf_link(Vaf *v, const char *rel, const char *to, int hard, int64_t time) { VAC_PUSH(v->link, v->nlink, v->clink, ((VafLink){vac_dup(rel), vac_dup(to), hard, time})); }
static int vaf_stays(const char *rel, const char *to) {               /* does this symbolic link stay in the folder? */
    int64_t deep = 0; if (!*to || *to == '/' || strchr(to, '\\') || strchr(to, ':')) return 0;
    for (const char *p = rel; (p = strchr(p, '/')); p++) deep++;
    for (const char *p = to; *p;) { const size_t k = strcspn(p, "/"); if (k == 2 && p[0] == '.' && p[1] == '.') { if (--deep < 0) return 0; } else if (k && !(k == 1 && *p == '.')) deep++; p += k; while (*p == '/') p++; }
    return 1;
}
static int vaf_finish(Vaf *v) {                                       /* hard links first: their files are here, and no other link is yet */
    int rc = VU_OK;
    for (int hard = 1; hard >= 0; hard--) for (uint64_t k = 0; k < v->nlink && !rc; k++) {
        const VafLink *l = &v->link[k]; if (l->hard != hard) continue;
        if (vaf_dirs(v, l->path, 0)) continue;
        char *p = vac_join(v->dir, l->path); V9Stat st; const int there = !vak_lstat(p, &st); int bad = there && V9_ISDIR(st.st_mode);
        if (hard) {
            int root; char *to = vaf_name(v, l->to, strlen(l->to), &root), *from = to ? vac_join(v->dir, to) : NULL;
            if (from && strcmp(from, p) && !bad) {
                if (vak_lstat(from, &st) || !V9_ISREG(st.st_mode)) vac_note(v->r, l->path, VU_E_NOTFOUND, "the file that it is another name of is not there");
                else {
                    if (there) (void)v9_unlink(p);
#ifndef _WIN32
                    if (link(from, p))
#endif
                    { char e[300]; if ((uint64_t)st.st_size > v->most - v->done) rc = vu_fail(v->err, v->errlen, VU_E_LIMIT, "%s: it unpacks to more than %llu MB", v->src, VU_U(v->most >> 20)); else if (vu_copy(from, p, VU_CREATE, e, sizeof e)) vac_note(v->r, l->path, VU_E_IO, "%s", e); else v->done += (uint64_t)st.st_size; }
                }
            }
            free(to); free(from);
        } else if (!vaf_stays(l->path, l->to)) vac_note(v->r, l->path, VU_E_PERM, "a link that leads out of the archive was left out");
        else if (!bad) {
            if (there) (void)v9_unlink(p);
#ifdef _WIN32
            vac_note(v->r, l->path, VU_E_UNSUPPORTED, "a symbolic link was left out");
#else
            if (symlink(l->to, p)) vac_note(v->r, l->path, sys_classify(errno), "the link cannot be made: %s", strerror(errno)); else vat_times(p, l->time, 1);
#endif
        }
        if (bad) vac_note(v->r, l->path, VU_E_EXISTS, "a folder has this name");
        free(p);
    }
    for (uint64_t k = v->nd; k-- && !rc;) { (void)chmod(v->d[k].path, (v->d[k].mode & 0777) | 0700); vat_times(v->d[k].path, v->d[k].time, 0); }      /* what is in them first: writing changes their time */
    return rc;
}
static void vaf_sweep(const char *dir, int deep) {                    /* the folder that was made here goes, with all in it. No link is followed */
    char **name = NULL; const int64_t n = sys_names(dir, &name);
    for (int64_t k = 0; k < n; k++) {
        char *p = vac_join(dir, name[k]); V9Stat st;
        if (!sys_is_link(p) && !vak_lstat(p, &st) && V9_ISDIR(st.st_mode)) { if (deep) vaf_sweep(p, deep - 1); } else (void)v9_unlink(p);
        free(p); free(name[k]);
    }
    if (n >= 0) free(name);
    (void)cv_rmdir(dir);
}

/* ---- ZIP: the list at its end counts, and the head of each file has to fit to it */
static uint64_t vaf_le(const uint8_t *p, int w) { uint64_t v = 0; for (int k = w - 1; k >= 0; k--) v = v << 8 | p[k]; return v; }
static int64_t vaf_dos(uint32_t t) {                                  /* a local time of two seconds each */
    struct tm m; memset(&m, 0, sizeof m); m.tm_year = (int)(t >> 25) + 80; m.tm_mon = (int)(t >> 21 & 15) - 1; m.tm_mday = (int)(t >> 16 & 31); m.tm_hour = (int)(t >> 11 & 31); m.tm_min = (int)(t >> 5 & 63); m.tm_sec = (int)(t & 31) * 2; m.tm_isdst = -1;
    const time_t s = mktime(&m); return s < 0 ? 0 : (int64_t)s * 1000000000;
}
static int vaf_inflate(Vaf *v, FILE *f, int how, const uint8_t *p, uint64_t n, uint64_t size, uint32_t crc) {      /* 0; 1: damaged; < 0 */
    uint8_t *o = (uint8_t *)edit_xmalloc(1 << 18); uint64_t got = 0; uLong c = crc32(0, NULL, 0); int rc = VU_OK, ok = 1;
    if (how == 0) for (uint64_t at = 0; at < n && !rc; at += 1 << 20) { const uint64_t k = n - at < 1 << 20 ? n - at : 1 << 20; c = crc32(c, p + at, (uInt)k); rc = vaf_put(v, f, p + at, k); got += k; }
    else if (how == 8) {
        z_stream s; memset(&s, 0, sizeof s); int z = inflateInit2(&s, -MAX_WBITS) == Z_OK ? Z_OK : Z_MEM_ERROR; uint64_t at = 0;
        while (z == Z_OK && !rc) {
            if (!s.avail_in && at < n) { const uint64_t k = n - at < 1u << 30 ? n - at : 1u << 30; s.next_in = (Bytef *)(uintptr_t)(p + at); s.avail_in = (uInt)k; at += k; }
            s.next_out = o; s.avail_out = 1 << 18; z = inflate(&s, Z_NO_FLUSH); const uint64_t k = (1 << 18) - s.avail_out;
            if (got + k > size) { ok = 0; break; }                    /* more than it said: no bomb goes on */
            c = crc32(c, o, (uInt)k); got += k; rc = vaf_put(v, f, o, k);
            if (z == Z_OK && !k && !s.avail_in && at >= n) break;
        }
        ok &= z == Z_STREAM_END; inflateEnd(&s);
    } else {                                                          /* 93: zstd */
        ZSTD_DStream *s = ZSTD_createDStream(); ZSTD_inBuffer i = {p, (size_t)n, 0}; size_t z = 1; if (s) ZSTD_initDStream(s);
        while (s && z && !rc) {
            ZSTD_outBuffer b = {o, 1 << 18, 0}; const size_t was = i.pos; z = ZSTD_decompressStream(s, &b, &i); if (ZSTD_isError(z) || got + b.pos > size || (z && !b.pos && i.pos == was)) { ok = 0; break; }
            c = crc32(c, o, (uInt)b.pos); got += b.pos; rc = vaf_put(v, f, o, b.pos);
        }
        ok &= s != NULL && !z; ZSTD_freeDStream(s);
    }
    free(o); return rc ? rc : ok && got == size && (uint32_t)c == crc ? 0 : 1;
}
static int vaf_cp437(const uint8_t *p, uint64_t n, WJBuf *o) {          /* names of old programs: the characters of the first PCs */
    static const uint16_t up[128] = {0xC7,0xFC,0xE9,0xE2,0xE4,0xE0,0xE5,0xE7,0xEA,0xEB,0xE8,0xEF,0xEE,0xEC,0xC4,0xC5,0xC9,0xE6,0xC6,0xF4,0xF6,0xF2,0xFB,0xF9,0xFF,0xD6,0xDC,0xA2,0xA3,0xA5,0x20A7,0x192,0xE1,0xED,0xF3,0xFA,0xF1,0xD1,0xAA,0xBA,0xBF,0x2310,0xAC,0xBD,0xBC,0xA1,0xAB,0xBB,0x2591,0x2592,0x2593,0x2502,0x2524,0x2561,0x2562,0x2556,0x2555,0x2563,0x2551,0x2557,0x255D,0x255C,0x255B,0x2510,0x2514,0x2534,0x252C,0x251C,0x2500,0x253C,0x255E,0x255F,0x255A,0x2554,0x2569,0x2566,0x2560,0x2550,0x256C,0x2567,0x2568,0x2564,0x2565,0x2559,0x2558,0x2552,0x2553,0x256B,0x256A,0x2518,0x250C,0x2588,0x2584,0x258C,0x2590,0x2580,0x3B1,0xDF,0x393,0x3C0,0x3A3,0x3C3,0xB5,0x3C4,0x3A6,0x398,0x3A9,0x3B4,0x221E,0x3C6,0x3B5,0x2229,0x2261,0xB1,0x2265,0x2264,0x2320,0x2321,0xF7,0x2248,0xB0,0x2219,0xB7,0x221A,0x207F,0xB2,0x25A0,0xA0};
    for (uint64_t k = 0; k < n; k++) { const uint32_t c = p[k] < 128 ? p[k] : up[p[k] - 128]; char u[3]; int m = 0; if (c < 0x80) u[m++] = (char)c; else if (c < 0x800) { u[m++] = (char)(0xC0 | c >> 6); u[m++] = (char)(0x80 | (c & 63)); } else { u[m++] = (char)(0xE0 | c >> 12); u[m++] = (char)(0x80 | (c >> 6 & 63)); u[m++] = (char)(0x80 | (c & 63)); } wjb_put(o, u, (uint64_t)m); }
    return 0;
}
static int vaf_zip(Vaf *v) {
    char *const err = v->err; const size_t errlen = v->errlen; conv_Map m; memset(&m, 0, sizeof m); if (map(v->src, &m, err, errlen)) return VU_E_IO;
    const uint8_t *p = m.p; const uint64_t n = m.n; uint64_t end = UINT64_MAX, count = 0, at = 0, size = 0, stop; int rc = VU_OK;
    for (uint64_t k = n - 22, back = 0; n >= 22 && back <= 65535; k--, back++) { if (!memcmp(p + k, "PK\5\6", 4) && k + 22 + vaf_le(p + k + 20, 2) <= n) { end = k; break; } if (!k) break; }
#define VAF_NO(what) { rc = vu_fail(err, errlen, VU_E_DATA, "%s: %s", v->src, what); goto out; }
    if (end == UINT64_MAX) VAF_NO("the ZIP file is cut off: its list of files is missing")
    count = vaf_le(p + end + 10, 2); size = vaf_le(p + end + 12, 4); at = vaf_le(p + end + 16, 4); stop = end;
    if ((vaf_le(p + end + 4, 2) && vaf_le(p + end + 4, 2) != 0xFFFF)) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a ZIP file in several parts", v->src); goto out; }
    if (end >= 20 && !memcmp(p + end - 20, "PK\6\7", 4)) {            /* ZIP64 */
        const uint64_t z = vaf_le(p + end - 12, 8);
        if (z > end - 20 || end - 20 - z < 56 || memcmp(p + z, "PK\6\6", 4)) VAF_NO("the ZIP file is damaged: its end makes no sense")
        count = vaf_le(p + z + 32, 8); size = vaf_le(p + z + 40, 8); at = vaf_le(p + z + 48, 8); stop = z;
    }
    if (size > stop || at > stop - size) VAF_NO("the ZIP file is damaged: its list of files is not where it should be")
    const uint64_t front = stop - size - at; at += front;             /* bytes in front of it: a program that unpacks itself */
    for (uint64_t k = 0; k < count && !rc; k++) {
        if (at > stop || stop - at < 46 || memcmp(p + at, "PK\1\2", 4)) { vac_note(v->r, "", VU_E_CORRUPT, "the list of files is damaged behind number %llu: the rest is missing", VU_U(k)); break; }
        const uint8_t *h = p + at; const uint32_t nl = (uint32_t)vaf_le(h + 28, 2), xl = (uint32_t)vaf_le(h + 30, 2), cl = (uint32_t)vaf_le(h + 32, 2), flags = (uint32_t)vaf_le(h + 8, 2), how = (uint32_t)vaf_le(h + 10, 2), attr = (uint32_t)vaf_le(h + 38, 4), crc = (uint32_t)vaf_le(h + 16, 4);
        if (stop - at - 46 < (uint64_t)nl + xl + cl) { vac_note(v->r, "", VU_E_CORRUPT, "the list of files is damaged behind number %llu: the rest is missing", VU_U(k)); break; }
        uint64_t packed = vaf_le(h + 20, 4), full = vaf_le(h + 24, 4), from = vaf_le(h + 42, 4); int64_t time = vaf_dos((uint32_t)vaf_le(h + 12, 4)); at += 46ull + nl + xl + cl;
        for (const uint8_t *x = h + 46 + nl, *e = x + xl; e - x >= 4;) {      /* large sizes, and the time as Unix has it */
            const uint32_t id = (uint32_t)vaf_le(x, 2), l = (uint32_t)vaf_le(x + 2, 2); const uint8_t *y = x + 4; if ((uint64_t)(e - y) < l) break;
            if (id == 1) { const uint8_t *z = y + l; if (full == UINT32_MAX && z - y >= 8) { full = vaf_le(y, 8); y += 8; } if (packed == UINT32_MAX && z - y >= 8) { packed = vaf_le(y, 8); y += 8; } if (from == UINT32_MAX && z - y >= 8) from = vaf_le(y, 8); }
            else if (id == 0x5455 && l >= 5 && *y & 1) time = (int64_t)(int32_t)vaf_le(y + 1, 4) * 1000000000;
            x += 4 + l;
        }
        WJBuf name = {NULL, 0, 0}; const uint8_t *raw = h + 46; const int unix_ = h[5] == 3 || h[5] == 19;
        if (!(flags & 0x800) && !vk()->utf8(raw, nl)) { (void)vaf_cp437(raw, nl, &name); } else wjb_put(&name, raw, nl);
        if (!unix_) for (uint64_t z = 0; z < name.n; z++) if (name.p[z] == '\\') name.p[z] = '/';      /* some programs of Windows write them so */
        int root = 0; const uint32_t mode = unix_ ? attr >> 16 : 0; const int folder = (name.n && name.p[name.n - 1] == '/') || (unix_ && (mode & 0170000) == 0040000); char *rel = vaf_name(v, name.p ? (const char *)name.p : "", name.n, &root); free(name.p);
        if (!rel) continue;
        if (folder) vaf_dir(v, rel, mode & 0777 ? mode : 0755, time);
        else if (flags & 0x2041) vac_note(v->r, rel, VU_E_PERM, "it is protected by a password");
        else if (how != 0 && how != 8 && how != 93) vac_note(v->r, rel, VU_E_UNSUPPORTED, "it is packed with method %u, which is not read here", how);
        else if (from > stop - front || (from += front) > stop - 30 || memcmp(p + from, "PK\3\4", 4)) vac_note(v->r, rel, VU_E_CORRUPT, "it is not where the list says");
        else {
            const uint64_t data = from + 30 + vaf_le(p + from + 26, 2) + vaf_le(p + from + 28, 2); FILE *f; char *path; int z;
            if (data > stop || packed > stop - data) vac_note(v->r, rel, VU_E_CORRUPT, "it is cut off");
            else if (unix_ && (mode & 0170000) == 0120000) {          /* a link: its file holds where it leads */
                if (how || full != packed || full > 4000 || memchr(p + data, 0, (size_t)full) || crc32(crc32(0, NULL, 0), p + data, (uInt)full) != crc) vac_note(v->r, rel, VU_E_CORRUPT, "a link that cannot be read"); else { char *to = vu_dup(p + data, (size_t)full); vaf_link(v, rel, to, 0, time); free(to); }
            } else if ((z = vaf_file(v, rel, &f, &path)) < 0) rc = z;
            else if (!z) { z = vaf_inflate(v, f, (int)how, p + data, packed, full, crc); if (z > 0) vac_note(v->r, rel, VU_E_CORRUPT, "it is damaged"); rc = vaf_shut(v, f, path, mode & 0777 ? mode : 0644, time, z); }
        }
        free(rel);
    }
out:
#undef VAF_NO
    conv_unmap(&m); return rc;
}

/* ---- tar */
static uint64_t vaf_num(const uint8_t *p, int n) {                    /* octal, or base 256 for what is too large for that. UINT64_MAX: neither */
    uint64_t v = 0; int k = 0; if (*p & 0x80) { if (*p != 0x80) return UINT64_MAX; for (k = 1; k < n; k++) { if (v >> 55) return UINT64_MAX; v = v << 8 | p[k]; } return v; }
    while (k < n && (p[k] == ' ' || !p[k])) k++;
    for (; k < n && p[k] >= '0' && p[k] <= '7'; k++) { if (v >> 60) return UINT64_MAX; v = v * 8 + p[k] - '0'; }
    return k < n && p[k] && p[k] != ' ' ? UINT64_MAX : v;
}
static int64_t vaf_when(const char *s) { char *e; const long long a = strtoll(s, &e, 10); int64_t ns = 0; if (a > 9000000000ll || a < -9000000000ll) return 0; if (*e == '.') for (int k = 0, on = 1; k < 9; k++) { on = on && e[1 + k] >= '0' && e[1 + k] <= '9'; ns = ns * 10 + (on ? e[1 + k] - '0' : 0); } return a * 1000000000ll + (*s == '-' ? -ns : ns); }
static int vaf_tar(Vaf *v) {
    char *const err = v->err; const size_t errlen = v->errlen; CvIn in; int rc = cv_open(&in, v->src, err, errlen); if (rc) return rc;
    uint8_t b[512], *buf = (uint8_t *)edit_xmalloc(1 << 18); char *lname = NULL, *lto = NULL; uint64_t lsize = UINT64_MAX, seen = 0; int64_t ltime = INT64_MIN; int sparse = 0, cut = 0;
    while (!rc) {
        if (!vaf_read(&in, b, 512)) { cut = in.bad || in.at != in.n || !seen; break; }      /* some programs leave the two empty blocks at the end out */
        uint32_t any = 0; for (int k = 0; k < 512; k++) any |= b[k]; if (!any) break;
        if (!vaf_tarred(b)) { if (!seen) rc = vu_fail(err, errlen, VU_E_DATA, "%s: this is no tar archive", v->src); else vac_note(v->r, "", VU_E_CORRUPT, "the archive is damaged behind %llu entries: the rest is missing", VU_U(seen)); break; }
        const int type = b[156]; uint64_t size = vaf_num(b + 124, 12), had = 0; const uint64_t mode = vaf_num(b + 100, 8), sec = vaf_num(b + 136, 12); int64_t time = sec > 9000000000ull ? 0 : (int64_t)sec * 1000000000; seen++;
        const int meta = type == 'x' || type == 'g' || type == 'L' || type == 'K';
        if (!meta && lsize != UINT64_MAX) size = lsize;
        if (size > INT64_MAX) { vac_note(v->r, "", VU_E_CORRUPT, "the archive is damaged behind %llu entries: the rest is missing", VU_U(seen)); break; }
        const uint64_t pad = -size & 511;
        if (meta) {                                                   /* longer names and more for the next one */
            if (size > 1u << 20) { rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: a name of more than 1 MB", v->src); break; }
            char *t = (char *)edit_xmalloc((size_t)size + 1); if (!vaf_read(&in, t, size) || !vaf_read(&in, NULL, pad)) { free(t); cut = 1; break; }
            t[size] = 0;
            if (type == 'L') { free(lname); lname = t; t = NULL; } else if (type == 'K') { free(lto); lto = t; t = NULL; }
            else if (type == 'x') for (uint64_t at = 0; at < size;) {      /* "27 path=..\n" */
                char *e; const unsigned long long l = strtoull(t + at, &e, 10); if (!l || l > size - at || *e != ' ' || t[at + l - 1] != '\n' || (uint64_t)(e + 1 - t) >= at + l) break;
                char *key = e + 1; t[at + l - 1] = 0; char *val = strchr(key, '='); at += l; if (!val) continue;
                *val++ = 0;
                if (!strcmp(key, "path")) { free(lname); lname = vac_dup(val); } else if (!strcmp(key, "linkpath")) { free(lto); lto = vac_dup(val); } else if (!strcmp(key, "size")) { errno = 0; lsize = strtoull(val, &e, 10); if (*e || errno || lsize > INT64_MAX) lsize = 0; } else if (!strcmp(key, "mtime")) ltime = vaf_when(val); else if (!strncmp(key, "GNU.sparse.", 11)) sparse = 1;
            }
            free(t); continue;
        }
        char name[260], to[101]; const int pre = !memcmp(b + 257, "ustar\0", 6) && b[345]; snprintf(name, sizeof name, "%.*s%s%.*s", pre ? 155 : 0, (const char *)b + 345, pre ? "/" : "", 100, (const char *)b); memcpy(to, b + 157, 100); to[100] = 0;
        const char *full = lname ? lname : name, *target = lto ? lto : to; int root = 0; char *rel = vaf_name(v, full, strlen(full), &root); if (ltime != INT64_MIN) time = ltime;
        const int file = type == '0' || !type || type == '7', dir = type == '5' || (file && *full && full[strlen(full) - 1] == '/');
        if (!rel) {} else if (sparse || type == 'S') vac_note(v->r, rel, VU_E_UNSUPPORTED, "a file with holes, as GNU tar writes it, was left out");
        else if (dir) vaf_dir(v, rel, mode > 0177777 ? 0755 : (uint32_t)mode, time);
        else if (type == '1' || type == '2') vaf_link(v, rel, target, type == '1', time);
        else if (!file) vac_note(v->r, rel, VU_E_UNSUPPORTED, "a device, or something else that is no file, was left out");
        else {
            FILE *f; char *path; int z = vaf_file(v, rel, &f, &path);
            if (z < 0) rc = z;
            else if (!z) {
                for (; had < size && !z; ) { const uint64_t k = size - had < 1 << 18 ? size - had : 1 << 18; if (!vaf_read(&in, buf, k)) { z = 1; cut = 1; break; } had += k; z = vaf_put(v, f, buf, k); }
                if (z > 0) vac_note(v->r, rel, VU_E_CORRUPT, "it is cut off");
                rc = vaf_shut(v, f, path, mode > 0177777 ? 0644 : (uint32_t)mode, time, z);
            }
        }
        free(rel); free(lname); free(lto); lname = lto = NULL; lsize = UINT64_MAX; ltime = INT64_MIN; sparse = 0;
        if (cut || (!rc && !vaf_read(&in, NULL, size - had + pad))) { cut = 1; break; }
    }
    if (!rc && cut) vac_note(v->r, "", VU_E_CORRUPT, "the archive is cut off or damaged: what is behind %llu entries is missing", VU_U(seen));
    free(lname); free(lto); free(buf); cv_close(&in); return rc;
}

static int vaf_create(const char *src, const char *file, const VacPack *o, VacReport *report, char *err, size_t errlen) {      /* src: a file */
    const int is = vaf_kind(src); VacReport own; memset(&own, 0, sizeof own); Vaf v; memset(&v, 0, sizeof v);
    if (!is) {
        uint8_t b[8] = {0}; FILE *f = v9_fopen(src, "rb"); if (f) { (void)!fread(b, 1, 8, f); fclose(f); }
        const char *what = !memcmp(b, "7z\xBC\xAF", 4) ? "7-Zip" : !memcmp(b, "Rar!", 4) ? "RAR" : !memcmp(b, "\xFD" "7zXZ", 5) ? "xz" : !memcmp(b, "BZh", 3) ? "bzip2" : NULL;
        return what ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: archives of %s are not read. Unpack it with its own program, then pack the folder", src, what) : vu_fail(err, errlen, VU_E_ARG, "%s: this is no folder, and no archive that is read here (.zip, .tar, .tar.gz, .tar.zst)", src);
    }
    v.src = src; v.r = &own; v.o = o; v.err = err; v.errlen = errlen; const uint64_t room = cln_space(file), said = o ? o->limits.total : 0; v.most = room == UINT64_MAX ? room : room > VAF_FREE ? room - VAF_FREE : 0; if (said && said < v.most) v.most = said;
    v.dir = tmp_name(file, "unpack"); if (!v.dir) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    int rc = v9_mkdir_own(v.dir) ? VU_SYS(v.dir) : VU_OK;
    if (!rc) {
        rc = is == VAF_ZIP ? vaf_zip(&v) : vaf_tar(&v); if (!rc) rc = vaf_finish(&v);
        if (!rc) { VacReport made; memset(&made, 0, sizeof made); rc = vac_create(v.dir, file, o, &made, err, errlen); own.files = made.files; own.bytes = made.bytes; own.packed = made.packed; for (uint64_t k = 0; k < made.n; k++) vac_note(&own, made.note[k].path, made.note[k].code, "%s", made.note[k].text ? made.note[k].text : ""); vac_report_free(&made); }
        vaf_sweep(v.dir, 4000);
    }
    for (uint64_t k = 0; k < v.nlink; k++) { free(v.link[k].path); free(v.link[k].to); }
    for (uint64_t k = 0; k < v.nd; k++) free(v.d[k].path);
    free(v.link); free(v.d); free(v.dir);
    if (report && !rc) { vac_report_free(report); *report = own; } else vac_report_free(&own);
    return rc;
}
/* into a folder that is there and empty, for others in this library. most: bytes. What was left out is told in report, as above */
static int vaf_unpack(const char *src, const char *dir, uint64_t most, VacReport *report, char *err, size_t errlen) {
    const int is = vaf_kind(src); if (!is) return vu_fail(err, errlen, VU_E_ARG, "%s: this is no archive that is read here (.zip, .tar, .tar.gz, .tar.zst)", src);
    Vaf v; memset(&v, 0, sizeof v); v.src = src; v.dir = vac_dup(dir); v.r = report; v.err = err; v.errlen = errlen; const uint64_t room = cln_space(dir); v.most = room == UINT64_MAX ? most : room > VAF_FREE ? room - VAF_FREE : 0; if (most < v.most) v.most = most;
    int rc = is == VAF_ZIP ? vaf_zip(&v) : vaf_tar(&v); if (!rc) rc = vaf_finish(&v);
    report->files = v.files; report->bytes = v.done; for (uint64_t k = 0; k < v.nlink; k++) { free(v.link[k].path); free(v.link[k].to); }
    for (uint64_t k = 0; k < v.nd; k++) free(v.d[k].path);
    free(v.link); free(v.d); free(v.dir); return rc;
}
