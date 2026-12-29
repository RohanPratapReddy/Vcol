/* regex.c: patterns, part of exec.c. For the ~ operator and regexp_ functions of SQL and for $regex of documents. */
#ifndef VCOL_EXEC_H
typedef int vdb_regex_part_of_vcol_c;
#else

/* A set of places in the pattern goes through the text once, so the time is at most length of the text times length of the pattern, whatever the pattern is */
enum { MR_SET, MR_ANY, MR_SPLIT, MR_JMP, MR_BOL, MR_EOL, MR_WORD, MR_NWORD, MR_BEGIN, MR_END, MR_SAVE, MR_OK };
typedef struct { uint8_t op, neg; uint32_t x, y; } MIns;             /* SET: ranges x .. x + y; SPLIT: x is tried first, with neg y; SAVE: this place is the x-th border of a group */
typedef struct MRe { MIns *i; uint32_t n, cap; uint32_t (*rg)[2]; uint32_t nr, rcap; int icase, multi, dot, ext; const char *p, *e; const char *why; int deep; uint32_t ngroup; int lazy; } MRe;
static uint32_t mr_cp(const char **p, const char *e) {
    const uint8_t *s = (const uint8_t *)*p; uint32_t c = *s, n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    if (n > 1) { if ((uint64_t)(e - *p) < n) n = 1; else { c &= 0xffu >> (n + 1); for (uint32_t k = 1; k < n; k++) c = c << 6 | (s[k] & 63); } }
    *p += n;
    return c;
}
static uint32_t mr_low(uint32_t c) { return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3a9) || (c >= 0x410 && c <= 0x42f) ? c + 32 : c >= 0x400 && c <= 0x40f ? c + 80 : c; }
static uint32_t mr_ins(MRe *r, int op, uint32_t x, uint32_t y) {
    if (r->n >= 20000) { r->why = "it is too large"; return 0; }
    if (r->n == r->cap) { r->cap = r->cap ? 2 * r->cap : 32; r->i = (MIns *)conv_xrealloc(r->i, r->cap * sizeof *r->i); }
    r->i[r->n] = (MIns){(uint8_t)op, (uint8_t)(op == MR_SPLIT && r->lazy), x, y};
    return r->n++;
}
static void mr_range(MRe *r, uint32_t a, uint32_t b) { if (r->nr == r->rcap) { r->rcap = r->rcap ? 2 * r->rcap : 32; r->rg = (uint32_t(*)[2])conv_xrealloc(r->rg, r->rcap * sizeof *r->rg); } r->rg[r->nr][0] = a; r->rg[r->nr++][1] = b; }
static int mr_class(MRe *r, char c) {                                /* \d \w \s and their opposites */
    static const uint32_t d[][2] = {{'0', '9'}}, w[][2] = {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}}, s[][2] = {{9, 13}, {' ', ' '}};
    int l = c | 32; const uint32_t (*t)[2] = l == 'd' ? d : l == 'w' ? w : s; uint32_t n = l == 'd' ? 1 : l == 'w' ? 4 : 2, from = 0;
    if (l != 'd' && l != 'w' && l != 's') return 0;
    if (c == l) for (uint32_t k = 0; k < n; k++) mr_range(r, t[k][0], t[k][1]);
    else { for (uint32_t k = 0; k < n; k++) { if (t[k][0] > from) mr_range(r, from, t[k][0] - 1); from = t[k][1] + 1; } mr_range(r, from, 0x10ffff); }
    return 1;
}
static uint32_t mr_esc(MRe *r) {                                     /* after the backslash, one character */
    uint32_t c = mr_cp(&r->p, r->e);
    switch (c) {
    case 'n': return '\n'; case 't': return '\t'; case 'r': return '\r'; case 'f': return '\f'; case 'v': return '\v'; case 'e': return 27; case 'a': return 7;
    case 'x': { uint32_t v = 0; int br = r->p < r->e && *r->p == '{', k = 0; if (br) r->p++; for (; r->p < r->e && k < (br ? 6 : 2) && isxdigit((uint8_t)*r->p); k++) v = v * 16 + (uint32_t)(isdigit((uint8_t)*r->p) ? *r->p - '0' : (*r->p | 32) - 'a' + 10), r->p++; if (br && r->p < r->e && *r->p == '}') r->p++; return v; }
    default: if (c < 128 && isalnum((int)c)) r->why = c >= '1' && c <= '9' ? "back references are not supported" : "an escape that is not known here"; return c;
    }
}
static void mr_alt(MRe *r);
static int mr_atom(MRe *r) {                                         /* 0: nothing here */
    if (r->ext) for (;;) { while (r->p < r->e && isspace((uint8_t)*r->p)) r->p++; if (r->p < r->e && *r->p == '#') { while (r->p < r->e && *r->p != '\n') r->p++; continue; } break; }
    if (r->p >= r->e || *r->p == '|' || *r->p == ')') return 0;
    uint32_t c = mr_cp(&r->p, r->e), at = r->nr;
    switch (c) {
    case '(': {
        int ic = r->icase, save = 1; uint32_t no = 0;
        if (r->p < r->e && *r->p == '?') {
            r->p++;
            if (r->p < r->e && *r->p == ':') { r->p++; save = 0; }
            else if (r->p < r->e && *r->p == 'i') { r->p++; r->icase = 1; save = 0; if (r->p < r->e && *r->p == ')') { r->p++; mr_ins(r, MR_JMP, r->n + 1, 0); return 1; } if (r->p < r->e && *r->p == ':') r->p++; else { r->why = "this group is not supported"; return 0; } }
            else { r->why = "look-around and named groups are not supported"; return 0; }
        }
        if (++r->deep > 200) { r->why = "it is nested too deep"; return 0; }
        if (save) { no = ++r->ngroup; mr_ins(r, MR_SAVE, 2 * no, 0); }
        mr_alt(r); r->deep--;
        if (save && !r->why) mr_ins(r, MR_SAVE, 2 * no + 1, 0);
        if (!r->why && (r->p >= r->e || *r->p++ != ')')) r->why = "a bracket is not closed";
        r->icase = ic;
        return 1;
    }
    case '^': mr_ins(r, r->multi ? MR_BOL : MR_BEGIN, 0, 0); return 2;
    case '$': mr_ins(r, MR_EOL, (uint32_t)r->multi, 0); return 2;
    case '.': if (r->dot) mr_range(r, 0, 0x10ffff); else { mr_range(r, 0, 9); mr_range(r, 11, 0x10ffff); } break;
    case '*': case '+': case '?': r->why = "nothing stands before a repetition"; return 0;
    case '[': {
        int neg = r->p < r->e && *r->p == '^', first = 1;
        if (neg) r->p++;
        while (r->p < r->e && (*r->p != ']' || first)) {
            first = 0;
            if (*r->p == '[' && r->p + 1 < r->e && r->p[1] == ':') {
                static const struct { const char *n; uint32_t g[4][2]; int k; } nm[] = {{"alpha", {{'A', 'Z'}, {'a', 'z'}}, 2}, {"digit", {{'0', '9'}}, 1}, {"alnum", {{'0', '9'}, {'A', 'Z'}, {'a', 'z'}}, 3}, {"space", {{9, 13}, {32, 32}}, 2}, {"upper", {{'A', 'Z'}}, 1}, {"lower", {{'a', 'z'}}, 1}, {"punct", {{33, 47}, {58, 64}, {91, 96}, {123, 126}}, 4}, {"xdigit", {{'0', '9'}, {'A', 'F'}, {'a', 'f'}}, 3}};
                int hit = 0;
                for (size_t k = 0; k < sizeof nm / sizeof *nm; k++) { size_t l = strlen(nm[k].n); if ((size_t)(r->e - r->p) >= l + 4 && !memcmp(r->p + 2, nm[k].n, l) && r->p[l + 2] == ':' && r->p[l + 3] == ']') { for (int z = 0; z < nm[k].k; z++) mr_range(r, nm[k].g[z][0], nm[k].g[z][1]); r->p += l + 4; hit = 1; break; } }
                if (hit) continue;
            }
            uint32_t a = mr_cp(&r->p, r->e), b;
            if (a == '\\') { if (r->p >= r->e) break; if (strchr("dwsDWS", *r->p)) { mr_class(r, *r->p++); continue; } if (*r->p == 'b') { r->p++; a = 8; } else a = mr_esc(r); }
            b = a;
            if (r->p + 1 < r->e && *r->p == '-' && r->p[1] != ']') { r->p++; b = mr_cp(&r->p, r->e); if (b == '\\' && r->p < r->e) b = mr_esc(r); if (b < a) r->why = "a range that goes down"; }
            mr_range(r, a, b);
        }
        if (r->p >= r->e) { r->why = "'[' is not closed"; return 0; }
        r->p++;
        const uint32_t z = mr_ins(r, MR_SET, at, r->nr - at);      /* first: it can move r->i */
        if (!r->why) r->i[z].neg = (uint8_t)(neg | r->icase << 1);
        return 1;
    }
    case '\\':
        if (r->p >= r->e) { r->why = "a backslash at the end"; return 0; }
        if (*r->p == 'b' || *r->p == 'B') { mr_ins(r, *r->p++ == 'b' ? MR_WORD : MR_NWORD, 0, 0); return 2; }
        if (*r->p == 'A') { r->p++; mr_ins(r, MR_BEGIN, 0, 0); return 2; }
        if (*r->p == 'z' || *r->p == 'Z') { mr_ins(r, *r->p++ == 'z' ? MR_END : MR_EOL, 0, 0); return 2; }
        if (strchr("dwsDWS", *r->p)) { mr_class(r, *r->p++); break; }
        c = mr_esc(r);
        /* fall through */
    default: mr_range(r, c, c);
    }
    const uint32_t z = mr_ins(r, MR_SET, at, r->nr - at);      /* first: it can move r->i */
    if (!r->why) r->i[z].neg = (uint8_t)(r->icase << 1);
    return 1;
}
static void mr_again(MRe *r, uint32_t a, uint32_t n) {               /* the instructions a .. a + n once more, at the end */
    uint32_t to = r->n;
    for (uint32_t k = 0; k < n && !r->why; k++) { MIns i = r->i[a + k]; uint32_t z = mr_ins(r, i.op, i.x, i.y); if (r->why) return; r->i[z].neg = i.neg; if (i.op == MR_JMP || i.op == MR_SPLIT) { r->i[z].x = i.x - a + to; if (i.op == MR_SPLIT) r->i[z].y = i.y - a + to; } }
}
static void mr_shift(MRe *r, uint32_t a) {                           /* room for one instruction before a */
    mr_ins(r, MR_JMP, 0, 0);
    if (r->why) return;
    memmove(r->i + a + 1, r->i + a, (r->n - 1 - a) * sizeof *r->i);
    for (uint32_t k = a + 1; k < r->n; k++) if (r->i[k].op == MR_JMP || r->i[k].op == MR_SPLIT) { if (r->i[k].x >= a) r->i[k].x++; if (r->i[k].op == MR_SPLIT && r->i[k].y >= a) r->i[k].y++; }
}
static void mr_seq(MRe *r) {
    for (;;) {
        uint32_t a = r->n, lo = 1, hi = 1; int got = mr_atom(r);
        if (!got || r->why) return;
        while (r->p < r->e && !r->why) {
            if (*r->p == '*') { lo = 0; hi = UINT32_MAX; r->p++; } else if (*r->p == '+') { lo = 1; hi = UINT32_MAX; r->p++; } else if (*r->p == '?') { lo = 0; hi = 1; r->p++; }
            else if (*r->p == '{' && r->p + 1 < r->e && isdigit((uint8_t)r->p[1])) {
                const char *s = r->p + 1; uint32_t x = 0, y; int more = 0;
                while (s < r->e && isdigit((uint8_t)*s) && x < 10000) x = x * 10 + (uint32_t)(*s++ - '0');
                y = x;
                if (s < r->e && *s == ',') { s++; more = 1; y = UINT32_MAX; if (s < r->e && isdigit((uint8_t)*s)) { y = 0; while (s < r->e && isdigit((uint8_t)*s) && y < 10000) y = y * 10 + (uint32_t)(*s++ - '0'); } }
                (void)more;
                if (s >= r->e || *s != '}') break;
                r->p = s + 1; lo = x; hi = y;
                if (lo > 1000 || (hi != UINT32_MAX && (hi > 1000 || hi < lo))) { r->why = "a repetition of more than 1000, or a wrong one"; return; }
            } else break;
            if (r->p < r->e && *r->p == '+') { r->why = "a repetition that gives nothing back is not supported"; return; }
            r->lazy = r->p < r->e && *r->p == '?'; if (r->lazy) r->p++;      /* whether it is there does not change, only which part mr_span names */
            uint32_t n = r->n - a;
            if (hi == 0) { r->n = a; mr_ins(r, MR_JMP, a + 1, 0); r->lazy = 0; break; }
            if (!lo) { mr_shift(r, a); if (r->why) return; r->i[a] = (MIns){MR_SPLIT, (uint8_t)r->lazy, a + 1, 0}; if (hi == UINT32_MAX) mr_ins(r, MR_JMP, a, 0); r->i[a].y = r->n; if (hi != UINT32_MAX && hi > 1) { for (uint32_t k = 1; k < hi && !r->why; k++) { uint32_t s = mr_ins(r, MR_SPLIT, r->n + 1, 0), b = r->n; mr_again(r, a + 1, n); if (!r->why) r->i[s].y = r->n; (void)b; } } }
            else {
                for (uint32_t k = 1; k < lo && !r->why; k++) mr_again(r, a, n);
                if (hi == UINT32_MAX) { uint32_t s = mr_ins(r, MR_SPLIT, r->n - n, 0); if (!r->why) r->i[s].y = r->n; }
                else for (uint32_t k = lo; k < hi && !r->why; k++) { uint32_t s = mr_ins(r, MR_SPLIT, r->n + 1, 0); mr_again(r, a, n); if (!r->why) r->i[s].y = r->n; }
            }
            r->lazy = 0;
            break;
        }
    }
}
static void mr_alt(MRe *r) {
    uint32_t a = r->n; mr_seq(r);
    while (!r->why && r->p < r->e && *r->p == '|') { r->p++; mr_shift(r, a); if (r->why) return; uint32_t j = mr_ins(r, MR_JMP, 0, 0); r->i[a] = (MIns){MR_SPLIT, 0, a + 1, r->n}; mr_alt(r); if (!r->why) r->i[j].x = r->n; }
}
static void mr_free(MRe *r) { if (r) { free(r->i); free(r->rg); free(r); } }
static MRe *mr_make(const char *p, uint32_t n, const char *opt, const char **why) {
    MRe *r = (MRe *)edit_xcalloc(sizeof *r);
    r->p = p; r->e = p + n;
    for (; opt && *opt; opt++) { if (*opt == 'i') r->icase = 1; else if (*opt == 'm') r->multi = 1; else if (*opt == 's') r->dot = 1; else if (*opt == 'x') r->ext = 1; else if (*opt != 'u' && *opt != 'g') r->why = "an option that is not known here"; }
    mr_ins(r, MR_JMP, 1, 0);
    mr_alt(r);
    if (!r->why && r->p < r->e) r->why = "a ')' without its '('";
    mr_ins(r, MR_OK, 0, 0);
    if (r->why) { *why = r->why; mr_free(r); return NULL; }
    return r;
}
static int mr_in(const MRe *r, const MIns *i, uint32_t c) {
    int hit = 0; uint32_t l = i->neg & 2 ? mr_low(c) : c;
    for (uint32_t k = i->x; k < i->x + i->y && !hit; k++) { hit = c >= r->rg[k][0] && c <= r->rg[k][1]; if (!hit && i->neg & 2) hit = (l >= r->rg[k][0] && l <= r->rg[k][1]) || (l < 128 && isalpha((int)l) && l - 32 >= r->rg[k][0] && l - 32 <= r->rg[k][1]) || (r->rg[k][0] == r->rg[k][1] && mr_low(r->rg[k][0]) == l); }
    return hit != (i->neg & 1);
}
static int mr_wordy(const char *s, const char *p, const char *e) { (void)s; return p < e && (isalnum((uint8_t)*p) || *p == '_'); }
static int mr_find(const MRe *r, const char *s, uint32_t n) {
    const char *e = s + n, *p = s; int hit = 0;
    uint32_t *now = (uint32_t *)edit_xmalloc((size_t)r->n * 16 + 16), *next = now + r->n, *todo = next + r->n, nn = 0; uint32_t *mark = (uint32_t *)edit_xcalloc((size_t)r->n * 4 + 4), gen = 0;
    for (;;) {
        uint32_t nt = 0, m = 0; gen++;
        if (nn) memcpy(now, next, nn * 4);
        for (uint32_t k = 0; k <= nn && !hit; k++) {                 /* where the last character led to, and the beginning */
            todo[nt++] = k < nn ? now[k] : 0;
            while (nt && !hit) {
                uint32_t a = todo[--nt];
                if (mark[a] == gen) continue;
                mark[a] = gen;
                const MIns *i = &r->i[a]; int go = 0;
                switch (i->op) {
                case MR_JMP: a = i->x; go = 1; break;
                case MR_SPLIT: if (nt < 2 * r->n - 1 && mark[i->y] != gen) todo[nt++] = i->y; a = i->x; go = 1; break;
                case MR_BOL: go = p == s || p[-1] == '\n'; a++; break;
                case MR_BEGIN: go = p == s; a++; break;
                case MR_END: go = p == e; a++; break;
                case MR_EOL: go = p == e || (*p == '\n' && (i->x || p + 1 == e)); a++; break;
                case MR_WORD: case MR_NWORD: { int x = p > s && mr_wordy(s, p - 1, e), y = mr_wordy(s, p, e); go = (x != y) == (i->op == MR_WORD); a++; break; }
                case MR_SAVE: go = 1; a++; break;
                case MR_OK: hit = 1; break;
                default: next[m++] = a;
                }
                if (go && mark[a] != gen) todo[nt++] = a;
            }
        }
        if (hit || p >= e) break;
        uint32_t c = mr_cp(&p, e); nn = 0;
        for (uint32_t k = 0; k < m; k++) if (mr_in(r, &r->i[next[k]], c)) next[nn++] = next[k] + 1;
    }
    free(now); free(mark);
    return hit;
}

/* The first place at or after `from` that fits, and what its groups hold: at[2k], at[2k + 1] are the borders of group k in bytes, 0 the whole; UINT32_MAX: that group was not used.
 * At most MR_GROUPS groups are told. As in other engines the leftmost one wins, then what stands first in the pattern */
enum { MR_GROUPS = 10 };
typedef struct { uint32_t at[2 * MR_GROUPS]; } MCaps;
typedef struct { const MRe *r; const char *s, *e; uint32_t *mark, gen; uint32_t *pc; MCaps *cap; uint32_t n; uint32_t *todo; MCaps *kept; } MRun;
static void mr_reach(MRun *x, uint32_t from, const char *p, const MCaps *c) {      /* all places that can be reached without a character, in the order of the pattern */
    const MRe *r = x->r; uint32_t nt = 0; x->todo[nt] = from; x->kept[nt++] = *c;
    while (nt) {
        uint32_t a = x->todo[--nt]; MCaps k = x->kept[nt];
        for (;;) {
            if (x->mark[a] == x->gen) break;
            x->mark[a] = x->gen;
            const MIns *i = &r->i[a]; int go = 1;
            switch (i->op) {
            case MR_JMP: a = i->x; continue;
            case MR_SPLIT: { const uint32_t one = i->neg ? i->y : i->x, two = i->neg ? i->x : i->y; if (x->mark[two] != x->gen) { x->todo[nt] = two; x->kept[nt++] = k; } a = one; continue; }
            case MR_SAVE: if (i->x < 2 * MR_GROUPS) k.at[i->x] = (uint32_t)(p - x->s); a++; continue;
            case MR_BOL: go = p == x->s || p[-1] == '\n'; break;
            case MR_BEGIN: go = p == x->s; break;
            case MR_END: go = p == x->e; break;
            case MR_EOL: go = p == x->e || (*p == '\n' && (i->x || p + 1 == x->e)); break;
            case MR_WORD: case MR_NWORD: { int u = p > x->s && mr_wordy(x->s, p - 1, x->e), v = mr_wordy(x->s, p, x->e); go = (u != v) == (i->op == MR_WORD); break; }
            default: x->pc[x->n] = a; x->cap[x->n++] = k; go = 0;
            }
            if (!go) break;
            a++;
        }
    }
}
static int mr_span(const MRe *r, const char *s, uint32_t n, uint32_t from, MCaps *out) {
    const size_t m = (size_t)r->n + 1; int hit = 0;
    uint32_t *u = (uint32_t *)edit_xcalloc(m * 5 * 4); MCaps *k = (MCaps *)edit_xmalloc(m * 4 * sizeof *k), none;
    memset(&none, 255, sizeof none);
    MRun now = {r, s, s + n, u, 0, u + m, k, 0, u + 2 * m, k + m}, next = now; next.pc = u + 4 * m; next.cap = k + 3 * m;      /* todo has 2m places */
    for (const char *p = s + from;;) {
        now.gen++;
        if (!hit) { MCaps c = none; c.at[0] = (uint32_t)(p - s); for (uint32_t z = 0; z < now.n; z++) now.mark[now.pc[z]] = now.gen; mr_reach(&now, 0, p, &c); }
        if (!now.n) break;
        const char *q = p; const int end = p >= now.e; const uint32_t ch = end ? 0 : mr_cp(&q, now.e);
        next.n = 0; next.gen = now.gen + 1; now.gen++;
        for (uint32_t z = 0; z < now.n; z++) {
            const MIns *i = &r->i[now.pc[z]];
            if (i->op == MR_OK) { *out = now.cap[z]; out->at[1] = (uint32_t)(p - s); hit = 1; break; }      /* those behind it come later in the pattern */
            if (!end && mr_in(r, i, ch)) mr_reach(&next, now.pc[z] + 1, q, &now.cap[z]);
        }
        if (end) break;
        uint32_t *tp = now.pc; MCaps *tc = now.cap; now.pc = next.pc; now.cap = next.cap; now.n = next.n; next.pc = tp; next.cap = tc;
        p = q;
        if (!now.n && hit) break;
    }
    free(u); free(k);
    return hit;
}
#endif
