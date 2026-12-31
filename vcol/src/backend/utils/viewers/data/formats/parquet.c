/* parquet.c: Apache Parquet, tables without columns inside of columns. Part of vcol.c, through ../data.c. Written from the description of the format (Apache Parquet, Thrift compact protocol) and of the packings (Snappy, LZ4 blocks)
 *
 * Reading: pages of both versions; plain values, dictionaries, runs, differences, split bytes; packed with nothing, Snappy, gzip, Zstandard or LZ4. Brotli and LZO are refused, also encrypted files and lists in cells.
 * Writing: the whole file anew with the schema and the notes that it had, byte for byte; plain values, packed as before (LZ4 becomes Snappy), without statistics. */

typedef struct { const uint8_t *p, *e; int bad; } DtpIn;
typedef struct { int phys, len, need, kind, bits, sign, scale, prec, unit; char *name; int codec; } DtpCol;      /* kind: see DTP_*; need: no nulls allowed */
typedef struct { uint64_t at, size; int64_t values; int codec, there; } DtpChunk;
struct DtpFile { DtpCol *c; uint32_t n; DtpChunk *k; uint32_t groups; uint64_t rows; DtaSpan schema, notes, orders; int64_t version; };
enum { DTP_NONE, DTP_TEXT, DTP_DEC, DTP_DATE, DTP_TIME, DTP_STAMP, DTP_INT, DTP_HALF };
enum { DTP_BOOL, DTP_I32, DTP_I64, DTP_I96, DTP_FLOAT, DTP_DOUBLE, DTP_BYTES, DTP_FIXED };

/* ================================================================ Thrift, compact protocol */

static uint64_t dtp_u(DtpIn *s) { uint64_t v = 0; for (int k = 0; k < 64; k += 7) { if (s->p >= s->e) break; const uint8_t c = *s->p++; v |= (uint64_t)(c & 127) << k; if (c < 128) return v; } s->bad = 1; return 0; }
static int64_t dtp_z(DtpIn *s) { const uint64_t v = dtp_u(s); return (int64_t)(v >> 1) ^ -(int64_t)(v & 1); }
static int dtp_field(DtpIn *s, int *last, int *type) {                /* the number of the next field, 0: no more */
    if (s->bad || s->p >= s->e) { s->bad = 1; return 0; }
    const uint8_t c = *s->p++; if (!c) return 0;
    *type = c & 15; *last = c >> 4 ? *last + (c >> 4) : (int)dtp_z(s); if (*last <= 0) s->bad = 1;
    return s->bad ? 0 : *last;
}
static uint64_t dtp_list(DtpIn *s, int *type) { if (s->p >= s->e) { s->bad = 1; return 0; } const uint8_t c = *s->p++; *type = c & 15; const uint64_t n = c >> 4 == 15 ? dtp_u(s) : c >> 4; if (n > (uint64_t)(s->e - s->p)) { s->bad = 1; return 0; } return n; }
static void dtp_skip(DtpIn *s, int type, int in_list, int deep) {
    if (s->bad || deep > 30) { s->bad = 1; return; }
    uint64_t n; int t, last = 0;
    switch (type) {
    case 1: case 2: if (!in_list) return; n = 1; break;               /* true and false stand in the type itself */
    case 3: n = 1; break; case 4: case 5: case 6: (void)dtp_u(s); return; case 7: n = 8; break; case 8: n = dtp_u(s); break;
    case 9: case 10: n = dtp_list(s, &t); while (n-- && !s->bad) dtp_skip(s, t, 1, deep + 1); return;
    case 11: n = dtp_u(s); if (!n) return; if (s->p >= s->e) { s->bad = 1; return; } t = *s->p++; while (n-- && !s->bad) { dtp_skip(s, t >> 4, 1, deep + 1); dtp_skip(s, t & 15, 1, deep + 1); } return;
    case 12: while (dtp_field(s, &last, &t)) dtp_skip(s, t, 0, deep + 1); return;
    default: s->bad = 1; return;
    }
    if (n > (uint64_t)(s->e - s->p)) s->bad = 1; else s->p += n;
}
static void dtp_unit(DtpIn *s, DtpCol *c) { int last = 0, t, f; while ((f = dtp_field(s, &last, &t)) != 0) { if (f == 2 && t == 12) { int l2 = 0, t2, g; while ((g = dtp_field(s, &l2, &t2)) != 0) { c->unit = 6 + g; dtp_skip(s, t2, 0, 0); } } else dtp_skip(s, t, 0, 0); } }      /* 1 ms, 2 us, 3 ns -> 7, 8, 9 */
static void dtp_logical(DtpIn *s, DtpCol *c, int *odd) {
    int last = 0, t, f; while ((f = dtp_field(s, &last, &t)) != 0) {
        if (t != 12) { dtp_skip(s, t, 0, 0); continue; }
        int l2 = 0, t2, g; if (f == 2 || f == 3) *odd = 1;
        if (f == 7 || f == 8) { c->kind = f == 7 ? DTP_TIME : DTP_STAMP; dtp_unit(s, c); continue; }
        if (f == 1 || f == 4 || f == 12) c->kind = DTP_TEXT; else if (f == 5) c->kind = DTP_DEC; else if (f == 6) c->kind = DTP_DATE; else if (f == 10) c->kind = DTP_INT; else if (f == 15) c->kind = DTP_HALF;
        while ((g = dtp_field(s, &l2, &t2)) != 0) {
            if (f == 5 && t2 == 5) { const int64_t x = dtp_z(s); if (g == 1) c->scale = (int)x; else if (g == 2) c->prec = (int)x; }
            else if (f == 10 && g == 1 && t2 == 3 && s->p < s->e) c->bits = *s->p++; else if (f == 10 && g == 2) c->sign = t2 == 1; else dtp_skip(s, t2, 0, 0);
        }
    }
}

/* ================================================================ the footer */

static int dtp_schema(DtpFile *q, DtpIn *s, const char *path, char *err, size_t errlen) {
    int type; const uint64_t n = dtp_list(s, &type); if (s->bad || type != 12 || n < 2 || n > DTA_COLS) return vu_fail(err, errlen, VU_E_DATA, "%s: it has no columns, or more than %u", path, DTA_COLS);
    q->c = (DtpCol *)edit_xcalloc((size_t)n * sizeof *q->c);
    for (uint64_t k = 0; k < n && !s->bad; k++) {
        DtpCol c; int last = 0, t, f, rep = 0, old = -1, odd = 0; int64_t kids = 0; memset(&c, 0, sizeof c); c.phys = -1; c.codec = -1;
        while ((f = dtp_field(s, &last, &t)) != 0) {
            if (f == 4 && t == 8) { const uint64_t l = dtp_u(s); if (l > (uint64_t)(s->e - s->p) || memchr(s->p, 0, (size_t)l)) { s->bad = 1; break; } free(c.name); c.name = vu_dup(s->p, (size_t)l); s->p += l; }
            else if (f == 10 && t == 12) dtp_logical(s, &c, &odd);
            else if (t == 5) { const int64_t x = dtp_z(s); if (f == 1) c.phys = (int)x; else if (f == 2) c.len = (int)x; else if (f == 3) rep = (int)x; else if (f == 5) kids = x; else if (f == 6) old = (int)x; else if (f == 7) c.scale = (int)x; else if (f == 8) c.prec = (int)x; }
            else dtp_skip(s, t, 0, 0);
        }
        if (!k) { free(c.name); if (kids != (int64_t)n - 1) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it has columns inside of columns, which are not shown here", path); continue; }
        if (kids || rep == 2 || odd || c.phys < 0 || c.phys > 7 || !c.name) { free(c.name); return vu_fail(err, errlen, s->bad ? VU_E_CORRUPT : VU_E_UNSUPPORTED, "%s: it has lists or columns inside of columns, which are not shown here", path); }
        if (c.kind == DTP_NONE) {                                     /* files of older programs */
            if (!old || old == 4 || old == 19) c.kind = DTP_TEXT; else if (old == 5) c.kind = DTP_DEC; else if (old == 6) c.kind = DTP_DATE; else if (old == 7 || old == 8) { c.kind = DTP_TIME; c.unit = old; } else if (old == 9 || old == 10) { c.kind = DTP_STAMP; c.unit = old - 2; }
            else if (old >= 11 && old <= 18) { c.kind = DTP_INT; c.sign = old >= 15; c.bits = 8 << (old - (c.sign ? 15 : 11)); }
        }
        if (c.phys == DTP_I96) { c.kind = DTP_STAMP; c.unit = 9; }
        if ((c.kind == DTP_STAMP || c.kind == DTP_TIME) && (c.unit < 7 || c.unit > 9)) c.kind = DTP_NONE;
        if (c.kind == DTP_DEC && (c.scale < 0 || c.scale > 38 || c.prec > 38 || c.prec < 1 || c.phys == DTP_BOOL || c.phys == DTP_FLOAT || c.phys == DTP_DOUBLE || (c.phys == DTP_FIXED && c.len > 16))) { free(c.name); return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it has decimals of more than 38 digits", path); }
        if ((c.kind == DTP_DATE && c.phys != DTP_I32) || (c.kind == DTP_TEXT && c.phys != DTP_BYTES) || (c.kind == DTP_TIME && c.phys != DTP_I32 && c.phys != DTP_I64) || (c.kind == DTP_STAMP && c.phys != DTP_I64 && c.phys != DTP_I96) || (c.kind == DTP_INT && c.phys != DTP_I32 && c.phys != DTP_I64)) c.kind = DTP_NONE;
        if (c.kind == DTP_INT && c.bits != 8 && c.bits != 16 && c.bits != 32 && c.bits != 64) c.kind = DTP_NONE;
        if (c.kind != DTP_INT) { c.sign = 1; c.bits = c.phys == DTP_I32 ? 32 : 64; }
        if (c.phys == DTP_FIXED && (c.len < 1 || c.len > 1 << 20)) { free(c.name); return vu_fail(err, errlen, VU_E_CORRUPT, "%s: a column has no length", path); }
        c.need = rep == 0; q->c[q->n++] = c;
    }
    return s->bad ? vu_fail(err, errlen, VU_E_CORRUPT, "%s: its list of columns is damaged", path) : VU_OK;
}
static void dtp_chunk(DtpIn *s, DtpChunk *k) {
    int last = 0, t, f; int64_t data = -1, dict = -1, size = 0; k->values = -1;
    while ((f = dtp_field(s, &last, &t)) != 0) {
        if (f != 3 || t != 12) { if (f == 1) s->bad = 1; dtp_skip(s, t, 0, 0); continue; }      /* 1: the values are in another file */
        int l2 = 0, t2, g; while ((g = dtp_field(s, &l2, &t2)) != 0) { if (t2 != 5 && t2 != 6) { dtp_skip(s, t2, 0, 0); continue; } const int64_t x = dtp_z(s); if (g == 4) k->codec = (int)x; else if (g == 5) k->values = x; else if (g == 7) size = x; else if (g == 9) data = x; else if (g == 11) dict = x; }
    }
    if (data < 4 || size < 0 || k->values < 0) s->bad = 1;
    k->at = (uint64_t)(dict >= 4 && dict < data ? dict : data); k->size = (uint64_t)size; k->there = 1;
}
static void dtp_free(DtpFile *q) { if (!q) return; for (uint32_t k = 0; k < q->n; k++) free(q->c[k].name); free(q->c); free(q->k); free(q); }
static int dtp_open(VcolData *v, int grow, char *err, size_t errlen) {
    const uint8_t *p = v->map.p; const uint64_t n = v->map.n; DtpFile *q = (DtpFile *)edit_xcalloc(sizeof *q); dtp_free(v->pq); v->pq = q;
    if (n >= 4 && !memcmp(p + n - 4, "PARE", 4)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is encrypted", v->path);
    const uint64_t foot = n >= 12 ? dxz_u(p + n - 8, 4) : 0; if (n < 12 || memcmp(p, "PAR1", 4) || memcmp(p + n - 4, "PAR1", 4) || foot > n - 12) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is no Parquet file, or it is cut off", v->path);
    DtpIn s = {p + n - 8 - foot, p + n - 8, 0}; int last = 0, t, f, rc = VU_OK; int64_t rows = -1; uint64_t sum = 0;
    while (!rc && (f = dtp_field(&s, &last, &t)) != 0) {
        const uint64_t at = (uint64_t)(s.p - p);
        if (f == 1 && t == 5) q->version = dtp_z(&s); else if (f == 2 && t == 9) { rc = dtp_schema(q, &s, v->path, err, errlen); q->schema = (DtaSpan){at, (uint64_t)(s.p - p) - at}; } else if (f == 3 && t == 6) rows = dtp_z(&s);
        else if (f == 4 && t == 9 && q->n) {
            int kind; const uint64_t m = dtp_list(&s, &kind); if (kind != 12 && m) s.bad = 1;
            if (m > 1u << 20) { s.bad = 1; break; }
            q->k = (DtpChunk *)edit_xcalloc((size_t)(m * q->n + 1) * sizeof *q->k);
            for (uint64_t g = 0; g < m && !s.bad; g++) {
                int l2 = 0, t2, h; int64_t r = -1; while ((h = dtp_field(&s, &l2, &t2)) != 0) {
                    if (h == 1 && t2 == 9) { int k3; const uint64_t c = dtp_list(&s, &k3); if (c != q->n || k3 != 12) { s.bad = 1; break; } for (uint64_t k = 0; k < c && !s.bad; k++) { DtpChunk *a = &q->k[g * q->n + k]; dtp_chunk(&s, a); if (!s.bad && (a->at > n || a->size > n - a->at)) s.bad = 1; if (q->c[k].codec < 0) q->c[k].codec = a->codec; } }
                    else if (h == 3 && t2 == 6) r = dtp_z(&s); else dtp_skip(&s, t2, 0, 0);
                }
                for (uint32_t k = 0; k < q->n && !s.bad; k++) if (!q->k[g * q->n + k].there || q->k[g * q->n + k].values != r) s.bad = 1;
                sum += r > 0 ? (uint64_t)r : 0; q->groups++;
            }
        } else { dtp_skip(&s, t, 0, 0); if (f == 5) q->notes = (DtaSpan){at, (uint64_t)(s.p - p) - at}; else if (f == 7) q->orders = (DtaSpan){at, (uint64_t)(s.p - p) - at}; }
    }
    if (rc) return rc;
    if (s.bad || rows < 0 || sum != (uint64_t)rows || !q->n) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: the list of its parts is damaged, or speaks of another file", v->path);
    q->rows = (uint64_t)rows; if (!grow) return VU_OK;
    v->name = (char **)edit_xcalloc((q->n + 1ull) * sizeof *v->name); v->ncol = q->n; v->rows = q->rows; for (uint32_t k = 0; k < q->n; k++) v->name[k] = dta_unique(&v->names, (const uint8_t *)q->c[k].name, strlen(q->c[k].name), k);
    return VU_OK;
}
static void dtp_type(const DtpCol *c, DtaCol *o) {
    DtaType t = {DT_BYTES, 0, 0, 0};
    if (c->phys == DTP_BOOL) t.t = DT_BOOL; else if (c->kind == DTP_TEXT || c->kind == DTP_TIME) t.t = DT_TEXT; else if (c->kind == DTP_DEC) { if (c->prec > 18) t.t = DT_TEXT; else { t.t = DT_DEC; t.places = (uint8_t)c->scale; } }
    else if (c->kind == DTP_DATE) { t.t = DT_TIME; t.unit = 3; } else if (c->kind == DTP_STAMP) { t.t = DT_TIME; t.unit = (uint8_t)c->unit; } else if (c->phys == DTP_I32 || c->phys == DTP_I64) t.t = c->sign ? DT_INT : DT_UINT;
    else if (c->phys == DTP_FLOAT || c->phys == DTP_DOUBLE) { t.t = DT_FLOAT; t.w = c->phys == DTP_FLOAT ? 4 : 8; }
    o->is = t;
}

/* ================================================================ packings */

static int dtp_unsnap(const uint8_t *p, uint64_t n, uint8_t *o, uint64_t m) {
    DtpIn s = {p, p + n, 0}; uint64_t at = 0; if (dtp_u(&s) != m || s.bad) return -1;
    while (s.p < s.e) {
        const uint8_t c = *s.p++; uint64_t l, back; const uint64_t left = (uint64_t)(s.e - s.p);
        if (!(c & 3)) { l = c >> 2; if (l >= 60) { const uint32_t w = (uint32_t)l - 59; if (left < w) return -1; l = dxz_u(s.p, (int)w); s.p += w; } l++; if (l > (uint64_t)(s.e - s.p) || l > m - at) return -1; memcpy(o + at, s.p, (size_t)l); s.p += l; at += l; continue; }
        if ((c & 3) == 1) { if (left < 1) return -1; l = 4 + ((c >> 2) & 7); back = (uint64_t)(c >> 5) << 8 | *s.p++; } else { const int w = (c & 3) == 2 ? 2 : 4; if (left < (uint64_t)w) return -1; l = 1 + (c >> 2); back = dxz_u(s.p, w); s.p += w; }
        if (!back || back > at || l > m - at) return -1;
        for (; l; l--, at++) o[at] = o[at - back];
    }
    return at == m ? 0 : -1;
}
static int dtp_unlz4(const uint8_t *p, uint64_t n, uint8_t *o, uint64_t m) {
    uint64_t i = 0, at = 0;
    while (i < n) {
        const uint8_t c = p[i++]; uint64_t l = c >> 4; if (l == 15) { uint8_t x; do { if (i >= n) return -1; x = p[i++]; l += x; } while (x == 255); }
        if (l > n - i || l > m - at) return -1;
        memcpy(o + at, p + i, (size_t)l); i += l; at += l; if (i == n) break;
        if (n - i < 2) return -1;
        const uint64_t back = dxz_u(p + i, 2); i += 2; l = c & 15; if (l == 15) { uint8_t x; do { if (i >= n) return -1; x = p[i++]; l += x; } while (x == 255); }
        l += 4; if (!back || back > at || l > m - at) return -1;
        for (; l; l--, at++) o[at] = o[at - back];
    }
    return at == m ? 0 : -1;
}
static int dtp_unpack(int codec, const uint8_t *p, uint64_t n, uint8_t *o, uint64_t m) {
    if (codec == 0) { if (n != m) return -1; if (n) memcpy(o, p, (size_t)n); return 0; }
    if (!m) return 0;
    if (codec == 1) return dtp_unsnap(p, n, o, m);
    if (codec == 6) return ZSTD_decompress(o, (size_t)m, p, (size_t)n) == (size_t)m ? 0 : -1;
    if (codec == 7) return dtp_unlz4(p, n, o, m);
    z_stream s; memset(&s, 0, sizeof s); if (codec != 2 || inflateInit2(&s, 15 + 32) != Z_OK) return -1;
    s.next_in = (Bytef *)(uintptr_t)p; s.avail_in = (uInt)n; s.next_out = o; s.avail_out = (uInt)m; int rc = inflate(&s, Z_FINISH);
    while (rc == Z_STREAM_END && s.avail_out && s.avail_in) { if (inflateReset(&s) != Z_OK) break; rc = inflate(&s, Z_FINISH); }      /* several streams, one behind the other */
    const int ok = rc == Z_STREAM_END && !s.avail_out; inflateEnd(&s); return ok ? 0 : -1;
}
static void dtp_snap_bytes(WJBuf *o, const uint8_t *p, uint64_t n) {   /* bytes as they are */
    while (n) { const uint64_t l = n < 65536 ? n : 65536; if (l <= 60) { const uint8_t c = (uint8_t)((l - 1) << 2); wjb_put(o, &c, 1); } else { const uint8_t c[3] = {61 << 2, (uint8_t)(l - 1), (uint8_t)((l - 1) >> 8)}; wjb_put(o, c, 3); } wjb_put(o, p, l); p += l; n -= l; }
}
static void dtp_snap(WJBuf *o, const uint8_t *p, uint64_t n) {        /* repetitions of at least four bytes, found with one table of places, in blocks of 64 KB */
    uint64_t x = n; do { const uint8_t c = (uint8_t)((x & 127) | (x > 127 ? 128 : 0)); wjb_put(o, &c, 1); x >>= 7; } while (x);
    uint16_t *seen = (uint16_t *)edit_xmalloc(16384 * sizeof *seen);
    for (uint64_t b = 0; b < n; b += 65536) {
        const uint8_t *q = p + b; const uint64_t m = n - b < 65536 ? n - b : 65536; uint64_t i = 1, from = 0; memset(seen, 0, 16384 * sizeof *seen);
        while (i + 4 <= m) {
            uint32_t w, u; memcpy(&w, q + i, 4); const uint32_t h = (w * 0x9E3779B1u) >> 18; const uint64_t j = seen[h]; seen[h] = (uint16_t)i; memcpy(&u, q + j, 4);
            if (u != w || j >= i) { i += 1 + ((i - from) >> 6); continue; }
            uint64_t l = 4; while (i + l < m && q[i + l] == q[j + l]) l++;
            if (i > from) dtp_snap_bytes(o, q + from, i - from);
            const uint64_t back = i - j; i += l; from = i;
            while (l) { uint64_t k = l > 64 ? 64 : l; const uint8_t c[3] = {(uint8_t)((k - 1) << 2 | 2), (uint8_t)back, (uint8_t)(back >> 8)}; wjb_put(o, c, 3); l -= k; }
        }
        if (m > from) dtp_snap_bytes(o, q + from, m - from);
    }
    free(seen);
}
static int dtp_pack(int codec, const uint8_t *p, uint64_t n, WJBuf *o) {
    if (codec == 0) { wjb_put(o, p, n); return 0; }
    if (codec == 1) { dtp_snap(o, p, n); return 0; }
    if (codec == 6) { const size_t room = ZSTD_compressBound((size_t)n); uint8_t *b = (uint8_t *)edit_xmalloc(room); const size_t l = ZSTD_compress(b, room, p, (size_t)n, 3); const int bad = ZSTD_isError(l) != 0; if (!bad) wjb_put(o, b, l); free(b); return bad ? -1 : 0; }
    z_stream s; memset(&s, 0, sizeof s); if (deflateInit2(&s, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) return -1;
    const uLong room = deflateBound(&s, (uLong)n); uint8_t *b = (uint8_t *)edit_xmalloc(room); s.next_in = (Bytef *)(uintptr_t)p; s.avail_in = (uInt)n; s.next_out = b; s.avail_out = (uInt)room;
    const int ok = deflate(&s, Z_FINISH) == Z_STREAM_END; if (ok) wjb_put(o, b, s.total_out);
    deflateEnd(&s); free(b); return ok ? 0 : -1;
}

/* ================================================================ encodings */

typedef struct { WJBuf b; uint64_t *end, n, cap; } DtpVals;            /* values back to back: of one width, or with their ends */
static void dtp_add(DtpVals *v, const uint8_t *p, uint64_t n, int var) { wjb_put(&v->b, n ? p : (const uint8_t *)"", n); if (var) { if (v->n == v->cap) { v->cap = v->cap ? 2 * v->cap : 1024; v->end = (uint64_t *)edit_xrealloc(v->end, (size_t)v->cap * 8); } v->end[v->n] = v->b.n; } v->n++; }
static void dtp_clear(DtpVals *v) { v->b.n = v->n = 0; }
static void dtp_gone(DtpVals *v) { free(v->b.p); free(v->end); memset(v, 0, sizeof *v); }
static int dtp_runs(const uint8_t *p, uint64_t n, int bits, uint64_t m, uint32_t *o) {      /* runs of one value, and values of a few bits */
    DtpIn s = {p, p + n, 0}; uint64_t at = 0; const uint64_t w = (uint64_t)(bits + 7) / 8; if (bits < 0 || bits > 32) return -1;
    while (at < m) {
        const uint64_t h = dtp_u(&s); if (s.bad) return -1;
        if (!(h & 1)) { uint64_t l = h >> 1; if (w > (uint64_t)(s.e - s.p) || !l) return -1; const uint32_t x = w ? dxz_u(s.p, (int)w) : 0; s.p += w; for (; l && at < m; l--) o[at++] = x; continue; }
        const uint64_t all = (h >> 1) * (uint64_t)bits, have = (uint64_t)(s.e - s.p), use = all < have ? all : have; uint64_t l = (h >> 1) * 8, acc = 0; int got = 0; const uint8_t *q = s.p, *e = s.p + use; if (!l || h >> 1 > 1u << 28) return -1;
        for (; l && at < m; l--) { while (got < bits) { if (q >= e) return -1; acc |= (uint64_t)*q++ << got; got += 8; } o[at++] = (uint32_t)(acc & ((1ull << bits) - 1)); acc >>= bits; got -= bits; }
        s.p = e;
    }
    return 0;
}
static int dtp_deltas(DtpIn *s, uint64_t most, int64_t **out, uint64_t *n) {      /* differences in blocks */
    const uint64_t block = dtp_u(s), mini = dtp_u(s), all = dtp_u(s); int64_t v = dtp_z(s); *out = NULL; *n = 0;
    if (s->bad || all > most || !mini || block % 128 || !block || block > 1u << 24 || mini > 1024 || block / mini % 32) return -1;
    int64_t *o = (int64_t *)edit_xmalloc((size_t)all * 8 + 8); uint64_t at = 0; if (all) o[at++] = v;
    const uint64_t per = block / mini;
    while (at < all) {
        const int64_t least = dtp_z(s); if (s->bad || mini > (uint64_t)(s->e - s->p)) goto no;
        const uint8_t *w = s->p; s->p += mini;
        for (uint64_t k = 0; k < mini && at < all; k++) {
            const int bits = w[k]; const uint64_t bytes = per * (uint64_t)bits / 8; if (bits > 64 || bytes > (uint64_t)(s->e - s->p)) goto no;
            unsigned __int128 acc = 0; int got = 0; const uint8_t *q = s->p;
            for (uint64_t j = 0; j < per && at < all; j++) { while (got < bits) { acc |= (unsigned __int128)*q++ << got; got += 8; } const uint64_t d = bits == 64 ? (uint64_t)acc : (uint64_t)acc & ((1ull << bits) - 1); acc >>= bits; got -= bits; v = (int64_t)((uint64_t)v + (uint64_t)least + d); o[at++] = v; }
            s->p += bytes;
        }
    }
    *out = o; *n = all; return 0;
no: free(o); return -1;
}
static uint32_t dtp_width(const DtpCol *c) { static const uint8_t w[] = {1, 4, 8, 12, 4, 8, 0, 0}; return c->phys == DTP_FIXED ? (uint32_t)c->len : w[c->phys]; }
/* m values out of p into o. dict: of this column */
static int dtp_values(const DtpCol *c, int enc, const uint8_t *p, uint64_t n, uint64_t m, const DtpVals *dict, DtpVals *o) {
    const uint32_t w = dtp_width(c); const int var = c->phys == DTP_BYTES; DtpIn s = {p, p + n, 0}; int64_t *a = NULL, *b = NULL; uint64_t na, nb; int rc = -1; if (!m) return 0;
    if (enc == 2 || enc == 8) {
        if (n < 1 || !dict->n) return -1;
        uint32_t *x = (uint32_t *)edit_xmalloc((size_t)m * 4); rc = dtp_runs(p + 1, n - 1, *p, m, x);
        for (uint64_t k = 0; k < m && !rc; k++) if (x[k] >= dict->n) rc = -1; else { const uint64_t at = var ? x[k] ? dict->end[x[k] - 1] : 0 : (uint64_t)x[k] * w; dtp_add(o, dict->b.p + at, var ? dict->end[x[k]] - at : w, var); }
        free(x); return rc;
    }
    if (enc == 0 && c->phys == DTP_BOOL) { if ((m + 7) / 8 > n) return -1; for (uint64_t k = 0; k < m; k++) { const uint8_t x = p[k / 8] >> k % 8 & 1; dtp_add(o, &x, 1, 0); } return 0; }
    if (enc == 3 && c->phys == DTP_BOOL) { if (n < 4 || dxz_u(p, 4) > n - 4) return -1; uint32_t *x = (uint32_t *)edit_xmalloc((size_t)m * 4); rc = dtp_runs(p + 4, dxz_u(p, 4), 1, m, x); for (uint64_t k = 0; k < m && !rc; k++) { const uint8_t y = (uint8_t)x[k]; dtp_add(o, &y, 1, 0); } free(x); return rc; }
    if (enc == 0 && !var) { if (m > n / w) return -1; wjb_put(&o->b, p, m * w); o->n += m; return 0; }
    if (enc == 0) { for (uint64_t k = 0; k < m; k++) { if (n < 4) return -1; const uint64_t l = dxz_u(p, 4); p += 4; n -= 4; if (l > n) return -1; dtp_add(o, p, l, 1); p += l; n -= l; } return 0; }
    if (enc == 9 && !var && c->phys != DTP_BOOL) { if (m > n / w) return -1; uint8_t *x = (uint8_t *)edit_xmalloc(w); for (uint64_t k = 0; k < m; k++) { for (uint32_t j = 0; j < w; j++) x[j] = p[j * m + k]; dtp_add(o, x, w, 0); } free(x); return 0; }
    if (enc == 5 && (c->phys == DTP_I32 || c->phys == DTP_I64)) { if (dtp_deltas(&s, m, &a, &na) || na != m) { free(a); return -1; } for (uint64_t k = 0; k < m; k++) dtp_add(o, (const uint8_t *)&a[k], w, 0); free(a); return 0; }      /* the lower bytes stand first */
    if (enc == 6 && var) { if (!dtp_deltas(&s, m, &a, &na) && na == m) { rc = 0; for (uint64_t k = 0; k < m && !rc; k++) if (a[k] < 0 || a[k] > s.e - s.p) rc = -1; else { dtp_add(o, s.p, (uint64_t)a[k], 1); s.p += a[k]; } } free(a); return rc; }
    if (enc == 7 && (var || c->phys == DTP_FIXED)) {                  /* what a value shares with the one before, and the rest */
        WJBuf t = {NULL, 0, 0}; if (!dtp_deltas(&s, m, &a, &na) && na == m && !dtp_deltas(&s, m, &b, &nb) && nb == m) { rc = 0; for (uint64_t k = 0; k < m && !rc; k++) if (a[k] < 0 || (uint64_t)a[k] > t.n || b[k] < 0 || b[k] > s.e - s.p || (!var && a[k] + b[k] != (int64_t)w)) rc = -1; else { t.n = (uint64_t)a[k]; wjb_put(&t, s.p, (uint64_t)b[k]); s.p += b[k]; dtp_add(o, t.p, t.n, var); } }
        free(t.p); free(a); free(b); return rc;
    }
    return -2;                                                        /* another encoding */
}

/* ================================================================ rows */

typedef struct { uint32_t group; const uint8_t *p, *e; int64_t left; DtpVals dict, v; uint32_t *def; uint64_t n, i, q; int on; } DtpCur;      /* of one column: the page that is open, its rows (n), the next one (i) and the next value (q) */
typedef struct { DtpCur *c; uint32_t n; } DtpRead;
static void dtp_end(DtaRead *r) { DtpRead *d = (DtpRead *)r->own; for (uint32_t k = 0; k < d->n; k++) { dtp_gone(&d->c[k].dict); dtp_gone(&d->c[k].v); free(d->c[k].def); } free(d->c); free(d); r->own = NULL; }
static int dtp_page(const VcolData *v, uint32_t k, DtpCur *u, char *err, size_t errlen) {      /* the next page of the column: 1, 0: no more, < 0 */
    const DtpFile *f = v->pq; const DtpCol *c = &f->c[k];
#define DTP_NO(what) do { free(o); return vu_fail(err, errlen, VU_E_CORRUPT, "%s: column '%.200s': %s", v->path, c->name, what); } while (0)
    for (;;) {
        uint8_t *o = NULL;
        if (!u->on || (u->on && !u->left)) { if (u->on) u->group++; if (u->group >= f->groups) return 0; const DtpChunk *a = &f->k[(uint64_t)u->group * f->n + k]; u->p = v->map.p + a->at; u->e = u->p + a->size; u->left = a->values; u->on = 1; dtp_clear(&u->dict); if (!u->left) continue; }
        const int codec = f->k[(uint64_t)u->group * f->n + k].codec; if (codec != 0 && codec != 1 && codec != 2 && codec != 6 && codec != 7) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is packed with %s, which is not read here", v->path, codec == 4 ? "Brotli" : codec == 3 ? "LZO" : codec == 5 ? "an old kind of LZ4" : "an unknown method");
        DtpIn s = {u->p, u->e, 0}; int last = 0, t, g, type = -1, enc = -1, defs = 3, packed = 1; int64_t size = -1, small = -1, num = -1, dl = 0, rl = 0;
        while ((g = dtp_field(&s, &last, &t)) != 0) {
            if (t == 5) { const int64_t x = dtp_z(&s); if (g == 1) type = (int)x; else if (g == 2) size = x; else if (g == 3) small = x; continue; }
            if (t != 12 || (g != 5 && g != 7 && g != 8)) { dtp_skip(&s, t, 0, 0); continue; }
            int l2 = 0, t2, h; while ((h = dtp_field(&s, &l2, &t2)) != 0) {
                if (g == 8 && h == 7) { packed = t2 == 1; continue; }
                if (t2 != 5) { dtp_skip(&s, t2, 0, 0); continue; }
                const int64_t x = dtp_z(&s); if (h == 1) num = x; else if (g == 8) { if (h == 4) enc = (int)x; else if (h == 5) dl = x; else if (h == 6) rl = x; } else if (h == 2) enc = (int)x; else if (h == 3 && g == 5) defs = (int)x;
            }
        }
        if (s.bad || size < 0 || small < 0 || small > s.e - s.p || size > 1 << 30) DTP_NO("a page is damaged");
        const uint8_t *in = s.p; u->p = s.p + small; if (type == 1) continue;      /* an index */
        if (num < 0 || (type != 0 && type != 2 && type != 3)) DTP_NO("a page is of no known kind");
        if (type != 2 && num > u->left) DTP_NO("it has more values than it says");
        o = (uint8_t *)malloc((size_t)size + 8); if (!o) return vu_fail(err, errlen, VU_E_FULL, "out of memory");
        const uint64_t head = type == 3 ? (uint64_t)(dl + rl) : 0; if (dl < 0 || rl != 0 || head > (uint64_t)small || head > (uint64_t)size) DTP_NO("a page is damaged");
        if (head) memcpy(o, in, (size_t)head);
        if (dtp_unpack(packed ? codec : 0, in + head, (uint64_t)small - head, o + head, (uint64_t)size - head)) DTP_NO("a page cannot be unpacked");
        if (type == 2) { dtp_clear(&u->dict); if (dtp_values(c, 0, o, (uint64_t)size, (uint64_t)num, &u->dict, &u->dict)) DTP_NO("its dictionary is damaged"); free(o); continue; }
        uint64_t at = head, full = (uint64_t)num; u->def = (uint32_t *)edit_xrealloc(u->def, (size_t)num * 4 + 4);
        if (!c->need) {
            const uint8_t *q = o; uint64_t l = (uint64_t)dl; if (type == 0) { if (defs != 3) DTP_NO("it marks its nulls in a way that is no longer used"); if (size < 4 || (l = dxz_u(o, 4)) > (uint64_t)size - 4) DTP_NO("a page is damaged"); q = o + 4; at = 4 + l; }
            if (dtp_runs(q, l, 1, (uint64_t)num, u->def)) DTP_NO("the marks of its nulls are damaged");
            full = 0; for (int64_t z = 0; z < num; z++) full += u->def[z] == 1;
        } else for (int64_t z = 0; z < num; z++) u->def[z] = 1;
        dtp_clear(&u->v); const int bad = dtp_values(c, enc, o + at, (uint64_t)size - at, full, &u->dict, &u->v); free(o); o = NULL;
        if (bad) return vu_fail(err, errlen, bad == -2 ? VU_E_UNSUPPORTED : VU_E_CORRUPT, "%s: column '%.200s': %s", v->path, c->name, bad == -2 ? "its values are written in a way that is not read here" : "its values are damaged");
        u->left -= num; u->n = (uint64_t)num; u->i = u->q = 0; if (num) return 1;
    }
#undef DTP_NO
}
static void dtp_digits(__int128 x, int places, WJBuf *o) {
    char t[64]; int n = 0; const int neg = x < 0; unsigned __int128 u = neg ? -(unsigned __int128)x : (unsigned __int128)x; do { if (n == places && places) t[n++] = '.'; t[n++] = (char)('0' + (int)(u % 10)); u /= 10; } while (u || n < places + (places ? 2 : 1));
    if (neg) t[n++] = '-';
    while (n) wjb_put(o, &t[--n], 1);
}
static int dtp_text(const DtpCol *c, const uint8_t *p, uint64_t n, WJBuf *o) {      /* a value as a cell -> its kind */
    int64_t x = 0; int32_t y; o->n = 0; if (c->phys == DTP_I32) { memcpy(&y, p, 4); x = c->sign ? y : (int64_t)(uint32_t)y; } else if (c->phys == DTP_I64) memcpy(&x, p, 8);
    if (c->phys == DTP_BOOL) { vu_s(o, *p ? "true" : "false"); return 'b'; }
    if (c->kind == DTP_DEC) { __int128 d = x; if (c->phys == DTP_BYTES || c->phys == DTP_FIXED) { if (n > 16) return -1; d = n && *p >> 7 ? -1 : 0; for (uint64_t k = 0; k < n; k++) d = (__int128)((unsigned __int128)d << 8 | p[k]); } dtp_digits(d, c->scale, o); return c->prec > 18 ? 's' : 'n'; }
    if (c->kind == DTP_DATE) { w5_iso(x, 3, o); return 'd'; }
    if (c->phys == DTP_I96) { uint64_t ns; uint32_t day; memcpy(&ns, p, 8); memcpy(&day, p + 8, 4); if (ns >= 86400000000000ull || day < 2440588 - 106751 || day > 2440588 + 106750) return -1; w5_iso(((int64_t)day - 2440588) * 86400000000000 + (int64_t)ns, 9, o); return 'd'; }
    if (c->kind == DTP_STAMP) { if (x == INT64_MIN) return -1; w5_iso(x, c->unit, o); return 'd'; }
    if (c->kind == DTP_TIME) { const int64_t per = c->unit == 7 ? 1000 : c->unit == 8 ? 1000000 : 1000000000, s = x / per; if (x < 0 || s >= 86400) return -1; vu_f(o, "%02d:%02d:%02d.%0*lld", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60), 3 * (c->unit - 6), (long long)(x % per)); return 's'; }
    if (c->phys == DTP_I32 || c->phys == DTP_I64) { if (c->sign) wj_int(x, o); else wj_uint((uint64_t)x, o); return 'n'; }
    if (c->phys == DTP_FLOAT) { float f; memcpy(&f, p, 4); vu_f(o, "%.9g", (double)f); return 'n'; }
    if (c->phys == DTP_DOUBLE) { double f; memcpy(&f, p, 8); vu_f(o, "%.17g", f); return 'n'; }
    if (n) wjb_put(o, p, n);
    return c->kind == DTP_TEXT ? 's' : 'x';
}
static int dtp_next(VcolData *v, DtaRead *r, char *err, size_t errlen) {
    const DtpFile *f = v->pq; DtpRead *d = (DtpRead *)r->own; if (!d) { d = (DtpRead *)edit_xcalloc(sizeof *d); d->n = f->n; d->c = (DtpCur *)edit_xcalloc((f->n + 1ull) * sizeof *d->c); r->own = d; }
    const uint64_t left = f->rows - r->first, n = left < 16384 ? left : 16384;
    for (uint32_t k = 0; k < f->n; k++) {
        const DtpCol *c = &f->c[k]; DtpCur *u = &d->c[k]; const uint32_t w = dtp_width(c);
        for (uint64_t q = 0; q < n; q++) {
            if (u->i == u->n) { const int rc = dtp_page(v, k, u, err, errlen); if (rc < 0) return rc; if (!rc) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: column '%.200s' has too few values", v->path, c->name); }
            if (u->def[u->i++] != 1) { dta_put(&r->c[k], 0, NULL, 0, 0, 0); continue; }
            const int var = c->phys == DTP_BYTES; const uint64_t at = var ? u->q ? u->v.end[u->q - 1] : 0 : u->q * w, l = var ? u->v.end[u->q] - at : w; u->q++; const int kind = dtp_text(c, l ? u->v.b.p + at : (const uint8_t *)"", l, &r->t);
            if (kind < 0) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: column '%.200s', row %llu: a time or number that is outside of what can be shown", v->path, c->name, VU_U(r->first + q));
            dta_put(&r->c[k], kind, r->t.p, r->t.n, 0, 0);
        }
    }
    for (uint64_t q = 0; q < n; q++) dta_row(r, 0, 0, 0, 0);
    r->end = r->first + n >= f->rows; return VU_OK;
}

/* ================================================================ writing */

/* a value of the table as Parquet has it, behind o. 0, or why it cannot be */
static int dtp_put(const DtpCol *c, const W5Val *v, uint64_t q, WJBuf *o, char *err, size_t errlen) {
    int64_t x = 0; uint64_t n = 0; const uint8_t *p = NULL; __int128 d = 0; if (v->kind == W5V_BYTES) p = dta_bytes(v, q, &n); else if (v->kind == W5V_NUMBERS && v->k != 'f') x = dta_i64(v, q); else if (v->kind == W5V_DATETIME || v->kind == W5V_DECIMAL) memcpy(&x, v->data + 8 * q, 8);
#define DTP_WHY(...) return vu_fail(err, errlen, VU_E_DATA, __VA_ARGS__)
    if (c->phys == DTP_FLOAT) { float f; if (v->w == 4) memcpy(&f, v->data + 4 * q, 4); else { double g; memcpy(&g, v->data + 8 * q, 8); f = (float)g; } wjb_put(o, &f, 4); return VU_OK; }
    if (c->phys == DTP_DOUBLE) { wjb_put(o, v->data + 8 * q, 8); return VU_OK; }
    if (c->kind == DTP_DEC) {
        d = x; if (p && !dta_dec(p, n, c->scale, &d)) DTP_WHY("this is no number with at most %d digits behind the point", c->scale);
        __int128 top = 1; for (int k = 0; k < c->prec; k++) top *= 10;
        if (d >= top || d <= -top) DTP_WHY("the column holds numbers of at most %d digits", c->prec);
        if (c->phys == DTP_BYTES || c->phys == DTP_FIXED) { uint8_t b[16]; for (int k = 0; k < 16; k++) b[15 - k] = (uint8_t)((unsigned __int128)d >> 8 * k); int from = c->phys == DTP_FIXED ? 16 - c->len : 0; if (c->phys == DTP_BYTES) { while (from < 15 && ((b[from] == 0 && b[from + 1] < 128) || (b[from] == 255 && b[from + 1] > 127))) from++; dxz_le(o, (uint64_t)(16 - from), 4); } wjb_put(o, b + from, (uint64_t)(16 - from)); return VU_OK; }
        x = (int64_t)d;
    }
    if (c->kind == DTP_TIME) {
        const int digits = 3 * (c->unit - 6); int64_t part = 0; if (n < 8 || p[2] != ':' || p[5] != ':' || !dta_digits(p, 2) || !dta_digits(p + 3, 2) || !dta_digits(p + 6, 2) || (n > 8 && (p[8] != '.' || n > 9u + (uint64_t)digits || !dta_digits(p + 9, n - 9)))) DTP_WHY("a time of the day is written like 10:20:30.5, with at most %d digits behind the point", digits);
        const int h = (p[0] - 48) * 10 + p[1] - 48, m = (p[3] - 48) * 10 + p[4] - 48, s = (p[6] - 48) * 10 + p[7] - 48; if (h > 23 || m > 59 || s > 59) DTP_WHY("there is no such time of the day");
        for (int k = 0; k < digits; k++) part = part * 10 + (9u + (uint64_t)k < n ? p[9 + k] - 48 : 0);
        x = h * 3600 + m * 60 + s; for (int k = 0; k < digits; k++) x *= 10;
        x += part;
    }
    if (c->phys == DTP_I96) { const int64_t day = floordiv(x, 86400000000000); const uint64_t ns = (uint64_t)(x - day * 86400000000000); dxz_le(o, ns, 8); dxz_le(o, (uint64_t)(day + 2440588), 4); return VU_OK; }
    if (c->phys == DTP_I32 || c->phys == DTP_I64) {
        if (c->sign && c->bits < 64 && (x >= 1ll << (c->bits - 1) || x < -(1ll << (c->bits - 1)))) DTP_WHY("the column holds whole numbers of %d bits: from %lld to %lld", c->bits, -(1ll << (c->bits - 1)), (1ll << (c->bits - 1)) - 1);
        if (!c->sign && c->bits < 64 && (uint64_t)x >> c->bits) DTP_WHY("the column holds whole numbers from 0 to %llu", VU_U((1ull << c->bits) - 1));
        dxz_le(o, (uint64_t)x, c->phys == DTP_I32 ? 4 : 8); return VU_OK;
    }
    if (c->phys == DTP_FIXED) { if (n != (uint64_t)c->len) DTP_WHY("every value of the column has %d bytes", c->len); wjb_put(o, p, n); return VU_OK; }
    if (n > INT32_MAX) DTP_WHY("a value has at most 2 GB");
    dxz_le(o, n, 4); if (n) wjb_put(o, p, n);
    return VU_OK;
#undef DTP_WHY
}
static void dtp_wu(WJBuf *o, uint64_t x) { do { const uint8_t c = (uint8_t)((x & 127) | (x > 127 ? 128 : 0)); wjb_put(o, &c, 1); x >>= 7; } while (x); }
static void dtp_wz(WJBuf *o, int64_t x) { dtp_wu(o, (uint64_t)x << 1 ^ (uint64_t)(x >> 63)); }
static void dtp_wf(WJBuf *o, int *last, int id, int type) { const uint8_t c = (uint8_t)((id - *last) << 4 | type); wjb_put(o, &c, 1); *last = id; }      /* the numbers never lie more than 15 apart here */
static void dtp_wi(WJBuf *o, int *last, int id, int type, int64_t x) { dtp_wf(o, last, id, type); dtp_wz(o, x); }
static void dtp_wl(WJBuf *o, int type, uint64_t n) { const uint8_t c = (uint8_t)((n < 15 ? n : 15) << 4 | (uint64_t)type); wjb_put(o, &c, 1); if (n >= 15) dtp_wu(o, n); }
static void dtp_w0(WJBuf *o) { wjb_put(o, "", 1); }                   /* the end of a struct */
static int dtp_save(VcolData *v, const DtaForm *f, DtaOut *o, char *err, size_t errlen) {
    const DtpFile *q = v->pq; const uint8_t *p = v->map.p; W5Val *val = (W5Val *)edit_xcalloc((q->n + 1ull) * sizeof *val); uint32_t *col = (uint32_t *)edit_xcalloc((q->n + 1ull) * 4); WJBuf groups = {NULL, 0, 0}, raw = {NULL, 0, 0}, small = {NULL, 0, 0}, b = {NULL, 0, 0}; uint64_t n = 0, rows = 0, ngroups = 0; int rc = VU_OK, more; W5ScanOpt so; memset(&so, 0, sizeof so);
    W5Many *t = f->none ? NULL : w5set_open(f->table, 2, err, errlen); W5Scan *sc = NULL; if (!t && !f->none) rc = dta_e(err);
    if (!rc && t && w5set_ncols(t) != f->n) rc = vu_fail(err, errlen, VU_E_SCHEMA, "the columns of a Parquet file cannot be changed here, but the table has others now");
    for (uint32_t k = 0; k < f->n && !rc && t; k++) { const int64_t c = w5set_find_name(t, (const uint8_t *)f->c[k].name, (uint32_t)strlen(f->c[k].name)); if (c < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "column '%.200s' is gone from the table", f->c[k].name); else col[k] = (uint32_t)c; }
    so.cols = col; so.nc = f->n; so.batch_rows = 1u << 18; so.batch_bytes = 128u << 20; if (!rc && t && !(sc = w5scan_open_opt(t, &so, err, errlen))) rc = dta_e(err);
    if (!rc) wjb_put(&o->b, "PAR1", 4);
    while (!rc && sc && (more = w5scan_next(sc, val, &n, err, errlen)) != 0) {
        if (more < 0) { rc = dta_e(err); break; }
        int64_t total = 0; int l1 = 0; const uint64_t was = groups.n; dtp_wf(&groups, &l1, 1, 9); dtp_wl(&groups, 12, q->n);
        for (uint32_t k = 0; k < q->n && !rc; k++) {
            const DtpCol *c = &q->c[k]; const int codec = c->codec == 7 ? 1 : c->codec < 0 ? 0 : c->codec; raw.n = small.n = b.n = 0; if (!dta_kind_ok(f->c[k].is, w5set_dtype(t, col[k]), &val[k])) { rc = vu_fail(err, errlen, VU_E_SCHEMA, "column '%.200s' has another type in the table now", c->name); break; }
            if (!c->need) { const uint64_t g = (n + 7) / 8; dtp_wu(&b, g << 1 | 1); for (uint64_t z = 0; z < g; z++) { uint8_t x = 0; for (uint64_t j = 0; j < 8 && 8 * z + j < n; j++) x |= (uint8_t)(!dta_isnull(&val[k], 8 * z + j) << j); wjb_put(&b, &x, 1); } dxz_le(&raw, b.n, 4); wjb_put(&raw, b.p, b.n); }
            uint8_t bits = 0; int nb = 0;
            for (uint64_t r = 0; r < n && !rc; r++) {
                if (dta_isnull(&val[k], r)) { if (c->need) rc = vu_fail(err, errlen, VU_E_DATA, "row %llu, column '%.200s': this column cannot be empty", VU_U(rows + r), c->name); continue; }
                if (c->phys == DTP_BOOL) { bits |= (uint8_t)((val[k].data[r] != 0) << nb); if (++nb == 8) { wjb_put(&raw, &bits, 1); bits = 0; nb = 0; } continue; }
                char why[240]; if ((rc = dtp_put(c, &val[k], r, &raw, why, sizeof why))) rc = vu_fail(err, errlen, rc, "row %llu, column '%.200s': %s", VU_U(rows + r), c->name, why);
            }
            if (nb) wjb_put(&raw, &bits, 1);
            if (!rc && raw.n > 1u << 30) rc = vu_fail(err, errlen, VU_E_LIMIT, "column '%.200s' has values too large to be written", c->name);
            if (!rc && dtp_pack(codec, raw.n ? raw.p : (const uint8_t *)"", raw.n, &small)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%.200s' cannot be packed as it was", c->name);
            if (rc) break;
            const uint64_t at = o->at + o->b.n; int l2 = 0, l3 = 0; b.n = 0; dtp_wi(&b, &l2, 1, 5, 0); dtp_wi(&b, &l2, 2, 5, (int64_t)raw.n); dtp_wi(&b, &l2, 3, 5, (int64_t)small.n); dtp_wf(&b, &l2, 5, 12); dtp_wi(&b, &l3, 1, 5, (int64_t)n); dtp_wi(&b, &l3, 2, 5, 0); dtp_wi(&b, &l3, 3, 5, 3); dtp_wi(&b, &l3, 4, 5, 3); dtp_w0(&b); dtp_w0(&b);
            wjb_put(&o->b, b.p, b.n); if (small.n) wjb_put(&o->b, small.p, small.n);
            l2 = l3 = 0; dtp_wi(&groups, &l2, 2, 6, (int64_t)at); dtp_wf(&groups, &l2, 3, 12); dtp_wi(&groups, &l3, 1, 5, c->phys); dtp_wf(&groups, &l3, 2, 9); dtp_wl(&groups, 5, 2); dtp_wz(&groups, 0); dtp_wz(&groups, 3); dtp_wf(&groups, &l3, 3, 9); dtp_wl(&groups, 8, 1); dtp_wu(&groups, strlen(c->name)); vu_s(&groups, c->name);
            dtp_wi(&groups, &l3, 4, 5, codec); dtp_wi(&groups, &l3, 5, 6, (int64_t)n); dtp_wi(&groups, &l3, 6, 6, (int64_t)(raw.n + b.n)); dtp_wi(&groups, &l3, 7, 6, (int64_t)(small.n + b.n)); dtp_wi(&groups, &l3, 9, 6, (int64_t)at); dtp_w0(&groups); dtp_w0(&groups); total += (int64_t)(raw.n + b.n);
            rc = dta_flush(o, 1u << 20, err, errlen);
        }
        dtp_wi(&groups, &l1, 2, 6, total); dtp_wi(&groups, &l1, 3, 6, (int64_t)n); dtp_w0(&groups); if (rc) groups.n = was;
        ngroups++; rows += n; for (uint32_t k = 0; k < f->n; k++) w5v_free(&val[k]);
    }
    if (!rc) {
        int l = 0; b.n = 0; dtp_wi(&b, &l, 1, 5, q->version ? q->version : 1); dtp_wf(&b, &l, 2, 9); wjb_put(&b, p + q->schema.at, q->schema.n); dtp_wi(&b, &l, 3, 6, (int64_t)rows); dtp_wf(&b, &l, 4, 9); dtp_wl(&b, 12, ngroups); if (groups.n) wjb_put(&b, groups.p, groups.n);
        if (q->notes.n) { dtp_wf(&b, &l, 5, 9); wjb_put(&b, p + q->notes.at, q->notes.n); }
        dtp_wf(&b, &l, 6, 8); dtp_wu(&b, 4); vu_s(&b, "vcol"); if (q->orders.n) { dtp_wf(&b, &l, 7, 9); wjb_put(&b, p + q->orders.at, q->orders.n); }
        dtp_w0(&b); wjb_put(&o->b, b.p, b.n); dxz_le(&o->b, b.n, 4); wjb_put(&o->b, "PAR1", 4);
    }
    if (sc) w5scan_close(sc);
    if (t) w5set_close(t);
    free(val); free(col); free(groups.p); free(raw.p); free(small.p); free(b.p); return rc;
}
