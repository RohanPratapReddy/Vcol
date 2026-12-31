/* each.c: a text of any length, piece by piece. Part of ../regex.c
 *
 * One thread: a window goes over the text. What is not decided at its end comes again at the beginning of the next one, and a window in which nothing was decided grows, up to `longest`.
 * Several: when no hit can go over the end of a line, a large piece is cut at ends of lines and all parts are searched at the same time. The hits come in the same order and are the same: a part begins behind \n, which it is told. */
#define RGX_SIDE (64u << 10)                                          /* bytes of a line on both sides of a hit */
#define RGX_BEHIND (1u << 20)                                         /* the most that a look behind sees of what a window has left behind */
#define RGX_PART (2u << 20)
#define RGX_THREADS 16
typedef struct {
    const VcolRegex *re; const VcolRegexEach *o; VcolRegexRead read; void *who_read; VcolRegexSee see; void *who_see;
    uint8_t *b; uint64_t cap, n, base; int end; int32_t before;       /* b[0 .. n) is the text from base on */
    uint64_t line, counted, stop, silent;                             /* line: the one of place `counted`. silent: this line has had its hit */
} RgxEach;

static uint64_t rgx_count_lines(int enc, const uint8_t *p, uint64_t n) {
    if (enc < 2) return rgx_lines(p, n);
    uint64_t s = 0; for (uint64_t k = 0; k + 1 < n; k += 2) s += p[k + (enc == 3)] == '\n' && !p[k + (enc == 2)]; return s;
}
static uint64_t rgx_from_line(int enc, const uint8_t *p, uint64_t at, uint64_t most) {      /* where the line begins, at most so far back */
    const uint64_t low = at > most ? at - most : 0;
    if (enc < 2) { while (at > low && p[at - 1] != '\n') at--; return at; }
    while (at >= low + 2 && !(p[at - 2 + (enc == 3)] == '\n' && !p[at - 2 + (enc == 2)])) at -= 2;
    return at;
}
static uint64_t rgx_to_line(int enc, const uint8_t *p, uint64_t at, uint64_t n) {      /* the \n, n: there is none */
    if (enc < 2) { const uint8_t *q = at < n ? (const uint8_t *)memchr(p + at, '\n', (size_t)(n - at)) : NULL; return q ? (uint64_t)(q - p) : n; }
    for (; at + 1 < n; at += 2) if (p[at + (enc == 3)] == '\n' && !p[at + (enc == 2)]) return at;
    return n;
}
static int rgx_each_fill(RgxEach *s, uint64_t want) {
    if (want > s->cap) { s->cap = want; s->b = (uint8_t *)edit_xrealloc(s->b, (size_t)want); }
    while (!s->end && s->n < want) {
        uint64_t got = 0; const int rc = s->read(s->who_read, s->base + s->n, s->b + s->n, want - s->n, &got); if (rc) return rc;
        if (!got) s->end = 1;
        s->n += got < want - s->n ? got : want - s->n;
    }
    return 0;
}
static int32_t rgx_before(const RgxEach *s, uint64_t k) {             /* the character before b[k] */
    if (!k) return s->before;
    uint32_t w; const uint32_t c = rgx_get_back(s->re->enc, s->b, k, &w); return c >= RGX_ODD ? 0 : (int32_t)c;
}
static void rgx_each_count(RgxEach *s, uint64_t to) { if (to > s->counted) { s->line += rgx_count_lines(s->re->enc, s->b + (s->counted - s->base), to - s->counted); s->counted = to; } }
static void rgx_each_drop(RgxEach *s, uint64_t k) {
    rgx_each_count(s, s->base + k); s->before = rgx_before(s, k); s->n -= k; s->base += k; if (s->n) memmove(s->b, s->b + k, (size_t)s->n);
}
/* h: in t, whose first byte is at place `base` */
static int rgx_each_say(RgxEach *s, VcolRegexRun *run, const VcolRegexText *t, uint64_t base, const VcolRegexHit *h, uint64_t line) {
    const int enc = s->re->enc; VcolRegexLine l; VcolRegexHit a = *h; uint64_t z = rgx_to_line(enc, t->p, h->to > h->from && (enc >= 2 || t->p[h->to - 1] == '\n') ? h->to - (enc < 2 ? 1 : 0) : h->to, t->n);
    if (z < h->to) z = h->to;
    l.in = t; l.hit = *h; l.run = run; l.line = line; const uint64_t from = rgx_from_line(enc, t->p, h->from, RGX_SIDE); if (z > h->to + RGX_SIDE) z = h->to + RGX_SIDE;
    l.at = base + from; l.text = t->p + from; l.n = z - from; a.from += base; a.to += base; a.again = 0; return s->see(s->who_see, &a, &l);
}
/* so much of the text before a place is kept: for the line that is shown, and for looks behind */
static uint64_t rgx_side_of(const VcolRegex *re, uint64_t longest) { const uint64_t n = re->behind < RGX_BEHIND ? re->behind : RGX_BEHIND, m = n < longest / 4 ? n : longest / 4; return m > RGX_SIDE ? (m + 1) & ~1ull : RGX_SIDE; }
static int rgx_each_one(RgxEach *s, VcolRegexRun *run, uint64_t block, uint64_t longest, VcolRegexDone *done) {
    uint64_t at = s->base + (done->at - s->base), last = UINT64_MAX, want = block; int rc = 0; const int enc = s->re->enc; const uint64_t side = rgx_side_of(s->re, longest);
    while (!rc) {
        if (s->n < at - s->base + block / 2 && want < at - s->base + block) want = at - s->base + block;
        if ((rc = rgx_each_fill(s, want))) break;
        if (at > s->base + s->n) at = s->base + s->n;                 /* it begins behind the end */
        const int whole = s->end || s->n >= longest; const VcolRegexText t = {s->b, s->n, s->before, !whole}; uint64_t again = UINT64_MAX; int over = 0; rgx_fresh(run);
        for (;;) {
            VcolRegexHit h; const int f = rgx_find(run, &t, at - s->base, 0, &h);
            if (f == VCOL_RX_NONE) { over = 1; break; }
            if (f == VCOL_RX_LIMIT) { rc = f; break; }
            if (f == VCOL_RX_MORE) { again = h.again; break; }
            const uint64_t from = s->base + h.from, to = s->base + h.to; const int empty = from == to;
            if (!(empty && to == last)) {
                const uint64_t eol = rgx_to_line(enc, s->b, h.to, s->n);
                if (eol == s->n && !whole && s->n - h.to < 4096) { again = h.from; break; }      /* the rest of its line comes with the next piece */
                rgx_each_count(s, from);
                if (!s->o->per_line || s->silent != s->line) {
                    if ((rc = rgx_each_say(s, run, &t, s->base, &h, s->line))) { at = from; break; }
                    s->silent = s->line;
                }
                last = to; at = to;
                if (s->o->per_line && !empty && eol > h.to && s->b[h.to - 1] != '\n') { at = s->base + eol; last = UINT64_MAX; if (eol < s->n) at += enc < 2 ? 1 : 2; }      /* the rest of the line does not count */
                if (at > s->stop) { again = at - s->base; break; }
            }
            if (empty) { uint32_t w; const uint32_t c = rgx_right(s->re, &t, at - s->base, &w); if (c == RGX_END) { again = at - s->base; break; } if (!w) { over = 1; break; } at += w; }
        }
        if (rc) break;
        if (over && s->end) { at = s->base + s->n; done->end = 1; break; }
        if (over) again = s->n;                                       /* longer than a hit may be: it goes on behind it */
        if (at < s->base + again) at = s->base + again;
        if (at >= s->stop) break;
        uint64_t keep = rgx_from_line(enc, s->b, again, side); if (over) keep = again; if (s->re->behind) { const uint64_t low = again > side ? again - side : 0; if (low < keep) keep = enc >= 2 ? low & ~1ull : low; }
        if (!keep && s->n >= want) { want = 2 * want < longest ? 2 * want : longest; if (s->n >= longest) keep = again ? again : s->n, at = s->base + keep; }
        if (keep) rgx_each_drop(s, keep);
        if (want < s->n + block / 2) want = s->n + block / 2 < longest ? s->n + block / 2 : longest;
    }
    if (at >= s->base && at <= s->base + s->n) rgx_each_count(s, at);      /* after an error or a hit that was refused: `at` is the place of that hit, and it comes again */
    done->at = at; done->line = s->line; return rc;
}

typedef struct { const VcolRegex *re; VcolRegexRun *run; VcolRegexText t; int per_line, last, limit; struct RgxFound { uint64_t from, to, line; uint32_t which; } *f; uint64_t n, cap, lines, begin; } RgxPart;      /* begin: what stands before it was searched already, and is there to be shown */
static int64_t rgx_part(void *ctx, char *err, size_t errlen) {
    RgxPart *a = (RgxPart *)ctx; VcolRegexHit h = {UINT64_MAX, UINT64_MAX, 0, 0}; uint64_t counted = a->begin, line = 0; (void)err; (void)errlen; a->n = 0; a->limit = 0; rgx_fresh(a->run); int f;
    for (f = rgx_next_at(a->run, &a->t, a->begin, 0, UINT64_MAX, &h); f == VCOL_RX_HIT; ) {
        if (h.from == a->t.n && !a->last) break;                      /* this place belongs to the next part */
        line += rgx_lines(a->t.p + counted, h.from - counted); counted = h.from;
        if (a->n == a->cap) { a->cap = a->cap ? 2 * a->cap : 256; a->f = (struct RgxFound *)edit_xrealloc(a->f, (size_t)a->cap * sizeof *a->f); }
        a->f[a->n++] = (struct RgxFound){h.from, h.to, line, h.which};
        if (!a->per_line) { f = rgx_next(a->run, &a->t, &h); continue; }
        const uint64_t z = rgx_to_line(0, a->t.p, h.to, a->t.n) + 1; if (z > a->t.n) break;      /* the rest of the line does not count */
        f = rgx_next_at(a->run, &a->t, z, 0, UINT64_MAX, &h);
    }
    a->limit = f == VCOL_RX_LIMIT; a->lines = line + rgx_lines(a->t.p + counted, a->t.n - counted); return 0;
}
static int rgx_each_many(RgxEach *s, uint32_t threads, VcolRegexDone *done, int *rest) {      /* *rest: there is a line that is too long: the other way goes on at done->at */
    RgxPart *a = (RgxPart *)edit_xcalloc(threads * sizeof *a); WkTask **task = (WkTask **)edit_xcalloc(threads * sizeof *task); int rc = 0; char no[64]; const uint64_t want = (uint64_t)threads * RGX_PART;
    for (uint32_t k = 0; k < threads; k++) a[k].run = vcol_regex_run(s->re);
    while (!rc) {
        if ((rc = rgx_each_fill(s, want))) break;
        uint64_t n = s->n; if (!s->end) { while (n && s->b[n - 1] != '\n') n--; if (!n) { *rest = 1; break; } }
        if (s->base + n < s->counted) { *rest = 1; break; }
        uint32_t parts = 0; uint64_t from = 0; const uint64_t each = n / threads + 1;
        do {
            uint64_t to = n - from > each ? from + each : n; if (to < n) { to = rgx_to_line(0, s->b, to, n); if (to < n) to++; }
            if (parts + 1 == threads) to = n;
            a[parts].re = s->re; a[parts].t = (VcolRegexText){s->b + from, to - from, from ? '\n' : s->before, 0}; a[parts].per_line = s->o->per_line; a[parts].last = s->end && to == n; a[parts].begin = !from && s->counted > s->base ? s->counted - s->base : 0; parts++; from = to;
        } while (from < n);
        for (uint32_t k = 1; k < parts; k++) { const WkJob j = {.fn = rgx_part, .ctx = &a[k]}; if (wk_go(&j, &task[k], no, sizeof no)) { task[k] = NULL; (void)rgx_part(&a[k], no, sizeof no); } }
        (void)rgx_part(&a[0], no, sizeof no);
        for (uint32_t k = 1; k < parts; k++) if (task[k]) { if (wk_wait(task[k], WK_FOREVER, no, sizeof no) < 0) rc = -1; wk_free(task[k]); task[k] = NULL; }      /* the program ends */
        for (uint32_t k = 0; k < parts && !rc; k++) {
            const uint64_t base = s->base + (uint64_t)(a[k].t.p - s->b); done->at = base; done->line = s->line;
            for (uint64_t i = 0; i < a[k].n && !rc; i++) { const VcolRegexHit h = {a[k].f[i].from, a[k].f[i].to, a[k].f[i].which, 0}; done->at = base + h.from; done->line = s->line + a[k].f[i].line; rc = rgx_each_say(s, a[k].run, &a[k].t, base, &h, s->line + a[k].f[i].line); }
            if (!rc && a[k].limit) rc = VCOL_RX_LIMIT;
            if (!rc) s->line += a[k].lines;
        }
        if (rc) break;
        s->before = '\n'; s->base += n; s->n -= n; if (s->n) memmove(s->b, s->b + n, (size_t)s->n);
        s->counted = done->at = s->base; done->line = s->line; if (s->end) { done->end = 1; break; }
        if (s->base >= s->stop) break;
    }
    for (uint32_t k = 0; k < threads; k++) { vcol_regex_run_free(a[k].run); free(a[k].f); }
    free(a); free(task); return rc;
}
int vcol_regex_each(const VcolRegex *re, const VcolRegexEach *o, VcolRegexRead read, void *who_read, VcolRegexSee see, void *who_see, VcolRegexDone *done) {
    static const VcolRegexEach none; VcolRegexDone own; RgxEach s; memset(&s, 0, sizeof s); if (!o) o = &none; if (!done) done = &own;
    s.re = re; s.o = o; s.read = read; s.who_read = who_read; s.see = see; s.who_see = who_see; s.line = o->line ? o->line : 1; s.before = -1; s.stop = o->most && o->most < UINT64_MAX - o->from ? o->from + o->most : UINT64_MAX;
    memset(done, 0, sizeof *done); done->at = o->from; done->line = s.line; const uint64_t longest = o->longest >= 4096 ? o->longest : 64ull << 20, block = o->block >= 4096 ? o->block < longest ? o->block : longest : 1u << 20; int rc = 0;
    s.base = s.counted = o->from; if (o->from) { const uint64_t side = rgx_side_of(re, longest); uint64_t back = o->from < side ? o->from : side; if (re->enc >= 2 && (back & 1)) back--; s.base -= back; if (s.base) s.before = 0; }      /* the line up to there is shown with the first hit */
    int go = 1;
    if (o->threads != 1 && re->in_line == 1) {
        rc = rgx_each_fill(&s, RGX_PART + (s.counted - s.base) + RGX_SIDE); uint32_t threads = o->threads > 0 ? (uint32_t)o->threads : rgx_cores(); if (threads > RGX_THREADS) threads = RGX_THREADS;
        if (!rc && !s.end && threads > 1) { int rest = 0; rc = rgx_each_many(&s, threads, done, &rest); go = rest; }
    }
    if (!rc && go) { VcolRegexRun *run = vcol_regex_run(re); rc = rgx_each_one(&s, run, block, longest, done); vcol_regex_run_free(run); }
    free(s.b); return rc;
}
