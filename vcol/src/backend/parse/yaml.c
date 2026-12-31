/* parse/yaml.c: YAML text to the same nodes. Part of vcol.c, which includes it. */

/* YAML text -> the flat nodes of w5json.h, as Python's yaml.safe_load (PyYAML 6, YAML 1.1) followed by json.dumps would see it.
 * The scanner, parser and composer follow PyYAML's (same tokens, simple keys, indentation and errors); the constructor follows
 * SafeConstructor, merge keys included. What JSON cannot hold is refused: dates, binary, sets, ordered maps, other tags,
 * several documents, recursive structures, collections as keys. Keys that are not strings are written as json.dumps writes them.
 * Nesting is limited to 1000 levels and alias expansion to 10 million nodes (and 256 MiB of text). */

#define MAXDEPTH 1000
#define MAXEXPAND 10000000ull
#define MAXEXPTEXT (256ull << 20)
#define PAD 16

/* ---------------------------------------------------------------- helpers (as in w5json.c) */

static inline void *wy_grow(void *p, uint64_t *cap, uint64_t need, size_t size) {
    if (need <= *cap) return p;
    uint64_t c = *cap ? *cap : 64;
    while (c < need) c *= 2;
    void *q = realloc(p, c * size);
    if (!q) { fputs("vcol: out of memory\n", stderr); abort(); }
    *cap = c;
    return q;
}
static inline uint64_t wy_add(WJDoc *d, uint8_t t) {
    d->node = (WJNode *)wy_grow(d->node, &d->cap, d->nnode + 1, sizeof *d->node);
    WJNode *q = &d->node[d->nnode];
    memset(q, 0, sizeof *q);
    q->t = t;
    q->end = d->nnode + 1;
    return d->nnode++;
}
static inline uint64_t wy_text(WJDoc *d, const void *p, uint64_t n) {
    d->text = (uint8_t *)wy_grow(d->text, &d->tcap, d->ntext + n + 1, 1);
    if (n) memcpy(d->text + d->ntext, p, n);
    d->ntext += n;
    return d->ntext - n;
}
/* the length of a valid UTF-8 sequence at p (no surrogates, shortest form), 0: not valid */
static inline int wy_seq(const uint8_t *p, const uint8_t *e) {
    uint8_t c = *p;
    if (c < 0x80) return 1;
    int n = c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
    if (!n || e - p < n) return 0;
    for (int k = 1; k < n; k++) if ((p[k] & 0xC0) != 0x80) return 0;
    if (c == 0xE0 && p[1] < 0xA0) return 0;
    if (c == 0xED && p[1] >= 0xA0) return 0;
    if (c == 0xF0 && p[1] < 0x90) return 0;
    if (c == 0xF4 && p[1] >= 0x90) return 0;
    return n;
}

/* ---------------------------------------------------------------- state */

enum { K_STREAM_START, K_STREAM_END, K_DIRECTIVE, K_DOC_START, K_DOC_END, K_BSEQ, K_BMAP, K_BEND, K_FSEQ, K_FSEQ_END, K_FMAP,
       K_FMAP_END, K_BENTRY, K_FENTRY, K_KEY, K_VALUE, K_ALIAS, K_ANCHOR, K_TAG, K_SCALAR };
typedef struct {
    uint8_t k, plain, dir, major1, handle;      /* dir: 1 %YAML, 2 %TAG, 0 another directive */
    uint64_t line, col;
    uint64_t a, n;                              /* scalar text, anchor or alias name, tag suffix, %TAG prefix (in the arena) */
    uint64_t ha, hn;                            /* tag handle, %TAG handle */
} Tok;
typedef struct { uint64_t tok, index, line, col; int required, present; } SKey;

/* tags */
enum { T_NULL, T_BOOL, T_INT, T_FLOAT, T_STR, T_SEQ, T_MAP, T_MERGE, T_VALUE, T_TIMESTAMP, T_BINARY, T_OMAP, T_PAIRS, T_SET, T_YAML,
       T_OTHER, T_NONSPEC };
enum { N_SCALAR, N_SEQ, N_MAP };
typedef struct { uint8_t t, nanc; int64_t i; double f; uint64_t a, n; uint32_t node; } KV;   /* a constructed scalar */
enum { V_NULL, V_FALSE, V_TRUE, V_INT, V_BIG, V_FLOAT, V_STR, V_DATE };
typedef struct {
    uint8_t kind, tag, built, emitted, busy;
    uint64_t a, n;                              /* scalar text in the arena */
    uint64_t ident;                             /* which Python string object the value is (merge keys compare by identity) */
    uint32_t *v; uint32_t nv, cv;               /* sequence: items; mapping: key, value, key, value ... */
    KV kv;                                      /* a scalar as made */
    uint32_t *ek, *ev; uint32_t ne;             /* a mapping as made: the dict's key nodes and value nodes */
} YN;
typedef struct { uint64_t a, n, pa, pn; } YamlHandle;
typedef struct { uint64_t a, n; uint32_t node; } Anchor;

typedef struct {
    WJDoc *d;
    jmp_buf jb;
    uint32_t *b; uint64_t n, ptr, line, col;    /* the text as code points, PAD zeros after it */
    uint8_t *ar; uint64_t na, car;              /* arena: UTF-8 of scalars, names, tags */
    uint32_t *tmp; uint64_t ntmp, ctmp;         /* code points waiting to be added (breaks, spaces) */
    Tok *tq; uint64_t th, tt, ctq, taken;       /* token queue th..tt */
    int done, allow;
    int64_t flow, indent; int64_t *ind; uint64_t nind, cind;
    SKey *sk; uint64_t csk; int64_t skhi;
    YN *nd; uint64_t nn, cnd;
    Anchor *an; uint64_t nan_, can; uint32_t *atab; uint64_t asize;
    YamlHandle *hd; uint64_t nhd, chd;
    int depth;
    uint32_t *queue; uint64_t nqueue, cqueue;     /* collections made but not filled yet */
    uint64_t expn, expt;
    WJBuf kb;
} Y;

static inline void die(Y *y, const char *fmt, ...) {
    if (!y->d->err[0]) {
        char m[100];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(m, sizeof m, fmt, ap);
        va_end(ap);
        snprintf(y->d->err, sizeof y->d->err, "YAML: %s (line %llu, column %llu)", m, (unsigned long long)y->line + 1, (unsigned long long)y->col + 1);
    }
    longjmp(y->jb, 1);
}
static inline int cfail(Y *y, const char *fmt, ...) {
    if (!y->d->err[0]) {
        char m[120];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(m, sizeof m, fmt, ap);
        va_end(ap);
        snprintf(y->d->err, sizeof y->d->err, "YAML: %s", m);
    }
    return -1;
}

/* ---------------------------------------------------------------- reader */

static inline uint32_t pk(const Y *y, uint64_t k) { return y->b[y->ptr + k]; }
static inline void fwd(Y *y, uint64_t k) {
    while (k--) {
        uint32_t c = y->b[y->ptr++];
        if (c == '\n' || c == 0x85 || c == 0x2028 || c == 0x2029 || (c == '\r' && y->b[y->ptr] != '\n')) { y->line++; y->col = 0; }
        else if (c != 0xFEFF) y->col++;
    }
}
static inline int is_br(uint32_t c) { return c == '\r' || c == '\n' || c == 0x85 || c == 0x2028 || c == 0x2029; }
static inline int is_bz(uint32_t c) { return c == 0 || is_br(c); }
static inline int is_sbz(uint32_t c) { return c == ' ' || is_bz(c); }
static inline int is_bbz(uint32_t c) { return c == '\t' || is_sbz(c); }
static inline int is_dig(uint32_t c) { return c >= '0' && c <= '9'; }
static inline int is_hex(uint32_t c) { return is_dig(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static inline int is_name(uint32_t c) { return is_dig(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_'; }
static inline int hexv(uint32_t c) { return c <= '9' ? (int)(c - '0') : c >= 'a' ? (int)(c - 'a' + 10) : (int)(c - 'A' + 10); }

static inline uint32_t slb(Y *y) {                     /* scan_line_break: '\n', U+2028, U+2029 or 0 */
    uint32_t c = pk(y, 0);
    if (c == '\r' || c == '\n' || c == 0x85) { fwd(y, c == '\r' && pk(y, 1) == '\n' ? 2 : 1); return '\n'; }
    if (c == 0x2028 || c == 0x2029) { fwd(y, 1); return c; }
    return 0;
}
static inline int doc_sep(const Y *y) {                /* '---' or '...' followed by a blank or the end */
    uint32_t a = pk(y, 0);
    return (a == '-' || a == '.') && pk(y, 1) == a && pk(y, 2) == a && is_bbz(pk(y, 3));
}

/* ---------------------------------------------------------------- arena */

static inline void aput(Y *y, uint32_t c) {
    y->ar = (uint8_t *)wy_grow(y->ar, &y->car, y->na + 4, 1);
    uint8_t *b = y->ar + y->na;
    if (c < 0x80) { b[0] = (uint8_t)c; y->na += 1; }
    else if (c < 0x800) { b[0] = (uint8_t)(0xC0 | c >> 6); b[1] = (uint8_t)(0x80 | (c & 63)); y->na += 2; }
    else if (c < 0x10000) { b[0] = (uint8_t)(0xE0 | c >> 12); b[1] = (uint8_t)(0x80 | (c >> 6 & 63)); b[2] = (uint8_t)(0x80 | (c & 63)); y->na += 3; }
    else { b[0] = (uint8_t)(0xF0 | c >> 18); b[1] = (uint8_t)(0x80 | (c >> 12 & 63)); b[2] = (uint8_t)(0x80 | (c >> 6 & 63)); b[3] = (uint8_t)(0x80 | (c & 63)); y->na += 4; }
}
static inline void abytes(Y *y, const void *p, uint64_t n) {
    y->ar = (uint8_t *)wy_grow(y->ar, &y->car, y->na + n + 1, 1);
    if (n) memcpy(y->ar + y->na, p, n);
    y->na += n;
}
static inline void aprefix(Y *y, uint64_t len) { for (uint64_t k = 0; k < len; k++) aput(y, pk(y, k)); fwd(y, len); }   /* prefix(len), forward(len) */
static inline void tput(Y *y, uint32_t c) { y->tmp = (uint32_t *)wy_grow(y->tmp, &y->ctmp, y->ntmp + 1, 4); y->tmp[y->ntmp++] = c; }
static inline void tflush(Y *y) { for (uint64_t k = 0; k < y->ntmp; k++) aput(y, y->tmp[k]); y->ntmp = 0; }

/* ---------------------------------------------------------------- tokens */

static inline Tok *tins(Y *y, uint64_t pos, int k, uint64_t line, uint64_t col) {   /* insert at queue position pos */
    if (y->th == y->tt) y->th = y->tt = 0;
    y->tq = (Tok *)wy_grow(y->tq, &y->ctq, y->tt + 1, sizeof *y->tq);
    uint64_t at = y->th + pos;
    memmove(y->tq + at + 1, y->tq + at, (y->tt - at) * sizeof *y->tq);
    y->tt++;
    Tok *t = &y->tq[at];
    memset(t, 0, sizeof *t);
    t->k = (uint8_t)k; t->line = line; t->col = col;
    return t;
}
static inline Tok *tpush(Y *y, int k) { return tins(y, y->tt - y->th, k, y->line, y->col); }

static inline uint64_t next_sk(const Y *y) {
    uint64_t m = UINT64_MAX;
    for (int64_t l = 0; l <= y->skhi; l++) if (y->sk[l].present && y->sk[l].tok < m) m = y->sk[l].tok;
    return m;
}
static inline void stale(Y *y) {
    for (int64_t l = 0; l <= y->skhi; l++) {
        SKey *s = &y->sk[l];
        if (s->present && (s->line != y->line || y->ptr - s->index > 1024)) {
            if (s->required) die(y, "while scanning a simple key: could not find expected ':'");
            s->present = 0;
        }
    }
}
static inline void remove_sk(Y *y) {
    if (y->flow <= y->skhi && y->sk[y->flow].present) {
        if (y->sk[y->flow].required) die(y, "while scanning a simple key: could not find expected ':'");
        y->sk[y->flow].present = 0;
    }
}
static inline void save_sk(Y *y) {
    int required = !y->flow && y->indent == (int64_t)y->col;
    if (y->allow) {
        remove_sk(y);
        y->sk = (SKey *)wy_grow(y->sk, &y->csk, (uint64_t)y->flow + 1, sizeof *y->sk);
        for (int64_t l = y->skhi + 1; l <= y->flow; l++) y->sk[l].present = 0;
        if (y->flow > y->skhi) y->skhi = y->flow;
        SKey *s = &y->sk[y->flow];
        s->tok = y->taken + (y->tt - y->th); s->required = required; s->index = y->ptr; s->line = y->line; s->col = y->col; s->present = 1;
    }
}
static inline void unwind(Y *y, int64_t col) {
    if (y->flow) return;
    while (y->indent > col) { y->indent = y->ind[--y->nind]; tpush(y, K_BEND); }
}
static inline int add_indent(Y *y, int64_t col) {
    if (y->indent < col) {
        y->ind = (int64_t *)wy_grow(y->ind, &y->cind, y->nind + 1, sizeof *y->ind);
        y->ind[y->nind++] = y->indent;
        y->indent = col;
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- scanning */

static inline void scan_to_next(Y *y) {
    if (y->ptr == 0 && pk(y, 0) == 0xFEFF) fwd(y, 1);
    for (;;) {
        while (pk(y, 0) == ' ') fwd(y, 1);
        if (pk(y, 0) == '#') while (!is_bz(pk(y, 0))) fwd(y, 1);
        if (slb(y)) { if (!y->flow) y->allow = 1; }
        else break;
    }
}
static inline void tag_handle(Y *y, uint64_t *a, uint64_t *n) {
    if (pk(y, 0) != '!') die(y, "expected '!'");
    uint64_t len = 1;
    uint32_t c = pk(y, 1);
    if (c != ' ') {
        while (is_name(c)) c = pk(y, ++len);
        if (c != '!') { fwd(y, len); die(y, "expected '!'"); }
        len++;
    }
    *a = y->na; aprefix(y, len); *n = y->na - *a;
}
static inline int uri_ch(uint32_t c) { return (c < 0x80 && is_name(c) && c != '-' && c != '_') || (c && c < 0x80 && strchr("-;/?:@&=+$,_.!~*'()[]%", (int)c)); }
static inline void tag_uri(Y *y, uint64_t *a, uint64_t *n) {
    *a = y->na;
    int any = 0;
    uint64_t len = 0;
    uint32_t c = pk(y, 0);
    while (uri_ch(c)) {
        if (c == '%') {
            aprefix(y, len); len = 0; any = 1;
            uint8_t bytes[64]; uint64_t nb = 0, start = y->na;
            while (pk(y, 0) == '%') {
                fwd(y, 1);
                if (!is_hex(pk(y, 0)) || !is_hex(pk(y, 1))) die(y, "expected URI escape sequence of 2 hexadecimal numbers");
                bytes[nb++] = (uint8_t)(hexv(pk(y, 0)) << 4 | hexv(pk(y, 1)));
                fwd(y, 2);
                if (nb == sizeof bytes) { abytes(y, bytes, nb); nb = 0; }
            }
            abytes(y, bytes, nb);
            if (!wj_utf8(y->ar + start, y->na - start)) die(y, "a URI escape is not UTF-8");
        } else len++;
        c = pk(y, len);
    }
    if (len) { aprefix(y, len); any = 1; }
    if (!any) die(y, "expected URI");
    *n = y->na - *a;
}
static inline void scan_directive(Y *y) {
    Tok t; memset(&t, 0, sizeof t);
    t.k = K_DIRECTIVE; t.line = y->line; t.col = y->col;
    fwd(y, 1);
    uint64_t len = 0;
    while (is_name(pk(y, len))) len++;
    if (!len) die(y, "while scanning a directive: expected alphabetic or numeric character");
    int isyaml = len == 4 && pk(y, 0) == 'Y' && pk(y, 1) == 'A' && pk(y, 2) == 'M' && pk(y, 3) == 'L';
    int istag = len == 3 && pk(y, 0) == 'T' && pk(y, 1) == 'A' && pk(y, 2) == 'G';
    fwd(y, len);
    if (!is_sbz(pk(y, 0))) die(y, "while scanning a directive: expected alphabetic or numeric character");
    if (isyaml) {
        t.dir = 1;
        while (pk(y, 0) == ' ') fwd(y, 1);
        for (int part = 0; part < 2; part++) {
            if (!is_dig(pk(y, 0))) die(y, "while scanning a directive: expected a digit");
            uint64_t l = 0, nz = 0, first = 0;
            while (is_dig(pk(y, l))) { if (pk(y, l) != '0') { if (!nz) first = pk(y, l); nz++; } l++; }
            if (part == 0) t.major1 = nz == 1 && first == '1';
            fwd(y, l);
            if (part == 0) { if (pk(y, 0) != '.') die(y, "while scanning a directive: expected a digit or '.'"); fwd(y, 1); }
        }
        if (!is_sbz(pk(y, 0))) die(y, "while scanning a directive: expected a digit or ' '");
    } else if (istag) {
        t.dir = 2;
        while (pk(y, 0) == ' ') fwd(y, 1);
        tag_handle(y, &t.ha, &t.hn);
        if (pk(y, 0) != ' ') die(y, "while scanning a directive: expected ' '");
        while (pk(y, 0) == ' ') fwd(y, 1);
        tag_uri(y, &t.a, &t.n);
        if (!is_sbz(pk(y, 0))) die(y, "while scanning a directive: expected ' '");
    } else
        while (!is_bz(pk(y, 0))) fwd(y, 1);
    while (pk(y, 0) == ' ') fwd(y, 1);
    if (pk(y, 0) == '#') while (!is_bz(pk(y, 0))) fwd(y, 1);
    if (!is_bz(pk(y, 0))) die(y, "while scanning a directive: expected a comment or a line break");
    slb(y);
    *tpush(y, K_DIRECTIVE) = t;
}
static inline void scan_anchor(Y *y, int k) {
    uint64_t line = y->line, col = y->col;
    fwd(y, 1);
    uint64_t len = 0;
    while (is_name(pk(y, len))) len++;
    if (!len) die(y, "while scanning an anchor or alias: expected alphabetic or numeric character");
    uint64_t a = y->na;
    aprefix(y, len);
    uint32_t c = pk(y, 0);
    if (!is_bbz(c) && !(c < 0x80 && strchr("?:,]}%@`", (int)c))) die(y, "while scanning an anchor or alias: expected alphabetic or numeric character");
    Tok *t = tins(y, y->tt - y->th, k, line, col);
    t->a = a; t->n = y->na - a;
}
static inline void scan_tag(Y *y) {
    uint64_t line = y->line, col = y->col, a, n, ha = 0, hn = 0;
    int handle = 0;
    uint32_t c = pk(y, 1);
    if (c == '<') {
        fwd(y, 2);
        tag_uri(y, &a, &n);
        if (pk(y, 0) != '>') die(y, "while parsing a tag: expected '>'");
        fwd(y, 1);
    } else if (is_bbz(c)) {
        a = y->na; aput(y, '!'); n = 1;
        fwd(y, 1);
    } else {
        uint64_t len = 1;
        int use = 0;
        while (!is_sbz(c)) { if (c == '!') { use = 1; break; } c = pk(y, ++len); }
        handle = 1;
        if (use) tag_handle(y, &ha, &hn);
        else { ha = y->na; aput(y, '!'); hn = 1; fwd(y, 1); }
        tag_uri(y, &a, &n);
    }
    if (!is_sbz(pk(y, 0))) die(y, "while scanning a tag: expected ' '");
    Tok *t = tins(y, y->tt - y->th, K_TAG, line, col);
    t->a = a; t->n = n; t->handle = (uint8_t)handle; t->ha = ha; t->hn = hn;
}
static inline void block_breaks(Y *y, int64_t ind) {   /* scan_block_scalar_breaks -> y->tmp */
    y->ntmp = 0;
    while ((int64_t)y->col < ind && pk(y, 0) == ' ') fwd(y, 1);
    while (is_br(pk(y, 0))) {
        tput(y, slb(y));
        while ((int64_t)y->col < ind && pk(y, 0) == ' ') fwd(y, 1);
    }
}
static inline void wy_scan_block(Y *y, int folded) {
    uint64_t line = y->line, col = y->col;
    fwd(y, 1);
    int chomp = -1, inc = 0;                    /* chomp: -1 clip, 0 strip, 1 keep */
    uint32_t c = pk(y, 0);
    if (c == '+' || c == '-') {
        chomp = c == '+';
        fwd(y, 1); c = pk(y, 0);
        if (is_dig(c)) { inc = (int)(c - '0'); if (!inc) die(y, "expected indentation indicator in the range 1-9, but found 0"); fwd(y, 1); }
    } else if (is_dig(c)) {
        inc = (int)(c - '0');
        if (!inc) die(y, "expected indentation indicator in the range 1-9, but found 0");
        fwd(y, 1); c = pk(y, 0);
        if (c == '+' || c == '-') { chomp = c == '+'; fwd(y, 1); }
    }
    if (!is_sbz(pk(y, 0))) die(y, "while scanning a block scalar: expected chomping or indentation indicators");
    while (pk(y, 0) == ' ') fwd(y, 1);
    if (pk(y, 0) == '#') while (!is_bz(pk(y, 0))) fwd(y, 1);
    if (!is_bz(pk(y, 0))) die(y, "while scanning a block scalar: expected a comment or a line break");
    slb(y);
    int64_t min = y->indent + 1, ind;
    if (min < 1) min = 1;
    if (!inc) {
        int64_t max = 0;
        y->ntmp = 0;
        while (pk(y, 0) == ' ' || is_br(pk(y, 0))) {
            if (pk(y, 0) != ' ') tput(y, slb(y));
            else { fwd(y, 1); if ((int64_t)y->col > max) max = (int64_t)y->col; }
        }
        ind = min > max ? min : max;
    } else {
        ind = min + inc - 1;
        block_breaks(y, ind);
    }
    uint64_t a = y->na;
    uint32_t lb = 0;
    while ((int64_t)y->col == ind && pk(y, 0) != 0) {
        tflush(y);
        int lead = pk(y, 0) != ' ' && pk(y, 0) != '\t';
        uint64_t len = 0;
        while (!is_bz(pk(y, len))) len++;
        aprefix(y, len);
        lb = slb(y);
        block_breaks(y, ind);
        if ((int64_t)y->col == ind && pk(y, 0) != 0) {
            if (folded && lb == '\n' && lead && pk(y, 0) != ' ' && pk(y, 0) != '\t') { if (!y->ntmp) aput(y, ' '); }
            else if (lb) aput(y, lb);
        } else break;
    }
    if (chomp != 0 && lb) aput(y, lb);
    if (chomp == 1) tflush(y);
    y->ntmp = 0;
    Tok *t = tins(y, y->tt - y->th, K_SCALAR, line, col);
    t->a = a; t->n = y->na - a;
}
static inline void flow_breaks(Y *y) {                 /* scan_flow_scalar_breaks: appends to y->tmp */
    for (;;) {
        if (doc_sep(y)) die(y, "while scanning a quoted scalar: found unexpected document separator");
        while (pk(y, 0) == ' ' || pk(y, 0) == '\t') fwd(y, 1);
        if (is_br(pk(y, 0))) tput(y, slb(y));
        else return;
    }
}
static inline void scan_flow_scalar(Y *y, int dbl) {
    uint64_t line = y->line, col = y->col;
    uint32_t quote = pk(y, 0);
    fwd(y, 1);
    uint64_t a = y->na;
    for (;;) {
        /* non-spaces */
        for (;;) {
            uint64_t len = 0;
            for (uint32_t c; (c = pk(y, len)) != '\'' && c != '"' && c != '\\' && !is_bbz(c);) len++;
            if (len) aprefix(y, len);
            uint32_t c = pk(y, 0);
            if (!dbl && c == '\'' && pk(y, 1) == '\'') { aput(y, '\''); fwd(y, 2); }
            else if ((dbl && c == '\'') || (!dbl && (c == '"' || c == '\\'))) { aput(y, c); fwd(y, 1); }
            else if (dbl && c == '\\') {
                fwd(y, 1);
                c = pk(y, 0);
                static const char from[] = "0abt\tnvfre \"\\/N_LP";
                static const uint32_t to[] = {0, 7, 8, 9, 9, 10, 11, 12, 13, 27, 32, '"', '\\', '/', 0x85, 0xA0, 0x2028, 0x2029};
                const char *f = c && c < 0x80 ? strchr(from, (int)c) : NULL;
                if (f) { aput(y, to[f - from]); fwd(y, 1); }
                else if (c == 'x' || c == 'u' || c == 'U') {
                    int len2 = c == 'x' ? 2 : c == 'u' ? 4 : 8;
                    fwd(y, 1);
                    uint64_t code = 0;
                    for (int k = 0; k < len2; k++) {
                        if (!is_hex(pk(y, (uint64_t)k))) die(y, "while scanning a double-quoted scalar: expected escape sequence of %d hexadecimal numbers", len2);
                        code = code << 4 | (uint64_t)hexv(pk(y, (uint64_t)k));
                    }
                    if (code > 0x10FFFF) die(y, "an escape is past U+10FFFF");
                    aput(y, (uint32_t)code);
                    fwd(y, (uint64_t)len2);
                } else if (is_br(c)) {
                    slb(y);
                    y->ntmp = 0;
                    flow_breaks(y);
                    tflush(y);
                } else die(y, "while scanning a double-quoted scalar: found unknown escape character");
            } else break;
        }
        if (pk(y, 0) == quote) break;
        /* spaces */
        uint64_t len = 0;
        while (pk(y, len) == ' ' || pk(y, len) == '\t') len++;
        uint64_t ws = y->ptr;
        fwd(y, len);
        uint32_t c = pk(y, 0);
        if (c == 0) die(y, "while scanning a quoted scalar: found unexpected end of stream");
        if (is_br(c)) {
            uint32_t lb = slb(y);
            y->ntmp = 0;
            flow_breaks(y);
            if (lb != '\n') aput(y, lb);
            else if (!y->ntmp) aput(y, ' ');
            tflush(y);
        } else for (uint64_t k = 0; k < len; k++) aput(y, y->b[ws + k]);
    }
    fwd(y, 1);
    Tok *t = tins(y, y->tt - y->th, K_SCALAR, line, col);
    t->a = a; t->n = y->na - a;
}
/* scan_plain_spaces: 0 = None, else the chunks are in y->tmp (maybe empty: returns 1 with ntmp 0 -> "not spaces") */
static inline int plain_spaces(Y *y) {
    y->ntmp = 0;
    uint64_t len = 0;
    while (pk(y, len) == ' ') len++;
    fwd(y, len);
    uint32_t c = pk(y, 0);
    if (is_br(c)) {
        uint32_t lb = slb(y);
        y->allow = 1;
        if (doc_sep(y)) return 0;
        uint64_t nb = 0;
        uint32_t *brk = NULL; uint64_t cb = 0;
        while (pk(y, 0) == ' ' || is_br(pk(y, 0))) {
            if (pk(y, 0) == ' ') fwd(y, 1);
            else {
                brk = (uint32_t *)wy_grow(brk, &cb, nb + 1, 4);
                brk[nb++] = slb(y);
                if (doc_sep(y)) { free(brk); return 0; }
            }
        }
        if (lb != '\n') tput(y, lb);
        else if (!nb) tput(y, ' ');
        for (uint64_t k = 0; k < nb; k++) tput(y, brk[k]);
        free(brk);
    } else
        for (uint64_t k = 0; k < len; k++) tput(y, ' ');
    return 1;
}
static inline void scan_plain(Y *y) {
    uint64_t line = y->line, col = y->col;
    int64_t ind = y->indent + 1;
    uint64_t a = y->na;
    y->ntmp = 0;
    for (;;) {
        if (pk(y, 0) == '#') break;
        uint64_t len = 0;
        for (;;) {
            uint32_t c = pk(y, len);
            if (is_bbz(c)) break;
            if (c == ':') {
                uint32_t e = pk(y, len + 1);
                if (is_bbz(e) || (y->flow && (e == ',' || e == '[' || e == ']' || e == '{' || e == '}'))) break;
            }
            if (y->flow && (c == ',' || c == '?' || c == '[' || c == ']' || c == '{' || c == '}')) break;
            len++;
        }
        if (!len) break;
        y->allow = 0;
        tflush(y);
        aprefix(y, len);
        int sp = plain_spaces(y);
        if (!sp || !y->ntmp || pk(y, 0) == '#' || (!y->flow && (int64_t)y->col < ind)) break;
    }
    y->ntmp = 0;
    Tok *t = tins(y, y->tt - y->th, K_SCALAR, line, col);
    t->a = a; t->n = y->na - a; t->plain = 1;
}
static inline int check_plain(const Y *y) {
    uint32_t c = pk(y, 0);
    int special = is_bbz(c) || (c < 0x80 && strchr("-?:,[]{}#&*!|>'\"%@`", (int)c));
    return !special || (!is_bbz(pk(y, 1)) && (c == '-' || (!y->flow && (c == '?' || c == ':'))));
}
static inline void fetch_more(Y *y) {
    scan_to_next(y);
    stale(y);
    unwind(y, (int64_t)y->col);
    uint32_t c = pk(y, 0);
    if (c == 0) {
        unwind(y, -1);
        remove_sk(y);
        y->allow = 0;
        for (int64_t l = 0; l <= y->skhi; l++) y->sk[l].present = 0;
        tpush(y, K_STREAM_END);
        y->done = 1;
        return;
    }
    if (c == '%' && y->col == 0) { unwind(y, -1); remove_sk(y); y->allow = 0; scan_directive(y); return; }
    if ((c == '-' || c == '.') && y->col == 0 && doc_sep(y)) {
        unwind(y, -1); remove_sk(y); y->allow = 0;
        tpush(y, c == '-' ? K_DOC_START : K_DOC_END);
        fwd(y, 3);
        return;
    }
    if (c == '[' || c == '{') {
        save_sk(y);
        y->flow++;
        y->allow = 1;
        tpush(y, c == '[' ? K_FSEQ : K_FMAP);
        fwd(y, 1);
        return;
    }
    if (c == ']' || c == '}') {
        remove_sk(y);
        y->flow--;
        y->allow = 0;
        tpush(y, c == ']' ? K_FSEQ_END : K_FMAP_END);
        fwd(y, 1);
        return;
    }
    if (c == ',') { y->allow = 1; remove_sk(y); tpush(y, K_FENTRY); fwd(y, 1); return; }
    if (c == '-' && is_bbz(pk(y, 1))) {
        if (!y->flow) {
            if (!y->allow) die(y, "sequence entries are not allowed here");
            if (add_indent(y, (int64_t)y->col)) tpush(y, K_BSEQ);
        }
        y->allow = 1;
        remove_sk(y);
        tpush(y, K_BENTRY);
        fwd(y, 1);
        return;
    }
    if (c == '?' && (y->flow || is_bbz(pk(y, 1)))) {
        if (!y->flow) {
            if (!y->allow) die(y, "mapping keys are not allowed here");
            if (add_indent(y, (int64_t)y->col)) tpush(y, K_BMAP);
        }
        y->allow = !y->flow;
        remove_sk(y);
        tpush(y, K_KEY);
        fwd(y, 1);
        return;
    }
    if (c == ':' && (y->flow || is_bbz(pk(y, 1)))) {
        if (y->flow <= y->skhi && y->sk[y->flow].present) {
            SKey s = y->sk[y->flow];
            y->sk[y->flow].present = 0;
            tins(y, s.tok - y->taken, K_KEY, s.line, s.col);
            if (!y->flow && add_indent(y, (int64_t)s.col)) tins(y, s.tok - y->taken, K_BMAP, s.line, s.col);
            y->allow = 0;
        } else {
            if (!y->flow) {
                if (!y->allow) die(y, "mapping values are not allowed here");
                if (add_indent(y, (int64_t)y->col)) tpush(y, K_BMAP);
            }
            y->allow = !y->flow;
            remove_sk(y);
        }
        tpush(y, K_VALUE);
        fwd(y, 1);
        return;
    }
    if (c == '*' || c == '&') { save_sk(y); y->allow = 0; scan_anchor(y, c == '*' ? K_ALIAS : K_ANCHOR); return; }
    if (c == '!') { save_sk(y); y->allow = 0; scan_tag(y); return; }
    if ((c == '|' || c == '>') && !y->flow) { y->allow = 1; remove_sk(y); wy_scan_block(y, c == '>'); return; }
    if (c == '\'' || c == '"') { save_sk(y); y->allow = 0; scan_flow_scalar(y, c == '"'); return; }
    if (check_plain(y)) { save_sk(y); y->allow = 0; scan_plain(y); return; }
    die(y, "found character U+%04X that cannot start any token", (unsigned)c);
}
static inline int need_more(Y *y) {
    if (y->done) return 0;
    if (y->th == y->tt) return 1;
    stale(y);
    return next_sk(y) == y->taken;
}
static inline const Tok *peek(Y *y) { while (need_more(y)) fetch_more(y); return &y->tq[y->th]; }
static inline int chk(Y *y, int k) { return peek(y)->k == k; }
static inline Tok get(Y *y) { Tok t = *peek(y); y->th++; y->taken++; return t; }

/* ---------------------------------------------------------------- resolving */

static inline int eqs(const uint8_t *s, uint64_t n, const char *w) { return strlen(w) == n && !memcmp(s, w, n); }
static inline int seg60(const uint8_t *s, uint64_t n, uint64_t *i) {       /* :[0-5]?[0-9] */
    if (*i + 1 < n && s[*i] >= '0' && s[*i] <= '5' && is_dig(s[*i + 1])) { *i += 2; return 1; }
    if (*i < n && is_dig(s[*i])) { *i += 1; return 1; }
    return 0;
}
static inline int m_float(const uint8_t *s, uint64_t n) {
    if (!n) return 0;
    if (n == 4 && s[0] == '.' && (eqs(s + 1, 3, "nan") || eqs(s + 1, 3, "NaN") || eqs(s + 1, 3, "NAN"))) return 1;
    uint64_t j = s[0] == '-' || s[0] == '+', i;
    if (n - j == 4 && s[j] == '.' && (eqs(s + j + 1, 3, "inf") || eqs(s + j + 1, 3, "Inf") || eqs(s + j + 1, 3, "INF"))) return 1;
    if (s[0] == '.') {
        i = 1;
        if (i >= n || !is_dig(s[i])) return 0;
        while (i < n && (is_dig(s[i]) || s[i] == '_')) i++;
        goto exp;
    }
    i = j;
    if (i >= n || !is_dig(s[i])) return 0;
    while (i < n && (is_dig(s[i]) || s[i] == '_')) i++;
    if (i < n && s[i] == '.') {
        i++;
        while (i < n && (is_dig(s[i]) || s[i] == '_')) i++;
        goto exp;
    }
    if (i < n && s[i] == ':') {
        while (i < n && s[i] == ':') { i++; if (!seg60(s, n, &i)) return 0; }
        if (i >= n || s[i] != '.') return 0;
        i++;
        while (i < n && (is_dig(s[i]) || s[i] == '_')) i++;
        return i == n;
    }
    return 0;
exp:
    if (i == n) return 1;
    if (s[i] != 'e' && s[i] != 'E') return 0;
    i++;
    if (i >= n || (s[i] != '-' && s[i] != '+')) return 0;
    i++;
    if (i >= n || !is_dig(s[i])) return 0;
    while (i < n && is_dig(s[i])) i++;
    return i == n;
}
static inline int m_int(const uint8_t *s, uint64_t n) {
    uint64_t j = n && (s[0] == '-' || s[0] == '+'), i;
    if (j >= n) return 0;
    if (s[j] == '0' && j + 1 < n && (s[j + 1] == 'b' || s[j + 1] == 'x')) {
        int hex = s[j + 1] == 'x';
        i = j + 2;
        if (i >= n) return 0;
        for (; i < n; i++) if (!(s[i] == '_' || (hex ? is_hex(s[i]) : (s[i] == '0' || s[i] == '1')))) return 0;
        return 1;
    }
    if (s[j] == '0') {
        for (i = j + 1; i < n; i++) if (!(s[i] == '_' || (s[i] >= '0' && s[i] <= '7'))) return 0;
        return 1;
    }
    if (s[j] < '1' || s[j] > '9') return 0;
    i = j + 1;
    while (i < n && (is_dig(s[i]) || s[i] == '_')) i++;
    if (i == n) return 1;
    if (s[i] != ':') return 0;
    while (i < n && s[i] == ':') { i++; if (!seg60(s, n, &i)) return 0; }
    return i == n;
}
static inline int m_time(const uint8_t *s, uint64_t n) {
    if (n < 8 || !is_dig(s[0]) || !is_dig(s[1]) || !is_dig(s[2]) || !is_dig(s[3]) || s[4] != '-') return 0;
    if (n == 10 && is_dig(s[5]) && is_dig(s[6]) && s[7] == '-' && is_dig(s[8]) && is_dig(s[9])) return 1;
    uint64_t i = 5;
#define D1() do { if (i >= n || !is_dig(s[i])) return 0; i++; } while (0)
#define D12() do { D1(); if (i < n && is_dig(s[i])) i++; } while (0)
#define CH(c) do { if (i >= n || s[i] != (c)) return 0; i++; } while (0)
    D12(); CH('-'); D12();
    if (i < n && (s[i] == 'T' || s[i] == 't')) i++;
    else { if (i >= n || (s[i] != ' ' && s[i] != '\t')) return 0; while (i < n && (s[i] == ' ' || s[i] == '\t')) i++; }
    D12(); CH(':'); D1(); D1(); CH(':'); D1(); D1();
    if (i < n && s[i] == '.') { i++; while (i < n && is_dig(s[i])) i++; }
    if (i == n) return 1;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i < n && s[i] == 'Z') i++;
    else {
        if (i >= n || (s[i] != '-' && s[i] != '+')) return 0;
        i++;
        D12();
        if (i < n && s[i] == ':') { i++; D1(); D1(); }
    }
#undef D1
#undef D12
#undef CH
    return i == n;
}
/* Resolver.resolve for an implicit scalar */
static inline int resolve(const uint8_t *s, uint64_t n) {
    if (!n) return T_NULL;
    uint8_t c = s[0];
    if (!c) return T_STR;
    if (n >= 2 && s[n - 1] == '\n') n--;        /* Python's '$' also matches before a last newline */
    if (c < 0x80 && strchr("yYnNtTfFoO", c)) {
        static const char *const w[] = {"yes", "Yes", "YES", "no", "No", "NO", "true", "True", "TRUE", "false", "False", "FALSE", "on", "On", "ON", "off", "Off", "OFF"};
        for (unsigned k = 0; k < sizeof w / sizeof *w; k++) if (eqs(s, n, w[k])) return T_BOOL;
    }
    if (c < 0x80 && strchr("-+0123456789.", c) && m_float(s, n)) return T_FLOAT;
    if (c < 0x80 && strchr("-+0123456789", c) && m_int(s, n)) return T_INT;
    if (c == '<' && eqs(s, n, "<<")) return T_MERGE;
    if ((c == '~' && n == 1) || eqs(s, n, "null") || eqs(s, n, "Null") || eqs(s, n, "NULL")) return T_NULL;
    if (is_dig(c) && m_time(s, n)) return T_TIMESTAMP;
    if (c == '=' && n == 1) return T_VALUE;
    if ((c == '!' || c == '&' || c == '*') && n == 1) return T_YAML;
    return T_STR;
}
static inline int wy_classify(const uint8_t *s, uint64_t n) {
    if (n == 1 && s[0] == '!') return T_NONSPEC;
    static const char pre[] = "tag:yaml.org,2002:";
    if (n < sizeof pre - 1 || memcmp(s, pre, sizeof pre - 1)) return T_OTHER;
    s += sizeof pre - 1; n -= sizeof pre - 1;
    static const char *const w[] = {"null", "bool", "int", "float", "str", "seq", "map", "merge", "value", "timestamp", "binary", "omap", "pairs", "set", "yaml"};
    for (int k = 0; k < (int)(sizeof w / sizeof *w); k++) if (eqs(s, n, w[k])) return k;
    return T_OTHER;
}

/* ---------------------------------------------------------------- parsing and composing */

static inline uint32_t newnode(Y *y, int kind, int tag) {
    if (y->nn >= UINT32_MAX - 1) die(y, "too many nodes");
    y->nd = (YN *)wy_grow(y->nd, &y->cnd, y->nn + 1, sizeof *y->nd);
    YN *q = &y->nd[y->nn];
    memset(q, 0, sizeof *q);
    q->kind = (uint8_t)kind; q->tag = (uint8_t)tag;
    q->ident = (1ull << 40) + y->nn;
    return (uint32_t)y->nn++;
}
static inline uint32_t wy_scalar(Y *y, uint64_t a, uint64_t n, int tag) {
    uint32_t id = newnode(y, N_SCALAR, tag);
    YN *q = &y->nd[id];
    q->a = a; q->n = n;
    /* CPython shares the empty string and the strings of one character below U+0100 */
    if (!n) q->ident = 1;
    else {
        const uint8_t *s = y->ar + a;
        if (n == 1) q->ident = 2 + s[0];
        else if (n == 2 && s[0] >= 0xC2 && s[0] <= 0xC3) q->ident = 2 + (uint64_t)((s[0] & 31) << 6 | (s[1] & 63));
    }
    return id;
}
static inline void push(Y *y, uint32_t id, uint32_t kid) {
    YN *q = &y->nd[id];
    if (q->nv == UINT32_MAX - 1) die(y, "too many items");
    if (q->nv == q->cv) {
        uint32_t c = q->cv ? q->cv * 2 : 4;
        if (c < q->cv) c = UINT32_MAX;
        uint32_t *v = (uint32_t *)realloc(q->v, (size_t)c * 4);
        if (!v) { fputs("vcol: out of memory\n", stderr); abort(); }
        q->v = v; q->cv = c;
    }
    q->v[q->nv++] = kid;
}
static inline uint64_t ahash(const uint8_t *p, uint64_t n) { uint64_t h = 1469598103934665603ull; for (uint64_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull; return h; }
static inline int64_t anchor_find(Y *y, uint64_t a, uint64_t n) {
    if (!y->asize) return -1;
    for (uint64_t at = ahash(y->ar + a, n) & (y->asize - 1); y->atab[at]; at = (at + 1) & (y->asize - 1)) {
        Anchor *e = &y->an[y->atab[at] - 1];
        if (e->n == n && !memcmp(y->ar + e->a, y->ar + a, n)) return (int64_t)(y->atab[at] - 1);
    }
    return -1;
}
static inline void anchor_add(Y *y, uint64_t a, uint64_t n, uint32_t node) {
    if (2 * (y->nan_ + 1) > y->asize) {
        uint64_t size = y->asize ? y->asize * 2 : 64;
        free(y->atab);
        y->atab = (uint32_t *)calloc(size, 4);
        if (!y->atab) { fputs("vcol: out of memory\n", stderr); abort(); }
        y->asize = size;
        for (uint64_t k = 0; k < y->nan_; k++) {
            uint64_t at = ahash(y->ar + y->an[k].a, y->an[k].n) & (size - 1);
            while (y->atab[at]) at = (at + 1) & (size - 1);
            y->atab[at] = (uint32_t)k + 1;
        }
    }
    y->an = (Anchor *)wy_grow(y->an, &y->can, y->nan_ + 1, sizeof *y->an);
    y->an[y->nan_].a = a; y->an[y->nan_].n = n; y->an[y->nan_].node = node;
    uint64_t at = ahash(y->ar + a, n) & (y->asize - 1);
    while (y->atab[at]) at = (at + 1) & (y->asize - 1);
    y->atab[at] = (uint32_t)++y->nan_;
}
static inline uint32_t empty(Y *y) { return wy_scalar(y, y->na, 0, T_NULL); }
static inline void handle_add(Y *y, uint64_t a, uint64_t n, uint64_t pa, uint64_t pn) {
    y->hd = (YamlHandle *)wy_grow(y->hd, &y->chd, y->nhd + 1, sizeof *y->hd);
    y->hd[y->nhd].a = a; y->hd[y->nhd].n = n; y->hd[y->nhd].pa = pa; y->hd[y->nhd].pn = pn;
    y->nhd++;
}
static inline int64_t handle_find(Y *y, const uint8_t *s, uint64_t n) {
    for (uint64_t k = 0; k < y->nhd; k++) if (y->hd[k].n == n && !memcmp(y->ar + y->hd[k].a, s, n)) return (int64_t)k;
    return -1;
}
static inline void handle_defaults(Y *y) {
    if (handle_find(y, (const uint8_t *)"!", 1) < 0) { uint64_t a = y->na; abytes(y, "!", 1); handle_add(y, a, 1, a, 1); }
    if (handle_find(y, (const uint8_t *)"!!", 2) < 0) {
        uint64_t a = y->na; abytes(y, "!!", 2);
        uint64_t p = y->na; abytes(y, "tag:yaml.org,2002:", 18);
        handle_add(y, a, 2, p, 18);
    }
}

static uint32_t pnode(Y *y, int block, int indentless);
static inline void collection(Y *y, uint32_t id, int k) {   /* after its start token */
    if (k == K_BSEQ) {
        for (;;) {
            if (chk(y, K_BENTRY)) {
                get(y);
                if (!chk(y, K_BENTRY) && !chk(y, K_BEND)) push(y, id, pnode(y, 1, 0));
                else push(y, id, empty(y));
                continue;
            }
            if (!chk(y, K_BEND)) die(y, "while parsing a block collection: expected <block end>");
            get(y);
            return;
        }
    }
    if (k == K_BENTRY) {                         /* an indentless sequence */
        while (chk(y, K_BENTRY)) {
            get(y);
            if (!chk(y, K_BENTRY) && !chk(y, K_KEY) && !chk(y, K_VALUE) && !chk(y, K_BEND)) push(y, id, pnode(y, 1, 0));
            else push(y, id, empty(y));
        }
        return;
    }
    if (k == K_BMAP) {
        for (;;) {
            if (chk(y, K_KEY)) {
                get(y);
                if (!chk(y, K_KEY) && !chk(y, K_VALUE) && !chk(y, K_BEND)) push(y, id, pnode(y, 1, 1));
                else push(y, id, empty(y));
                if (chk(y, K_VALUE)) {
                    get(y);
                    if (!chk(y, K_KEY) && !chk(y, K_VALUE) && !chk(y, K_BEND)) push(y, id, pnode(y, 1, 1));
                    else push(y, id, empty(y));
                } else push(y, id, empty(y));
                continue;
            }
            if (!chk(y, K_BEND)) die(y, "while parsing a block mapping: expected <block end>");
            get(y);
            return;
        }
    }
    int map = k == K_FMAP, endk = map ? K_FMAP_END : K_FSEQ_END;
    for (int first = 1;; first = 0) {
        if (chk(y, endk)) break;
        if (!first) {
            if (chk(y, K_FENTRY)) get(y);
            else die(y, map ? "while parsing a flow mapping: expected ',' or '}'" : "while parsing a flow sequence: expected ',' or ']'");
        }
        if (chk(y, K_KEY)) {
            get(y);
            uint32_t m = id;
            if (!map) {
                if (++y->depth > MAXDEPTH) die(y, "nested too deep");
                m = newnode(y, N_MAP, T_MAP);
                push(y, id, m);
            }
            if (!chk(y, K_VALUE) && !chk(y, K_FENTRY) && !chk(y, endk)) push(y, m, pnode(y, 0, 0));
            else push(y, m, empty(y));
            if (chk(y, K_VALUE)) {
                get(y);
                if (!chk(y, K_FENTRY) && !chk(y, endk)) push(y, m, pnode(y, 0, 0));
                else push(y, m, empty(y));
            } else push(y, m, empty(y));
            if (!map) y->depth--;
        } else if (!chk(y, endk)) {
            push(y, id, pnode(y, 0, 0));
            if (map) push(y, id, empty(y));
        }
    }
    get(y);
}
static inline uint32_t pnode(Y *y, int block, int indentless) {
    if (++y->depth > MAXDEPTH) die(y, "nested too deep");
    if (chk(y, K_ALIAS)) {
        Tok t = get(y);
        int64_t k = anchor_find(y, t.a, t.n);
        if (k < 0) die(y, "found undefined alias");
        y->depth--;
        return y->an[k].node;
    }
    int has_anchor = 0, has_tag = 0;
    Tok an, tg;
    memset(&an, 0, sizeof an); memset(&tg, 0, sizeof tg);
    if (chk(y, K_ANCHOR)) { an = get(y); has_anchor = 1; if (chk(y, K_TAG)) { tg = get(y); has_tag = 1; } }
    else if (chk(y, K_TAG)) { tg = get(y); has_tag = 1; if (chk(y, K_ANCHOR)) { an = get(y); has_anchor = 1; } }
    int tag = T_NONSPEC;
    if (has_tag) {
        if (tg.handle) {
            int64_t h = handle_find(y, y->ar + tg.ha, tg.hn);
            if (h < 0) die(y, "found undefined tag handle");
            y->kb.n = 0;
            wjb_put(&y->kb, y->ar + y->hd[h].pa, y->hd[h].pn);
            wjb_put(&y->kb, y->ar + tg.a, tg.n);
            tag = wy_classify(y->kb.p, y->kb.n);
        } else tag = wy_classify(y->ar + tg.a, tg.n);
    }
    if (has_anchor && anchor_find(y, an.a, an.n) >= 0) die(y, "found duplicate anchor");
    int nonspec = tag == T_NONSPEC;
    uint32_t id = 0;
    const Tok *t = peek(y);
    if (indentless && t->k == K_BENTRY) {
        id = newnode(y, N_SEQ, nonspec ? T_SEQ : tag);
        if (has_anchor) anchor_add(y, an.a, an.n, id);
        collection(y, id, K_BENTRY);
    } else if (t->k == K_SCALAR) {
        Tok s = get(y);
        int implicit = (s.plain && !has_tag) || (has_tag && nonspec);
        id = wy_scalar(y, s.a, s.n, nonspec ? (implicit ? resolve(y->ar + s.a, s.n) : T_STR) : tag);
        if (has_anchor) anchor_add(y, an.a, an.n, id);
    } else if (t->k == K_FSEQ || t->k == K_FMAP || (block && (t->k == K_BSEQ || t->k == K_BMAP))) {
        int k = t->k, map = k == K_FMAP || k == K_BMAP;
        get(y);
        id = newnode(y, map ? N_MAP : N_SEQ, nonspec ? (map ? T_MAP : T_SEQ) : tag);
        if (has_anchor) anchor_add(y, an.a, an.n, id);
        collection(y, id, k);
    } else if (has_anchor || has_tag) {
        id = wy_scalar(y, y->na, 0, nonspec ? T_NULL : tag);
        if (has_anchor) anchor_add(y, an.a, an.n, id);
    } else
        die(y, block ? "while parsing a block node: expected the node content" : "while parsing a flow node: expected the node content");
    y->depth--;
    return id;
}
/* the stream: one document -> its node, or UINT32_MAX for none */
static inline uint32_t pstream(Y *y) {
    get(y);                                     /* stream start */
    uint32_t root = UINT32_MAX;
    if (!chk(y, K_DIRECTIVE) && !chk(y, K_DOC_START) && !chk(y, K_STREAM_END)) {
        handle_defaults(y);
        root = pnode(y, 1, 0);
        if (chk(y, K_DOC_END)) get(y);
    } else {
        while (chk(y, K_DOC_END)) get(y);
        if (!chk(y, K_STREAM_END)) {
            int version = 0;
            y->nhd = 0;
            while (chk(y, K_DIRECTIVE)) {
                Tok t = get(y);
                if (t.dir == 1) {
                    if (version) die(y, "found duplicate YAML directive");
                    if (!t.major1) die(y, "found incompatible YAML document (version 1.* is required)");
                    version = 1;
                } else if (t.dir == 2) {
                    if (handle_find(y, y->ar + t.ha, t.hn) >= 0) die(y, "duplicate tag handle");
                    handle_add(y, t.ha, t.hn, t.a, t.n);
                }
            }
            handle_defaults(y);
            if (!chk(y, K_DOC_START)) die(y, "expected '<document start>'");
            get(y);
            if (chk(y, K_DIRECTIVE) || chk(y, K_DOC_START) || chk(y, K_DOC_END) || chk(y, K_STREAM_END)) root = empty(y);
            else root = pnode(y, 1, 0);
            if (chk(y, K_DOC_END)) get(y);
        }
    }
    if (root != UINT32_MAX) {
        while (chk(y, K_DOC_END)) get(y);
        if (!chk(y, K_STREAM_END)) die(y, "expected a single document in the stream, but found another document");
    }
    return root;
}

/* ---------------------------------------------------------------- constructing */

/* construct_scalar: the text of a scalar, or of the '=' value of a mapping */
static inline int scal(Y *y, uint32_t id, uint64_t *a, uint64_t *n, int depth) {
    const YN *q = &y->nd[id];
    if (depth > MAXDEPTH) return cfail(y, "nested too deep");
    if (q->kind == N_SCALAR) { *a = q->a; *n = q->n; return 0; }
    if (q->kind == N_MAP)
        for (uint32_t k = 0; k + 1 < q->nv; k += 2)
            if (y->nd[q->v[k]].tag == T_VALUE) return scal(y, q->v[k + 1], a, n, depth + 1);
    return cfail(y, "expected a scalar node, but found a %s", q->kind == N_MAP ? "mapping" : "sequence");
}

/* integers as Python has them: limbs of 10^9, at most 4300 decimal digits (Python's int_max_str_digits) */
#define LIMBS 640
typedef struct { uint32_t l[LIMBS]; int n; } Big;
static inline int big_muladd(Big *b, uint32_t m, uint32_t a) {
    uint64_t carry = a;
    for (int k = 0; k < b->n; k++) { uint64_t v = (uint64_t)b->l[k] * m + carry; b->l[k] = (uint32_t)(v % 1000000000u); carry = v / 1000000000u; }
    while (carry) { if (b->n == LIMBS) return -1; b->l[b->n++] = (uint32_t)(carry % 1000000000u); carry /= 1000000000u; }
    return 0;
}
static inline int big_add(Big *b, const Big *c) {
    uint64_t carry = 0;
    for (int k = 0; k < c->n || carry; k++) {
        if (k == b->n) { if (b->n == LIMBS) return -1; b->l[b->n++] = 0; }
        uint64_t v = (uint64_t)b->l[k] + (k < c->n ? c->l[k] : 0) + carry;
        b->l[k] = (uint32_t)(v % 1000000000u); carry = v / 1000000000u;
    }
    return 0;
}
/* str.strip() as int() and float() do it: Python's white space (UTF-8 text) */
static inline int py_space(uint32_t c) {
    return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x1F) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A)
        || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}
static inline uint32_t dec(const uint8_t *s, int k) {
    return k == 1 ? s[0] : k == 2 ? (uint32_t)(s[0] & 31) << 6 | (s[1] & 63)
         : k == 3 ? (uint32_t)(s[0] & 15) << 12 | (uint32_t)(s[1] & 63) << 6 | (s[2] & 63)
         : (uint32_t)(s[0] & 7) << 18 | (uint32_t)(s[1] & 63) << 12 | (uint32_t)(s[2] & 63) << 6 | (s[3] & 63);
}
static inline int seqlen(uint8_t c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }    /* text from the arena: well formed */
static inline void py_strip(const uint8_t **s, uint64_t *n) {
    while (*n) { int k = seqlen((*s)[0]); if ((uint64_t)k > *n || !py_space(dec(*s, k))) break; *s += k; *n -= (uint64_t)k; }
    while (*n) {
        uint64_t b = *n - 1;
        while (b && ((*s)[b] & 0xC0) == 0x80) b--;
        int k = seqlen((*s)[b]);
        if (b + (uint64_t)k != *n || !py_space(dec(*s + b, k))) break;
        *n = b;
    }
}
/* int(s, base) on text without '_': -> sign and magnitude; -1 error */
static inline int py_int(Y *y, const uint8_t *s, uint64_t n, int base, Big *o, int *neg) {
    py_strip(&s, &n);
    *neg = 0;
    if (n && (s[0] == '+' || s[0] == '-')) { *neg = s[0] == '-'; s++; n--; }
    if (n >= 2 && s[0] == '0') {
        uint8_t p = (uint8_t)(s[1] | 0x20);
        if ((base == 16 && p == 'x') || (base == 8 && p == 'o') || (base == 2 && p == 'b')) { s += 2; n -= 2; }
    }
    if (!n) return cfail(y, "invalid literal for int()");
    uint64_t sig = 0, lead = 1;
    for (uint64_t k = 0; k < n; k++) {
        int v = is_dig(s[k]) ? s[k] - '0' : (s[k] | 0x20) >= 'a' && (s[k] | 0x20) <= 'z' ? (s[k] | 0x20) - 'a' + 10 : 99;
        if (s[k] >= 0x80) return cfail(y, "an integer with characters outside ASCII is not supported");
        if (v >= base) return cfail(y, "invalid literal for int() with base %d", base);
        if (v) lead = 0;
        if (!lead) sig++;
    }
    if (base == 10 && n > 4300) return cfail(y, "an integer has more than 4300 digits");
    double ldig = base == 2 ? 0.30103 : base == 8 ? 0.90309 : base == 16 ? 1.20412 : 1.0;
    if ((double)sig * ldig > 4310) return cfail(y, "an integer has more than 4300 digits");
    o->n = 0;
    for (uint64_t k = 0; k < n; k++) if (big_muladd(o, (uint32_t)base, (uint32_t)(is_dig(s[k]) ? s[k] - '0' : (s[k] | 0x20) - 'a' + 10))) return cfail(y, "an integer is too large");
    return 0;
}
/* the decimal text of sign * b; -1: more than 4300 digits */
static inline int big_text(Y *y, const Big *b, int neg, uint64_t *a, uint64_t *n) {
    char t[16];
    *a = y->na;
    int top = b->n;
    while (top > 0 && !b->l[top - 1]) top--;
    if (!top) { abytes(y, "0", 1); *n = 1; return 0; }
    if (neg) abytes(y, "-", 1);
    abytes(y, t, (uint64_t)snprintf(t, sizeof t, "%u", b->l[top - 1]));
    for (int k = top - 2; k >= 0; k--) abytes(y, t, (uint64_t)snprintf(t, sizeof t, "%09u", b->l[k]));
    *n = y->na - *a;
    if (*n - (uint64_t)neg > 4300) return cfail(y, "an integer has more than 4300 digits");
    return 0;
}
static inline int c_int(Y *y, const uint8_t *s0, uint64_t n0, KV *o) {
    y->kb.n = 0;
    for (uint64_t k = 0; k < n0; k++) if (s0[k] != '_') wjb_put(&y->kb, s0 + k, 1);
    uint8_t *s = y->kb.p; uint64_t n = y->kb.n;
    if (!n) return cfail(y, "an empty integer");
    int neg = s[0] == '-', ineg = 0;
    if (s[0] == '-' || s[0] == '+') { s++; n--; }
    if (!n) return cfail(y, "an integer without digits");
    Big b, part;
    if (n == 1 && s[0] == '0') { b.n = 0; }
    else if (n >= 2 && s[0] == '0' && s[1] == 'b') { if (py_int(y, s + 2, n - 2, 2, &b, &ineg)) return -1; }
    else if (n >= 2 && s[0] == '0' && s[1] == 'x') { if (py_int(y, s + 2, n - 2, 16, &b, &ineg)) return -1; }
    else if (s[0] == '0') { if (py_int(y, s, n, 8, &b, &ineg)) return -1; }
    else if (memchr(s, ':', n)) {
        b.n = 0;
        for (uint64_t i = 0; i <= n;) {
            uint64_t j = i;
            while (j < n && s[j] != ':') j++;
            int pn;
            if (py_int(y, s + i, j - i, 10, &part, &pn)) return -1;
            int nz = 0;
            for (int k = 0; k < part.n; k++) nz |= part.l[k] != 0;
            if (pn && nz) return cfail(y, "a sexagesimal integer with a negative part is not supported");
            if (big_muladd(&b, 60, 0) || big_add(&b, &part)) return cfail(y, "an integer is too large");
            i = j + 1;
        }
    } else if (py_int(y, s, n, 10, &b, &ineg)) return -1;
    neg ^= ineg;
    uint64_t a, len;
    if (big_text(y, &b, neg, &a, &len)) return -1;
    const char *t = (const char *)y->ar + a;
    uint64_t dl = len - (uint64_t)(t[0] == '-');
    if (dl < 19 || (dl == 19 && memcmp(t + (t[0] == '-'), t[0] == '-' ? "9223372036854775808" : "9223372036854775807", 19) <= 0)) {
        char tmp[24];
        memcpy(tmp, t, len); tmp[len] = 0;
        o->t = V_INT;
        o->i = t[0] == '-' ? (int64_t)(0 - strtoull(tmp + 1, NULL, 10)) : (int64_t)strtoull(tmp, NULL, 10);
        y->na = a;
    } else { o->t = V_BIG; o->a = a; o->n = len; }
    return 0;
}
/* float(s) on lower case text without '_' */
static inline int py_float(Y *y, const uint8_t *s, uint64_t n, double *o) {
    py_strip(&s, &n);
    for (uint64_t k = 0; k < n; k++) if (s[k] >= 0x80) return cfail(y, "a float with characters outside ASCII is not supported");
    uint64_t i = 0;
    int neg = 0;
    if (i < n && (s[i] == '+' || s[i] == '-')) { neg = s[i] == '-'; i++; }
    if (eqs(s + i, n - i, "inf") || eqs(s + i, n - i, "infinity")) { *o = neg ? -INFINITY : INFINITY; return 0; }
    if (eqs(s + i, n - i, "nan")) { *o = NAN; return 0; }
    uint64_t d = 0;
    while (i < n && is_dig(s[i])) { i++; d++; }
    if (i < n && s[i] == '.') { i++; while (i < n && is_dig(s[i])) { i++; d++; } }
    if (!d) return cfail(y, "could not convert string to float");
    if (i < n && s[i] == 'e') {
        i++;
        if (i < n && (s[i] == '+' || s[i] == '-')) i++;
        if (i >= n || !is_dig(s[i])) return cfail(y, "could not convert string to float");
        while (i < n && is_dig(s[i])) i++;
    }
    if (i != n) return cfail(y, "could not convert string to float");
    char *t = (char *)malloc(n + 1);
    if (!t) { fputs("vcol: out of memory\n", stderr); abort(); }
    memcpy(t, s, n); t[n] = 0;
    *o = strtod(t, NULL);
    free(t);
    return 0;
}
static inline int c_float(Y *y, const uint8_t *s0, uint64_t n0, KV *o) {
    y->kb.n = 0;
    for (uint64_t k = 0; k < n0; k++) if (s0[k] != '_') { uint8_t c = s0[k] >= 'A' && s0[k] <= 'Z' ? (uint8_t)(s0[k] | 0x20) : s0[k]; wjb_put(&y->kb, &c, 1); }
    if (!y->kb.n) return cfail(y, "an empty float");
    uint8_t *s = (uint8_t *)malloc(y->kb.n + 1);
    if (!s) { fputs("vcol: out of memory\n", stderr); abort(); }
    memcpy(s, y->kb.p, y->kb.n);
    uint64_t n = y->kb.n, i = 0;
    double sign = s[0] == '-' ? -1.0 : 1.0, v = 0;
    int rc = 0;
    o->t = V_FLOAT; o->nanc = 0;
    if (s[0] == '-' || s[0] == '+') i = 1;
    if (eqs(s + i, n - i, ".inf")) v = sign * INFINITY;
    else if (eqs(s + i, n - i, ".nan")) { v = NAN; o->nanc = 1; }
    else if (memchr(s + i, ':', n - i)) {
        uint64_t parts = 1;
        for (uint64_t k = i; k < n; k++) parts += s[k] == ':';
        if (parts > 14) rc = cfail(y, "a sexagesimal float with more than 14 parts is not supported");
        double base = 1, sum = 0.0;
        for (uint64_t e = n; !rc;) {             /* the parts from the last one */
            uint64_t b = e;
            while (b > i && s[b - 1] != ':') b--;
            double dg;
            if (py_float(y, s + b, e - b, &dg)) { rc = -1; break; }
            sum += dg * base;
            base *= 60;
            if (b == i) break;
            e = b - 1;
        }
        v = sign * sum;
    } else {
        double f;
        if (py_float(y, s + i, n - i, &f)) rc = -1;
        v = sign * f;
    }
    free(s);
    o->f = v;
    return rc;
}
/* construct_yaml_timestamp: a date Python's datetime would take (JSON cannot hold it: refused when written) */
static inline int c_time(Y *y, const uint8_t *s, uint64_t n) {
    if (n && s[n - 1] == '\n') n--;           /* '$' */
    uint64_t i = 0;
    int v[8] = {0}, nd;
#define NUM(k, lo, hi) do { nd = 0; v[k] = 0; while (i < n && is_dig(s[i]) && nd < (hi)) { v[k] = v[k] * 10 + s[i] - '0'; i++; nd++; } if (nd < (lo)) goto bad; } while (0)
#define CH(c) do { if (i >= n || s[i] != (c)) goto bad; i++; } while (0)
    NUM(0, 4, 4); CH('-'); NUM(1, 1, 2); CH('-'); NUM(2, 1, 2);
    if (i < n) {
        if (s[i] == 'T' || s[i] == 't') i++;
        else { if (s[i] != ' ' && s[i] != '\t') goto bad; while (i < n && (s[i] == ' ' || s[i] == '\t')) i++; }
        NUM(3, 1, 2); CH(':'); NUM(4, 2, 2); CH(':'); NUM(5, 2, 2);
        if (i < n && s[i] == '.') { i++; while (i < n && is_dig(s[i])) i++; }
        if (i < n) {
            while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
            if (i < n && s[i] == 'Z') i++;
            else {
                if (i >= n || (s[i] != '-' && s[i] != '+')) goto bad;
                i++;
                NUM(6, 1, 2);
                if (i < n && s[i] == ':') { i++; NUM(7, 2, 2); }
                if (v[6] * 60 + v[7] >= 1440) return cfail(y, "a time zone offset of 24 hours or more");
            }
        }
        if (i != n) goto bad;
        if (v[3] > 23 || v[4] > 59 || v[5] > 59) return cfail(y, "a time out of range");
    }
#undef NUM
#undef CH
    if (i != n) goto bad;
    static const int mdays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int leap = (v[0] % 4 == 0 && v[0] % 100 != 0) || v[0] % 400 == 0;
    if (v[0] < 1 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > mdays[v[1] - 1] + (v[1] == 2 && leap)) return cfail(y, "a date out of range");
    return 0;
bad:
    return cfail(y, "not a timestamp");
}
static inline int c_scalar(Y *y, uint32_t id, KV *o) {
    uint64_t a = 0, n = 0;
    int tag = y->nd[id].tag;
    memset(o, 0, sizeof *o);
    o->node = id;
    switch (tag) {
    case T_NULL: if (scal(y, id, &a, &n, 0)) return -1; o->t = V_NULL; return 0;
    case T_BOOL: {
        if (scal(y, id, &a, &n, 0)) return -1;
        char w[6];
        if (n > 5) return cfail(y, "not a boolean");
        for (uint64_t k = 0; k < n; k++) w[k] = (char)(y->ar[a + k] >= 'A' && y->ar[a + k] <= 'Z' ? y->ar[a + k] | 0x20 : y->ar[a + k]);
        w[n] = 0;
        if (!strcmp(w, "yes") || !strcmp(w, "true") || !strcmp(w, "on")) o->t = V_TRUE;
        else if (!strcmp(w, "no") || !strcmp(w, "false") || !strcmp(w, "off")) o->t = V_FALSE;
        else return cfail(y, "not a boolean");
        return 0;
    }
    case T_INT: if (scal(y, id, &a, &n, 0)) return -1; return c_int(y, y->ar + a, n, o);
    case T_FLOAT: if (scal(y, id, &a, &n, 0)) return -1; return c_float(y, y->ar + a, n, o);
    case T_STR: if (scal(y, id, &a, &n, 0)) return -1; o->t = V_STR; o->a = a; o->n = n; return 0;
    case T_TIMESTAMP:
        if (y->nd[id].kind != N_SCALAR) return cfail(y, "a timestamp from a collection");
        if (c_time(y, y->ar + y->nd[id].a, y->nd[id].n)) return -1;
        o->t = V_DATE;
        return 0;
    case T_SEQ: case T_MAP: return cfail(y, "found unhashable key");
    case T_BINARY: case T_OMAP: case T_PAIRS: return cfail(y, "the tags !!binary, !!omap and !!pairs are not supported");
    default: return cfail(y, "could not determine a constructor for a tag");
    }
}

/* SafeConstructor.flatten_mapping, changing the node the same way */
static inline int idset_add(uint64_t **tab, uint64_t *size, uint64_t *count, uint64_t id) {    /* 1: added, 0: there */
    if (2 * (*count + 1) > *size) {
        uint64_t ns = *size ? *size * 2 : 32, *nt = (uint64_t *)calloc(ns, 8);
        if (!nt) { fputs("vcol: out of memory\n", stderr); abort(); }
        for (uint64_t k = 0; k < *size; k++) if ((*tab)[k]) { uint64_t at = ((*tab)[k] * 0x9E3779B97F4A7C15ull) >> 20 & (ns - 1); while (nt[at]) at = (at + 1) & (ns - 1); nt[at] = (*tab)[k]; }
        free(*tab); *tab = nt; *size = ns;
    }
    uint64_t at = (id * 0x9E3779B97F4A7C15ull) >> 20 & (*size - 1);
    for (; (*tab)[at]; at = (at + 1) & (*size - 1)) if ((*tab)[at] == id) return 0;
    (*tab)[at] = id; (*count)++;
    return 1;
}
static inline int flatten(Y *y, uint32_t id, int depth) {
    if (depth > MAXDEPTH) return cfail(y, "merge keys nested too deep");
    uint32_t *merge = NULL; uint64_t nm = 0, cm = 0;
    uint64_t *ids = NULL, isize = 0, icount = 0;
    int rc = 0;
    for (uint32_t index = 0; !rc && 2 * index < y->nd[id].nv;) {
        YN *q = &y->nd[id];
        uint32_t k = q->v[2 * index], v = q->v[2 * index + 1];
        if (y->nd[k].tag == T_MERGE) {
            memmove(q->v + 2 * index, q->v + 2 * index + 2, (size_t)(q->nv - 2 * index - 2) * 4);
            q->nv -= 2;
            uint32_t nsub = y->nd[v].kind == N_MAP ? 1 : y->nd[v].kind == N_SEQ ? y->nd[v].nv : 0;
            if (y->nd[v].kind == N_SCALAR) { rc = cfail(y, "expected a mapping or list of mappings for merging"); break; }
            for (uint32_t j = 0; j < nsub && !rc; j++) {
                uint32_t sub = y->nd[v].kind == N_MAP ? v : y->nd[v].v[j];
                if (y->nd[sub].kind != N_MAP) { rc = cfail(y, "expected a mapping for merging"); break; }
                if (flatten(y, sub, depth + 1)) { rc = -1; break; }
                for (uint32_t p = 0; p + 1 < y->nd[sub].nv; p += 2) {
                    uint32_t pk_ = y->nd[sub].v[p];
                    if (idset_add(&ids, &isize, &icount, y->nd[pk_].ident)) {
                        if (nm + 2 > UINT32_MAX - 2) { rc = cfail(y, "too many merged keys"); break; }
                        merge = (uint32_t *)wy_grow(merge, &cm, nm + 2, 4);
                        merge[nm++] = pk_; merge[nm++] = y->nd[sub].v[p + 1];
                    }
                }
            }
        } else {
            if (y->nd[k].tag == T_VALUE) y->nd[k].tag = T_STR;
            index++;
        }
    }
    if (!rc && nm) {
        YN *q = &y->nd[id];
        if (nm + q->nv > UINT32_MAX - 2) rc = cfail(y, "too many merged keys");
        else {
            if ((y->expn += nm / 2) > MAXEXPAND) rc = cfail(y, "too many nodes from aliases (more than 10 million)");
            uint32_t *nv = (uint32_t *)malloc((size_t)(nm + q->nv + 1) * 4);
            if (!nv) { fputs("vcol: out of memory\n", stderr); abort(); }
            memcpy(nv, merge, nm * 4);
            if (q->nv) memcpy(nv + nm, q->v, (size_t)q->nv * 4);
            free(q->v);
            q->v = nv; q->nv = (uint32_t)(nm + q->nv); q->cv = q->nv + 1;
        }
    }
    free(merge); free(ids);
    return rc;
}

/* dict keys compare as Python's: 1 == 1.0 == True, a NaN only equals itself */
typedef struct { uint8_t c; int64_t i; double f; uint64_t a, n; } NK;     /* c: 0 None, 1 int, 2 float, 3 big or str text (with type byte), 4 a NaN or a date (equal only to itself) */
static inline void normkey(Y *y, const KV *k, NK *o) {
    memset(o, 0, sizeof *o);
    switch (k->t) {
    case V_NULL: o->c = 0; break;
    case V_FALSE: case V_TRUE: o->c = 1; o->i = k->t == V_TRUE; break;
    case V_INT: o->c = 1; o->i = k->i; break;
    case V_BIG: o->c = 3; o->a = k->a; o->n = k->n; o->i = 'b'; break;
    case V_STR: o->c = 3; o->a = k->a; o->n = k->n; o->i = 's'; break;
    case V_DATE: o->c = 4; o->i = (int64_t)k->node; break;
    case V_FLOAT:
        if (isnan(k->f)) { o->c = 4; o->i = k->nanc ? -1 : (int64_t)k->node; }
        else if (isinf(k->f) || k->f != floor(k->f)) { o->c = 2; o->f = k->f; }
        else if (fabs(k->f) < 9223372036854775808.0) { o->c = 1; o->i = (int64_t)k->f; }
        else {
            char t[400];
            int len = snprintf(t, sizeof t, "%.0f", k->f);
            o->c = 3; o->a = y->na; abytes(y, t, (uint64_t)len); o->n = (uint64_t)len; o->i = 'b';
        }
        break;
    }
}
static inline uint64_t nkhash(const Y *y, const NK *k) {
    uint64_t h = k->c * 0x100000001B3ull;
    if (k->c == 1 || k->c == 4) h ^= (uint64_t)k->i * 0x9E3779B97F4A7C15ull;
    else if (k->c == 2) { uint64_t b; memcpy(&b, &k->f, 8); h ^= b * 0x9E3779B97F4A7C15ull; }
    else if (k->c == 3) h ^= ahash(y->ar + k->a, k->n) + (uint64_t)k->i;
    return h ^ h >> 29;
}
static inline int nkeq(const Y *y, const NK *a, const NK *b) {
    if (a->c != b->c) return 0;
    switch (a->c) {
    case 0: return 1;
    case 1: case 4: return a->i == b->i;
    case 2: return a->f == b->f;
    default: return a->i == b->i && a->n == b->n && !memcmp(y->ar + a->a, y->ar + b->a, a->n);
    }
}

/* construct_object: a scalar is made at once (and kept: Python makes each node once), a collection is queued and filled later,
 * in the order of Python's state generators, so that merge keys change the nodes in the same order */
static inline int cobj(Y *y, uint32_t id) {
    YN *q = &y->nd[id];
    if (q->built) return 0;
    if (q->tag == T_SEQ || q->tag == T_MAP || q->tag == T_SET) {        /* a set is made like a mapping, refused when written */
        if (q->kind != (q->tag == T_SEQ ? N_SEQ : N_MAP)) return cfail(y, q->tag == T_SEQ ? "expected a sequence node" : "expected a mapping node");
        q->built = 1;
        y->queue = (uint32_t *)wy_grow(y->queue, &y->cqueue, y->nqueue + 1, 4);
        y->queue[y->nqueue++] = id;
        return 0;
    }
    KV kv;
    if (c_scalar(y, id, &kv)) return -1;
    y->nd[id].kv = kv;
    y->nd[id].built = 1;
    return 0;
}
/* construct_mapping: flatten, make the keys and values, keep the dict's entries (first key, last value) */
static inline int build_map(Y *y, uint32_t id) {
    if (flatten(y, id, 0)) return -1;
    uint32_t np = y->nd[id].nv / 2, m = 0;
    uint32_t *keys = (uint32_t *)malloc(((size_t)np + 1) * 4), *vals = (uint32_t *)malloc(((size_t)np + 1) * 4);
    uint64_t size = 16;
    while (size < 2ull * np) size *= 2;
    uint32_t *tab = (uint32_t *)calloc(size, 4);
    NK *nks = (NK *)malloc(((size_t)np + 1) * sizeof *nks);
    if (!keys || !vals || !tab || !nks) { fputs("vcol: out of memory\n", stderr); abort(); }
    int rc = 0;
    for (uint32_t p = 0; p < np; p++) {
        uint32_t kn = y->nd[id].v[2 * p], vn = y->nd[id].v[2 * p + 1];
        if (cobj(y, kn)) { rc = -1; break; }
        if (y->nd[kn].tag == T_SEQ || y->nd[kn].tag == T_MAP || y->nd[kn].tag == T_SET) { rc = cfail(y, "found unhashable key (a sequence or a mapping)"); break; }
        if (cobj(y, vn)) { rc = -1; break; }
        NK nk;
        normkey(y, &y->nd[kn].kv, &nk);
        uint64_t at = nkhash(y, &nk) & (size - 1);
        for (; tab[at]; at = (at + 1) & (size - 1)) if (nkeq(y, &nks[tab[at] - 1], &nk)) break;
        if (tab[at]) vals[tab[at] - 1] = vn;
        else { tab[at] = m + 1; keys[m] = kn; nks[m] = nk; vals[m] = vn; m++; }
    }
    free(tab); free(nks);
    if (rc) { free(keys); free(vals); return -1; }
    YN *q = &y->nd[id];
    q->ek = keys; q->ev = vals; q->ne = m;
    return 0;
}
static inline int construct(Y *y, uint32_t root) {
    if (cobj(y, root)) return -1;
    for (uint64_t k = 0; k < y->nqueue; k++) {
        uint32_t id = y->queue[k];
        if (y->nd[id].tag != T_SEQ) { if (build_map(y, id)) return -1; }
        else for (uint32_t j = 0; j < y->nd[id].nv; j++) if (cobj(y, y->nd[id].v[j])) return -1;
    }
    return 0;
}

/* json.dumps of what was made: depth first, an alias written out again each time it is met */
static inline int add_text(Y *y, uint64_t at, const uint8_t *p, uint64_t n, int exp) {
    if (exp && (y->expt += n) > MAXEXPTEXT) return cfail(y, "too much text from aliases (more than 256 MiB)");
    y->d->node[at].v.s.a = wy_text(y->d, p, n);
    y->d->node[at].v.s.b = n;
    return 0;
}
static inline int emit_key(Y *y, const KV *k, int exp) {     /* a key as json.dumps writes it */
    uint64_t at = wy_add(y->d, WJ_STR);
    char t[32];
    switch (k->t) {
    case V_NULL: return add_text(y, at, (const uint8_t *)"null", 4, exp);
    case V_FALSE: return add_text(y, at, (const uint8_t *)"false", 5, exp);
    case V_TRUE: return add_text(y, at, (const uint8_t *)"true", 4, exp);
    case V_INT: return add_text(y, at, (const uint8_t *)t, (uint64_t)snprintf(t, sizeof t, "%lld", (long long)k->i), exp);
    case V_FLOAT: y->kb.n = 0; wj_float(k->f, &y->kb); return add_text(y, at, y->kb.p, y->kb.n, exp);
    case V_DATE: return cfail(y, "a YAML date is not supported");
    default: return add_text(y, at, y->ar + k->a, k->n, exp);
    }
}
static inline int emit(Y *y, uint32_t id, int depth, int exp) {
    if (depth > MAXDEPTH) return cfail(y, "nested too deep");
    YN *q = &y->nd[id];
    if (q->busy) return cfail(y, "a recursive structure (an alias inside its own anchor) is not supported");
    if (q->tag == T_SET) return cfail(y, "a YAML set is not supported");
    exp |= q->emitted;
    q->emitted = 1;
    if (exp && ++y->expn > MAXEXPAND) return cfail(y, "too many nodes from aliases (more than 10 million)");
    if (q->tag == T_SEQ || q->tag == T_MAP) {
        int map = q->tag == T_MAP;
        uint32_t n = map ? q->ne : q->nv;
        uint64_t at = wy_add(y->d, map ? WJ_OBJ : WJ_ARR);
        int rc = 0;
        q->busy = 1;
        for (uint32_t k = 0; k < n && !rc; k++) {
            if (map) {
                if (exp && ++y->expn > MAXEXPAND) { rc = cfail(y, "too many nodes from aliases (more than 10 million)"); break; }
                rc = emit_key(y, &y->nd[y->nd[id].ek[k]].kv, exp) || emit(y, y->nd[id].ev[k], depth + 1, exp) ? -1 : 0;
            } else rc = emit(y, y->nd[id].v[k], depth + 1, exp);
        }
        y->nd[id].busy = 0;
        y->d->node[at].n = map ? 2 * n : n;
        y->d->node[at].end = y->d->nnode;
        return rc;
    }
    const KV *v = &q->kv;
    uint64_t at;
    switch (v->t) {
    case V_NULL: wy_add(y->d, WJ_NULL); return 0;
    case V_FALSE: wy_add(y->d, WJ_FALSE); return 0;
    case V_TRUE: wy_add(y->d, WJ_TRUE); return 0;
    case V_INT: at = wy_add(y->d, WJ_INT); y->d->node[at].v.i = v->i; return 0;
    case V_FLOAT: at = wy_add(y->d, WJ_FLOAT); y->d->node[at].v.f = v->f; return 0;
    case V_BIG: at = wy_add(y->d, WJ_BIG); return add_text(y, at, y->ar + v->a, v->n, exp);
    case V_DATE: return cfail(y, "a YAML date is not supported");
    default: at = wy_add(y->d, WJ_STR); return add_text(y, at, y->ar + v->a, v->n, exp);
    }
}

/* ---------------------------------------------------------------- the whole */

static inline void y_free(Y *y) {
    for (uint64_t k = 0; k < y->nn; k++) { free(y->nd[k].v); free(y->nd[k].ek); free(y->nd[k].ev); }
    free(y->queue);
    free(y->nd); free(y->b); free(y->ar); free(y->tmp); free(y->tq); free(y->ind); free(y->sk);
    free(y->an); free(y->atab); free(y->hd); free(y->kb.p);
    free(y);
}
int64_t wy_parse(WJDoc *d, const uint8_t *p, uint64_t n) {
    uint64_t at = d->nnode, attext = d->ntext;
    d->err[0] = 0;
    Y *y = (Y *)calloc(1, sizeof *y);
    if (!y) { fputs("vcol: out of memory\n", stderr); abort(); }
    y->d = d;
    if (setjmp(y->jb)) { y_free(y); d->nnode = at; d->ntext = attext; return -1; }
    /* the reader: UTF-8 only, printable characters only */
    y->b = (uint32_t *)malloc((n + PAD) * 4);
    if (!y->b) { fputs("vcol: out of memory\n", stderr); abort(); }
    const uint8_t *s = p, *e = p + n;
    while (s < e) {
        int k = wy_seq(s, e);
        if (!k) die(y, "the text is not UTF-8 (byte %llu)", (unsigned long long)(s - p));
        uint32_t c = dec(s, k);
        if (!(c == 9 || c == 10 || c == 13 || (c >= 0x20 && c <= 0x7E) || c == 0x85 || (c >= 0xA0 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD) || c >= 0x10000))
            die(y, "special characters are not allowed (U+%04X at byte %llu)", (unsigned)c, (unsigned long long)(s - p));
        y->b[y->n++] = c;
        s += k;
    }
    for (int k = 0; k < PAD; k++) y->b[y->n + (uint64_t)k] = 0;
    y->indent = -1; y->allow = 1; y->skhi = -1;
    tpush(y, K_STREAM_START);
    uint32_t root = pstream(y);
    int rc = 0;
    if (root == UINT32_MAX) wy_add(d, WJ_NULL);
    else rc = construct(y, root) || emit(y, root, 0, 0) ? -1 : 0;
    y_free(y);
    if (rc) { d->nnode = at; d->ntext = attext; return -1; }
    return (int64_t)at;
}
#undef MAXDEPTH
#undef MAXEXPAND
#undef MAXEXPTEXT
#undef PAD
#undef D1
#undef D12
#undef CH
#undef LIMBS
#undef NUM
