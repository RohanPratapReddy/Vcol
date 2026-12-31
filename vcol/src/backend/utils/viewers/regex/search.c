/* search.c: see regex.h, part 2. Part of regex.c, behind workers, logs.c (lp_), archive, fs, versioning and db; with viewers.c in front of it documents are searched by their words */
#define SRX_BATCH (16u << 20)                                         /* small files that are read together */
#define SRX_SMALL (4u << 20)                                          /* a file above it is searched piece by piece */
#define SRX_FILES 256
#define SRX_CELLS (8u << 20)                                          /* so many bytes of a column at once, about */
#define SRX_LOOK (64u << 10)                                          /* a zero byte in here: no text */
enum { SRX_CHECK, SRX_FIND, SRX_COUNT, SRX_REPLACE };
enum { SRX_FULL = 1, SRX_ENOUGH = 2 };                                /* from srx_see: no room for this hit; one was all that is wanted */
typedef struct { char *path; uint64_t size; } SrxFile;
typedef struct {
    LpOpt q; int what, every, groups, binary, words, spare, family, versions, fixed; uint64_t most, left, size, wide; uint32_t threads;
    uint32_t np, flags; const char *const *pattern; uint64_t *len; VcolRegex *re[4]; uint8_t tried[4];
    WJBuf hits, in, skipped, next; uint64_t nhit, files, bytes; int stop;
    uint64_t *seen, nseen, cseen; char tag[96];                       /* tag: "version": .., of every hit */
    const char *r_path, *r_base, *r_table, *r_column, *r_tag; uint64_t r_at, r_line, r_row; int resume;
    SrxFile *f; uint64_t nf, cf;
    const char *show;                                                 /* how a Word or PDF file is opened */
    const VcolSearchMay *may;                                         /* for whom. NULL: for the account of this program */
    char *err; size_t errlen;
} Srx;
typedef struct { Srx *s; const VcolRegex *re; int enc, one; uint64_t skip, limit, n; const char *path, *base, *table, *column; uint64_t row, page; WJBuf out; } SrxHits;      /* one: the first hit is enough */
typedef struct { int kind; const uint8_t *p; uint64_t n, skip; int fd; Vac *a; Vfs *v; const char *path; char *err; size_t errlen; } SrxFrom;      /* kind: m memory, d disk, a archive, f file system */

/* ---------------------------------------------------------------- patterns */
static int srx_capital(const char *p, uint64_t n, int regex) {        /* a capital letter that stands for itself */
    RgxSet lu = {NULL, 0, 0}; (void)rgx_set_named(&lu, "lu"); int yes = 0; uint32_t w;
    for (uint64_t k = 0; k < n && !yes; k += w) {
        const uint32_t c = rgx_get_utf8((const uint8_t *)p + k, n - k, &w);
        if (regex && c == '\\' && k + 1 < n) {
            const char d = p[k + 1]; w = 2; if ((d == 'k' || d == 'g') && k + 2 < n && strchr("<{'", p[k + 2])) { w = 3; while (k + w < n && !strchr(">}'", p[k + w])) w++; continue; }
            if (strchr("pPxuUb", d) && k + 2 < n && p[k + 2] == '{') while (k + w < n && p[k + w - 1] != '}') w++;
            else if (d == 'x') w = 4; else if (d == 'u') w = 6; else if (d == 'p' || d == 'P') w = 3;
            continue;
        }
        if (regex && c == '(' && k + 3 < n && !memcmp(p + k, "(?P=", 4)) { while (k + w < n && p[k + w] != ')') w++; continue; }
        if (regex && c == '(' && k + 2 < n && p[k + 1] == '?') { while (k + w < n && !strchr(":)=!>", p[k + w])) w++; continue; }      /* flags and names of groups */
        uint32_t a = 0, z = lu.n; while (a < z) { const uint32_t h = (a + z) / 2; if (lu.r[h][1] < c) a = h + 1; else z = h; }
        yes = a < lu.n && lu.r[a][0] <= c;
    }
    free(lu.r); return yes;
}
static int srx_how(Srx *s) {                                          /* the words of HOW */
    LpOpt *q = &s->q; s->pattern = lp_texts(q, "pattern", &s->np); if (q->rc) return q->rc;
    if (!s->np) return lp_bad(q, "pattern", "there: what is looked for?");
    s->len = (uint64_t *)edit_xcalloc((size_t)s->np * 8); int capital = 0; const WJNode *b = lp_get(q, q->x, "regex"); const int plain = b && b->t == WJ_FALSE; (void)lp_flag(q, "regex");
    for (uint32_t k = 0; k < s->np; k++) { s->len[k] = strlen(s->pattern[k]); if (!capital) capital = srx_capital(s->pattern[k], s->len[k], !plain); if (!s->len[k] && s->what != SRX_CHECK) return lp_bad(q, "pattern", "a text with something in it"); }
    b = lp_get(q, q->x, "case"); uint32_t f = VCOL_RX_LINES | VCOL_RX_CRLF; if (b ? !lp_flag(q, "case") : !capital) f |= VCOL_RX_NOCASE;
    if (lp_flag(q, "word")) f |= VCOL_RX_WORD;
    if (plain) f |= VCOL_RX_PLAIN;
    if (lp_flag(q, "ascii")) f |= VCOL_RX_ASCII;
    if (lp_flag(q, "dotall")) f |= VCOL_RX_DOTALL;
    if (lp_flag(q, "spaced")) f |= VCOL_RX_SPACED;
    if (!lp_flag(q, "across")) f |= VCOL_RX_ONE_LINE;
    const char *e = lp_text(q, "encoding"); s->fixed = -1;
    if (e) { static const char *const name[] = {"utf-8", "bytes", "utf-16le", "utf-16be"}; for (int k = 0; k < 4; k++) if (!strcmp(e, name[k])) s->fixed = k; if (s->fixed < 0) lp_bad(q, "encoding", "utf-8, bytes, utf-16le or utf-16be"); }
    if (lp_flag(q, "hex")) { f = VCOL_RX_HEX; s->fixed = 1; }
    s->flags = f; return q->rc;
}
static VcolRegex *srx_make(const Srx *s, int enc, VcolRegexErr *e) {
    static const uint32_t with[4] = {0, VCOL_RX_BYTES, VCOL_RX_UTF16LE, VCOL_RX_UTF16BE};
    return vcol_regex_many(s->pattern, s->len, s->np, s->flags & VCOL_RX_HEX ? s->flags : s->flags | with[enc], e);
}
/* *enc: another one when the pattern cannot be asked of bytes: letters of Unicode are looked for as UTF-8 then */
static const VcolRegex *srx_regex(Srx *s, int *enc) {
    if (!s->tried[*enc]) { s->tried[*enc] = 1; s->re[*enc] = srx_make(s, *enc, NULL); }
    if (!s->re[*enc]) { *enc = 0; if (!s->tried[0]) { s->tried[0] = 1; s->re[0] = srx_make(s, 0, NULL); } }
    return s->re[*enc];
}
static int srx_pattern(Srx *s) {                                      /* is it a pattern at all? */
    VcolRegexErr e; const int enc = s->fixed < 0 ? 0 : s->fixed; s->tried[enc] = 1; s->re[enc] = srx_make(s, enc, &e);
    if (!s->re[enc]) return vu_fail(s->err, s->errlen, e.code == VCOL_RX_LARGE ? VU_E_LIMIT : VU_E_ARG, "the pattern, at byte %u: %s", e.at, e.text);
    return VU_OK;
}

/* ---------------------------------------------------------------- hits as JSON */
/* p[a .. z) with what stands in p[0 .. n) around it, as "text", "from", "to" */
static void srx_around(WJBuf *o, int enc, const uint8_t *p, uint64_t n, uint64_t a, uint64_t z, uint64_t wide) {
    if (enc == 1) enc = 0;                                            /* letters in bytes are shown as letters */
    uint64_t k = a > wide ? a - wide : 0, end = z - a > 4096 ? a + 4096 : z; end = n - end > wide ? end + wide : n; WJBuf t = {0}; uint64_t unit = 0, from = 0, to = 0; int fa = 0, fz = 0;
    if (!enc) for (int i = 0; i < 3 && k && k < a && (p[k] & 0xC0) == 0x80; i++) k++; else if (k & 1) k++;
    const int tail = end == n; while (tail && end > z && (p[end - 1] == '\n' || p[end - 1] == '\r' || (enc && !p[end - 1] && end > z + 1 && (p[end - 2] == '\r' || p[end - 2] == '\n')))) end--;
    while (k < end) {
        if (!fa && k >= a) { fa = 1; from = unit; }
        if (!fz && k >= z) { fz = 1; to = unit; }
        uint32_t w; uint8_t u[4]; uint32_t c = rgx_get(enc, p + k, n - k, &w); if (c >= RGX_ODD) c = 0xFFFD;
        wjb_put(&t, u, rgx_put(0, c, u)); unit += c > 0xFFFF ? 2 : 1; k += w;
    }
    if (!fa) from = unit;
    if (!fz) to = unit;
    vu_s(o, "\"text\":"); (void)wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_f(o, ",\"from\":%llu,\"to\":%llu", VU_U(from), VU_U(to)); free(t.p);
}
static void srx_name(WJBuf *o, const char *key, const char *t) { vu_f(o, "\"%s\":", key); vu_q(o, t); vu_s(o, ","); }
static void srx_where(WJBuf *o, const Srx *s, const SrxHits *h) {     /* ends with a comma */
    if (h->path) srx_name(o, "path", h->path);
    if (h->base) srx_name(o, "database", h->base);
    if (h->table) srx_name(o, "table", h->table);
    if (h->column) srx_name(o, "column", h->column);
    if (s->tag[0]) { vu_s(o, s->tag); vu_s(o, ","); }
}
static int srx_new(Srx *s, uint64_t h) {                              /* 1: not seen before */
    if (!h) h = 1;
    if (2 * (s->nseen + 1) > s->cseen) {
        const uint64_t had = s->cseen; uint64_t *old = s->seen; s->cseen = had ? 2 * had : 1024; s->seen = (uint64_t *)edit_xcalloc((size_t)s->cseen * 8);
        for (uint64_t k = 0; k < had; k++) if (old[k]) { uint64_t i = (old[k] ^ old[k] >> 32) & (s->cseen - 1); while (s->seen[i]) i = (i + 1) & (s->cseen - 1); s->seen[i] = old[k]; }
        free(old);
    }
    uint64_t i = (h ^ h >> 32) & (s->cseen - 1); for (; s->seen[i]; i = (i + 1) & (s->cseen - 1)) if (s->seen[i] == h) return 0;
    s->seen[i] = h; s->nseen++; return 1;
}
static uint64_t srx_hash(uint64_t h, const void *p, uint64_t n) { const uint8_t *b = (const uint8_t *)p; h ^= n; for (uint64_t k = 0; k < n; k++) h = (h ^ b[k]) * 1099511628211ull; return h ^ h >> 31; }
static int srx_see(void *who, const VcolRegexHit *hit, const VcolRegexLine *l) {
    SrxHits *h = (SrxHits *)who; Srx *s = h->s; WJBuf *o = &h->out; const uint64_t a = hit->from - l->at, z = hit->to - l->at;
    if (s->versions) {                                                /* one thread only */
        uint64_t x = 1469598103934665603ull; const char *const w[4] = {h->path, h->base, h->table, h->column}; for (int k = 0; k < 4; k++) if (w[k]) x = srx_hash(x, w[k], strlen(w[k]));
        x = srx_hash(x, l->text, l->n); if (s->every) x = srx_hash(x, &a, 8);
        if (h->n >= h->limit) return SRX_FULL;
        if (!srx_new(s, x)) return h->one ? SRX_ENOUGH : 0;
    }
    if (h->n >= h->limit) return SRX_FULL;
    h->n++; if (s->what == SRX_COUNT) return h->one ? SRX_ENOUGH : 0;
    vu_s(o, o->n ? ",{" : "{"); srx_where(o, s, h);
    if (h->column) vu_f(o, "\"row\":%llu,", VU_U(h->row));
    if (h->page) vu_f(o, "\"page\":%llu,", VU_U(h->page));
    vu_f(o, "\"line\":%llu,", VU_U(l->line)); if (!s->words) vu_f(o, "\"at\":%llu,\"n\":%llu,", VU_U(hit->from + h->skip), VU_U(hit->to - hit->from));
    srx_around(o, h->enc, l->text, l->n, a, z, s->wide); if (s->np > 1) vu_f(o, ",\"which\":%u", hit->which);
    if (s->groups) {
        const uint32_t g = vcol_regex_groups(h->re); uint64_t *at = (uint64_t *)edit_xmalloc(((size_t)g + 1) * 16); (void)vcol_regex_parts(l->run, l->in, &l->hit, at); vu_s(o, ",\"groups\":[");
        for (uint32_t k = 1; k <= g; k++) {
            if (k > 1) vu_s(o, ",");
            if (at[2 * k] == UINT64_MAX || at[2 * k + 1] == UINT64_MAX) { vu_s(o, "null"); continue; }
            const uint64_t ga = at[2 * k] - l->hit.from + hit->from, gn = at[2 * k + 1] - at[2 * k]; vu_s(o, "{"); if (vcol_regex_name(h->re, k)) srx_name(o, "name", vcol_regex_name(h->re, k));
            if (!s->words) vu_f(o, "\"at\":%llu,\"n\":%llu,", VU_U(ga + h->skip), VU_U(gn));
            WJBuf t = {0}; srx_around(&t, h->enc, l->in->p + at[2 * k], gn < 4096 ? gn : 4096, 0, gn < 4096 ? gn : 4096, 0); uint64_t e = t.n; while (e && t.p[e] != '"') e--;      /* the last '"' is that of "to": .."TEXT","from":0,"to":9 */
            for (int q = 0; q < 4 && e; ) if (t.p[--e] == '"') q++;
            wjb_put(o, t.p, e + 1); vu_s(o, "}"); free(t.p);
        }
        vu_s(o, "]"); free(at);
    }
    vu_s(o, "}"); return h->one ? SRX_ENOUGH : 0;
}

/* ---------------------------------------------------------------- bytes, wherever they are */
static int srx_read(void *who, uint64_t at, uint8_t *p, uint64_t n, uint64_t *got) {
    const SrxFrom *f = (const SrxFrom *)who; at += f->skip; *got = 0;
    switch (f->kind) {
    case 'm': if (at < f->n) { *got = n < f->n - at ? n : f->n - at; memcpy(p, f->p + at, (size_t)*got); } return VU_OK;
    case 'a': return vac_read(f->a, f->path, at, p, n, got, f->err, f->errlen);
    case 'f': return vfs_read(f->v, f->path, at, p, n, got, f->err, f->errlen);
    default:
        for (;;) { const int64_t k = v9_pread(f->fd, p, n > 1u << 30 ? 1u << 30 : (size_t)n, at); if (k >= 0) { *got = (uint64_t)k; return VU_OK; } if (errno != EINTR) return vu_sys(f->err, f->errlen, errno, f->path); }
    }
}
/* what the first bytes say: the encoding and how many bytes stand in front of the text. 0: no text, and nobody asked for such files */
static int srx_kind(const Srx *s, const uint8_t *p, uint64_t n, int *enc, uint64_t *skip) {
    *skip = 0; if (n > SRX_LOOK) n = SRX_LOOK;
    if (s->fixed >= 0) { *enc = s->fixed; return 1; }
    if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) { *enc = 2; *skip = 2; return 1; }
    if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) { *enc = 3; *skip = 2; return 1; }
    *enc = 0; if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) *skip = 3;
    if (!n || !memchr(p, 0, (size_t)n)) return 1;
    *enc = 1; *skip = 0; return s->binary;
}
static void srx_skipped(Srx *s, const char *path, const char *why) {
    if (s->skipped.n > 256 << 10) return;                             /* thousands of them say no more */
    vu_s(&s->skipped, s->skipped.n ? ",{" : "{"); if (s->tag[0]) { vu_s(&s->skipped, s->tag); vu_s(&s->skipped, ","); } srx_name(&s->skipped, "path", path); vu_s(&s->skipped, "\"error\":"); vu_q(&s->skipped, why); vu_s(&s->skipped, "}");
}
static void srx_next(Srx *s, const SrxHits *h, uint64_t at, uint64_t line) {
    s->stop = 1; s->next.n = 0; vu_s(&s->next, "{"); srx_where(&s->next, s, h); if (h->column) vu_f(&s->next, "\"row\":%llu,", VU_U(h->row));
    vu_f(&s->next, "\"at\":%llu,\"line\":%llu}", VU_U(at), VU_U(line));
}
static void srx_take(Srx *s, SrxHits *h) {                            /* the hits of a file or cell go to all others */
    if (h->n) {
        if (h->out.n) { if (s->hits.n) vu_s(&s->hits, ","); wjb_put(&s->hits, h->out.p, h->out.n); }
        if (s->what == SRX_COUNT) { vu_s(&s->in, s->in.n ? ",{" : "{"); srx_where(&s->in, s, h); vu_f(&s->in, "\"hits\":%llu}", VU_U(h->n)); }
        s->nhit += h->n;
    }
    free(h->out.p); memset(&h->out, 0, sizeof h->out);
}
/* one text, whole or piece by piece. at, line: where to begin */
static int srx_one(Srx *s, SrxHits *h, SrxFrom *f, uint64_t at, uint64_t line, uint64_t size, VcolRegexDone *d) {
    VcolRegexEach o; memset(&o, 0, sizeof o); o.from = at; o.line = line; o.most = s->left; o.threads = s->versions || f->kind == 'm' ? 1 : (int)s->threads; o.per_line = !s->every; if (f->kind == 'm') { o.most = 0; o.block = size < 4096 ? 4096 : size + 1; }
    h->s = s; h->skip = f->skip; h->limit = s->what == SRX_COUNT ? UINT64_MAX : s->most - s->nhit;
    return vcol_regex_each(h->re, &o, srx_read, f, srx_see, h, d);
}

/* ---------------------------------------------------------------- many files */
static int srx_words(Srx *s, const char *real, const char *path, int *is);
#define SRX_GAVE_UP "the pattern needs too many steps here: only what comes before was searched"
/* may a file of this name, which begins with these bytes, be one that a viewer shows by its words? */
static int srx_doc_like(const Srx *s, const char *name, const uint8_t *p, uint64_t n) {
#if defined VCOL_VIEWERS_H && defined VCOL_LINKER_H
    if (s->fixed >= 0 || s->binary || n < 8) return 0;
    if (!memcmp(p, "%PDF", 4)) return 1;
    return (!memcmp(p, "PK\3\4", 4) || !memcmp(p, "\xD0\xCF\x11\xE0", 4) || !memcmp(p, "{\\rtf", 5)) && lkn_in("docx docm dotx dotm doc dot rtf odt ott pptx pptm ppsx ppt pps odp", lkn_end(name));
#else
    (void)s; (void)name; (void)p; (void)n; return 0;
#endif
}
#if defined VCOL_VIEWERS_H && defined VCOL_LINKER_H
static int vwr_home(char **out, char *err, size_t errlen);            /* utils/viewing/viewing.c: the private folder of copies; what a killed program left there goes when it is old */
/* A file of an archive or file system, searched by its words. The viewers open files on the disk, so it is copied into a folder that only this account can open, and the copy goes at once. p: its bytes, or NULL: f reads them */
static void srx_doc(Srx *s, const SrxFrom *f, const uint8_t *p, uint64_t n, const char *name, int *is) {
    LkCopy c; char *home = NULL, *in = NULL, why[400] = "", no[200]; uint8_t r[8]; int fd = -1, rc = vwr_home(&home, why, sizeof why); memset(&c, 0, sizeof c); *is = 0; c.name = lkn_clean(name);
    if (!rc && v9_random_bytes(r, 8)) rc = vu_fail(why, sizeof why, VU_E_IO, "no random bytes");
    if (!rc) { for (int k = 0; k < 8; k++) snprintf(c.id + 2 * k, 3, "%02x", r[k]); c.dir = vu_path(home, c.id); in = vu_path(c.dir, "files"); c.path = vu_path(in, c.name); if (v9_mkdir_own(c.dir) || v9_mkdir_own(in) || (fd = v9_open(c.path, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0400)) < 0) rc = vu_sys(why, sizeof why, errno, c.dir); }
    if (!rc && p) { if (wall(fd, p, n, 0)) rc = vu_sys(why, sizeof why, errno, c.path); }
    else if (!rc) {
        uint8_t *b = (uint8_t *)edit_xmalloc(1u << 20); uint64_t at = 0, got = 1; SrxFrom g = *f; g.skip = 0; g.err = why; g.errlen = sizeof why;
        while (!rc && got && !(rc = srx_read(&g, at, b, 1u << 20, &got)) && got) { if (at + got > VCOL_LINK_MOST) rc = vu_fail(why, sizeof why, VU_E_LIMIT, "too large to be searched by its words"); else if (wall(fd, b, got, at)) rc = vu_sys(why, sizeof why, errno, c.path); at += got; }
        free(b);
    }
    if (fd >= 0 && v9_close_fd(fd) && !rc) rc = vu_sys(why, sizeof why, errno, c.path);
    if (!rc && (rc = srx_words(s, c.path, name, is)) && s->err[0]) snprintf(why, sizeof why, "%s", s->err);
    if (rc) { srx_skipped(s, name, why); s->resume = 0; *is = 1; }
    s->words = 0; if (c.dir) (void)lkc_drop(&c, no, sizeof no);
    lkc_free(&c); free(home); free(in);
}
#else
static void srx_doc(Srx *s, const SrxFrom *f, const uint8_t *p, uint64_t n, const char *name, int *is) { (void)s; (void)f; (void)p; (void)n; (void)name; *is = 0; }
#endif
typedef struct { SrxFile *f; uint8_t *p; uint64_t n; int bad, use, state; char why[200]; SrxHits h; SrxFrom from; VcolRegexDone d; int doc; } SrxJob;      /* use: it is searched. doc: perhaps by its words. state: what the search said */
typedef struct { Srx *s; SrxJob *j; uint32_t n, first, step; } SrxPart;
static int64_t srx_part(void *ctx, char *err, size_t errlen) {
    const SrxPart *a = (const SrxPart *)ctx; VcolRegexRun *run[4] = {NULL, NULL, NULL, NULL}; (void)err; (void)errlen;
    for (uint32_t k = a->first; k < a->n; k += a->step) {
        SrxJob *j = &a->j[k]; if (!j->use || j->doc) continue;
        VcolRegexRun **r = &run[j->h.enc]; if (!*r) *r = vcol_regex_run(j->h.re);
        if (vcol_regex_is(*r, j->p + j->from.skip, j->n - j->from.skip)) j->state = srx_one(a->s, &j->h, &j->from, 0, 1, j->n, &j->d);      /* most files have nothing */
    }
    for (int k = 0; k < 4; k++) vcol_regex_run_free(run[k]);
    return 0;
}
static int srx_big(Srx *s, SrxFrom *f, const char *path, uint64_t size) {      /* or one that is gone on with */
    uint8_t *head = (uint8_t *)edit_xmalloc(SRX_LOOK); uint64_t n = 0, got = 1; int rc = 0, enc; char why[300] = ""; f->err = why; f->errlen = sizeof why; f->path = path; f->skip = 0;
    while (!rc && n < SRX_LOOK && got) { rc = srx_read(f, n, head + n, SRX_LOOK - n, &got); n += got; }
    if (!rc && (f->kind == 'a' || f->kind == 'f') && srx_doc_like(s, path, head, n)) { int is; srx_doc(s, f, NULL, 0, path, &is); if (is) { free(head); s->left = s->left > size ? s->left - size : 0; return VU_OK; } }
    const int text = rc ? 0 : srx_kind(s, head, n, &enc, &f->skip); free(head);
    if (rc) { srx_skipped(s, path, why); s->resume = 0; return VU_OK; }
    if (!text) { s->resume = 0; return VU_OK; }
    SrxHits h; memset(&h, 0, sizeof h); h.path = path; h.enc = enc; h.re = srx_regex(s, &h.enc); VcolRegexDone d; const uint64_t at = s->resume ? s->r_at : 0, line = s->resume && s->r_line ? s->r_line : 1; s->resume = 0;
    if (!h.re) { srx_skipped(s, path, "this pattern cannot be asked of this encoding"); return VU_OK; }
    rc = srx_one(s, &h, f, at, line, size, &d); const uint64_t went = d.at > at ? d.at - at : 0; s->bytes += went; s->left = s->left > went ? s->left - went : 0; s->files++; const int full = rc == SRX_FULL || (!rc && !d.end);
    if (full) srx_next(s, &h, d.at, d.line);
    if (rc < 0) srx_skipped(s, path, rc == VCOL_RX_LIMIT ? SRX_GAVE_UP : why);
    srx_take(s, &h); return VU_OK;
}
static int srx_files(Srx *s, SrxFrom *f) {                            /* s->f, in their order */
    uint64_t k = 0; int rc = VU_OK;
    if (s->resume && s->r_path) { while (k < s->nf && strcmp(s->f[k].path, s->r_path)) k++; if (k == s->nf) return vu_fail(s->err, s->errlen, VU_E_CONFLICT, "%s, where the search stopped, is not there any more: begin again", s->r_path); }
    SrxJob *j = (SrxJob *)edit_xcalloc(SRX_FILES * sizeof *j);
    while (!rc && !s->stop && k < s->nf) {
        if (s->size && s->f[k].size > s->size) { k++; s->resume = 0; continue; }
        if (!s->left || (s->what != SRX_COUNT && s->nhit >= s->most)) { SrxHits h; memset(&h, 0, sizeof h); h.path = s->f[k].path; srx_next(s, &h, 0, 1); break; }
        if (s->resume || s->f[k].size > SRX_SMALL) { rc = srx_big(s, f, s->f[k].path, s->f[k].size); k++; continue; }
        uint32_t n = 0; uint64_t bytes = 0, all = 0;
        for (uint64_t i = k; i < s->nf && n < SRX_FILES; i++) { const uint64_t z = s->f[i].size; if (z > SRX_SMALL || (n && (all + z > SRX_BATCH || all + z > s->left)) || (s->size && z > s->size)) break; all += z + 64; n++; }
        uint8_t *room = (uint8_t *)edit_xmalloc((size_t)all + 1);
        for (uint32_t i = 0; i < n; i++) {
            SrxJob *x = &j[i]; memset(x, 0, sizeof *x); x->f = &s->f[k + i]; x->p = room + bytes; uint64_t got = 1; f->path = x->f->path; f->err = x->why; f->errlen = sizeof x->why; f->skip = 0;
            while (!x->bad && x->n < x->f->size && got) { x->bad = srx_read(f, x->n, x->p + x->n, x->f->size - x->n, &got); x->n += got; }
            bytes += x->f->size + 64; if (x->bad) continue;
            x->doc = srx_doc_like(s, x->f->path, x->p, x->n); int enc; uint64_t skip; if (!srx_kind(s, x->p, x->n, &enc, &skip)) continue;
            x->h.enc = enc; x->h.path = x->f->path; if (!(x->h.re = srx_regex(s, &x->h.enc))) { x->bad = 1; snprintf(x->why, sizeof x->why, "this pattern cannot be asked of this encoding"); continue; }
            x->from = (SrxFrom){'m', x->p, x->n, skip, -1, NULL, NULL, x->f->path, NULL, 0}; x->d.end = 1; x->use = 1;
        }
        uint32_t t = s->threads ? s->threads : rgx_cores(); if (t > n) t = n; if (t > RGX_THREADS) t = RGX_THREADS; if (bytes < 256 << 10 || s->versions) t = 1;
        SrxPart part[RGX_THREADS]; WkTask *task[RGX_THREADS]; char no[64];
        for (uint32_t i = 0; i < t; i++) { part[i] = (SrxPart){s, j, n, i, t}; task[i] = NULL; }
        for (uint32_t i = 1; i < t; i++) { WkJob w; memset(&w, 0, sizeof w); w.fn = srx_part; w.ctx = &part[i]; if (wk_go(&w, &task[i], no, sizeof no)) { task[i] = NULL; (void)srx_part(&part[i], no, sizeof no); } }
        (void)srx_part(&part[0], no, sizeof no);
        for (uint32_t i = 1; i < t; i++) if (task[i]) { if (wk_wait(task[i], WK_FOREVER, no, sizeof no) < 0) rc = vu_fail(s->err, s->errlen, VU_E_OTHER, "the search was stopped"); wk_free(task[i]); }
        for (uint32_t i = 0; i < n; i++) {
            SrxJob *x = &j[i]; if (rc || s->stop) { free(x->h.out.p); continue; }
            s->files++; s->bytes += x->n; s->left = s->left > x->n ? s->left - x->n : 0; if (x->bad) srx_skipped(s, x->f->path, x->why[0] ? x->why : "it cannot be read");
            if (x->doc) {
                if (s->what != SRX_COUNT && s->nhit >= s->most) { SrxHits h; memset(&h, 0, sizeof h); h.path = x->f->path; srx_next(s, &h, 0, 1); continue; }
                int is; srx_doc(s, NULL, x->p, x->n, x->f->path, &is); if (is) { s->files--; continue; }
                if (x->use) x->state = srx_one(s, &x->h, &x->from, 0, 1, x->n, &x->d);      /* no document after all */
            }
            if (!x->use) continue;
            if (x->state == VCOL_RX_LIMIT) srx_skipped(s, x->f->path, SRX_GAVE_UP);
            if (s->what != SRX_COUNT && x->h.n) {
                const uint64_t rest = s->most - s->nhit;
                if (!rest) { srx_next(s, &x->h, 0, 1); free(x->h.out.p); continue; }
                if (x->h.n > rest) { free(x->h.out.p); memset(&x->h.out, 0, sizeof x->h.out); x->h.n = 0; x->state = srx_one(s, &x->h, &x->from, 0, 1, x->n, &x->d); }      /* once more, only as many as there is room for */
            }
            if (x->state == SRX_FULL) srx_next(s, &x->h, x->d.at, x->d.line);
            srx_take(s, &x->h);
        }
        free(room); k += n;
    }
    free(j); return rc;
}
static int srx_add(Srx *s, const char *a, const char *b, uint64_t nb, uint64_t size) {      /* a + b */
    if (s->nf == s->cf) { s->cf = s->cf ? 2 * s->cf : 256; s->f = (SrxFile *)edit_xrealloc(s->f, (size_t)s->cf * sizeof *s->f); }
    const size_t n = strlen(a); char *t = (char *)edit_xmalloc(n + (size_t)nb + 1); memcpy(t, a, n); if (nb) memcpy(t + n, b, (size_t)nb); t[n + nb] = 0; s->f[s->nf++] = (SrxFile){t, size}; return 0;
}
static void srx_forget(Srx *s) { for (uint64_t k = 0; k < s->nf; k++) free(s->f[k].path); s->nf = 0; }
/* '*' any bytes but '/', '**' any bytes, '?' one byte; as vac_find */
static int srx_fits(const char *p, const char *t) {
    const char *sp = NULL, *st = NULL; int deep = 0;
    for (;;) {
        if (*p == '*') { deep = p[1] == '*'; p += deep ? 2 : 1; sp = p; st = t; continue; }
        if (*t && (*p == '?' ? *t != '/' : *p == *t)) { p++; t++; continue; }
        if (!*t && !*p) return 1;
        if (!sp || !*st || (!deep && *st == '/')) return 0;
        t = ++st; p = sp;
    }
}
typedef struct { Srx *s; const char *const *name; uint32_t nname; const char *dir; char **sub; uint32_t nsub, csub; } SrxWalk;
static int srx_named(const SrxWalk *w, const char *path) {
    if (!w->nname) return 1;
    const char *last = strrchr(path, '/'); last = last ? last + 1 : path; if (*path == '/') path++;
    for (uint32_t k = 0; k < w->nname; k++) { const char *n = w->name[k]; if (*n == '/') n++; if (srx_fits(n, strchr(n, '/') ? path : last)) return 1; }
    return 0;
}
static int srx_vac_see(void *who, const VacEntry *e) { SrxWalk *w = (SrxWalk *)who; if (e->kind == VAC_FILE && srx_named(w, e->path)) srx_add(w->s, "", e->path, strlen(e->path), e->size); return 0; }      /* a hard link is the same file once more */
static int srx_vfs_see(void *who, const VfsEntry *e) {
    SrxWalk *w = (SrxWalk *)who; if (e->kind == VFS_FOLDER) { if (w->nsub == w->csub) { w->csub = w->csub ? 2 * w->csub : 16; w->sub = (char **)edit_xrealloc(w->sub, w->csub * sizeof *w->sub); } w->sub[w->nsub++] = vu_dup(e->name, e->name_len); }
    else if (e->kind == VFS_FILE) { srx_add(w->s, w->dir, e->name, e->name_len, e->size); if (!srx_named(w, w->s->f[w->s->nf - 1].path)) free(w->s->f[--w->s->nf].path); }
    return 0;
}
static int srx_vfs_walk(Srx *s, Vfs *v, const char *dir, const char *const *name, uint32_t nname, int depth) {      /* dir ends with '/'. The files of a folder, then its folders */
    SrxWalk w; memset(&w, 0, sizeof w); w.s = s; w.name = name; w.nname = nname; w.dir = dir; char why[300] = ""; const size_t n = strlen(dir); char *plain = vu_dup(dir, n > 1 ? n - 1 : n);
    int rc = vfs_list(v, plain, NULL, srx_vfs_see, &w, why, sizeof why); free(plain);
    if (rc) { srx_skipped(s, dir, why); rc = rc == VU_E_CORRUPT || rc == VU_E_IO ? vu_fail(s->err, s->errlen, rc, "%s", why) : VU_OK; }      /* a folder that this user may not see */
    for (uint32_t k = 0; k < w.nsub; k++) {
        if (!rc && depth < 1000) { const size_t m = strlen(w.sub[k]); char *d = (char *)edit_xmalloc(n + m + 2); memcpy(d, dir, n); memcpy(d + n, w.sub[k], m); memcpy(d + n + m, "/", 2); rc = srx_vfs_walk(s, v, d, name, nname, depth + 1); free(d); }
        free(w.sub[k]);
    }
    free(w.sub); return rc;
}

/* ---------------------------------------------------------------- documents, by their words */
static int srx_words(Srx *s, const char *real, const char *path, int *is) {      /* real: the file, path: what the hits call it */
    *is = 0;
#ifdef VCOL_VIEWERS_H
    uint8_t b[8]; const int fd = v9_open(real, O_RDONLY | O_CLOEXEC | O_BINARY); if (fd < 0) return VU_OK;
    const int64_t n = v9_pread(fd, b, 8, 0); v9_close_fd(fd); if (n < 8 || (memcmp(b, "PK\3\4", 4) && memcmp(b, "%PDF", 4) && memcmp(b, "\xD0\xCF\x11\xE0", 4) && memcmp(b, "{\\rtf", 5))) return VU_OK;
    VcolShow *v = NULL; char why[300] = ""; if (vcol_show_open(real, 0, s->show, s->show ? strlen(s->show) : 0, &v, why, sizeof why)) return VU_OK;      /* then as bytes */
    const char *kind = vcol_show_kind(v); const int pdf = !strcmp(kind, "pdf"); if (!pdf && strcmp(kind, "docx")) { vcol_show_close(v); return VU_OK; }
    *is = 1; s->words = 1; uint64_t pages = 1; int rc = VU_OK; WJBuf o = {0}; WJDoc d; int64_t x;
    if (pdf) { static const char ask[] = "{\"do\":\"state\"}"; rc = vcol_show(v, ask, sizeof ask - 1, &o, s->err, s->errlen); wj_init(&d); if (!rc && (x = wj_parse(&d, o.p, o.n)) >= 0) pages = (uint64_t)vu_get_int(&d, x, "pages", 0); wj_free(&d); }
    uint64_t page = s->resume ? s->r_row + 1 : 1, at = s->resume ? s->r_at : 0, line = s->resume ? s->r_line : 1; s->resume = 0; s->files++;
    for (; !rc && !s->stop && page <= pages; page++, at = 0, line = 1) {
        char ask[64]; if (pdf) snprintf(ask, sizeof ask, "{\"do\":\"text\",\"page\":%llu}", VU_U(page)); else snprintf(ask, sizeof ask, "{\"do\":\"text\"}");
        o.n = 0; if ((rc = vcol_show(v, ask, strlen(ask), &o, s->err, s->errlen))) break;
        wj_init(&d); x = wj_parse(&d, o.p, o.n); const int64_t t = x < 0 ? -1 : vu_get(&d, x, "text");
        if (t >= 0 && d.node[t].t == WJ_STR) {
            SrxHits h; memset(&h, 0, sizeof h); h.path = path; h.page = pdf ? page : 0; h.re = srx_regex(s, &h.enc); SrxFrom f; memset(&f, 0, sizeof f); f.kind = 'm'; f.p = d.text + d.node[t].v.s.a; f.n = d.node[t].v.s.b; VcolRegexDone e;
            const int st = srx_one(s, &h, &f, at, line, f.n, &e), full = st == SRX_FULL; s->bytes += f.n; if (st == VCOL_RX_LIMIT) srx_skipped(s, path, SRX_GAVE_UP);
            if (full) { s->stop = 1; s->next.n = 0; vu_s(&s->next, "{"); srx_where(&s->next, s, &h); vu_f(&s->next, "\"row\":%llu,\"at\":%llu,\"line\":%llu}", VU_U(page - 1), VU_U(e.at), VU_U(e.line)); }
            srx_take(s, &h);
        }
        wj_free(&d);
    }
    free(o.p); vcol_show_close(v); return rc;
#else
    (void)s; (void)real; (void)path; return VU_OK;
#endif
}

/* ---------------------------------------------------------------- tables */
typedef struct { const VcolRegex *re; const uint8_t *p; const uint64_t *ends; const uint8_t *valid; uint64_t from, n; uint8_t *yes; } SrxRows;
static int64_t srx_rows_part(void *ctx, char *err, size_t errlen) {
    const SrxRows *a = (const SrxRows *)ctx; (void)err; (void)errlen; if (!a->n) return 0;
    const uint64_t base = a->from ? a->ends[a->from - 1] : 0; uint64_t *e = NULL; if (base) { e = (uint64_t *)edit_xmalloc((size_t)a->n * 8); for (uint64_t k = 0; k < a->n; k++) e[k] = a->ends[a->from + k] - base; }
    VcolRegexRun *r = vcol_regex_run(a->re); (void)vcol_regex_rows(r, a->p + base, e ? e : a->ends + a->from, a->n, a->valid ? a->valid + a->from : NULL, a->yes + a->from); vcol_regex_run_free(r); free(e); return 0;
}
static int srx_rows(Srx *s, const VcolRegex *re, const uint8_t *p, const uint64_t *ends, uint64_t n, const uint8_t *valid, uint8_t *yes) {
    uint32_t t = s->threads ? s->threads : rgx_cores(); if (t > RGX_THREADS) t = RGX_THREADS; if (!n) return VU_OK; if (ends[n - 1] < 1u << 20 || t > n) t = 1;
    SrxRows a[RGX_THREADS]; WkTask *task[RGX_THREADS]; char no[64]; int rc = VU_OK;
    for (uint32_t k = 0; k < t; k++) { const uint64_t x = n * k / t; a[k] = (SrxRows){re, p, ends, valid, x, n * (k + 1) / t - x, yes}; task[k] = NULL; }
    for (uint32_t k = 1; k < t; k++) { WkJob w; memset(&w, 0, sizeof w); w.fn = srx_rows_part; w.ctx = &a[k]; if (wk_go(&w, &task[k], no, sizeof no)) { task[k] = NULL; (void)srx_rows_part(&a[k], no, sizeof no); } }
    (void)srx_rows_part(&a[0], no, sizeof no);
    for (uint32_t k = 1; k < t; k++) if (task[k]) { if (wk_wait(task[k], WK_FOREVER, no, sizeof no) < 0) rc = vu_fail(s->err, s->errlen, VU_E_OTHER, "the search was stopped"); wk_free(task[k]); }
    return rc;
}
/* numbers, dates and single characters as texts, written as in JSON but without quotes. *valid: which rows have one */
static void srx_texts(const W5Val *v, uint64_t n, WJBuf *b, uint64_t **ends, uint8_t **valid) {
    *ends = (uint64_t *)edit_xmalloc((size_t)(n + 1) * 8); *valid = (uint8_t *)edit_xmalloc((size_t)n + 1);
    for (uint64_t k = 0; k < n; k++) {
        const uint64_t at = b->n; int is = !v->valid || v->valid[k];
        if (is && v->kind == W5V_CHAR) { uint32_t c; uint8_t u[4]; memcpy(&c, v->data + 4 * k, 4); if (c < RGX_ODD) wjb_put(b, u, rgx_put(0, c, u)); }
        else if (is) {
            is = !w5v_json(v, k, 0, b) && !(b->n - at == 4 && !memcmp(b->p + at, "null", 4)); if (!is) b->n = at;
            else if (b->n - at >= 2 && b->p[at] == '"') { memmove(b->p + at, b->p + at + 1, (size_t)(b->n - at - 2)); b->n -= 2; }
        }
        (*valid)[k] = (uint8_t)is; (*ends)[k] = b->n;
    }
}
static int srx_no_number(const VcolRegex *re) {                       /* every hit has a letter that no number and no date has */
    if (!re->has_lit) return 0;
    for (uint32_t k = 0; k < re->lit.n; k++) { const uint8_t c = re->lit.b[k]; if (!c || (!strchr("0123456789+-.,:[] eETZNaInfityruls", c) && !(re->lit.fold[k] && strchr("ETZNI", c - 32)))) return 1; }
    return 0;
}
static void srx_cell_skipped(Srx *s, const SrxHits *h) {
    if (s->skipped.n > 256 << 10) return;
    vu_s(&s->skipped, s->skipped.n ? ",{" : "{"); srx_where(&s->skipped, s, h); vu_f(&s->skipped, "\"row\":%llu,\"error\":", VU_U(h->row)); vu_q(&s->skipped, SRX_GAVE_UP); vu_s(&s->skipped, "}");
}
static int srx_column(Srx *s, W5Many *m, uint32_t col, const char *base, const char *table, const char *column, int asked) {      /* asked: by its name */
    const uint64_t rows = w5set_rows(m); uint64_t row = 0, step = 4096; int rc = VU_OK; SrxHits h; memset(&h, 0, sizeof h); h.path = NULL; h.base = base; h.table = table; h.column = column; h.enc = s->fixed < 0 ? 0 : s->fixed; h.re = srx_regex(s, &h.enc);
    uint64_t at = 0, line = 1, sum = 0; if (s->resume) { row = s->r_row; at = s->r_at; line = s->r_line; s->resume = 0; }
    if (!h.re) return VU_OK;
    uint8_t *yes = NULL, *level = NULL; const uint8_t *had = NULL; uint32_t nhad = 0;
    while (!rc && !s->stop && row < rows) {
        if (!s->left) { h.row = row; srx_next(s, &h, at, line); break; }
        const uint64_t n = rows - row < step ? rows - row : step; W5Val v; memset(&v, 0, sizeof v); if ((rc = w5set_values(m, col, row, n, &v, s->err, s->errlen))) break;
        const int plain = v.kind == W5V_NUMBERS || v.kind == W5V_DATETIME || v.kind == W5V_DECIMAL || v.kind == W5V_CHAR || (v.kind == W5V_ARRAY && asked && !v.formats); WJBuf made = {0}; uint64_t *mends = NULL; uint8_t *mvalid = NULL;
        if ((!plain && v.kind != W5V_BYTES && v.kind != W5V_LABELS) || (plain && v.kind != W5V_CHAR && srx_no_number(h.re))) { w5v_free(&v); break; }      /* pictures, sound, film */
        if (plain) srx_texts(&v, n, &made, &mends, &mvalid);
        yes = (uint8_t *)edit_xrealloc(yes, (size_t)n + 1); uint8_t *mine = NULL; const uint8_t *valid = plain ? mvalid : v.valid, *const vb = plain ? made.p ? made.p : (const uint8_t *)"" : v.bytes; const uint64_t *const ve = plain ? mends : v.ends; uint64_t bytes = 0; const uint32_t *code = (const uint32_t *)(const void *)v.data;
        if (plain) { bytes = n ? ve[n - 1] : 0; rc = srx_rows(s, h.re, vb, ve, n, valid, yes); }
        else if (v.kind == W5V_BYTES) {
            bytes = n ? v.ends[n - 1] : 0;
            if (!s->binary && s->fixed < 0 && !v.json && bytes && memchr(v.bytes, 0, (size_t)bytes)) {      /* cells with zero bytes are no texts */
                mine = (uint8_t *)edit_xmalloc((size_t)n); for (uint64_t k = 0; k < n; k++) { const uint64_t a = k ? v.ends[k - 1] : 0, z = v.ends[k] - a < SRX_LOOK ? v.ends[k] - a : SRX_LOOK; mine[k] = (!valid || valid[k]) && !(z && memchr(v.bytes + a, 0, (size_t)z)); }
                valid = mine;
            }
            rc = srx_rows(s, h.re, v.bytes, v.ends, n, valid, yes);
        } else {
            if (!level || had != v.lbytes || nhad != v.nlevels) { level = (uint8_t *)edit_xrealloc(level, (size_t)v.nlevels + 1); had = v.lbytes; nhad = v.nlevels; rc = srx_rows(s, h.re, v.lbytes, v.lends, v.nlevels, NULL, level); bytes = nhad ? v.lends[nhad - 1] : 0; }
            for (uint64_t k = 0; k < n && !rc; k++) yes[k] = (!valid || valid[k]) && code[k] < v.nlevels ? level[code[k]] : 0;
        }
        s->bytes += bytes; s->left = s->left > bytes ? s->left - bytes : 0;
        for (uint64_t k = 0; k < n && !rc && !s->stop; k++, at = 0, line = 1) {
            if (!yes[k]) continue;
            if (s->what == SRX_COUNT && !s->versions && !s->every && yes[k] == 1) { sum++; continue; }
            const int labels = v.kind == W5V_LABELS; const uint64_t i = labels ? code[k] : k; const uint64_t *e = labels ? v.lends : ve; const uint64_t a = i ? e[i - 1] : 0;
            SrxFrom f; memset(&f, 0, sizeof f); f.kind = 'm'; f.p = (labels ? v.lbytes : vb) + a; f.n = e[i] - a; f.err = s->err; f.errlen = s->errlen; h.row = row + k; h.n = 0; h.one = !s->every; VcolRegexDone d;
            const int st = srx_one(s, &h, &f, at, line, f.n, &d); if (st == SRX_FULL) srx_next(s, &h, d.at, d.line); else if (st == VCOL_RX_LIMIT) srx_cell_skipped(s, &h); else if (st < 0) rc = st;
            if (s->what == SRX_COUNT) sum += h.n; else srx_take(s, &h);
        }
        free(mine); free(made.p); free(mends); free(mvalid); w5v_free(&v); row += n; at = 0; line = 1;
        if (bytes > 2 * SRX_CELLS && step > 64) step /= 4; else if (bytes < SRX_CELLS / 2 && step < 1u << 20) step *= 2;
    }
    if (sum) { h.n = sum; srx_take(s, &h); }
    free(h.out.p); free(yes); free(level); return rc;
}
static int srx_in_list(const char *const *l, uint32_t n, const char *t) { if (!n) return 1; for (uint32_t k = 0; k < n; k++) if (!strcmp(l[k], t)) return 1; return 0; }
static int srx_columns(Srx *s, W5Many *m, const char *base, const char *table, const char *const *want, uint32_t nwant) {
    int rc = VU_OK; const uint32_t n = w5set_ncols(m); uint32_t c = 0;
    if (s->resume && s->r_column) { const int64_t x = w5set_find_name(m, (const uint8_t *)s->r_column, (uint32_t)strlen(s->r_column)); if (x < 0) return vu_fail(s->err, s->errlen, VU_E_CONFLICT, "the column %s, where the search stopped, is not there any more: begin again", s->r_column); c = (uint32_t)x; }
    for (; !rc && !s->stop && c < n; c++) {
        uint32_t l = 0; const uint8_t *p = w5set_col_name(m, c, &l); char *t = vu_dup((const char *)p, l);
        if (srx_in_list(want, nwant, t)) rc = srx_column(s, m, c, base, table, t, nwant > 0);
        free(t);
    }
    s->files++; return rc;
}
static int srx_number(const WJNode *b, uint64_t *v) { if (!b || b->t != WJ_INT || b->v.i < 0) return 0; *v = (uint64_t)b->v.i; return 1; }
/* shown: its name in the hits. A table as it is, or before the change `state`, or (states) as it is and then before every change */
static int srx_table(Srx *s, Vdb *d, const char *path, const char *base, const char *table, const char *shown, const uint64_t *state, int states, const char *const *want, uint32_t nwant) {
    char why[400] = ""; int rc = VU_OK; char *at = vdb_address(path, base, table); W5VersionInfo *v = NULL; uint32_t n = 0;
    if (!state && (!s->resume || !s->r_tag)) {
        W5Many *m = vdb_table(d, table, why, sizeof why); if (!m && why[0]) { free(at); return vu_fail(s->err, s->errlen, vu_classify(0, why), "%s", why); }
        if (m) { rc = srx_columns(s, m, base, shown, want, nwant); w5set_close(m); } else s->resume = 0;
    }
    if (!rc && states && !s->stop) { if (w5_versions(at, &v, &n, why, sizeof why)) n = 0; } else if (!rc && state) n = 1;
    for (uint32_t k = n; k-- > 0 && !rc && !s->stop; ) {
        const uint64_t x = state ? *state : v[k].version; char num[32]; snprintf(num, sizeof num, "%llu", VU_U(x)); if (s->resume && s->r_tag && strcmp(num, s->r_tag)) continue;
        W5Many *m = w5set_open_at(at, 2, x, why, sizeof why);
        if (!m) { if (state) rc = vu_fail(s->err, s->errlen, vu_classify(0, why), "%s", why); else srx_skipped(s, shown, why); continue; }
        snprintf(s->tag, sizeof s->tag, "\"version\":%s", num); rc = srx_columns(s, m, base, shown, want, nwant); w5set_close(m);
        if (rc && !state) { srx_skipped(s, shown, s->err); rc = VU_OK; }      /* values that were not kept */
        s->tag[0] = 0;
    }
    if (v) w5_versions_free(v, n);
    free(at); return rc;
}
static int srx_names(WJBuf *b, WJDoc *d, int64_t *list, char *err, size_t errlen) { wj_init(d); if ((*list = wj_parse(d, b->p, b->n)) < 0 || d->node[*list].t != WJ_ARR) return vu_fail(err, errlen, VU_E_CORRUPT, "the list of tables cannot be read"); return VU_OK; }
static char *srx_name_of(const WJDoc *d, uint64_t x) { const int64_t n = vu_get(d, (int64_t)x, "name"); return n >= 0 && d->node[n].t == WJ_STR ? vu_dup((const char *)d->text + d->node[n].v.s.a, (size_t)d->node[n].v.s.b) : v9_strdup(""); }
static char *srx_like_file(const char *path) {                        /* what a table without a name is called: the file, without .vcol */
    const char *a = path; for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') a = p + 1;
    const size_t n = strlen(a); return vu_dup(a, n > 5 && !strcmp(a + n - 5, ".vcol") ? n - 5 : n);
}
/* ---- who may */
static int srx_as(const Srx *s, Vdb *d, const char *path) {           /* d belongs to whoever asks */
    const VcolSearchMay *m = s->may; int rc = VU_OK; if (!m) return rc;
    if (m->who) { d->no_files = 1; rc = vdb_as(d, m->who, s->err, s->errlen); }
    if (!rc && m->name) rc = vdb_login(d, m->name, m->password ? m->password : "", s->err, s->errlen);
    if (!rc && m->permissions) { rg_cap_drop(d->cap); d->cap = NULL; rc = rg_cap_make(m->permissions, path, &d->cap, s->err, s->errlen); }
    return rc;
}
static void srx_shut(const Srx *s, Vdb *d) { if (!d) return; if (s->may && d->cap) { rg_cap_drop(d->cap); d->cap = NULL; } (void)vdb_close(d, NULL, 0); }
/* the file itself, before anything of it is read. kind as in srx_place */
static int srx_may(Srx *s, int kind, const char *path) {
    const VcolSearchMay *m = s->may; int rc = VU_OK;
    if (m && m->reach && (rc = m->reach(m->ctx, path, s->err, s->errlen))) return rc;
    if (m && m->permissions) {
        char *real = *path == '/' && !strstr(path, "/../") && !strstr(path, "/./") && !strstr(path, "//") ? vu_dup(path, strlen(path)) : mde_real(path); if (!real) return vu_sys(s->err, s->errlen, errno, path);
        rg_strokes(real); uint32_t whole = 0; const uint32_t any = rg_text_on(m->permissions, real, 0, &whole); free(real);
        if (!((kind == 't' ? any : whole) & RG_SELECT)) return vu_fail(s->err, s->errlen, VU_E_PERM, "this user has no right to select%s", kind == 't' ? " anything in this file" : " on the whole file");
    }
    if (kind == 't') return VU_OK;                                    /* its tables are asked one by one */
    if ((rc = vcol_may(path, VCOL_MAY_READ, s->err, s->errlen))) return rc;      /* the permissions of the file itself */
    if (m && vfi_protected(path, NULL) == 1) return vu_fail(s->err, s->errlen, VU_E_PERM, "a protected database is searched as 'table', where the rights of its users count");
    if (vt_is(path) || !vr_is(path)) return VU_OK;
    char *beside = qv_path(path); V9Stat st; const int none = v9_stat(beside, &st) && errno == ENOENT; free(beside); if (none) return VU_OK;
    VdbOpt o; memset(&o, 0, sizeof o); o.read_only = 1; Vdb *d = NULL; if (!(rc = vdb_open(path, &o, &d, s->err, s->errlen)) && !(rc = srx_as(s, d, path))) rc = rg_need(d, NULL, NULL, RG_ALL | RG_GRANT, s->err, s->errlen);      /* its bytes, or its files, are all of it */
    srx_shut(s, d); return rc;
}
/* 0: yes, 1: no, and it is left out, < 0: no, and it was asked for by name */
static int srx_may_table(Srx *s, Vdb *gate, const char *base, const char *table, int named) {
    char why[300] = ""; if (!rg_sees(gate, base, table)) return 1;    /* not even its name is told */
    if (!rg_need(gate, base, table, RG_SELECT, why, sizeof why)) return 0;
    if (named) return vu_fail(s->err, s->errlen, VU_E_PERM, "%s", why);
    srx_skipped(s, table ? table : base, why); return 1;
}
static int srx_tables(Srx *s, const char *path, const char *called, const uint64_t *state, int states) {      /* called: the file that was asked for; path may be a version of it */
    LpOpt *q = &s->q; const char *only = lp_text(q, "database"); uint32_t nt = 0, nc = 0; const char *const *tables = q->rc ? NULL : lp_texts(q, "tables", &nt), *const *columns = q->rc ? NULL : lp_texts(q, "columns", &nc); int rc = q->rc, some = 0;
    VdbOpt o; memset(&o, 0, sizeof o); o.read_only = 1; Vdb *d = NULL, *other = NULL; WJBuf l = {0}; WJDoc a; wj_init(&a); int64_t la = -1; const int plain = !vdb_is(path); W5FileTables ft; memset(&ft, 0, sizeof ft); const int alone = plain && path != called && !w5file_tables(path, &ft, s->err, s->errlen) && !ft.named; w5file_tables_free(&ft);
    /* an older version has no rights of its own: those of the file as it is now count */
    if (!rc && path != called && !(rc = vdb_open(called, &o, &other, s->err, s->errlen))) rc = srx_as(s, other, called);
    if (!rc && !(rc = vdb_open(path, &o, &d, s->err, s->errlen)) && (path != called || !(rc = srx_as(s, d, path))) && !(rc = vdb_db_list(d, &l, s->err, s->errlen))) rc = srx_names(&l, &a, &la, s->err, s->errlen);
    uint64_t x = la < 0 ? 0 : (uint64_t)la + 1;
    for (uint32_t k = 0; !rc && !s->stop && k < a.node[la].n; k++, x = wj_next(&a, x)) {
        char *base = srx_name_of(&a, x); WJBuf t = {0}; WJDoc b; wj_init(&b); int64_t lb = -1;
        if ((!only || !strcmp(only, base)) && !(s->resume && s->r_base && strcmp(s->r_base, base))) {
            if (!(rc = vdb_use(d, base, s->err, s->errlen)) && !(rc = vdb_tables(d, &t, s->err, s->errlen))) rc = srx_names(&t, &b, &lb, s->err, s->errlen);
            uint64_t y = lb < 0 ? 0 : (uint64_t)lb + 1;
            for (uint32_t i = 0; !rc && !s->stop && i < b.node[lb].n; i++, y = wj_next(&b, y)) {
                char *table = srx_name_of(&b, y), *shown = alone ? srx_like_file(called) : v9_strdup(table);
                if (srx_in_list(tables, nt, shown) && !(s->resume && s->r_table && strcmp(s->r_table, shown))) { const int no = srx_may_table(s, other ? other : d, base, alone ? NULL : table, nt > 0); if (no != 1) some = 1; rc = no < 0 ? no : VU_OK; if (!no) rc = srx_table(s, d, path, plain ? NULL : base, table, shown, state, states, columns, nc); }
                free(table); free(shown);
            }
        }
        wj_free(&b); free(t.p); free(base);
    }
    if (!rc && !some && (only || nt)) rc = vu_fail(s->err, s->errlen, VU_E_NOTFOUND, "%s: no such table", path);
    if (!rc && s->resume) rc = vu_fail(s->err, s->errlen, VU_E_CONFLICT, "the table where the search stopped is not there any more: begin again");
    free((void *)tables); free((void *)columns); wj_free(&a); free(l.p); if (path == called) srx_shut(s, d); else { if (d) (void)vdb_close(d, NULL, 0); srx_shut(s, other); }
    return rc;
}

/* ---------------------------------------------------------------- places */
/* kind: p path, a archive, d disk, t table. real: the file to read, shown: how the hits call it */
static int srx_place(Srx *s, int kind, const char *real, const char *shown, const uint64_t *state, int states) {
    LpOpt *q = &s->q; int rc = VU_OK; SrxFrom f; memset(&f, 0, sizeof f); f.fd = -1;
    if (kind == 't') return srx_tables(s, real, shown, state, states);
    if (kind == 'p') {
        int is = 0; s->words = 0; if (s->fixed < 0 && !s->binary && ((rc = srx_words(s, real, shown, &is)) || is)) return rc;
        V9Stat st; f.kind = 'd'; if ((f.fd = v9_open(real, O_RDONLY | O_CLOEXEC | O_BINARY)) < 0) return vu_sys(s->err, s->errlen, errno, real);
        if (v9_fstat(f.fd, &st)) rc = vu_sys(s->err, s->errlen, errno, real); else if (V9_ISDIR(st.st_mode)) rc = vu_fail(s->err, s->errlen, VU_E_ARG, "%s: this is a folder; a file is wanted", shown);
        else rc = srx_big(s, &f, shown, (uint64_t)st.st_size);
        v9_close_fd(f.fd); return rc;
    }
    uint32_t nn = 0; const char *in = lp_text(q, "in"), *const *name = q->rc ? NULL : lp_texts(q, "name", &nn); if (q->rc) return q->rc;
    if (kind == 'a') {
        SrxWalk w; memset(&w, 0, sizeof w); w.s = s; w.name = name; w.nname = nn; f.kind = 'a';
        if (!(rc = vac_open(real, NULL, &f.a, s->err, s->errlen)) && !(rc = vac_list(f.a, in ? in : "", 0, srx_vac_see, &w, s->err, s->errlen))) rc = srx_files(s, &f);
        if (f.a) (void)vac_close(f.a, NULL, 0);
    } else {
        VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1; f.kind = 'f'; o.user = (uint64_t)lp_in(q, q->x, "user", 0, 0, INT64_MAX); rc = q->rc;
        if (!rc && s->may) { if (o.user) rc = vu_fail(s->err, s->errlen, VU_E_PERM, "'user' is not said in the question: the program knows who asks"); else if (!s->may->user && !s->may->all_files) rc = vu_fail(s->err, s->errlen, VU_E_PERM, "this user is not known in this file system"); o.user = s->may->all_files ? 0 : s->may->user; } VfsEntry e;
        if (!rc && !(rc = vfs_open(real, &o, &f.v, s->err, s->errlen))) {
            char *dir = in && *in && strcmp(in, "/") ? (char *)edit_xmalloc(strlen(in) + 3) : NULL; if (dir) { snprintf(dir, strlen(in) + 3, "%s%s", *in == '/' ? "" : "/", in); size_t n = strlen(dir); while (n > 1 && dir[n - 1] == '/') dir[--n] = 0; }
            if (dir && (rc = vfs_stat(f.v, dir, &e, s->err, s->errlen)) == VU_OK && e.kind == VFS_FILE) srx_add(s, dir, "", 0, e.size);
            else if (!rc) { if (dir) memcpy(dir + strlen(dir), "/", 2); rc = srx_vfs_walk(s, f.v, dir ? dir : "/", name, nn, 0); }
            free(dir); if (!rc) rc = srx_files(s, &f);
        }
        if (f.v) (void)vfs_close(f.v, NULL, 0);
    }
    srx_forget(s); free((void *)name); return rc;
}
static int srx_version(Srx *s, Vvr *v, int kind, const char *name, const char *shown) {      /* one version of a family */
    char *p = NULL; int temporary = 0, rc = vvr_path(v, name, &p, &temporary, s->err, s->errlen); if (!rc) rc = srx_place(s, kind, p, shown, NULL, 0);
    if (p && temporary) vvr_drop_file(p);
    free(p); return rc;
}
static int srx_search(Srx *s) {
    static const struct { const char *key; int kind; } where[] = {{"path", 'p'}, {"archive", 'a'}, {"disk", 'd'}, {"table", 't'}}; LpOpt *q = &s->q; const char *path = NULL, *on = lp_text(q, "on"); int kind = 0, rc = q->rc;
    for (int k = 0; k < 4 && !rc; k++) { const char *t = lp_text(q, where[k].key); if (!t) continue; if (path || on) return vu_fail(s->err, s->errlen, VU_E_ARG, "one place at a time: on, path, archive, disk or table"); path = t; kind = where[k].kind; }
    if (rc || (rc = q->rc)) return rc;
    if (!path && !on) return vu_fail(s->err, s->errlen, VU_E_ARG, "where? on, path, archive, disk or table");
    const int64_t c = ov_get(&q->d, q->x, "next");
    if (c >= 0 && q->d.node[c].t != WJ_NULL) {
        if (q->d.node[c].t != WJ_OBJ) return lp_bad(q, "next", "what the last answer said");
        const WJNode *b; uint64_t n = 0; s->resume = 1; s->r_line = 1;
        if ((b = lp_get(q, c, "path"))) s->r_path = lp_node_text(q, b, "next");
        if ((b = lp_get(q, c, "database"))) s->r_base = lp_node_text(q, b, "next");
        if ((b = lp_get(q, c, "table"))) s->r_table = lp_node_text(q, b, "next");
        if ((b = lp_get(q, c, "column"))) s->r_column = lp_node_text(q, b, "next");
        if ((b = lp_get(q, c, "version")) && srx_number(b, &n)) { char t[32]; snprintf(t, sizeof t, "%llu", VU_U(n)); s->r_tag = (const char *)edit_kept(&q->keep, v9_strdup(t)); }
        s->r_at = (uint64_t)lp_in(q, c, "at", 0, 0, INT64_MAX); s->r_line = (uint64_t)lp_in(q, c, "line", 1, 1, INT64_MAX); s->r_row = (uint64_t)lp_in(q, c, "row", 0, 0, INT64_MAX);
        if (q->rc) return q->rc;
        if (kind == 't' ? !s->r_table || !s->r_column : path && !s->r_path) return lp_bad(q, "next", "of this place");
    }
    if (on) {
        SrxHits h; memset(&h, 0, sizeof h); h.enc = s->fixed == 1 ? 1 : 0; if (s->fixed > 1) return lp_bad(q, "encoding", "for a text in the question, which is UTF-8"); h.re = srx_regex(s, &h.enc);
        SrxFrom f; memset(&f, 0, sizeof f); f.kind = 'm'; f.p = (const uint8_t *)on; f.n = strlen(on); VcolRegexDone d; rc = srx_one(s, &h, &f, s->resume ? s->r_at : 0, s->r_line ? s->r_line : 1, f.n, &d); s->resume = 0; s->bytes = f.n;
        if (rc == SRX_FULL) { srx_next(s, &h, d.at, d.line); rc = 0; }
        if (rc == VCOL_RX_LIMIT) { srx_skipped(s, "", SRX_GAVE_UP); rc = 0; }
        srx_take(s, &h); return rc;
    }
    if ((rc = srx_may(s, kind, path))) return rc;
    s->versions = lp_flag(q, "versions"); const WJNode *b = lp_get(q, q->x, "version"); uint64_t state = 0; char num[32]; const char *name = NULL; const int isnum = srx_number(b, &state); if (q->rc) return q->rc;
    if (b) { if (isnum) { snprintf(num, sizeof num, "%llu", VU_U(state)); name = num; } else if (!(name = lp_node_text(q, b, "version"))) return q->rc; }
    if (name && s->versions) return vu_fail(s->err, s->errlen, VU_E_ARG, "version or versions, not both");
    if (!name && !s->versions) return srx_place(s, kind, path, path, NULL, 0);
    Vvr *v = NULL; if (vvr_is(path) && (rc = vvr_open(path, &v, s->err, s->errlen))) return rc;
    if (v && vvr_kind(v) == VVR_SET) { vvr_close(v); return vu_fail(s->err, s->errlen, VU_E_UNSUPPORTED, "the versions of a set of files cannot be searched at once: search in its files"); }
    if (name) {
        if (v) rc = srx_version(s, v, kind, name, path); else if (kind == 't' && isnum) rc = srx_place(s, kind, path, path, &state, 0); else rc = vu_fail(s->err, s->errlen, VU_E_NOTFOUND, "%s has no versions", path);
        if (v) vvr_close(v);
        return rc;
    }
    if (!v) { if (kind == 't') return srx_place(s, kind, path, path, NULL, 1); return vu_fail(s->err, s->errlen, VU_E_NOTFOUND, "%s has no versions", path); }
    if (!s->r_tag) rc = srx_place(s, kind, path, path, NULL, 0);
    WJBuf l = {0}; WJDoc d; wj_init(&d); int64_t list = -1; if (!rc && !s->stop && !(rc = vvr_log(v, "", 0, 1, NULL, &l, s->err, s->errlen)) && (list = wj_parse(&d, l.p, l.n)) < 0) rc = vu_fail(s->err, s->errlen, VU_E_CORRUPT, "the list of versions cannot be read");
    uint64_t x = list < 0 ? 0 : (uint64_t)list + 1;
    for (uint32_t k = 0; list >= 0 && !rc && !s->stop && k < d.node[list].n; k++, x = wj_next(&d, x)) {
        const int64_t no = vu_get_int(&d, (int64_t)x, "version", -1); if (no < 0) continue;
        snprintf(num, sizeof num, "%lld", (long long)no); if (s->resume && s->r_tag) { if (strcmp(num, s->r_tag)) continue; s->r_tag = NULL; }
        snprintf(s->tag, sizeof s->tag, "\"version\":%s", num); rc = srx_version(s, v, kind, num, path);
        if (rc == VU_E_NOTFOUND) { srx_skipped(s, path, s->err); rc = VU_OK; }      /* a table or folder that was not there then */
        s->tag[0] = 0;
    }
    if (!rc && s->resume && s->r_tag) rc = vu_fail(s->err, s->errlen, VU_E_CONFLICT, "version %s, where the search stopped, is not there any more: begin again", s->r_tag);
    wj_free(&d); free(l.p); vvr_close(v); return rc;
}
static void srx_put(void *who, const uint8_t *p, uint64_t n) { wjb_put((WJBuf *)who, p, n); }
static int srx_replace(Srx *s, WJBuf *o) {
    LpOpt *q = &s->q; const char *text = lp_text(q, "text"), *with = lp_text(q, "with"); if (q->rc) return q->rc; if (!text || !with) return vu_fail(s->err, s->errlen, VU_E_ARG, "'text' and 'with' are wanted");
    int enc = s->fixed == 1 ? 1 : 0; const VcolRegex *re = srx_regex(s, &enc); if (s->fixed > 1 || !re) return lp_bad(q, "encoding", "for a text in the question, which is UTF-8");
    VcolRegexRun *r = vcol_regex_run(re); const uint64_t n = strlen(text); const VcolRegexText t = {(const uint8_t *)text, n, -1, 0}; VcolRegexHit h = {UINT64_MAX, UINT64_MAX, 0, 0}; uint64_t done = 0, sum = 0, *at = (uint64_t *)edit_xmalloc(((size_t)vcol_regex_groups(re) + 1) * 16); WJBuf b = {0}; int rc = VU_OK;
    const int plain = (s->flags & VCOL_RX_PLAIN) != 0;
    for (int f; !rc && (f = vcol_regex_next(r, &t, &h)) != VCOL_RX_NONE; ) {
        if (f != VCOL_RX_HIT) { rc = vu_fail(s->err, s->errlen, VU_E_LIMIT, "the pattern needs too many steps in this text: nothing was replaced"); break; }
        wjb_put(&b, text + done, h.from - done); done = h.to; sum++;
        if (plain) { wjb_put(&b, with, strlen(with)); continue; }
        if (vcol_regex_parts(r, &t, &h, at)) { rc = vu_fail(s->err, s->errlen, VU_E_LIMIT, "the groups of a hit need too much memory or too many steps"); break; }
        const char *why = vcol_regex_replace(re, (const uint8_t *)text, at, with, strlen(with), srx_put, &b); if (why) rc = vu_fail(s->err, s->errlen, VU_E_ARG, "'with': %s", why);
    }
    if (!rc) { wjb_put(&b, text + done, n - done); vu_s(o, "{\"text\":"); (void)wj_quote(b.p ? b.p : (const uint8_t *)"", b.n, 0, o); vu_f(o, ",\"n\":%llu}", VU_U(sum)); }
    free(b.p); free(at); vcol_regex_run_free(r); return rc;
}
static int srx_check(Srx *s, WJBuf *o) {
    VcolRegexErr e; memset(&e, 0, sizeof e); VcolRegex *re = NULL; uint32_t one = 0; const int enc = s->fixed < 0 ? 0 : s->fixed;
    for (; one < s->np; one++) { Srx t = *s; t.pattern = s->pattern + one; t.len = s->len + one; t.np = 1; vcol_regex_free(re); if (!(re = srx_make(&t, enc, &e))) break; }
    if (re && s->np > 1) { vcol_regex_free(re); re = srx_make(s, enc, &e); one = 0; }
    if (!re) { vu_f(o, "{\"good\":false,\"one\":%u,\"at\":%u,\"why\":", one, e.at); vu_q(o, e.text); vu_s(o, "}"); return VU_OK; }
    vu_s(o, "{\"good\":true,\"groups\":["); for (uint32_t k = 1; k <= vcol_regex_groups(re); k++) { if (k > 1) vu_s(o, ","); const char *t = vcol_regex_name(re, k); if (t) vu_q(o, t); else vu_s(o, "null"); }
    vu_f(o, "],\"in_line\":%s}", vcol_regex_in_line(re) ? "true" : "false"); vcol_regex_free(re); return VU_OK;
}
int vcol_search(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) { return vcol_search_as(NULL, ask, n, out, err, errlen); }
int vcol_search_as(const VcolSearchMay *may, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    static const char *const what[] = {"check", "find", "count", "replace"}; char own[512]; if (!err || errlen < 2) { err = own; errlen = sizeof own; } err[0] = 0;
    if (!out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    Srx s; memset(&s, 0, sizeof s); s.err = err; s.errlen = errlen; s.may = may; const uint64_t had = out->n;
    int rc = lp_open(&s.q, ask, n, " do pattern case word regex ascii dotall spaced across hex encoding on text with path archive disk table database tables columns in name user version versions most bytes next binary per_line groups wide size threads program ", err, errlen);
    const char *w = rc ? NULL : s.q.x < 0 ? "" : lp_text(&s.q, "do"); s.what = -1; if (!rc && !(rc = s.q.rc)) { for (int k = 0; k < 4; k++) if (w && !strcmp(w, what[k])) s.what = k; if (s.what < 0) rc = vu_fail(err, errlen, VU_E_ARG, "'do' is check, find, count or replace"); }
    if (!rc) rc = srx_how(&s);
    if (!rc && s.what == SRX_CHECK) rc = srx_check(&s, out);
    else if (!rc && !(rc = srx_pattern(&s))) {
        LpOpt *q = &s.q; const WJNode *b = lp_get(q, q->x, "per_line"); (void)lp_flag(q, "per_line"); s.every = b && b->t == WJ_FALSE; s.groups = lp_flag(q, "groups"); s.binary = lp_flag(q, "binary"); s.most = (uint64_t)lp_in(q, q->x, "most", 1000, 1, 1000000);
        s.left = (uint64_t)lp_in(q, q->x, "bytes", 1 << 30, 1, INT64_MAX); s.wide = (uint64_t)lp_in(q, q->x, "wide", 200, 0, 32768); s.size = (uint64_t)lp_in(q, q->x, "size", 0, 0, INT64_MAX); s.threads = (uint32_t)lp_in(q, q->x, "threads", 0, 0, 1024);
        const char *prog = lp_text(q, "program"); if (prog && strcmp(prog, "none")) (void)lp_bad(q, "program", "none, or left out"); s.show = prog ? "{\"program\":\"none\"}" : NULL;
        if ((rc = q->rc)) ; else if (s.what == SRX_REPLACE) rc = srx_replace(&s, out);
        else if (!(rc = srx_search(&s))) {
            if (s.what == SRX_COUNT) { vu_f(out, "{\"hits\":%llu,\"in\":[", VU_U(s.nhit)); if (s.in.n) wjb_put(out, s.in.p, s.in.n); } else { vu_s(out, "{\"hits\":["); if (s.hits.n) wjb_put(out, s.hits.p, s.hits.n); }
            vu_f(out, "],\"files\":%llu,\"bytes\":%llu,\"skipped\":[", VU_U(s.files), VU_U(s.bytes)); if (s.skipped.n) wjb_put(out, s.skipped.p, s.skipped.n);
            vu_s(out, "],\"next\":"); if (s.next.n) wjb_put(out, s.next.p, s.next.n); else vu_s(out, "null"); vu_s(out, "}");
        }
    }
    if (rc) out->n = had;
    if (!rc) err[0] = 0;
    for (int k = 0; k < 4; k++) vcol_regex_free(s.re[k]);
    srx_forget(&s); free(s.f); free(s.len); free((void *)s.pattern); free(s.hits.p); free(s.in.p); free(s.skipped.p); free(s.next.p); free(s.seen); lp_close(&s.q); return rc;
}
