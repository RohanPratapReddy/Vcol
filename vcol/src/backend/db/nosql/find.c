/* find.c: the stage $search: words in documents, ranked. Every document of the collection is read; the score of a word is BM25 (k1 1.2, b 0.75) with the counts of this very state, for each
 * field by itself. A document that was found has its score at MV.o, a place no other object uses, where {$meta: "searchScore"} finds it. doc2.c includes this file. */

/* ---- words: letters and digits of all scripts, in small letters; Chinese characters and Hiragana one by one; ' . and , inside of a word or number belong to it */
static uint32_t ms_char(const uint8_t *p, uint64_t n, uint32_t *c) {
    if (*p < 0x80) { *c = *p; return 1; }
    const uint32_t k = *p >= 0xF0 ? 4 : *p >= 0xE0 ? 3 : *p >= 0xC0 ? 2 : 1;
    if (k == 1 || k > n) { *c = 0xFFFD; return 1; }
    *c = *p & (0x7Fu >> k); for (uint32_t z = 1; z < k; z++) *c = *c << 6 | (p[z] & 0x3F);
    return k;
}
static int ms_wordy(uint32_t c) {
    if (c < 0x80) return isalnum((int)c) || c == '_';
    if (c < 0xC0) return c == 0xAA || c == 0xB5 || c == 0xBA;
    return c != 0xD7 && c != 0xF7 && !(c >= 0x2000 && c < 0x2070) && !(c >= 0x20A0 && c < 0x2C00) && !(c >= 0x2E00 && c < 0x2E80) && !(c >= 0x3000 && c < 0x3005) && !(c >= 0x3008 && c < 0x3021) && !(c >= 0xFE30 && c < 0xFE70) && !(c >= 0xFF00 && c < 0xFF10) && !(c >= 0xFF1A && c < 0xFF21) && c < 0xFFF0 + 0u ? 1 : c >= 0x10000 && !(c >= 0x1F000 && c < 0x1FB00);
}
static int ms_alone(uint32_t c) { return (c >= 0x3041 && c < 0x30A0) || (c >= 0x3400 && c < 0xA000) || (c >= 0xF900 && c < 0xFB00) || (c >= 0x20000 && c < 0x32000); }
static uint32_t ms_low(uint32_t c) {
    if (c < 0x80) return (uint32_t)tolower((int)c);
    if ((c >= 0xC0 && c < 0xDF && c != 0xD7) || (c >= 0x391 && c < 0x3AC && c != 0x3A2) || (c >= 0x410 && c < 0x430)) return c + 32;
    if (c >= 0x400 && c < 0x410) return c + 80;
    if ((c >= 0x100 && c < 0x138 && c != 0x130 && c != 0x131) || (c >= 0x14A && c < 0x178) || (c >= 0x460 && c < 0x482) || (c >= 0x48A && c < 0x4C0) || (c >= 0x4D0 && c < 0x530) || (c >= 0x1E00 && c < 0x1E96) || (c >= 0x1EA0 && c < 0x1F00)) return c | 1;
    if ((c >= 0x139 && c < 0x149) || (c >= 0x179 && c < 0x17F)) return c & 1 ? c + 1 : c;
    return c == 0x178 ? 0xFF : c == 0x3C2 ? 0x3C3 : c >= 0x531 && c < 0x557 ? c + 48 : c;
}
static void ms_put(WJBuf *b, uint32_t c) { uint8_t u[4]; uint32_t n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4; if (n == 1) u[0] = (uint8_t)c; else { for (uint32_t z = n - 1; z; z--) { u[z] = (uint8_t)(0x80 | (c & 0x3F)); c >>= 6; } u[0] = (uint8_t)((0xF00u >> n & 0xFF) | c); } wjb_put(b, u, n); }
typedef struct { const uint8_t *p; uint64_t n, at; WJBuf w; } MSay;
static int ms_next(MSay *s) {                                         /* the next word, in w */
    s->w.n = 0; uint32_t last = 0;
    while (s->at < s->n) {
        uint32_t c, d = 0; const uint32_t k = ms_char(s->p + s->at, s->n - s->at, &c);
        if (ms_wordy(c)) { if (ms_alone(c)) { if (s->w.n) return 1; ms_put(&s->w, c); s->at += k; return 1; } ms_put(&s->w, last = ms_low(c)); s->at += k; continue; }
        if (s->w.n) {
            if (s->at + k < s->n) ms_char(s->p + s->at + k, s->n - s->at - k, &d);
            const int num = last >= '0' && last <= '9' && d >= '0' && d <= '9', text = !(last >= '0' && last <= '9') && !(d >= '0' && d <= '9');
            if (!d || !ms_wordy(d) || ms_alone(d) || !((c == '\'' || c == 0x2019) ? text : c == '.' ? num || text : c == ',' && num)) return 1;
            ms_put(&s->w, c == 0x2019 ? '\'' : c);
        }
        s->at += k;
    }
    return s->w.n != 0;
}

/* ---- the question */

enum { MS_TERM, MS_WORDS, MS_PHRASE, MS_WILD, MS_TEST, MS_ALL };
typedef struct { const char *w; uint32_t n; uint32_t field; int edits, prefix, max; uint64_t df; } MTerm;      /* a word in a field, and in how many documents it stands */
typedef struct { const char *path; uint32_t n; int wild; uint64_t docs, words; } MField;      /* wild: a pattern of names. docs, words: how many have it, how many words are in it altogether */
typedef struct MAsk {
    int kind; uint32_t *term, nterm, field; int all; uint32_t slop, col; const MV *test; const char *pat; uint32_t npat;      /* the terms; of a phrase in their order. col: where a phrase, pattern or test keeps its number */
    struct MAsk *kid; uint32_t nkid; int role, least; double boost, constant; int fixed;      /* role in the one around it: 0 must, 1 should, 2 filter, 3 mustNot. least: so many of should */
} MAsk;
typedef struct { MQ *q; MField *f; uint32_t nf; MTerm *t; uint32_t nt; uint32_t ncol; MAsk **leaf; uint32_t nleaf; float *hit; uint32_t *len; } MSearch;      /* hit: per document, first the terms, then the others; len: per document and field, its words */
#define MS_MORE(p, n) (!((n) & ((n) - 1)) || !(n) ? ms_grow(s->q, (void **)&(p), (n), sizeof *(p)) : 0)
static int ms_grow(MQ *q, void **p, uint32_t n, size_t w) { void *e = xm_get(q->m, (uint64_t)(n ? 2 * n : 1) * w); if (!e) return MQ_BIG(); if (n) memcpy(e, *p, n * w); *p = e; return 0; }
static int ms_field(MSearch *s, const char *p, uint32_t n, int wild, uint32_t *o) {
    MQ *q = s->q;
    if (!n) return MQ_NO(VU_E_ARG, "$search: a path cannot be empty");
    for (uint32_t k = 0; k < s->nf; k++) if (s->f[k].n == n && s->f[k].wild == wild && !memcmp(s->f[k].path, p, n)) { *o = k; return VU_OK; }
    if (s->nf == 64) return MQ_NO(VU_E_LIMIT, "$search: at most 64 paths");
    if (MS_MORE(s->f, s->nf)) return VU_E_LIMIT;
    s->f[s->nf] = (MField){p, n, wild, 0, 0}; *o = s->nf++;
    return VU_OK;
}
static int ms_term(MSearch *s, const char *w, uint32_t n, uint32_t field, int edits, int prefix, int max, uint32_t *o) {
    for (uint32_t k = 0; k < s->nt; k++) if (s->t[k].n == n && s->t[k].field == field && s->t[k].edits == edits && s->t[k].prefix == prefix && !memcmp(s->t[k].w, w, n)) { *o = k; return VU_OK; }
    MQ *q = s->q; if (s->nt == 1024) return MQ_NO(VU_E_LIMIT, "$search: at most 1024 words");
    if (MS_MORE(s->t, s->nt)) return VU_E_LIMIT;
    s->t[s->nt] = (MTerm){w, n, field, edits, prefix, max, 0}; *o = s->nt++;
    return VU_OK;
}
static int ms_kid(MSearch *s, MAsk *a, MAsk **o) { MQ *q = s->q; if (a->nkid == 1024) return MQ_NO(VU_E_LIMIT, "$search: too many clauses"); if (!(a->nkid & (a->nkid - 1)) || !a->nkid) if (ms_grow(q, (void **)&a->kid, a->nkid, sizeof *a->kid)) return VU_E_LIMIT; *o = &a->kid[a->nkid++]; memset(*o, 0, sizeof **o); (*o)->boost = 1; return VU_OK; }
static int ms_known(MQ *q, const MV *op, const char *const *k) { for (uint32_t z = 0; z < op->n; z++) { int hit = mv_is(&op->u.v[z], "score"); for (const char *const *y = k; *y && !hit; y++) hit = mv_is(&op->u.v[z], *y); if (!hit) return MQ_NO(VU_E_UNSUPPORTED, "$search: %.*s: '%.*s' is not supported", (int)op->kn, op->k, (int)op->u.v[z].kn, op->u.v[z].k); } return VU_OK; }
static int ms_int(MQ *q, const MV *v, const char *k, int64_t lo, int64_t hi, int64_t *o) { if ((v = mv_at(v, k)) && (!mv_whole(v, o) || *o < lo || *o > hi)) return MQ_NO(VU_E_ARG, "$search: %s has to be a whole number from %lld to %lld", k, (long long)lo, (long long)hi); return VU_OK; }
/* the paths and texts of an operator: a value or a list of them */
static int ms_paths(MSearch *s, const MV *op, uint32_t *o, uint32_t *n) {
    MQ *q = s->q; const MV *p = mv_at(op, "path"); int rc = VU_OK; *n = 0;
    if (!p) return MQ_NO(VU_E_ARG, "$search: %.*s needs a path", (int)op->kn, op->k);
    for (uint32_t k = 0; k < (p->t == M_ARR ? p->n : 1) && !rc; k++) {
        const MV *x = p->t == M_ARR ? &p->u.v[k] : p, *w = x->t == M_OBJ ? mv_at(x, "wildcard") : NULL, *v = x->t == M_OBJ ? mv_at(x, "value") : NULL;
        if (x->t == M_OBJ && mv_at(x, "multi")) return MQ_NO(VU_E_UNSUPPORTED, "$search: a path with 'multi' is not supported");
        if (v) x = v;
        if (w ? w->t != M_STR : x->t != M_STR) return MQ_NO(VU_E_ARG, "$search: a path is a text, a list of them or {wildcard: ..}");
        if (*n == 64) return MQ_NO(VU_E_LIMIT, "$search: at most 64 paths");
        rc = w ? ms_field(s, w->u.s, w->n, 1, &o[(*n)++]) : ms_field(s, x->u.s, x->n, 0, &o[(*n)++]);
    }
    return rc;
}
static int ms_leaf(MSearch *s, MAsk *a) { if (MS_MORE(s->leaf, s->nleaf)) return VU_E_LIMIT; a->col = s->ncol++; s->leaf[s->nleaf++] = a; return VU_OK; }
static int ms_score(MQ *q, const MV *op, MAsk *a) {
    const MV *c = mv_at(op, "score"), *b, *v; if (!c) return VU_OK;
    if (c->t != M_OBJ || c->n != 1) return MQ_NO(VU_E_ARG, "$search: score is {boost: {value: ..}} or {constant: {value: ..}}");
    b = &c->u.v[0]; v = b->t == M_OBJ ? mv_at(b, "value") : NULL;
    if ((!mv_is(b, "boost") && !mv_is(b, "constant")) || !v || !mv_num(v) || !(mv_d(v) >= 0)) return MQ_NO(VU_E_UNSUPPORTED, "$search: score is {boost: {value: ..}} or {constant: {value: ..}}, with a number that is not negative");
    if (mv_is(b, "boost")) a->boost = mv_d(v); else { a->fixed = 1; a->constant = mv_d(v); }
    return VU_OK;
}
static int ms_ask(MSearch *s, const MV *op, MAsk *a, int deep) {     /* {operator: {..}}, its member */
    MQ *q = s->q; uint32_t path[64], np = 0; int rc; const MV *qu = op->t == M_OBJ ? mv_at(op, "query") : NULL;
    if (op->t != M_OBJ) return MQ_NO(VU_E_ARG, "$search: %.*s needs an object", (int)op->kn, op->k);
    if (deep > 32) return MQ_NO(VU_E_LIMIT, "$search: nested too deep");
    if ((rc = ms_score(q, op, a))) return rc;
#define MA(z) mv_is(op, z)
    if (MA("compound")) {
        static const char *const k[] = {"must", "should", "filter", "mustNot", "minimumShouldMatch", NULL}; int64_t least = 0; uint32_t many = 0, others = 0;
        a->kind = MS_ALL; if ((rc = ms_known(q, op, k)) || (rc = ms_int(q, op, "minimumShouldMatch", 0, 1024, &least))) return rc;
        for (int z = 0; z < 4; z++) {
            const MV *l = mv_at(op, k[z]); if (!l) continue;
            for (uint32_t y = 0; y < (l->t == M_ARR ? l->n : 1); y++) {
                const MV *x = l->t == M_ARR ? &l->u.v[y] : l; MAsk *b; const MV *in = NULL, *sc = NULL;
                if (x->t != M_OBJ || !x->n || x->n > 2) return MQ_NO(VU_E_ARG, "$search: %s is a list of operators", k[z]);
                for (uint32_t i = 0; i < x->n; i++) { if (mv_is(&x->u.v[i], "score")) sc = x; else if (in) return MQ_NO(VU_E_ARG, "$search: one operator for each entry of %s", k[z]); else in = &x->u.v[i]; }
                if (!in) return MQ_NO(VU_E_ARG, "$search: %s is a list of operators", k[z]);
                if ((rc = ms_kid(s, a, &b)) || (rc = ms_ask(s, in, b, deep + 1)) || (sc && (rc = ms_score(q, sc, b)))) return rc;
                b->role = z; if (z == 1) many++; else others += z != 3;
            }
        }
        if (!a->nkid) return MQ_NO(VU_E_ARG, "$search: compound needs must, should, filter or mustNot");
        if ((uint64_t)least > many) return MQ_NO(VU_E_ARG, "$search: minimumShouldMatch is larger than the number of should clauses");
        a->least = least || !many || others ? (int)least : 1;
        return VU_OK;
    }
    if (MA("text") || MA("phrase") || MA("wildcard") || MA("regex") || MA("autocomplete")) {
        /* maxExpansions is a limit for indexes: here every word is compared, and none is left out */
        static const char *const kt[] = {"query", "path", "fuzzy", "matchCriteria", NULL}, *const kp[] = {"query", "path", "slop", NULL}, *const kw[] = {"query", "path", "allowAnalyzedField", NULL}; const int text = MA("text"), ph = MA("phrase"), wi = MA("wildcard");
        if (!text && !ph && !wi) return MQ_NO(VU_E_UNSUPPORTED, "$search: '%.*s' is not supported; there are text, phrase, wildcard, equals, in, range, exists and compound", (int)op->kn, op->k);
        if ((rc = ms_known(q, op, text ? kt : ph ? kp : kw)) || (rc = ms_paths(s, op, path, &np))) return rc;
        if (!qu || (qu->t != M_STR && qu->t != M_ARR) || (qu->t == M_ARR && !qu->n)) return MQ_NO(VU_E_ARG, "$search: %.*s needs a query, a text or a list of them", (int)op->kn, op->k);
        const MV *fz = mv_at(op, "fuzzy"), *mc = mv_at(op, "matchCriteria"); int64_t ed = 2, pre = 0, mx = 50, slop = 0; const int all = mc && mc->t == M_STR && !strcmp(mc->u.s, "all");
        if (mc && !all && (mc->t != M_STR || strcmp(mc->u.s, "any"))) return MQ_NO(VU_E_ARG, "$search: matchCriteria is \"any\" or \"all\"");
        if (fz && (fz->t != M_OBJ || (rc = ms_int(q, fz, "maxEdits", 1, 2, &ed)) || (rc = ms_int(q, fz, "prefixLength", 0, 1000, &pre)) || (rc = ms_int(q, fz, "maxExpansions", 1, 1000, &mx)))) return rc ? rc : MQ_NO(VU_E_ARG, "$search: fuzzy needs an object");
        if ((rc = ms_int(q, op, "slop", 0, 1000, &slop))) return rc;
        a->kind = MS_ALL; a->least = 1;                               /* any of the paths and texts */
        for (uint32_t f = 0; f < np; f++) for (uint32_t z = 0; z < (qu->t == M_ARR ? qu->n : 1); z++) {
            const MV *x = qu->t == M_ARR ? &qu->u.v[z] : qu; MAsk *b;
            if (x->t != M_STR) return MQ_NO(VU_E_ARG, "$search: a query is a text");
            if ((rc = ms_kid(s, a, &b))) return rc;
            b->role = 1; b->field = path[f]; b->slop = (uint32_t)slop;
            if (wi) { WJBuf t = {0}; b->kind = MS_WILD; for (uint64_t y = 0; y < x->n;) { uint32_t c; y += ms_char((const uint8_t *)x->u.s + y, x->n - y, &c); ms_put(&t, ms_low(c)); } b->npat = (uint32_t)t.n; b->pat = mv_dup(q, t.p, t.n); free(t.p); if (!b->pat) return MQ_BIG(); if ((rc = ms_leaf(s, b))) return rc; continue; }
            b->kind = ph ? MS_PHRASE : MS_WORDS; b->all = all;
            MSay y = {(const uint8_t *)x->u.s, x->n, 0, {0}};
            while (!rc && ms_next(&y)) { const char *w = mv_dup(q, y.w.p, y.w.n); if (!w) rc = MQ_BIG(); else if (!(b->nterm & (b->nterm - 1)) || !b->nterm) rc = ms_grow(q, (void **)&b->term, b->nterm, sizeof *b->term); if (!rc && b->nterm == 256) rc = MQ_NO(VU_E_LIMIT, "$search: a query of at most 256 words"); if (!rc) rc = ms_term(s, w, (uint32_t)y.w.n, path[f], text && fz ? (int)ed : 0, fz ? (int)pre : 0, (int)mx, &b->term[b->nterm]); if (!rc) b->nterm++; }
            free(y.w.p); if (rc) return rc;
            if (ph && (rc = ms_leaf(s, b))) return rc;
        }
        return VU_OK;
    }
    if (MA("equals") || MA("in") || MA("range") || MA("exists")) {   /* as in a filter; one that fits counts 1 */
        static const char *const ke[] = {"path", "value", NULL}, *const kr[] = {"path", "gt", "gte", "lt", "lte", NULL}, *const kx[] = {"path", NULL}; const MV *v = mv_at(op, "value"); const int ra = MA("range"), ex = MA("exists");
        if ((rc = ms_known(q, op, ra ? kr : ex ? kx : ke)) || (rc = ms_paths(s, op, path, &np))) return rc;
        if (!ra && !ex && (!v || (MA("in") && v->t != M_ARR))) return MQ_NO(VU_E_ARG, "$search: %.*s needs a value", (int)op->kn, op->k);
        if (ra && op->n - 1 - (mv_at(op, "score") != NULL) < 1) return MQ_NO(VU_E_ARG, "$search: range needs gt, gte, lt or lte");
        a->kind = MS_ALL; a->least = 1;
        for (uint32_t f = 0; f < np; f++) {
            MAsk *b; MV t = mv(M_OBJ), *full = mv_list(q, 1); if (!full) return MQ_BIG();
            if (s->f[path[f]].wild) return MQ_NO(VU_E_ARG, "$search: %.*s needs the name of a field", (int)op->kn, op->k);
            if (ra) { static const char *const o1[] = {"gt", "gte", "lt", "lte"}, *const o2[] = {"$gt", "$gte", "$lt", "$lte"}; for (int z = 0; z < 4; z++) if (mv_at(op, o1[z]) && !mv_setz(q, &t, o2[z], *mv_at(op, o1[z]))) return MQ_BIG(); }
            else if (!mv_setz(q, &t, ex ? "$exists" : MA("in") ? "$in" : "$eq", ex ? mv_b(1) : *v)) return MQ_BIG();
            *full = mv(M_OBJ); if (!mv_set(q, full, s->f[path[f]].path, s->f[path[f]].n, t)) return MQ_BIG();
            if ((rc = ms_kid(s, a, &b))) return rc;
            b->role = 1; b->kind = MS_TEST; b->test = full; if ((rc = ms_leaf(s, b))) return rc;
        }
        return VU_OK;
    }
#undef MA
    return MQ_NO(VU_E_UNSUPPORTED, "$search: '%.*s' is not supported; there are text, phrase, wildcard, equals, in, range, exists and compound", (int)op->kn, op->k);
}

/* ---- one document */

static int ms_glob(const char *p, uint32_t m, const char *s, uint32_t n, int esc) {      /* * any text, ? one character, \ before one of them */
    uint32_t i = 0, k = 0, star = UINT32_MAX, from = 0, c;
    while (i < n) {
        const uint32_t w = ms_char((const uint8_t *)s + i, n - i, &c);
        if (k < m && p[k] == '*') { star = k++; from = i; continue; }
        if (k < m && p[k] == '?') { k++; i += w; continue; }
        const uint32_t e = esc && k + 1 < m && p[k] == '\\' ? k + 1 : k;
        if (e < m && e + w <= m && !memcmp(p + e, s + i, w)) { k = e + w; i += w; continue; }
        if (star == UINT32_MAX) return 0;
        k = star + 1; from += ms_char((const uint8_t *)s + from, n - from, &c); i = from;
    }
    while (k < m && p[k] == '*') k++;
    return k == m;
}
static int ms_near(const char *a, uint32_t n, const char *b, uint32_t m, int most, int prefix) {      /* how many characters differ; most + 1: too many. Two neighbours that changed places are one */
    uint32_t x[64], y[64], nx = 0, ny = 0, d[3][66];
    for (uint32_t k = 0; k < n && nx < 64;) k += ms_char((const uint8_t *)a + k, n - k, &x[nx++]);
    for (uint32_t k = 0; k < m && ny < 64;) k += ms_char((const uint8_t *)b + k, m - k, &y[ny++]);
    if (nx == 64 || ny == 64 || (nx > ny ? nx - ny : ny - nx) > (uint32_t)most) return n == m && !memcmp(a, b, n) ? 0 : most + 1;
    for (int k = 0; k < prefix; k++) { if ((uint32_t)k >= nx || (uint32_t)k >= ny) { if (nx != ny) return most + 1; break; } if (x[k] != y[k]) return most + 1; }
    for (uint32_t k = 0; k <= ny; k++) d[0][k] = k;
    for (uint32_t i = 1; i <= nx; i++) {
        uint32_t *u = d[i % 3], *v = d[(i + 2) % 3], *w = d[(i + 1) % 3]; u[0] = i;
        for (uint32_t k = 1; k <= ny; k++) { uint32_t z = v[k - 1] + (x[i - 1] != y[k - 1]); if (v[k] + 1 < z) z = v[k] + 1; if (u[k - 1] + 1 < z) z = u[k - 1] + 1; if (i > 1 && k > 1 && x[i - 1] == y[k - 2] && x[i - 2] == y[k - 1] && w[k - 2] + 1 < z) z = w[k - 2] + 1; u[k] = z; }
    }
    const uint32_t r = d[nx % 3][ny]; return r > (uint32_t)most ? most + 1 : (int)r;
}
typedef struct { uint32_t term, at; } MPos;
typedef struct { MSearch *s; uint32_t field, at; float *hit; MPos *pos; uint64_t npos, cap; int any; } MWalk;
static void ms_text(MWalk *w, const MV *v) {                          /* the words of one text */
    MSearch *s = w->s; MSay y = {(const uint8_t *)v->u.s, v->n, 0, {0}}; const uint32_t was = w->at;
    while (ms_next(&y)) {
        for (uint32_t k = 0; k < s->nt; k++) {
            const MTerm *t = &s->t[k]; float f = 0; if (t->field != w->field) continue;
            if (t->n == y.w.n && !memcmp(t->w, y.w.p, t->n)) f = 1;
            else if (t->edits) { const int d = ms_near(t->w, t->n, (const char *)y.w.p, (uint32_t)y.w.n, t->edits, t->prefix); if (d <= t->edits) f = d < 1 ? 1 : 1.0f / (float)(1 + d); }
            if (!f) continue;
            w->hit[k] += f;
            if (w->npos == w->cap) { w->cap = w->cap ? 2 * w->cap : 64; w->pos = (MPos *)conv_xrealloc(w->pos, (size_t)w->cap * sizeof *w->pos); }
            w->pos[w->npos++] = (MPos){k, w->at};
        }
        for (uint32_t k = 0; k < s->nleaf; k++) { const MAsk *a = s->leaf[k]; if (a->kind == MS_WILD && a->field == w->field && ms_glob(a->pat, a->npat, (const char *)y.w.p, (uint32_t)y.w.n, 1)) w->hit[s->nt + a->col] = 1; }
        w->at++;
    }
    free(y.w.p); w->any = 1;
    if (w->at > was) w->at += 100;                                    /* no phrase goes from one text to the next */
}
static uint32_t ms_reach(MWalk *w, const MV *v, uint32_t *n) {        /* all texts of a value; how many words */
    if (v->t == M_STR) { const uint32_t a = w->at; ms_text(w, v); if (w->at > a) *n += w->at - a - 100; }
    else if (v->t == M_ARR) for (uint32_t k = 0; k < v->n; k++) ms_reach(w, &v->u.v[k], n);
    return *n;
}
static void ms_named(MWalk *w, const MV *v, const char *p, uint32_t n, uint32_t *words) {      /* below a path; lists on the way count as their entries */
    if (v->t == M_ARR) { for (uint32_t k = 0; k < v->n; k++) if (v->u.v[k].t == M_OBJ) ms_named(w, &v->u.v[k], p, n, words); return; }
    if (v->t != M_OBJ) return;
    const char *d = (const char *)memchr(p, '.', n); const uint32_t m = d ? (uint32_t)(d - p) : n; const MV *x = mv_get(v, p, m);
    if (!x) return;
    if (d) ms_named(w, x, d + 1, n - m - 1, words); else ms_reach(w, x, words);
}
static void ms_wild(MWalk *w, const MV *v, WJBuf *name, uint32_t *words) {      /* every text whose path fits the pattern */
    if (v->t == M_ARR) { for (uint32_t k = 0; k < v->n; k++) ms_wild(w, &v->u.v[k], name, words); return; }
    if (v->t == M_STR) { const MField *f = &w->s->f[w->field]; if (ms_glob(f->path, f->n, (const char *)name->p, (uint32_t)name->n, 0)) ms_reach(w, v, words); return; }
    if (v->t != M_OBJ) return;
    const size_t was = name->n;
    for (uint32_t k = 0; k < v->n; k++) { if (was) wjb_put(name, ".", 1); wjb_put(name, v->u.v[k].k, v->u.v[k].kn); ms_wild(w, &v->u.v[k], name, words); name->n = was; }
}
static double ms_phrase(const MSearch *s, const MAsk *a, const MWalk *w) {      /* how often, each place by how far its words stand apart */
    double sum = 0; (void)s;
    if (!a->nterm) return 0;
    for (uint64_t k = 0; k < w->npos; k++) {
        if (w->pos[k].term != a->term[0]) continue;
        uint32_t at = w->pos[k].at, off = 0, z = 1;
        for (; z < a->nterm; z++) {                                   /* the nearest place behind the word before */
            uint32_t best = UINT32_MAX;
            for (uint64_t y = k; y < w->npos && w->pos[y].at <= at + 1 + a->slop - off; y++) if (w->pos[y].term == a->term[z] && w->pos[y].at > at) { best = w->pos[y].at; break; }
            if (best == UINT32_MAX) break;
            off += best - at - 1; at = best;
        }
        if (z == a->nterm) sum += 1.0 / (1 + off);
    }
    return sum;
}

/* ---- the score. < 0: the document does not fit */
static double ms_idf(uint64_t docs, uint64_t df) { return log(1 + ((double)docs - (double)df + 0.5) / ((double)df + 0.5)); }
static double ms_tf(const MSearch *s, const MField *f, uint32_t field, uint64_t doc, double n) { const double avg = f->docs ? (double)f->words / (double)f->docs : 1; return n / (n + 1.2 * (0.25 + 0.75 * s->len[doc * s->nf + field] / (avg > 0 ? avg : 1))); }
static double ms_worth(const MSearch *s, const MAsk *a, uint64_t doc) {
    const float *h = s->hit + doc * (s->nt + s->ncol); double sum = 0; int fits = 1, should = 0;
    switch (a->kind) {
    case MS_WORDS:
        fits = 0; for (uint32_t k = 0; k < a->nterm; k++) { const MTerm *t = &s->t[a->term[k]]; const double n = h[a->term[k]]; if (n > 0) { fits++; sum += ms_idf(s->f[t->field].docs, t->df) * ms_tf(s, &s->f[t->field], t->field, doc, n); } }
        fits = a->all ? a->nterm && fits == (int)a->nterm : fits > 0; break;
    case MS_PHRASE: { const double n = h[s->nt + a->col]; double idf = 0; for (uint32_t k = 0; k < a->nterm; k++) idf += ms_idf(s->f[a->field].docs, s->t[a->term[k]].df); if ((fits = n > 0)) sum = idf * ms_tf(s, &s->f[a->field], a->field, doc, n); break; }
    case MS_ALL:
        for (uint32_t k = 0; k < a->nkid && fits; k++) { const MAsk *b = &a->kid[k]; const double v = ms_worth(s, b, doc); if (b->role == 3) fits = v < 0; else if (b->role == 1) { if (v >= 0) { should++; sum += v; } } else if (v < 0) fits = 0; else if (!b->role) sum += v; }
        if (should < a->least) fits = 0;
        break;
    default: fits = h[s->nt + a->col] > 0; sum = 1; break;
    }
    return !fits ? -1 : a->fixed ? a->constant : sum * a->boost;
}

typedef struct { double score; uint64_t at; } MRank;
static int ms_better(const void *a, const void *b) { const MRank *x = (const MRank *)a, *y = (const MRank *)b; return x->score > y->score ? -1 : x->score < y->score ? 1 : (x->at > y->at) - (x->at < y->at); }
static int mx_search(MQ *q, const MV *st, MDocs *d, int meta) {      /* meta: $searchMeta, only how many */
    static const char *const more[] = {"index", "count", "sort", NULL}; const MV *op = NULL, *so = mv_at(st, "sort"), *cn = mv_at(st, "count"); MSearch all, *s = &all; MAsk top; int rc = VU_OK;
    memset(s, 0, sizeof *s); s->q = q; memset(&top, 0, sizeof top); top.boost = 1;
    if (st->t != M_OBJ) return MQ_NO(VU_E_ARG, "$search needs an object");
    for (uint32_t k = 0; k < st->n; k++) { int hit = 0; for (const char *const *z = more; *z; z++) hit |= mv_is(&st->u.v[k], *z); if (hit) continue; if (mv_is(&st->u.v[k], "highlight") || mv_is(&st->u.v[k], "returnStoredSource") || mv_is(&st->u.v[k], "scoreDetails") || mv_is(&st->u.v[k], "searchAfter") || mv_is(&st->u.v[k], "searchBefore")) return MQ_NO(VU_E_UNSUPPORTED, "$search: '%.*s' is not supported", (int)st->u.v[k].kn, st->u.v[k].k); if (op) return MQ_NO(VU_E_ARG, "$search takes one operator: join several in compound"); op = &st->u.v[k]; }
    if (!op) return MQ_NO(VU_E_ARG, "$search needs an operator, such as text");
    if (so && (so->t != M_OBJ || !so->n)) return MQ_NO(VU_E_ARG, "$search: sort needs an object");
    if (so && (rc = mr_sort(q, so))) return rc;
    if ((rc = ms_ask(s, op, &top, 0))) return rc;
    const uint32_t w = s->nt + s->ncol;
    if (!(s->hit = (float *)xm_get(q->m, (d->n * w + 1) * sizeof(float))) || !(s->len = (uint32_t *)xm_get(q->m, (d->n * s->nf + 1) * 4))) return MQ_BIG();
    memset(s->hit, 0, (size_t)(d->n * w + 1) * sizeof(float)); memset(s->len, 0, (size_t)(d->n * s->nf + 1) * 4);
    MWalk x; memset(&x, 0, sizeof x); x.s = s; WJBuf name = {0};
    for (uint64_t k = 0; k < d->n && !rc; k++) {
        if (!(k & 255) && (rc = qr_stop(q->r))) break;
        x.hit = s->hit + k * w; x.npos = 0;
        for (uint32_t f = 0; f < s->nf; f++) {
            uint32_t n = 0; x.field = f; x.at = 0; x.any = 0; name.n = 0;
            if (s->f[f].wild) ms_wild(&x, &d->v[k], &name, &n); else ms_named(&x, &d->v[k], s->f[f].path, s->f[f].n, &n);
            s->len[k * s->nf + f] = n; s->f[f].words += n; s->f[f].docs += x.any;
        }
        for (uint32_t t = 0; t < s->nt; t++) s->t[t].df += x.hit[t] > 0;
        for (uint32_t t = 0; t < s->nleaf && !rc; t++) {
            const MAsk *a = s->leaf[t];
            if (a->kind == MS_PHRASE) x.hit[s->nt + a->col] = (float)ms_phrase(s, a, &x);
            else if (a->kind == MS_TEST) { const int hit = mm_doc(q, &d->v[k], a->test); if (hit < 0) rc = VU_E_ARG; x.hit[s->nt + a->col] = (float)hit; }
        }
    }
    free(x.pos); free(name.p);
    if (rc) return rc;
    MRank *r = (MRank *)xm_get(q->m, (d->n + 1) * sizeof *r); uint64_t n = 0; if (!r) return MQ_BIG();
    for (uint64_t k = 0; k < d->n; k++) { const double v = ms_worth(s, &top, k); if (v >= 0) r[n++] = (MRank){v, k}; }
    if (meta) {
        MV c = mv(M_OBJ), o = mv(M_OBJ); const MV *ty = cn && cn->t == M_OBJ ? mv_at(cn, "type") : NULL; MDocs one = {0};
        if (!mv_setz(q, &c, ty && ty->t == M_STR && !strcmp(ty->u.s, "total") ? "total" : "lowerBound", mv_l((int64_t)n)) || !mv_setz(q, &o, "count", c)) return MQ_BIG();
        rc = md_add(q, &one, &o); *d = one; return rc;
    }
    qsort(r, (size_t)n, sizeof *r, ms_better);
    MV *o = mv_list(q, n); double *v = (double *)xm_get(q->m, (n + 1) * sizeof *v); if (!o || !v) return MQ_BIG();
    for (uint64_t k = 0; k < n; k++) { o[k] = d->v[r[k].at]; v[k] = r[k].score; o[k].o = (const char *)&v[k]; }
    d->v = o; d->n = d->cap = n;
    if (so) me_sort(d->v, d->n, so->u.v, so->n);
    return VU_OK;
}
static int mx_meta(MQ *q, const MV *a, MV *o) {                      /* {$meta: "searchScore"} */
    if (a->t != M_STR || strcmp(a->u.s, "searchScore")) return MQ_NO(VU_E_UNSUPPORTED, "$meta: only \"searchScore\" is known");
    *o = mv(M_GONE);
    for (const MVar *z = q->vars; z; z = z->up) if (z->n == 4 && !memcmp(z->name, "ROOT", 4)) { if (z->v.t == M_OBJ && z->v.o) *o = mv_f(*(const double *)(const void *)z->v.o); break; }
    return VU_OK;
}
