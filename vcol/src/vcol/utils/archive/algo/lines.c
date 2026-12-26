/* algo/lines.c: texts made of similar lines, such as logs: the parts that are always the same once, the parts that change as columns (design section 8.1; archive.h part 8). To be included
 * by vcol.c before archive.c; compiled by itself it is empty.
 * STATE: compiled and tested 2026-12-25 in .dmp/.compressions/archive_test. Part of vcol.c since 2026-12-26, not compiled there yet; archive.c calls it. It follows phase0/proto/lines.py, which was measured: five logs became 22 to 66 % smaller than with xz -9e.
 *
 * WHAT A PATTERN IS: a run of letters and digits (ASCII) that holds a digit is a field, everything else in a line is fixed. Lines with the same fixed bytes have the same pattern. What has
 *   fewer than VAL_LEAST lines, or is too long, or holds a zero byte, is a plain line. Lines end with '\n'; a '\r' before it is a byte of the line like any other.
 * A FIELD, over all lines of its pattern, is the first of these that fits:
 *   the same everywhere     once, in the pattern
 *   a number                only when writing it out gives the same bytes: no zeros in front, or all of one width. As it is, or the difference to the line before when that is smaller
 *   few different values    each value once, and its number in each line
 *   else                    the bytes
 * STREAMS: columns of the same form stand one after another in one stream, pattern by pattern, so there are at most VAL_ROLES. An empty stream is left out.
 *   recipe        u32 number of streams, then a byte for each: what it is (VAL_R_*), rising
 *   VAL_R_PATTERN u8 1 (version), varint patterns, varint fields of all of them. Per pattern: varint lines, varint length, the fixed bytes with a zero for each field. Then per field u8 form:
 *                 SAME varint length, bytes; NUMBER u8 digits (0: no zeros in front), u8 bytes of a value; STEPS the same, varint first value; WORDS varint how many, varint their bytes;
 *                 BYTES varint their bytes. A varint has 7 bits per byte, the lowest first
 *   VAL_R_LINES   for each line the number of its pattern, 0: a plain one. In 1 byte with up to 255 patterns, else 2
 *   numbers       for a column of n values first the n lowest bytes, then the n next ones ...; steps are signed (two's complement)
 *   others        values that end with '\n'
 * VAL_JOIN trusts nothing: every length and number is tested, and it never writes behind out + n. Whether the bytes are the right ones is what the check of the content is for.
 * FOR THE CALLER: the text is put together as a whole, so whoever wants one line pays for all of them: give long files in stretches that end after a '\n'. */
#ifndef VCOL_UTILS_INSIDE
typedef int val_lines_part_of_vcol_c;
#else
#include "../archive.h"

#define VAL_VERSION 1
#define VAL_LEAST 8u                                                  /* lines a pattern needs */
#define VAL_TEXT_LEAST 4096u                                          /* a shorter text is not worth a recipe */
#define VAL_TEXT_MOST (1ull << 30)
#define VAL_LINE_MOST 65536u
#define VAL_FIELDS_MOST 1024u                                         /* in a line */
#define VAL_PATTERNS_MOST 65535u
#define VAL_VALUE_END 1000000000000000000ull                          /* numbers have up to 18 digits */
#define VAL_NONE UINT32_MAX

enum { VAL_F_SAME, VAL_F_NUMBER, VAL_F_STEPS, VAL_F_WORDS, VAL_F_BYTES };      /* forms of a field */
enum { VAL_R_PATTERN, VAL_R_LINES, VAL_R_PLAIN, VAL_R_WORDS, VAL_R_BYTES, VAL_R_INDEX1, VAL_R_INDEX2, VAL_R_INDEX4, VAL_R_NUMBER1, VAL_R_NUMBER2, VAL_R_NUMBER4, VAL_R_NUMBER8,
       VAL_R_STEPS1, VAL_R_STEPS2, VAL_R_STEPS4, VAL_R_STEPS8, VAL_ROLES };
static const uint8_t val_kind[VAL_ROLES] = {VAL_PATTERN, VAL_INDEX, VAL_PLAIN, VAL_WORDS, VAL_TEXT, VAL_INDEX, VAL_INDEX, VAL_INDEX, VAL_NUMBER, VAL_NUMBER, VAL_NUMBER, VAL_NUMBER,
                                            VAL_TIME, VAL_TIME, VAL_TIME, VAL_TIME};

/* ================================================================ small things */

static inline uint32_t val_log(uint32_t size) { return size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3; }
static void val_put(WJBuf *b, uint64_t v) {
    uint8_t t[10];
    uint32_t n = 0;
    for (; v > 127; v >>= 7) t[n++] = (uint8_t)(v | 128);
    t[n++] = (uint8_t)v;
    wjb_put(b, t, n);
}
static void val_put1(WJBuf *b, uint32_t v) { const uint8_t c = (uint8_t)v; wjb_put(b, &c, 1); }
static int val_get(const uint8_t **p, const uint8_t *end, uint64_t *v) {      /* 1: read */
    *v = 0;
    for (uint32_t s = 0; s < 63 && *p < end; s += 7) { const uint8_t c = *(*p)++; *v |= (uint64_t)(c & 127) << s; if (c < 128) return 1; }
    return 0;
}
static inline int val_digit(uint8_t c) { return c >= '0' && c <= '9'; }
static inline int val_word(uint8_t c) { return val_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
/* the next field from *at on, before end -> 1, *at and *len are where it is; 0: there is none */
static inline int val_field(const uint8_t *p, uint32_t end, uint32_t *at, uint32_t *len) {
    for (uint32_t a = *at; a < end;) {
        if (!val_word(p[a])) { a++; continue; }
        uint32_t e = a;
        int digit = 0;
        for (; e < end && val_word(p[e]); e++) digit |= val_digit(p[e]);
        if (digit) { *at = a; *len = e - a; return 1; }
        a = e;
    }
    return 0;
}

void val_free(ValSplit *s) {
    if (!s) return;
    for (uint32_t k = 0; k < s->n; k++) free(s->s[k].p);
    free(s->s); free(s->recipe);
    memset(s, 0, sizeof *s);
}

/* ================================================================ text -> streams */

typedef struct { const uint8_t *p; WJBuf b[VAL_ROLES]; } ValOut;

/* the bytes of n values of `size` bytes: first the lowest of all of them */
static void val_planes(WJBuf *b, const uint64_t *v, uint64_t n, uint32_t size) {
    uint8_t *t = (uint8_t *)box_xmalloc((size_t)n * size);
    for (uint32_t j = 0; j < size; j++) for (uint64_t k = 0; k < n; k++) t[n * j + k] = (uint8_t)(v[k] >> 8 * j);
    wjb_put(b, t, n * size);
    free(t);
}
static int val_as_number(ValOut *o, const uint32_t *at, const uint32_t *len, uint64_t n) {      /* 1: done */
    int zeros = 0, widths = 0;
    for (uint64_t k = 0; k < n; k++) {
        if (len[k] > 18) return 0;
        for (uint32_t j = 0; j < len[k]; j++) if (!val_digit(o->p[at[k] + j])) return 0;
        zeros |= o->p[at[k]] == '0' && len[k] > 1;
        widths |= len[k] != len[0];
        if (zeros && widths) return 0;
    }
    uint64_t *v = (uint64_t *)box_xmalloc((size_t)n * 8), most = 0, up = 0, down = 0;      /* the longest step to either side */
    double all = 0, steps = 0;
    for (uint64_t k = 0; k < n; k++) {
        uint64_t x = 0;
        for (uint32_t j = 0; j < len[k]; j++) x = 10 * x + (uint64_t)(o->p[at[k] + j] - '0');
        v[k] = x;
        if (x > most) most = x;
        if (!k) continue;
        const uint64_t s = x >= v[k - 1] ? x - v[k - 1] : v[k - 1] - x;
        if (x >= v[k - 1]) { if (s > up) up = s; } else if (s > down) down = s;
        all += (double)x; steps += (double)s;
    }
    const int step = steps < all / 2;
    uint32_t size;
    if (step) {
        const uint64_t w = up >= down ? up : down - 1;                /* -128 fits into a byte, 128 does not */
        size = w < 1u << 7 ? 1 : w < 1u << 15 ? 2 : w < 1ull << 31 ? 4 : 8;
    } else size = most < 1u << 8 ? 1 : most < 1u << 16 ? 2 : most < 1ull << 32 ? 4 : 8;
    WJBuf *const m = &o->b[VAL_R_PATTERN];
    val_put1(m, step ? VAL_F_STEPS : VAL_F_NUMBER);
    val_put1(m, zeros ? len[0] : 0);
    val_put1(m, size);
    if (step) {
        val_put(m, v[0]);
        for (uint64_t k = n; --k;) v[k] -= v[k - 1];                  /* modulo 2^64: the lower bytes are the signed step */
        v[0] = 0;
    }
    val_planes(&o->b[(step ? VAL_R_STEPS1 : VAL_R_NUMBER1) + val_log(size)], v, n, size);
    free(v);
    return 1;
}
static int val_as_words(ValOut *o, const uint32_t *at, const uint32_t *len, uint64_t n) {       /* 1: done */
    W5Map m;
    w5map_init(&m);
    uint64_t *v = (uint64_t *)box_xmalloc((size_t)n * 8), k = 0;
    for (; k < n && m.n < n / 4 + 1; k++) v[k] = w5map_put(&m, o->p + at[k], len[k], NULL);     /* numbered as they come: the same on every machine */
    const int few = k == n && m.n < n / 4 + 1;
    if (few) {
        const uint32_t size = m.n <= 1u << 8 ? 1 : m.n <= 1u << 16 ? 2 : 4;
        WJBuf *const w = &o->b[VAL_R_WORDS];
        for (uint64_t e = 0; e < m.n; e++) { wjb_put(w, m.kb + m.ko[e], m.ko[e + 1] - m.ko[e]); val_put1(w, '\n'); }
        val_put1(&o->b[VAL_R_PATTERN], VAL_F_WORDS);
        val_put(&o->b[VAL_R_PATTERN], m.n);
        val_put(&o->b[VAL_R_PATTERN], m.kn + m.n);
        val_planes(&o->b[VAL_R_INDEX1 + val_log(size)], v, n, size);
    }
    free(v);
    w5map_free(&m);
    return few;
}
static void val_column(ValOut *o, const uint32_t *at, const uint32_t *len, uint64_t n) {
    WJBuf *const m = &o->b[VAL_R_PATTERN];
    uint64_t same = 1;
    while (same < n && len[same] == len[0] && !memcmp(o->p + at[same], o->p + at[0], len[0])) same++;
    if (same == n) { val_put1(m, VAL_F_SAME); val_put(m, len[0]); wjb_put(m, o->p + at[0], len[0]); return; }
    if (val_as_number(o, at, len, n) || val_as_words(o, at, len, n)) return;
    uint64_t bytes = 0;
    for (uint64_t k = 0; k < n; k++) { wjb_put(&o->b[VAL_R_BYTES], o->p + at[k], len[k]); val_put1(&o->b[VAL_R_BYTES], '\n'); bytes += len[k] + 1u; }
    val_put1(m, VAL_F_BYTES);
    val_put(m, bytes);
}

int val_split(const uint8_t *p, uint64_t n, ValSplit *out, char *err, size_t errlen) {
    VU_ERR;
    if (!out || (n && !p)) return vu_fail(err, errlen, VU_E_ARG, "no text, or no place for its streams");
    memset(out, 0, sizeof *out);
    if (n < VAL_TEXT_LEAST || n > VAL_TEXT_MOST || memchr(p, 0, n < 65536 ? (size_t)n : 65536)) return 1;

    /* the lines, and the pattern of each */
    uint64_t nl = 1;
    for (const uint8_t *q = p; (q = (const uint8_t *)memchr(q, '\n', (size_t)(p + n - q))) != NULL; q++) nl++;
    uint32_t *start = (uint32_t *)box_xmalloc((size_t)(nl + 1) * 4);  /* line k: start[k] .. start[k + 1] - 1, where its '\n' is */
    uint32_t *pat = (uint32_t *)box_xmalloc((size_t)nl * 4);
    uint32_t *lines = NULL;                                           /* of each pattern */
    uint64_t room = 0, at = 0;
    W5Map m;
    WJBuf key = {0};
    w5map_init(&m);
    for (uint64_t k = 0; k < nl; k++) {
        const uint8_t *e = (const uint8_t *)memchr(p + at, '\n', (size_t)(n - at));
        const uint32_t end = (uint32_t)(e ? (uint64_t)(e - p) : n);
        start[k] = (uint32_t)at;
        pat[k] = VAL_NONE;
        if (end - at <= VAL_LINE_MOST && !memchr(p + at, 0, (size_t)(end - at))) {
            uint32_t a = (uint32_t)at, len, from = a, nf = 0;
            for (key.n = 0; nf <= VAL_FIELDS_MOST && val_field(p, end, &a, &len); from = a += len, nf++) { wjb_put(&key, p + from, a - from); val_put1(&key, 0); }
            if (nf <= VAL_FIELDS_MOST) {
                int added;
                wjb_put(&key, p + from, end - from);
                const uint64_t x = w5map_put(&m, key.p, key.n, &added);
                if (x == room) {
                    const uint64_t more = room ? 2 * room : 1024;
                    uint32_t *q = (uint32_t *)box_xmalloc((size_t)more * 4);
                    if (room) memcpy(q, lines, (size_t)room * 4);
                    free(lines);
                    lines = q; room = more;
                }
                if (added) lines[x] = 0;
                lines[x]++;
                pat[k] = (uint32_t)x;
            }
        }
        at = (uint64_t)end + 1;
    }
    start[nl] = (uint32_t)(n + 1);
    free(key.p);

    /* those with enough lines get the numbers 1, 2, .. in the order they came; the lines of each in one row */
    uint32_t np = 0;
    uint32_t *num = (uint32_t *)box_xcalloc((size_t)(m.n + 1) * 4), *of = (uint32_t *)box_xmalloc((VAL_PATTERNS_MOST + 1) * 4);
    uint64_t *first = (uint64_t *)box_xcalloc((VAL_PATTERNS_MOST + 2) * 8), nfields = 0, most = 0, in = 0;
    for (uint64_t x = 0; x < m.n && np < VAL_PATTERNS_MOST; x++) {
        if (lines[x] < VAL_LEAST) continue;
        of[np] = (uint32_t)x; num[x] = ++np;
        first[np] = first[np - 1] + lines[x];
        if (lines[x] > most) most = lines[x];
        for (uint64_t q = m.ko[x]; q < m.ko[x + 1]; q++) nfields += !m.kb[q];
    }
    for (uint64_t k = 0; k < nl; k++) { pat[k] = pat[k] == VAL_NONE ? 0 : num[pat[k]]; if (pat[k]) in += start[k + 1] - start[k]; }
    free(num); free(lines);
    int rc = in < n / 2;                                              /* most of it would stay as it is */
    ValOut o;
    memset(&o, 0, sizeof o);
    o.p = p;
    if (!rc) {
        uint32_t *row = (uint32_t *)box_xmalloc((size_t)first[np] * 4), *a = (uint32_t *)box_xmalloc((size_t)most * 4), *len = (uint32_t *)box_xmalloc((size_t)most * 4);
        uint64_t *fill = (uint64_t *)box_xmalloc((size_t)np * 8);
        memcpy(fill, first, (size_t)np * 8);
        for (uint64_t k = 0; k < nl; k++) {
            if (pat[k]) row[fill[pat[k] - 1]++] = (uint32_t)k;
            else wjb_put(&o.b[VAL_R_PLAIN], p + start[k], start[k + 1] - start[k] - 1u), val_put1(&o.b[VAL_R_PLAIN], '\n');
            const uint8_t id[2] = {(uint8_t)pat[k], (uint8_t)(pat[k] >> 8)};
            wjb_put(&o.b[VAL_R_LINES], id, np < 256 ? 1 : 2);
        }
        free(fill);
        WJBuf *const b = &o.b[VAL_R_PATTERN];
        val_put1(b, VAL_VERSION); val_put(b, np); val_put(b, nfields);
        for (uint32_t x = 0; x < np; x++) {
            const uint64_t from = m.ko[of[x]], size = m.ko[of[x] + 1] - from, rows = first[x + 1] - first[x];
            const uint32_t *r = row + first[x];
            uint32_t nf = 0;
            val_put(b, rows); val_put(b, size); wjb_put(b, m.kb + from, size);
            for (uint64_t q = 0; q < size; q++) nf += !m.kb[from + q];
            for (uint64_t k = 0; k < rows; k++) { a[k] = start[r[k]]; len[k] = 0; }
            for (uint32_t f = 0; f < nf; f++) {                       /* all lines of a pattern have the same fields */
                for (uint64_t k = 0; k < rows; k++) { a[k] += len[k]; val_field(p, start[r[k] + 1] - 1u, &a[k], &len[k]); }
                val_column(&o, a, len, rows);
            }
        }
        free(row); free(a); free(len);
    }
    free(start); free(pat); free(of); free(first);
    w5map_free(&m);

    if (!rc) {
        out->s = (ValStream *)box_xcalloc(VAL_ROLES * sizeof *out->s);
        out->recipe = (uint8_t *)box_xcalloc(4 + VAL_ROLES);
        for (uint32_t k = 0; k < VAL_ROLES; k++) {
            if (!o.b[k].n) continue;
            out->s[out->n] = (ValStream){o.b[k].p, o.b[k].n, val_kind[k]};
            out->recipe[4 + out->n++] = (uint8_t)k;
            o.b[k].p = NULL;
        }
        out->recipe[0] = (uint8_t)out->n;                             /* u32, the lowest byte first; the others are 0 */
        out->nrecipe = 4 + (uint64_t)out->n;

        /* nothing is stored that does not come back as it was */
        VacBytes s[VAL_ROLES];
        for (uint32_t k = 0; k < out->n; k++) s[k] = (VacBytes){out->s[k].p, out->s[k].n};
        uint8_t *back = (uint8_t *)box_xmalloc((size_t)n);
        rc = val_join(s, out->n, out->recipe, out->nrecipe, back, n, err, errlen);
        if (!rc && memcmp(back, p, (size_t)n)) rc = VU_E_OTHER;
        if (rc) rc = vu_fail(err, errlen, VU_E_OTHER, "line patterns did not give the same text again: it has to be stored as it is");
        free(back);
    }
    for (uint32_t k = 0; k < VAL_ROLES; k++) free(o.b[k].p);
    if (rc) val_free(out);
    return rc;
}

/* ================================================================ streams -> text */

typedef struct {
    const uint8_t *fixed; uint32_t nfixed;                            /* the bytes in front of the field */
    uint8_t form, digits, size;
    const uint8_t *p, *end;                                           /* SAME: the value; NUMBER, STEPS, WORDS: the column; BYTES: what is left of it */
    const uint8_t *word; const uint32_t *ends; uint64_t nword;        /* WORDS: word k ends before ends[k], where its '\n' is */
    uint64_t before;                                                  /* STEPS: the value of the line before */
} ValField;
typedef struct { uint64_t rows, at; uint64_t field; uint32_t nfield, ntail; const uint8_t *tail; } ValPattern;
typedef struct { VacBytes s[VAL_ROLES]; uint64_t used[VAL_ROLES]; } ValIn;

static const uint8_t *val_take(ValIn *in, uint32_t role, uint64_t n) {      /* the next n bytes of a stream, NULL: there are not so many */
    if (n > in->s[role].n - in->used[role] || !in->s[role].p) return NULL;
    const uint8_t *p = in->s[role].p + in->used[role];
    in->used[role] += n;
    return p;
}
static inline uint64_t val_at(const ValField *f, uint64_t rows, uint64_t r) {
    uint64_t v = 0;
    for (uint32_t j = 0; j < f->size; j++) v |= (uint64_t)f->p[rows * j + r] << 8 * j;
    return v;
}
/* one field of the pattern stream. ends: room for the words, *nends of it is used */
static int val_open_field(ValIn *in, const uint8_t **q, const uint8_t *end, uint64_t rows, ValField *f, uint32_t *ends, uint64_t *nends) {      /* 1: it is good */
    uint64_t v;
    if (*q >= end) return 0;
    f->form = *(*q)++;
    switch (f->form) {
    case VAL_F_SAME:
        if (!val_get(q, end, &v) || v > (uint64_t)(end - *q)) return 0;
        f->p = *q; *q += v; f->end = *q;
        return 1;
    case VAL_F_NUMBER: case VAL_F_STEPS:
        if (end - *q < 2) return 0;
        f->digits = *(*q)++; f->size = *(*q)++;
        if (f->digits > 18 || (f->size != 1 && f->size != 2 && f->size != 4 && f->size != 8)) return 0;
        if (f->form == VAL_F_STEPS && (!val_get(q, end, &f->before) || f->before >= VAL_VALUE_END)) return 0;
        return (f->p = val_take(in, (f->form == VAL_F_STEPS ? VAL_R_STEPS1 : VAL_R_NUMBER1) + val_log(f->size), rows * f->size)) != NULL;
    case VAL_F_WORDS: {
        if (!val_get(q, end, &f->nword) || !val_get(q, end, &v) || !f->nword || f->nword > v) return 0;
        if (!(f->word = val_take(in, VAL_R_WORDS, v))) return 0;
        f->ends = ends + *nends;                                      /* a word has a '\n' at least: there is room for as many as the stream has bytes */
        const uint8_t *w = f->word, *const stop = w + v;
        for (uint64_t k = 0; k < f->nword; k++) {
            const uint8_t *e = w < stop ? (const uint8_t *)memchr(w, '\n', (size_t)(stop - w)) : NULL;
            if (!e) return 0;
            ends[(*nends)++] = (uint32_t)(e - f->word);
            w = e + 1;
        }
        f->size = f->nword <= 1u << 8 ? 1 : f->nword <= 1u << 16 ? 2 : 4;
        return w == stop && (f->p = val_take(in, VAL_R_INDEX1 + val_log(f->size), rows * f->size)) != NULL;
    }
    case VAL_F_BYTES:
        if (!val_get(q, end, &v) || !(f->p = val_take(in, VAL_R_BYTES, v))) return 0;
        f->end = f->p + v;
        return 1;
    default: return 0;
    }
}

#define VAL_BAD(why) do { rc = vu_fail(err, errlen, VU_E_CORRUPT, "line patterns: %s", why); goto done; } while (0)
#define VAL_COPY(from, len) do { const uint64_t m_ = (len); if (m_ > n - w) VAL_BAD("the text is longer than it should be"); if (m_) memcpy(out + w, from, (size_t)m_); w += m_; } while (0)
int val_join(const VacBytes *stream, uint32_t nstream, const uint8_t *recipe, uint64_t nrecipe, uint8_t *out, uint64_t n, char *err, size_t errlen) {
    VU_ERR;
    if ((n && !out) || (nstream && !stream) || !recipe) return vu_fail(err, errlen, VU_E_ARG, "no streams, no recipe, or no place for the text");
    ValIn in;
    ValPattern *pat = NULL;
    ValField *field = NULL;
    uint32_t *ends = NULL;
    uint64_t np = 0, nf = 0, w = 0, nends = 0, v;
    int rc = VU_OK;
    memset(&in, 0, sizeof in);
    if (nrecipe < 4 || nstream > VAL_ROLES || nrecipe != 4 + (uint64_t)nstream || box_g32(recipe) != nstream) VAL_BAD("the recipe is damaged");
    for (uint32_t k = 0; k < nstream; k++) {
        const uint8_t role = recipe[4 + k];
        if (role >= VAL_ROLES || (k && role <= recipe[3 + k])) VAL_BAD("the recipe is damaged");
        if (!stream[k].p || !stream[k].n || stream[k].n >= UINT32_MAX) VAL_BAD("a stream has a wrong size");
        in.s[role] = stream[k];
    }

    /* the patterns, and where the columns of their fields begin */
    const uint8_t *q = in.s[VAL_R_PATTERN].p, *const end = q ? q + in.s[VAL_R_PATTERN].n : NULL;
    if (!q) VAL_BAD("there are no patterns");
    if (*q++ != VAL_VERSION) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "line patterns of a version that this library does not know"); goto done; }
    if (!val_get(&q, end, &np) || !val_get(&q, end, &nf) || np > VAL_PATTERNS_MOST || np > (uint64_t)(end - q) || nf > (uint64_t)(end - q)) VAL_BAD("the patterns are damaged");
    const uint32_t wide = np < 256 ? 1 : 2;
    const uint8_t *const id = in.s[VAL_R_LINES].p;
    const uint64_t nl = in.s[VAL_R_LINES].n / wide;
    if (!nl || in.s[VAL_R_LINES].n % wide) VAL_BAD("the numbers of the patterns are damaged");
    pat = (ValPattern *)box_xcalloc((size_t)(np + 1) * sizeof *pat);
    field = (ValField *)box_xcalloc((size_t)(nf + 1) * sizeof *field);
    ends = (uint32_t *)box_xmalloc((size_t)(in.s[VAL_R_WORDS].n + 1) * 4);
    uint64_t have = 0;
    for (uint64_t k = 0; k < np; k++) {
        ValPattern *x = &pat[k];
        if (!val_get(&q, end, &x->rows) || !val_get(&q, end, &v) || !x->rows || x->rows > nl || v > (uint64_t)(end - q)) VAL_BAD("a pattern is damaged");
        const uint8_t *t = q, *const stop = q + v, *z;
        x->field = have;
        while (t < stop && (z = (const uint8_t *)memchr(t, 0, (size_t)(stop - t))) != NULL) {
            if (have == nf) VAL_BAD("a pattern has too many fields");
            field[have].fixed = t; field[have++].nfixed = (uint32_t)(z - t);
            t = z + 1;
        }
        x->tail = t; x->ntail = (uint32_t)(stop - t);
        x->nfield = (uint32_t)(have - x->field);
        q = stop;
        for (uint64_t f = x->field; f < have; f++) if (!val_open_field(&in, &q, end, x->rows, &field[f], ends, &nends)) VAL_BAD("a field is damaged");
    }
    if (have != nf || q != end) VAL_BAD("the patterns are damaged");

    /* line by line */
    const uint8_t *plain = in.s[VAL_R_PLAIN].p, *const plain_end = plain ? plain + in.s[VAL_R_PLAIN].n : NULL;
    for (uint64_t k = 0; k < nl; k++) {
        if (k) VAL_COPY("\n", 1);
        const uint32_t x = wide == 1 ? id[k] : id[2 * k] | (uint32_t)id[2 * k + 1] << 8;
        if (!x) {
            const uint8_t *e = plain < plain_end ? (const uint8_t *)memchr(plain, '\n', (size_t)(plain_end - plain)) : NULL;
            if (!e) VAL_BAD("a plain line is missing");
            VAL_COPY(plain, (uint64_t)(e - plain));
            plain = e + 1;
            continue;
        }
        if (x > np || pat[x - 1].at == pat[x - 1].rows) VAL_BAD("a line has a pattern that is not there");
        ValPattern *const t = &pat[x - 1];
        const uint64_t r = t->at++;
        for (ValField *f = field + t->field, *const last = f + t->nfield; f < last; f++) {
            VAL_COPY(f->fixed, f->nfixed);
            switch (f->form) {
            case VAL_F_SAME: VAL_COPY(f->p, (uint64_t)(f->end - f->p)); break;
            case VAL_F_WORDS: {
                const uint64_t i = val_at(f, t->rows, r);
                if (i >= f->nword) VAL_BAD("a value is not in its list");
                const uint32_t a = i ? f->ends[i - 1] + 1 : 0;
                VAL_COPY(f->word + a, f->ends[i] - a);
                break;
            }
            case VAL_F_BYTES: {
                const uint8_t *e = f->p < f->end ? (const uint8_t *)memchr(f->p, '\n', (size_t)(f->end - f->p)) : NULL;
                if (!e) VAL_BAD("a value is missing");
                VAL_COPY(f->p, (uint64_t)(e - f->p));
                f->p = e + 1;
                break;
            }
            default: {
                v = val_at(f, t->rows, r);
                if (f->form == VAL_F_STEPS) {
                    const uint64_t sign = 1ull << (8 * f->size - 1);
                    v = f->before += r ? (v ^ sign) - sign : 0;       /* the first value stands in the pattern */
                }
                if (v >= VAL_VALUE_END) VAL_BAD("a number is too large");
                uint32_t d = 1;
                for (uint64_t y = v; y >= 10; y /= 10) d++;
                if (f->digits) { if (d > f->digits) VAL_BAD("a number has too many digits"); d = f->digits; }
                if (d > n - w) VAL_BAD("the text is longer than it should be");
                for (uint32_t j = d; j--; v /= 10) out[w + j] = (uint8_t)('0' + v % 10);
                w += d;
            }
            }
        }
        VAL_COPY(t->tail, t->ntail);
    }
    if (w != n) VAL_BAD("the text is shorter than it should be");
    if (plain != plain_end) VAL_BAD("plain lines are left");
    for (uint64_t k = 0; k < np; k++) if (pat[k].at != pat[k].rows) VAL_BAD("a pattern has lines that do not come");
done:
    free(pat); free(field); free(ends);
    return rc;
}
#undef VAL_COPY
#undef VAL_BAD
#endif
