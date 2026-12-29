/* pb.c: Protocol Buffers, only what the messages of vcolnet.proto and app.proto need. Reading: nothing is believed. A length is compared with what is left, a number has at most ten bytes, fields that
 * are not known are skipped, groups are refused; one error, and the rest of the message is empty. */
#ifdef VCOL_UTILS_INSIDE
/* ---- writing */
static void pb_n(WJBuf *o, uint64_t v) { uint8_t b[10]; int n = 0; while (v > 127) { b[n++] = (uint8_t)(v | 128); v >>= 7; } b[n++] = (uint8_t)v; wjb_put(o, b, (uint64_t)n); }
static uint64_t pb_zig(int64_t v) { return (uint64_t)v << 1 ^ (uint64_t)(v >> 63); }
static void pb_num(WJBuf *o, uint32_t f, uint64_t v) { pb_n(o, (uint64_t)f << 3); pb_n(o, v); }
static void pb_int(WJBuf *o, uint32_t f, int64_t v) { pb_num(o, f, pb_zig(v)); }
static void pb_raw(WJBuf *o, uint32_t f, const void *p, uint64_t n) { pb_n(o, (uint64_t)f << 3 | 2); pb_n(o, n); if (n) wjb_put(o, p, n); }
static void pb_str(WJBuf *o, uint32_t f, const char *s) { pb_raw(o, f, s, strlen(s)); }
static void pb_dbl(WJBuf *o, uint32_t f, double d) { pb_n(o, (uint64_t)f << 3 | 1); wjb_put(o, &d, 8); }
/* a message in a message: its length is written when it ends, always in five bytes, which every reader takes */
static uint64_t pb_open(WJBuf *o, uint32_t f) { static const uint8_t z[5]; pb_n(o, (uint64_t)f << 3 | 2); wjb_put(o, z, 5); return o->n; }
static void pb_shut(WJBuf *o, uint64_t at) { uint64_t n = o->n - at; uint8_t *p = o->p + at - 5; for (int k = 0; k < 5; k++, n >>= 7) p[k] = (uint8_t)((n & 127) | (k < 4 ? 128 : 0)); }

/* ---- reading */
typedef struct { const uint8_t *p, *end; int bad; uint32_t f, w; uint64_t v; const uint8_t *s; } PbIn;      /* f, w: field and its form; v: number, or length of the bytes at s */
static uint64_t pb_get(PbIn *r) {
    uint64_t v = 0;
    for (int k = 0; k < 10 && r->p < r->end; k++) { const uint8_t b = *r->p++; if (k == 9 && b > 1) break; v |= (uint64_t)(b & 127) << 7 * k; if (!(b & 128)) return v; }
    r->bad = 1; r->p = r->end; return 0;
}
static int pb_next(PbIn *r) {                                         /* 0: that was all, or it is bad */
    if (r->p >= r->end) return 0;
    const uint64_t t = pb_get(r);
    r->f = (uint32_t)(t >> 3); r->w = (uint32_t)t & 7; r->s = NULL; r->v = 0;
    if (r->bad || !r->f || t >> 32) { r->bad = 1; return 0; }
    if (r->w == 0) r->v = pb_get(r);
    else if (r->w == 1 || r->w == 5) { const size_t n = r->w == 1 ? 8 : 4; if ((size_t)(r->end - r->p) < n) r->bad = 1; else { memcpy(&r->v, r->p, n); r->p += n; } }
    else if (r->w == 2) { r->v = pb_get(r); if (r->v > (uint64_t)(r->end - r->p)) r->bad = 1; else { r->s = r->p; r->p += r->v; } }
    else r->bad = 1;
    if (r->bad) r->p = r->end;
    return !r->bad;
}
static int64_t pb_zag(uint64_t v) { return (int64_t)(v >> 1) ^ -(int64_t)(v & 1); }
static PbIn pb_in(const uint8_t *p, uint64_t n) { PbIn r; memset(&r, 0, sizeof r); r.p = p ? p : (const uint8_t *)""; r.end = r.p + (p ? n : 0); return r; }

/* a Value as a parameter of a command: texts stay where they are. 0, -1 */
static int pb_cell(const uint8_t *p, uint64_t n, VdbCell *c) {
    PbIn r = pb_in(p, n);
    memset(c, 0, sizeof *c);
    while (pb_next(&r)) {
        static const uint8_t form[9] = {0, 0, 0, 1, 2, 2, 2, 2, 2}, type[9] = {0, VDB_T_BOOL, VDB_T_INT, VDB_T_FLOAT, VDB_T_DECIMAL, VDB_T_DATE, VDB_T_TEXT, VDB_T_BYTES, VDB_T_JSON};
        if (r.f > 8) continue;
        if (r.w != form[r.f]) return -1;
        memset(c, 0, sizeof *c); c->type = type[r.f];
        if (r.f == 1) c->i = r.v != 0; else if (r.f == 2) c->i = pb_zag(r.v); else if (r.f == 3) memcpy(&c->f, &r.v, 8); else { c->p = (const char *)r.s; c->n = r.v; }
        if (r.f > 3 && r.f != 7 && !vk()->utf8(r.s, r.v)) return -1;
    }
    return r.bad ? -1 : 0;
}

/* ---- results */
static int pb_text_ok(const VdbCell *c) { return c->type == VDB_T_BYTES || !c->n || vk()->utf8((const uint8_t *)c->p, c->n); }
static void pb_value(WJBuf *o, uint32_t f, const VdbCell *c) {
    const uint64_t at = pb_open(o, f);
    if (c->type == VDB_T_BOOL) pb_num(o, 1, c->i != 0);
    else if (c->type == VDB_T_INT) pb_int(o, 2, c->i);
    else if (c->type == VDB_T_FLOAT) pb_dbl(o, 3, c->f);
    else if (c->type != VDB_T_NULL) pb_raw(o, pb_text_ok(c) ? (uint32_t)c->type : 7, c->p, c->n);      /* the types of cells have the numbers of these fields */
    pb_shut(o, at);
}
static int pb_column(WJBuf *o, VdbResult *s, uint32_t col, uint64_t from, uint64_t n) {
    const uint64_t begin = o->n; int type = VDB_T_NULL, mixed = 0; uint64_t nulls = 0;
    uint8_t *bit = (uint8_t *)edit_xcalloc((size_t)n / 8 + 1);
    for (int again = 0; again < 2; again++) {
        uint64_t in = 0, list = 0;
        o->n = begin; const uint64_t at = pb_open(o, 2);
        type = mixed ? 9 : VDB_T_NULL;
        const uint64_t place = o->n; pb_num(o, 1, 0);                 /* the type: one byte, written at the end */
        nulls = 0; memset(bit, 0, (size_t)n / 8 + 1);
        for (uint64_t k = 0; k < n; k++) {
            const VdbCell *c = vdb_result_cell(s, from + k, col);
            if (!c) { free(bit); return -1; }
            if (c->type == VDB_T_NULL) { bit[k >> 3] |= (uint8_t)(1 << (k & 7)); nulls++; }
            if (mixed) { if (!in) in = pb_open(o, 8); pb_value(o, 1, c); continue; }
            if (c->type != VDB_T_NULL && type == VDB_T_NULL) {        /* the first value says what the column is; the nulls before it get their entries now */
                type = c->type;
                in = pb_open(o, type == VDB_T_BOOL ? 3 : type == VDB_T_INT ? 4 : type == VDB_T_FLOAT ? 5 : type == VDB_T_BYTES ? 7 : 6);
                if (type <= VDB_T_FLOAT) list = pb_open(o, 1);
                static const uint8_t z[8];
                for (uint64_t q = 0; q < k; q++) if (type <= VDB_T_FLOAT) wjb_put(o, z, type == VDB_T_FLOAT ? 8 : 1); else pb_raw(o, 1, NULL, 0);
            }
            if (type == VDB_T_NULL) continue;
            if (c->type != VDB_T_NULL && (c->type != type || !pb_text_ok(c))) { mixed = 1; break; }
            if (type == VDB_T_FLOAT) { const double d = c->type == VDB_T_NULL ? 0 : c->f; wjb_put(o, &d, 8); }
            else if (type <= VDB_T_INT) pb_n(o, c->type == VDB_T_NULL ? 0 : type == VDB_T_BOOL ? c->i != 0 : pb_zig(c->i));
            else pb_raw(o, 1, c->type == VDB_T_NULL ? NULL : c->p, c->type == VDB_T_NULL ? 0 : c->n);
        }
        if (mixed && !again) continue;
        if (list) pb_shut(o, list);
        if (in) pb_shut(o, in);
        if (nulls) pb_raw(o, 2, bit, (n + 7) / 8);
        o->p[place + 1] = (uint8_t)type;
        pb_shut(o, at);
        break;
    }
    free(bit);
    return 0;
}
/* rows from .. of s, count at most, as one Batch in field f: about 1 MiB, or one row. How many it has, -1: out of memory */
static int64_t pb_batch(WJBuf *o, uint32_t f, VdbResult *s, uint64_t from, uint64_t count) {
    const uint64_t rows = vdb_result_rows(s), begin = o->n; const uint32_t nc = vdb_result_cols(s);
    uint64_t n = from >= rows ? 0 : rows - from < count ? rows - from : count; if (n > 4096) n = 4096;
    for (;;) {
        const uint64_t at = pb_open(o, f);
        pb_num(o, 1, n);
        for (uint32_t k = 0; k < nc; k++) { if (pb_column(o, s, k, from, n)) return -1; if (n > 1 && o->n - at > 4u << 20) break; }
        if (from) pb_num(o, 3, from);
        pb_shut(o, at);
        const uint64_t size = o->n - at;
        if (n <= 1 || size <= 1u << 20) return (int64_t)n;
        const uint64_t less = n * (1u << 20) / size; n = less < n / 2 ? (less ? less : 1) : n / 2;
        o->n = begin;
    }
}
static void pb_head(WJBuf *o, uint32_t f, const VdbResult *s) { const uint64_t at = pb_open(o, f); for (uint32_t k = 0; k < vdb_result_cols(s); k++) pb_str(o, 1, vdb_result_name(s, k)); pb_num(o, 2, vdb_result_rows(s)); pb_shut(o, at); }
static void pb_tail(WJBuf *o, uint32_t f, const VdbResult *s) { const uint64_t at = pb_open(o, f); if (vdb_result_changed(s)) pb_num(o, 1, vdb_result_changed(s)); if (vdb_result_last_id(s)) pb_int(o, 2, vdb_result_last_id(s)); if (*vdb_result_notice(s)) pb_str(o, 3, vdb_result_notice(s)); pb_shut(o, at); }
#endif
