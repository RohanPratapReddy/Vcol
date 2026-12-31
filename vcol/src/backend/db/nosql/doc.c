/* doc.c: commands on collections of documents, which are tables of _id and doc (vcol-commands.md, A5). db.c includes it after sql/query.c, whose reading and writing of tables it uses.
 * 1 values, 2 patterns, 3 tests, 4 expressions, 5 projections, 6 updates, 7 pipelines, 8 commands */
typedef int vdb_doc_part_of_vcol_c;

/* ================================================================ 1. values */

enum { M_GONE, M_MIN, M_NULL, M_INT, M_LONG, M_DOUBLE, M_DEC, M_STR, M_OBJ, M_ARR, M_BIN, M_OID, M_BOOL, M_DATE, M_TS, M_RE, M_RAW, M_MAX, M_UNDEF };      /* GONE: no such field. RAW: kept as its JSON. UNDEF: how an empty list is sorted */
struct MRe;
typedef struct MV { uint8_t t, sub; uint32_t n, kn; const char *k; union { int64_t i; double f; const char *s; struct MV *v; } u; const char *o; struct MRe *re; } MV;      /* n: bytes or members; k: its name; o: options of a pattern */
typedef struct MVar { const char *name; uint32_t n; MV v; struct MVar *up; } MVar;
typedef struct { QRun *r; XMem *m; int64_t pos, now; int deep; const MV *filters; MVar *vars; uint64_t top; } MQ;      /* top: how many a $sort has to give, 0: all */      /* m: where values are made. pos: the place in a list that the test has found, for $ */
#define MQ_NO(code, ...) vu_fail(q->r->err, q->r->errlen, (code), __VA_ARGS__)
#define MQ_BIG() MQ_NO(VU_E_LIMIT, "the command needs more memory than it may use")
static const int8_t mv_rank[] = {1, -1, 1, 2, 2, 2, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0};

static MV mv(int t) { MV v; memset(&v, 0, sizeof v); v.t = (uint8_t)t; return v; }
static MV mv_i(int64_t i) { MV v = mv(i >= INT32_MIN && i <= INT32_MAX ? M_INT : M_LONG); v.u.i = i; return v; }
static MV mv_l(int64_t i) { MV v = mv(M_LONG); v.u.i = i; return v; }
static MV mv_f(double f) { MV v = mv(M_DOUBLE); v.u.f = f; return v; }
static MV mv_b(int b) { MV v = mv(M_BOOL); v.u.i = b != 0; return v; }
static MV mv_s(const char *s, uint64_t n) { MV v = mv(M_STR); v.u.s = s; v.n = (uint32_t)n; return v; }
static MV mv_z(const char *s) { return mv_s(s, strlen(s)); }
static int mv_num(const MV *v) { return v->t >= M_INT && v->t <= M_DEC; }
static int mv_nil(const MV *v) { return v->t == M_GONE || v->t == M_NULL; }
static MV *mv_list(MQ *q, uint64_t n) { MV *v = (MV *)xm_get(q->m, (n + 1) * sizeof *v); if (v) memset(v, 0, (size_t)(n + 1) * sizeof *v); return v; }
static const char *mv_dup(MQ *q, const void *p, uint64_t n) { char *z = (char *)xm_get(q->m, n + 1); if (z) { if (n) memcpy(z, p, (size_t)n); z[n] = 0; } return z; }
static MV *mv_get(const MV *v, const char *k, uint32_t n) { if (v->t == M_OBJ) for (uint32_t i = 0; i < v->n; i++) if (v->u.v[i].kn == n && !memcmp(v->u.v[i].k, k, n)) return &v->u.v[i]; return NULL; }
static MV *mv_at(const MV *v, const char *k) { return mv_get(v, k, (uint32_t)strlen(k)); }
static int mv_is(const MV *v, const char *name) { return v->kn == strlen(name) && !memcmp(v->k, name, v->kn); }
static double mv_d(const MV *v) { return v->t == M_DOUBLE ? v->u.f : v->t == M_DEC ? strtod(v->u.s, NULL) : (double)v->u.i; }
static int mv_true(const MV *v) { return !(mv_nil(v) || (v->t == M_BOOL && !v->u.i) || (mv_num(v) && mv_d(v) == 0)); }
static int mv_whole(const MV *v, int64_t *o) { if (v->t == M_INT || v->t == M_LONG) { *o = v->u.i; return 1; } if (!mv_num(v)) return 0; double f = mv_d(v); if (!(fabs(f) < 9.2e18) || trunc(f) != f) return 0; *o = (int64_t)f; return 1; }
/* one more member of a list or object that is only ours */
static MV *mv_add(MQ *q, MV *v, const char *k, uint32_t kn) {
    if (!v->u.v || (v->n && !(v->n & (v->n - 1))) || v->sub != 1) { uint64_t cap = 1; while (cap <= v->n) cap *= 2; MV *w = mv_list(q, cap); if (!w) return NULL; if (v->n) memcpy(w, v->u.v, v->n * sizeof *w); v->u.v = w; v->sub = 1; }      /* sub 1: its room is a power of two */
    MV *m = &v->u.v[v->n++];
    memset(m, 0, sizeof *m); m->k = k; m->kn = kn;
    return m;
}
static MV *mv_set(MQ *q, MV *o, const char *k, uint32_t kn, MV v) { MV *m = mv_get(o, k, kn); if (!m && !(m = mv_add(q, o, k, kn))) return NULL; v.k = m->k; v.kn = m->kn; *m = v; return m; }
static MV *mv_setz(MQ *q, MV *o, const char *k, MV v) { return mv_set(q, o, k, (uint32_t)strlen(k), v); }
static MV *mv_push(MQ *q, MV *a, MV v) { MV *m = mv_add(q, a, NULL, 0); if (m) { v.k = NULL; v.kn = 0; *m = v; } return m; }
static void mv_drop(MV *o, MV *m) { uint32_t i = (uint32_t)(m - o->u.v); memmove(m, m + 1, (o->n - i - 1) * sizeof *m); o->n--; }
static int mv_copy(MQ *q, const MV *a, MV *o) {                      /* so that a change of one is none of the other; the texts are shared */
    *o = *a;
    if (a->t != M_OBJ && a->t != M_ARR) return VU_OK;
    o->sub = 0;
    if (!(o->u.v = mv_list(q, a->n))) return MQ_BIG();
    for (uint32_t i = 0; i < a->n; i++) { int rc = mv_copy(q, &a->u.v[i], &o->u.v[i]); if (rc) return rc; }
    return VU_OK;
}
static int mv_oid(const char *s, uint32_t n) { if (n != 24) return 0; for (uint32_t i = 0; i < n; i++) if (!isxdigit((uint8_t)s[i])) return 0; return 1; }
static int mv_date(const char *s, uint32_t n, int64_t *o) {          /* 2024-01-31T10:11:12.123Z, +02:00 */
    int64_t off = 0; int ok; char z[48];
    if (n > 40 || n < 4) return 0;
    memcpy(z, s, n); z[n] = 0;
    if (z[n - 1] == 'Z') z[--n] = 0;
    else if (n > 16) for (uint32_t i = n - 1; i > 12; i--) if (z[i] == '+' || z[i] == '-') { int h = 0, m = 0; if (sscanf(z + i + 1, "%2d:%2d", &h, &m) < 1 && sscanf(z + i + 1, "%2d%2d", &h, &m) < 1) return 0; off = (h * 60 + m) * 60000ll * (z[i] == '-' ? -1 : 1); n = i; z[n] = 0; break; }
    *o = w5_parse_datetime((const uint8_t *)z, n, 7, &ok) - off;
    return ok;
}
static int mv_node(MQ *q, const WJDoc *d, uint64_t x, MV *o, int deep) {
    const WJNode *n = &d->node[x]; const char *k = o->k; uint32_t kn = o->kn; int rc = VU_OK;
    if (deep > 180) return MQ_NO(VU_E_LIMIT, "documents inside documents, too many");
    memset(o, 0, sizeof *o); o->k = k; o->kn = kn;
    switch (n->t) {
    case WJ_NULL: o->t = M_NULL; return VU_OK;
    case WJ_TRUE: case WJ_FALSE: o->t = M_BOOL; o->u.i = n->t == WJ_TRUE; return VU_OK;
    case WJ_INT: o->t = n->v.i >= INT32_MIN && n->v.i <= INT32_MAX ? M_INT : M_LONG; o->u.i = n->v.i; return VU_OK;
    case WJ_STR: o->t = M_STR; o->n = (uint32_t)n->v.s.b; o->u.s = mv_dup(q, d->text + n->v.s.a, n->v.s.b); return o->u.s ? VU_OK : MQ_BIG();
    case WJ_ARR: { o->t = M_ARR; o->n = (uint32_t)n->n; if (!(o->u.v = mv_list(q, n->n))) return MQ_BIG(); uint64_t c = x + 1; for (uint32_t i = 0; i < o->n && !rc; i++, c = wj_next(d, c)) rc = mv_node(q, d, c, &o->u.v[i], deep + 1); return rc; }
    case WJ_OBJ: break;
    default: { WJBuf b = {0}; wj_dump(d, x, 0, &b); wjb_put(&b, "", 1); o->t = M_DOUBLE; o->u.f = strtod((const char *)b.p, NULL); free(b.p); return VU_OK; }
    }
    uint64_t *kk, *vv; uint32_t m = wj_items(d, x, &kk, &vv);
    const WJNode *f = m ? &d->node[kk[0]] : NULL; uint64_t wn = m ? f->v.s.b : 0; const char *w = wn ? (const char *)d->text + f->v.s.a : "";
#define MJ(s) (wn == sizeof(s) - 1 && !memcmp(w, s, wn))
    if (m && *w == '$' && m <= 2) {
        const WJNode *v = &d->node[vv[0]]; const char *s = v->t == WJ_STR ? (const char *)d->text + v->v.s.a : NULL; uint64_t sn = s ? v->v.s.b : 0; char num[64] = ""; int hit = 1, bad = 0;
        if (s && sn < sizeof num) { memcpy(num, s, (size_t)sn); num[sn] = 0; }
        if (MJ("$oid")) { if ((bad = !s || !mv_oid(s, (uint32_t)sn)) == 0) { o->t = M_OID; o->n = 24; o->u.s = mv_dup(q, s, 24); if (o->u.s) for (int i = 0; i < 24; i++) ((char *)(uintptr_t)o->u.s)[i] = (char)tolower((uint8_t)o->u.s[i]); } }
        else if (MJ("$numberInt") || MJ("$numberLong")) { char *e; errno = 0; o->t = MJ("$numberInt") ? M_INT : M_LONG; o->u.i = strtoll(num, &e, 10); bad = !*num || *e || errno; }
        else if (MJ("$numberDouble")) { char *e; o->t = M_DOUBLE; o->u.f = strtod(num, &e); bad = !*num || *e; }
        else if (MJ("$numberDecimal")) { o->t = M_DEC; o->n = (uint32_t)sn; o->u.s = mv_dup(q, num, sn); bad = !*num; }
        else if (MJ("$date")) { o->t = M_DATE; if (s) bad = !mv_date(s, (uint32_t)sn, &o->u.i); else { MV t; memset(&t, 0, sizeof t); bad = mv_node(q, d, vv[0], &t, deep + 1) || !mv_whole(&t, &o->u.i); } }
        else if (MJ("$binary") && v->t == WJ_OBJ) { const uint8_t *bp, *sp; uint64_t bn, sbn; WJBuf raw = {0}; bad = bs_text(d, ov_get(d, (int64_t)vv[0], "base64"), &bp, &bn) || bs_text(d, ov_get(d, (int64_t)vv[0], "subType"), &sp, &sbn) || cv_unb64(bp, bn, &raw); o->t = M_BIN; if (!bad) { char h[4] = ""; memcpy(h, sp, sbn < 3 ? (size_t)sbn : 3); o->sub = (uint8_t)strtoul(h, NULL, 16); o->n = (uint32_t)raw.n; o->u.s = mv_dup(q, raw.p, raw.n); } free(raw.p); }
        else if (MJ("$regularExpression") && v->t == WJ_OBJ) { const uint8_t *bp, *sp; uint64_t bn, sn2; bad = bs_text(d, ov_get(d, (int64_t)vv[0], "pattern"), &bp, &bn) || bs_text(d, ov_get(d, (int64_t)vv[0], "options"), &sp, &sn2); if (!bad) { o->t = M_RE; o->n = (uint32_t)bn; o->u.s = mv_dup(q, bp, bn); o->o = mv_dup(q, sp, sn2); } }
        else if (MJ("$timestamp") && v->t == WJ_OBJ) { o->t = M_TS; o->u.i = (int64_t)((uint64_t)vj_int(d, (int64_t)vv[0], "t", 0) << 32 | (uint32_t)vj_int(d, (int64_t)vv[0], "i", 0)); }
        else if (MJ("$minKey")) o->t = M_MIN; else if (MJ("$maxKey")) o->t = M_MAX; else if (MJ("$undefined")) o->t = M_NULL;
        else if (MJ("$symbol") || MJ("$code") || MJ("$dbPointer")) { WJBuf b = {0}; wj_dump(d, x, 0, &b); o->t = M_RAW; o->n = (uint32_t)b.n; o->u.s = mv_dup(q, b.p, b.n); free(b.p); }
        else hit = 0;
        if (hit) { free(kk); free(vv); if (bad) return MQ_NO(VU_E_DATA, "a wrong value after %.*s", (int)wn, w); return VU_OK; }
    }
    o->t = M_OBJ; o->n = m;
    if (!(o->u.v = mv_list(q, m))) rc = MQ_BIG();
    for (uint32_t i = 0; i < m && !rc; i++) { const WJNode *kd = &d->node[kk[i]]; o->u.v[i].kn = (uint32_t)kd->v.s.b; if (!(o->u.v[i].k = mv_dup(q, d->text + kd->v.s.a, kd->v.s.b))) rc = MQ_BIG(); else rc = mv_node(q, d, vv[i], &o->u.v[i], deep + 1); }
    free(kk); free(vv);
    return rc;
}
static int mv_parse(MQ *q, const void *p, uint64_t n, MV *o) {
    WJDoc d; wj_init(&d); memset(o, 0, sizeof *o);
    int64_t x = wj_parse(&d, (const uint8_t *)p, n);
    int rc = x < 0 ? MQ_NO(VU_E_DATA, "this is not JSON") : mv_node(q, &d, (uint64_t)x, o, 0);
    wj_free(&d);
    return rc;
}
/* an _id as an import and an insert write it: "text", {"$oid":"..."}, {"$numberInt":"5"}, {"$numberLong":"5"}. 0: something else, or another way to write it */
static int mv_fast(const uint8_t *p, uint64_t n, MV *o) {
    static const char oid[] = "{\"$oid\":\"", i4[] = "{\"$numberInt\":\"", i8[] = "{\"$numberLong\":\"";
    memset(o, 0, sizeof *o);
    if (n >= 2 && p[0] == '"' && p[n - 1] == '"' && n < UINT32_MAX) {
        for (uint64_t k = 1; k + 1 < n; k++) if (p[k] < 0x20 || p[k] > 0x7e || p[k] == '\\' || p[k] == '"') return 0;
        o->t = M_STR; o->u.s = (const char *)p + 1; o->n = (uint32_t)n - 2; return 1;
    }
    if (n == sizeof oid - 1 + 26 && !memcmp(p, oid, sizeof oid - 1) && p[n - 2] == '"' && p[n - 1] == '}') {
        p += sizeof oid - 1;
        for (int k = 0; k < 24; k++) if (!((p[k] >= '0' && p[k] <= '9') || (p[k] >= 'a' && p[k] <= 'f'))) return 0;
        o->t = M_OID; o->u.s = (const char *)p; o->n = 24; return 1;
    }
    for (int k = 0; k < 2; k++) {
        const char *w = k ? i8 : i4; const uint64_t l = k ? sizeof i8 - 1 : sizeof i4 - 1, most = k ? 18 : 9; int neg;
        if (n < l + 3 || memcmp(p, w, l) || p[n - 2] != '"' || p[n - 1] != '}') continue;
        p += l; n -= l + 2; neg = *p == '-'; p += neg; n -= (uint64_t)neg;
        if (!n || n > most || (*p == '0' && (n > 1 || neg))) return 0;
        for (uint64_t z = 0; z < n; z++) { if (p[z] < '0' || p[z] > '9') return 0; o->u.i = o->u.i * 10 + (p[z] - '0'); }
        if (neg) o->u.i = -o->u.i;
        o->t = k ? M_LONG : M_INT; return 1;
    }
    return 0;
}
static int mv_id(MQ *q, const void *p, uint64_t n, MV *o) {          /* mv_parse for an _id */
    if (!mv_fast((const uint8_t *)p, n, o)) return mv_parse(q, p, n, o);
    if (o->t >= M_STR) { const char *s = mv_dup(q, o->u.s, o->n); if (!s) return MQ_BIG(); o->u.s = s; }
    return VU_OK;
}
static void mv_put(WJBuf *o, const MV *v) {                          /* canonical Extended JSON, as an import writes it */
    switch (v->t) {
    case M_GONE: case M_NULL: vu_s(o, "null"); return;
    case M_MIN: vu_s(o, "{\"$minKey\":1}"); return;
    case M_MAX: vu_s(o, "{\"$maxKey\":1}"); return;
    case M_INT: vu_f(o, "{\"$numberInt\":\"%d\"}", (int)v->u.i); return;
    case M_LONG: vu_f(o, "{\"$numberLong\":\"%lld\"}", (long long)v->u.i); return;
    case M_DOUBLE: vu_s(o, "{\"$numberDouble\":\""); wj_float(v->u.f, o); vu_s(o, "\"}"); return;
    case M_DEC: vu_f(o, "{\"$numberDecimal\":\"%.*s\"}", (int)v->n, v->u.s); return;
    case M_STR: wj_quote((const uint8_t *)v->u.s, v->n, 0, o); return;
    case M_OID: vu_f(o, "{\"$oid\":\"%.24s\"}", v->u.s); return;
    case M_BOOL: vu_s(o, v->u.i ? "true" : "false"); return;
    case M_DATE: vu_f(o, "{\"$date\":{\"$numberLong\":\"%lld\"}}", (long long)v->u.i); return;
    case M_TS: vu_f(o, "{\"$timestamp\":{\"t\":%u,\"i\":%u}}", (uint32_t)((uint64_t)v->u.i >> 32), (uint32_t)v->u.i); return;
    case M_BIN: vu_s(o, "{\"$binary\":{\"base64\":"); b64((const uint8_t *)v->u.s, v->n, o); vu_f(o, ",\"subType\":\"%02x\"}}", v->sub); return;
    case M_RE: vu_s(o, "{\"$regularExpression\":{\"pattern\":"); wj_quote((const uint8_t *)v->u.s, v->n, 0, o); vu_s(o, ",\"options\":"); vu_q(o, v->o ? v->o : ""); vu_s(o, "}}"); return;
    case M_RAW: wjb_put(o, v->u.s, v->n); return;
    case M_ARR: vu_s(o, "["); for (uint32_t i = 0; i < v->n; i++) { if (i) vu_s(o, ","); mv_put(o, &v->u.v[i]); } vu_s(o, "]"); return;
    default: { int k = 0; vu_s(o, "{"); for (uint32_t i = 0; i < v->n; i++) { if (v->u.v[i].t == M_GONE) continue; if (k++) vu_s(o, ","); wj_quote((const uint8_t *)v->u.v[i].k, v->u.v[i].kn, 0, o); vu_s(o, ":"); mv_put(o, &v->u.v[i]); } vu_s(o, "}"); }
    }
}
static int mv_bytes(const char *a, uint32_t an, const char *b, uint32_t bn) { int c = memcmp(a, b, an < bn ? an : bn); return c ? c : (an > bn) - (an < bn); }
static int mv_cmp(const MV *a, const MV *b) {                        /* the order of BSON */
    int ra = mv_rank[a->t], rb = mv_rank[b->t], c;
    if (ra != rb) return ra < rb ? -1 : 1;
    switch (ra) {
    case 2: {
        if (a->t <= M_LONG && b->t <= M_LONG) return (a->u.i > b->u.i) - (a->u.i < b->u.i);
        long double x = a->t == M_DOUBLE ? (long double)a->u.f : a->t == M_DEC ? strtold(a->u.s, NULL) : (long double)a->u.i, y = b->t == M_DOUBLE ? (long double)b->u.f : b->t == M_DEC ? strtold(b->u.s, NULL) : (long double)b->u.i;
        if (isnan(x) || isnan(y)) return !isnan(x) - !isnan(y);
        return (x > y) - (x < y);
    }
    case 3: case 7: case 12: return mv_bytes(a->u.s, a->n, b->u.s, b->n);
    case 6: if (a->n != b->n) return a->n < b->n ? -1 : 1; if (a->sub != b->sub) return a->sub < b->sub ? -1 : 1; return mv_bytes(a->u.s, a->n, b->u.s, b->n);
    case 8: case 9: return (a->u.i > b->u.i) - (a->u.i < b->u.i);
    case 10: return ((uint64_t)a->u.i > (uint64_t)b->u.i) - ((uint64_t)a->u.i < (uint64_t)b->u.i);
    case 11: c = mv_bytes(a->u.s, a->n, b->u.s, b->n); return c ? c : strcmp(a->o ? a->o : "", b->o ? b->o : "");
    case 4: case 5:
        for (uint32_t i = 0; i < a->n && i < b->n; i++) {
            const MV *x = &a->u.v[i], *y = &b->u.v[i];
            if (ra == 4) { if (mv_rank[x->t] != mv_rank[y->t]) return mv_rank[x->t] < mv_rank[y->t] ? -1 : 1; if ((c = mv_bytes(x->k, x->kn, y->k, y->kn))) return c; }
            if ((c = mv_cmp(x, y))) return c;
        }
        return (a->n > b->n) - (a->n < b->n);
    }
    return 0;
}
static void mv_key(WJBuf *b, const MV *v) {                          /* the same bytes for equal values: 1, 1.0 and NumberLong(1) are equal */
    int8_t r = mv_rank[v->t]; int64_t i;
    wjb_put(b, &r, 1);
    if (r == 2) { if (mv_whole(v, &i)) { wjb_put(b, "i", 1); wjb_put(b, &i, 8); } else { double f = mv_d(v); if (isnan(f)) f = NAN; wjb_put(b, "d", 1); wjb_put(b, &f, 8); } }
    else if (r == 3 || r == 6 || r == 7 || r == 11 || r == 12) { wjb_put(b, &v->n, 4); wjb_put(b, &v->sub, 1); wjb_put(b, v->u.s, v->n); }
    else if (r >= 8 && r <= 10) wjb_put(b, &v->u.i, 8);
    else if (r == 4 || r == 5) { wjb_put(b, &v->n, 4); for (uint32_t k = 0; k < v->n; k++) { if (r == 4) { wjb_put(b, &v->u.v[k].kn, 4); wjb_put(b, v->u.v[k].k, v->u.v[k].kn); } mv_key(b, &v->u.v[k]); } }
}
static const char *mv_type(const MV *v) { static const char *const n[] = {"missing", "minKey", "null", "int", "long", "double", "decimal", "string", "object", "array", "binData", "objectId", "bool", "date", "timestamp", "regex", "javascript", "maxKey", "undefined"}; return n[v->t]; }

/* ================================================================ 2. patterns (exec/regex.c) */

/* the patterns of a command are made once and freed at its end */
static __thread MRe **mr_all; static __thread uint32_t mr_n;
static void mr_done(void) { for (uint32_t k = 0; k < mr_n; k++) mr_free(mr_all[k]); free(mr_all); mr_all = NULL; mr_n = 0; }
static int mr_match(MQ *q, const MV *re, const char *opt, const MV *v) {
    MV *w = (MV *)(uintptr_t)re;
    if (!w->re) { const char *why = ""; MRe *r = mr_make(re->u.s, re->n, opt ? opt : re->o, &why); if (!r) { MQ_NO(VU_E_ARG, "the pattern '%.*s': %s", (int)(re->n < 60 ? re->n : 60), re->u.s, why); return -1; } mr_all = (MRe **)conv_xrealloc(mr_all, ((size_t)mr_n + 1) * sizeof *mr_all); mr_all[mr_n++] = w->re = r; }
    return mr_find(w->re, v->u.s, v->n);
}

/* ================================================================ 3. tests */

enum { MM_EQ, MM_GT, MM_GTE, MM_LT, MM_LTE, MM_IN, MM_EXISTS, MM_TYPE, MM_SIZE, MM_MOD, MM_RE, MM_ELEM, MM_BITS };
static int me_eval(MQ *q, const MV *e, MV *o);
/* doc2.c: what is not known here is asked there */
static int mx_eval(MQ *q, const MV *a, MV *o, int *hit);
static int mx_test(MQ *q, const MV *v, const char *path, const MV *a);
static int mx_top(MQ *q, const MV *v, const MV *a);
static int mx_zone(MQ *q, const MV *v, int64_t *ms);
static int mx_read(MQ *q, const MV *s, const MV *f, int64_t off, MV *o);
static int mm_doc(MQ *q, const MV *v, const MV *f);
static int mx_meta(MQ *q, const MV *a, MV *o);
static int mm_ops(MQ *q, const MV *v, const char *path, const MV *ops);
static int mm_type(MQ *q, const MV *v, const MV *want) {
    static const struct { const char *n; int c, t; } a[] = {{"double", 1, M_DOUBLE}, {"string", 2, M_STR}, {"object", 3, M_OBJ}, {"array", 4, M_ARR}, {"binData", 5, M_BIN}, {"objectId", 7, M_OID}, {"bool", 8, M_BOOL}, {"date", 9, M_DATE}, {"null", 10, M_NULL}, {"regex", 11, M_RE}, {"javascript", 13, M_RAW}, {"int", 16, M_INT}, {"timestamp", 17, M_TS}, {"long", 18, M_LONG}, {"decimal", 19, M_DEC}, {"minKey", -1, M_MIN}, {"maxKey", 127, M_MAX}};
    int64_t c = 0;
    if (want->t == M_ARR) { for (uint32_t k = 0; k < want->n; k++) { int r = mm_type(q, v, &want->u.v[k]); if (r) return r; } return 0; }
    if (want->t == M_STR && want->n == 6 && !memcmp(want->u.s, "number", 6)) return mv_num(v);
    if (want->t != M_STR && !mv_whole(want, &c)) { MQ_NO(VU_E_ARG, "$type needs the name or number of a type"); return -1; }
    for (size_t k = 0; k < sizeof a / sizeof *a; k++) if (want->t == M_STR ? strlen(a[k].n) == want->n && !memcmp(a[k].n, want->u.s, want->n) : a[k].c == c) return v->t == a[k].t;
    MQ_NO(VU_E_ARG, "$type: there is no such type");
    return -1;
}
static int mm_one(MQ *q, const MV *v, int op, const MV *a) {         /* one value, without looking into a list */
    int c;
    switch (op) {
    case MM_EQ: if (a->t == M_RE && v->t == M_STR) return mr_match(q, a, NULL, v); return !mv_cmp(v, a);
    case MM_IN: for (uint32_t k = 0; k < a->n; k++) { int r = mm_one(q, v, MM_EQ, &a->u.v[k]); if (r) return r; } return 0;
    case MM_GT: case MM_GTE: case MM_LT: case MM_LTE:
        if (mv_rank[v->t] != mv_rank[a->t] && a->t != M_MIN && a->t != M_MAX) return 0;
        if (mv_num(v) && mv_num(a) && (v->t == M_DOUBLE && isnan(v->u.f)) != (a->t == M_DOUBLE && isnan(a->u.f))) return 0;
        c = mv_cmp(v, a); return op == MM_GT ? c > 0 : op == MM_GTE ? c >= 0 : op == MM_LT ? c < 0 : c <= 0;
    case MM_TYPE: return v->t == M_GONE ? 0 : mm_type(q, v, a);
    case MM_RE: return v->t == M_STR ? mr_match(q, a, NULL, v) : v->t == M_RE ? !mv_cmp(v, a) : 0;
    case MM_MOD: { int64_t d, m, i; if (!mv_num(v)) return 0; double f = trunc(mv_d(v)); if (!mv_whole(v, &i)) { if (!(fabs(f) < 9e18)) return 0; i = (int64_t)f; } d = (int64_t)trunc(mv_d(&a->u.v[0])); m = (int64_t)trunc(mv_d(&a->u.v[1])); return d == -1 ? !m : i % d == m; }
    }
    return 0;
}
static int mm_leaf(MQ *q, const MV *v, int op, const MV *a) {
    int r;
    if (op == MM_EXISTS) return v->t != M_GONE;
    if (op == MM_SIZE) return v->t == M_ARR && (int64_t)v->n == a->u.i;
    if (op == MM_ELEM) {
        if (v->t != M_ARR) return 0;
        int ops = a->n && *a->u.v[0].k == '$' && !mv_is(&a->u.v[0], "$and") && !mv_is(&a->u.v[0], "$or") && !mv_is(&a->u.v[0], "$nor") && !mv_is(&a->u.v[0], "$expr");
        for (uint32_t k = 0; k < v->n; k++) { r = ops ? mm_ops(q, &v->u.v[k], "", a) : v->u.v[k].t == M_OBJ || v->u.v[k].t == M_ARR ? mm_doc(q, &v->u.v[k], a) : 0; if (r) { if (r > 0) q->pos = k; return r; } }
        return 0;
    }
    if (v->t == M_ARR) for (uint32_t k = 0; k < v->n; k++) if ((r = mm_one(q, &v->u.v[k], op, a))) { if (r > 0) q->pos = k; return r; }
    return mm_one(q, v, op, a);
}
static int mm_index(const char *p, size_t n, uint64_t *i) { *i = 0; if (!n || n > 9 || (n > 1 && *p == '0')) return 0; for (size_t k = 0; k < n; k++) { if (!isdigit((uint8_t)p[k])) return 0; *i = *i * 10 + (uint64_t)(p[k] - '0'); } return 1; }
static int mm_any(MQ *q, const MV *v, const char *p, int op, const MV *a) {      /* is there a value on this path for which it is true? */
    static const MV none = {0};
    if (!*p) return mm_leaf(q, v, op, a);
    size_t n = strcspn(p, "."); const char *rest = p[n] ? p + n + 1 : p + n; uint64_t i; int r;
    if (v->t == M_OBJ) { const MV *w = mv_get(v, p, (uint32_t)n); return w ? mm_any(q, w, rest, op, a) : mm_leaf(q, &none, op, a); }
    if (v->t == M_ARR) {
        int objs = 0;
        if (mm_index(p, n, &i) && i < v->n) { const MV *w = &v->u.v[i]; if ((r = !*rest && w->t == M_ARR && op != MM_EXISTS && op != MM_SIZE && op != MM_ELEM ? mm_one(q, w, op, a) : mm_any(q, w, rest, op, a))) return r; objs = 1; }
        for (uint32_t k = 0; k < v->n; k++) if (v->u.v[k].t == M_OBJ) { objs = 1; if ((r = mm_any(q, &v->u.v[k], p, op, a))) { if (r > 0) q->pos = k; return r; } }
        (void)objs;
        return 0;
    }
    return mm_leaf(q, &none, op, a);
}
static int mm_ops(MQ *q, const MV *v, const char *path, const MV *ops) {
    static const struct { const char *n; int op; } cmp[] = {{"$eq", MM_EQ}, {"$gt", MM_GT}, {"$gte", MM_GTE}, {"$lt", MM_LT}, {"$lte", MM_LTE}, {"$in", MM_IN}, {"$type", MM_TYPE}, {"$size", MM_SIZE}, {"$mod", MM_MOD}, {"$elemMatch", MM_ELEM}, {"$regex", MM_RE}};
    for (uint32_t k = 0; k < ops->n; k++) {
        MV *a = &ops->u.v[k]; int r = -2;
        if (mv_is(a, "$options")) { if (!mv_at(ops, "$regex")) { MQ_NO(VU_E_ARG, "$options needs a $regex"); return -1; } continue; }
        if (mv_is(a, "$comment")) continue;
        if ((mv_is(a, "$in") || mv_is(a, "$nin") || mv_is(a, "$all")) && a->t != M_ARR) { MQ_NO(VU_E_ARG, "%.*s needs an array", (int)a->kn, a->k); return -1; }
        if (mv_is(a, "$ne")) { r = mm_any(q, v, path, MM_EQ, a); r = r < 0 ? r : !r; }
        else if (mv_is(a, "$nin")) { r = mm_any(q, v, path, MM_IN, a); r = r < 0 ? r : !r; }
        else if (mv_is(a, "$exists")) r = mm_any(q, v, path, MM_EXISTS, a) == mv_true(a);
        else if (mv_is(a, "$not")) { if (a->t == M_RE) r = mm_any(q, v, path, MM_RE, a); else if (a->t == M_OBJ && a->n) r = mm_ops(q, v, path, a); else { MQ_NO(VU_E_ARG, "$not needs a pattern or operators"); return -1; } r = r < 0 ? r : !r; }
        else if (mv_is(a, "$all")) { r = a->n != 0; for (uint32_t z = 0; z < a->n && r > 0; z++) { const MV *w = &a->u.v[z], *em = w->t == M_OBJ ? mv_at(w, "$elemMatch") : NULL; r = em ? mm_any(q, v, path, MM_ELEM, em) : mm_any(q, v, path, MM_EQ, w); } }
        else for (size_t z = 0; z < sizeof cmp / sizeof *cmp; z++) if (mv_is(a, cmp[z].n)) {
            int op = cmp[z].op; int64_t i;
            if (op == MM_SIZE) { if (!mv_whole(a, &i) || i < 0) { MQ_NO(VU_E_ARG, "$size needs a whole number that is not negative"); return -1; } MV s = mv_l(i); r = mm_any(q, v, path, op, &s); break; }
            if (op == MM_MOD && (a->t != M_ARR || a->n != 2 || !mv_num(&a->u.v[0]) || !mv_num(&a->u.v[1]) || fabs(trunc(mv_d(&a->u.v[0]))) < 1)) { MQ_NO(VU_E_ARG, "$mod needs a divisor that is not 0 and a remainder"); return -1; }
            if (op == MM_ELEM && a->t != M_OBJ) { MQ_NO(VU_E_ARG, "$elemMatch needs an object"); return -1; }
            if (op == MM_RE) { if (a->t != M_STR && a->t != M_RE) { MQ_NO(VU_E_ARG, "$regex has to be a string"); return -1; } const MV *o = mv_at(ops, "$options"); if (o && o->t == M_STR) a->o = o->u.s; }
            r = mm_any(q, v, path, op, a); break;
        }
        if (r == -2) r = mx_test(q, v, path, a);
        if (r == -2) { MQ_NO(VU_E_ARG, "unknown operator: %.*s", (int)a->kn, a->k); return -1; }
        if (r <= 0) return r;
    }
    return 1;
}
static int mm_doc(MQ *q, const MV *v, const MV *f) {                 /* 1, 0, or -1 with the message in err */
    for (uint32_t k = 0; k < f->n; k++) {
        const MV *a = &f->u.v[k]; int r;
        if (*a->k == '$') {
            int kind = mv_is(a, "$and") ? 1 : mv_is(a, "$or") ? 2 : mv_is(a, "$nor") ? 3 : 0;
            if (mv_is(a, "$comment")) continue;
            if (mv_is(a, "$expr")) { MVar root = {"ROOT", 4, *v, q->vars}; MV o; q->vars = &root; r = me_eval(q, a, &o); q->vars = root.up; if (r) return -1; if (!mv_true(&o)) return 0; continue; }
            if (!kind && (r = mx_top(q, v, a)) != -2) { if (r <= 0) return r; continue; }
            if (!kind) { MQ_NO(mv_is(a, "$where") ? VU_E_UNSUPPORTED : VU_E_ARG, "unknown top level operator: %.*s", (int)a->kn, a->k); return -1; }
            if (a->t != M_ARR || !a->n) { MQ_NO(VU_E_ARG, "%.*s needs an array that is not empty", (int)a->kn, a->k); return -1; }
            int all = 1, any = 0;
            for (uint32_t z = 0; z < a->n; z++) { if (a->u.v[z].t != M_OBJ) { MQ_NO(VU_E_ARG, "%.*s: its entries have to be objects", (int)a->kn, a->k); return -1; } if ((r = mm_doc(q, v, &a->u.v[z])) < 0) return r; all &= r; any |= r; if (kind == 1 ? !r : r) break; }
            if (kind == 1 ? !all : kind == 2 ? !any : any) return 0;
            continue;
        }
        if (a->t == M_OBJ && a->n && *a->u.v[0].k == '$' && !mv_is(&a->u.v[0], "$ref") && !mv_is(&a->u.v[0], "$id")) r = mm_ops(q, v, a->k, a);
        else r = mm_any(q, v, a->k, a->t == M_RE ? MM_RE : MM_EQ, a);
        if (r <= 0) return r;
    }
    return 1;
}

/* ================================================================ 4. expressions */

static int me_path(MQ *q, const MV *v, const char *p, MV *o) {       /* a list on the way: the values of all its entries */
    if (!*p) { *o = *v; return VU_OK; }
    size_t n = strcspn(p, "."); *o = mv(M_GONE);
    if (v->t == M_OBJ) { const MV *w = mv_get(v, p, (uint32_t)n); return w ? me_path(q, w, p[n] ? p + n + 1 : p + n, o) : VU_OK; }
    if (v->t == M_ARR) { MV a = mv(M_ARR); for (uint32_t k = 0; k < v->n; k++) { MV w; int rc = v->u.v[k].t == M_OBJ || v->u.v[k].t == M_ARR ? me_path(q, &v->u.v[k], p, &w) : (w = mv(M_GONE), VU_OK); if (rc) return rc; if (w.t != M_GONE && !mv_push(q, &a, w)) return MQ_BIG(); } *o = a; }
    return VU_OK;
}
static int me_var(MQ *q, const char *p, uint32_t n, MV *o) {         /* what follows $$ */
    uint32_t w = 0; char *rest;
    while (w < n && p[w] != '.') w++;
    if (!(rest = (char *)(uintptr_t)mv_dup(q, p + (w < n ? w + 1 : w), n - (w < n ? w + 1 : w)))) return MQ_BIG();
    if (w == 3 && !memcmp(p, "NOW", 3)) { *o = mv(M_DATE); o->u.i = q->now; return VU_OK; }
    if (w == 6 && !memcmp(p, "REMOVE", 6)) { *o = mv(M_GONE); return VU_OK; }
    if (w == 7 && !memcmp(p, "CURRENT", 7)) { p = "ROOT"; w = 4; }
    for (MVar *z = q->vars; z; z = z->up) if (z->n == w && !memcmp(z->name, p, w)) return me_path(q, &z->v, rest, o);
    return MQ_NO(VU_E_ARG, "use of undefined variable: %.*s", (int)w, p);
}
static int me_rooted(MQ *q, const char *p, MV *o) { for (MVar *z = q->vars; z; z = z->up) if (z->n == 4 && !memcmp(z->name, "ROOT", 4)) return me_path(q, &z->v, p, o); return VU_OK; }      /* "$a.b" */
static int me_dec(MQ *q, const MV *v, XVal *o) { char t[40]; if (v->t <= M_LONG) { *o = xv_int(v->u.i); return 0; } if (v->t == M_DOUBLE) { snprintf(t, sizeof t, "%.15g", v->u.f); if (!isfinite(v->u.f) || !xv_number((const uint8_t *)t, strlen(t), 1, o)) return MQ_NO(VU_E_UNSUPPORTED, "this number does not go with a Decimal128"); return 0; } return !xv_number((const uint8_t *)v->u.s, v->n, 1, o) ? MQ_NO(VU_E_UNSUPPORTED, "arithmetic with the Decimal128 %.*s is not supported", (int)v->n, v->u.s) : 0; }
static int me_math(MQ *q, int op, const MV *a, const MV *b, MV *o) {      /* + - * / % of two numbers */
    if (a->t == M_DEC || b->t == M_DEC) {
        static const int xo[] = {XO_ADD, XO_SUB, XO_MUL, XO_DIV, XO_MOD}; XVal x, y, z, t; QFrame nf = {NULL, NULL, NULL, NULL}; XCtx c = qx_ctx(q->r, &nf, q->m);
        int rc = me_dec(q, a, &x); if (!rc) rc = me_dec(q, b, &y);
        if (rc) return rc;
        if (x.t == XV_INT) x = xv_dec(x.v.i, 0);
        if (x_math(&c, xo[op == '+' ? 0 : op == '-' ? 1 : op == '*' ? 2 : op == '/' ? 3 : 4], &x, &y, &z) || x_text(&c, &z, &t)) return c.code;
        *o = mv_s((const char *)t.v.p, t.n); o->t = M_DEC;
        if (op == '/') { const char *p1 = (const char *)memchr(a->u.s, '.', a->t == M_DEC ? a->n : 0), *p2 = (const char *)memchr(b->u.s, '.', b->t == M_DEC ? b->n : 0), *d = (const char *)memchr(o->u.s, '.', o->n); int64_t want = (p1 ? a->u.s + a->n - p1 - 1 : 0) - (p2 ? b->u.s + b->n - p2 - 1 : 0); if (want < 0) want = 0; while (d && o->u.s[o->n - 1] == '0' && o->u.s + o->n - d - 1 > want) o->n--; if (d && o->u.s + o->n - d == 1) o->n--; }
        return VU_OK;
    }
    if (a->t == M_DOUBLE || b->t == M_DOUBLE || op == '/') {
        double x = mv_d(a), y = mv_d(b);
        if (op == '/' && y == 0) return MQ_NO(VU_E_DATA, "can't $divide by zero");
        if (op == '%' && y == 0) return MQ_NO(VU_E_DATA, "can't $mod by zero");
        *o = mv_f(op == '+' ? x + y : op == '-' ? x - y : op == '*' ? x * y : op == '/' ? x / y : fmod(x, y));
        int64_t i; if (op == '/' && a->t != M_DOUBLE && b->t != M_DOUBLE && mv_whole(o, &i) && fabs(o->u.f) < 9e15) { *o = a->t == M_LONG || b->t == M_LONG ? mv_l(i) : mv_i(i); }
        return VU_OK;
    }
    int64_t i; int big = 0;
    if (op == '%') { if (!b->u.i) return MQ_NO(VU_E_DATA, "can't $mod by zero"); i = b->u.i == -1 ? 0 : a->u.i % b->u.i; }
    else big = op == '+' ? __builtin_add_overflow(a->u.i, b->u.i, &i) : op == '-' ? __builtin_sub_overflow(a->u.i, b->u.i, &i) : __builtin_mul_overflow(a->u.i, b->u.i, &i);
    if (big) *o = mv_f(op == '+' ? mv_d(a) + mv_d(b) : op == '-' ? mv_d(a) - mv_d(b) : mv_d(a) * mv_d(b));
    else *o = a->t == M_LONG || b->t == M_LONG ? mv_l(i) : mv_i(i);
    return VU_OK;
}
typedef struct { __int128 whole; double hi, lo; int real, wide, dec; MV d; uint64_t n; } MSum;
static int ms_add(MQ *q, MSum *s, const MV *v) {
    if (!mv_num(v)) return VU_OK;
    s->n++;
    if (v->t == M_DEC || s->dec) { MV w; int rc; if (!s->dec) { s->dec = 1; s->d = s->real ? mv_f(s->hi + s->lo + (double)s->whole) : mv_l((int64_t)s->whole); } if ((rc = me_math(q, '+', &s->d, v, &w))) return rc; s->d = w; return VU_OK; }
    if (v->t == M_DOUBLE) { double t = s->hi + v->u.f; if (isfinite(t)) s->lo += fabs(s->hi) >= fabs(v->u.f) ? (s->hi - t) + v->u.f : (v->u.f - t) + s->hi; s->hi = t; s->real = 1; return VU_OK; }
    s->whole += v->u.i; s->wide |= v->t == M_LONG;
    return VU_OK;
}
static double ms_real(const MSum *s) { double w = (double)s->whole, t = s->hi + w; if (!isfinite(t)) return t; return t + (s->lo + (fabs(s->hi) >= fabs(w) ? (s->hi - t) + w : (w - t) + s->hi)); }
static int ms_end(MQ *q, const MSum *s, int avg, MV *o) {
    if (avg && !s->n) { *o = mv(M_NULL); return VU_OK; }
    if (s->dec) { MV n = mv_l((int64_t)s->n); if (!avg) { *o = s->d; return VU_OK; } return me_math(q, '/', &s->d, &n, o); }
    if (avg) { *o = mv_f(ms_real(s) / (double)s->n); return VU_OK; }
    if (s->real || s->whole > INT64_MAX || s->whole < INT64_MIN) { *o = mv_f(ms_real(s)); return VU_OK; }
    *o = mv_i((int64_t)s->whole); if (s->wide) o->t = M_LONG;
    return VU_OK;
}
static int me_text(MQ *q, const MV *v, MV *o) {                      /* $toString */
    WJBuf b = {0};
    switch (v->t) {
    case M_STR: *o = *v; return VU_OK;
    case M_BOOL: *o = mv_z(v->u.i ? "true" : "false"); return VU_OK;
    case M_OID: *o = mv_s(v->u.s, 24); return VU_OK;
    case M_DEC: *o = mv_s(v->u.s, v->n); return VU_OK;
    case M_INT: case M_LONG: vu_f(&b, "%lld", (long long)v->u.i); break;
    case M_DOUBLE: { double f = v->u.f; if (trunc(f) == f && fabs(f) < 1e15) vu_f(&b, "%.0f", f); else { char t[40]; int p = 15; do snprintf(t, sizeof t, "%.*g", p, f); while (strtod(t, NULL) != f && ++p < 18); vu_s(&b, t); } break; }
    case M_DATE: w5_iso(v->u.i, 7, &b); vu_s(&b, "Z"); break;
    default: return MQ_NO(VU_E_DATA, "a value of the type %s cannot become a string", mv_type(v));
    }
    *o = mv_s(mv_dup(q, b.p, b.n), b.n); free(b.p);
    return o->u.s ? VU_OK : MQ_BIG();
}
static int me_conv(MQ *q, int to, const MV *v, MV *o) {
    int64_t i = 0;
    if (mv_nil(v)) { *o = mv(M_NULL); return VU_OK; }
    if (v->t == to) { *o = *v; return VU_OK; }
    if (to == M_STR) return me_text(q, v, o);
    if (to == M_BOOL) { *o = mv_b(mv_true(v)); return VU_OK; }
    if (to == M_OID) { if (v->t != M_STR || !mv_oid(v->u.s, v->n)) return MQ_NO(VU_E_DATA, "this cannot become an ObjectId"); *o = *v; o->t = M_OID; return VU_OK; }
    if (to == M_DATE) {
        *o = mv(M_DATE);
        if (v->t == M_STR) { if (!mv_date(v->u.s, v->n, &o->u.i)) return MQ_NO(VU_E_DATA, "'%.*s' is no date", (int)(v->n < 60 ? v->n : 60), v->u.s); return VU_OK; }
        if (v->t == M_LONG || v->t == M_DOUBLE || v->t == M_DEC) { o->u.i = v->t == M_LONG ? v->u.i : (int64_t)mv_d(v); return VU_OK; }
        if (v->t == M_OID) { char h[9]; memcpy(h, v->u.s, 8); h[8] = 0; o->u.i = (int64_t)strtoul(h, NULL, 16) * 1000; return VU_OK; }
        return MQ_NO(VU_E_DATA, "a value of the type %s cannot become a date", mv_type(v));
    }
    MV n = *v;
    if (v->t == M_STR) {
        char t[64], *e; if (!v->n || v->n >= sizeof t) return MQ_NO(VU_E_DATA, "this is no number"); memcpy(t, v->u.s, v->n); t[v->n] = 0;
        errno = 0;
        if (to == M_DEC) { n = mv_s(v->u.s, v->n); n.t = M_DEC; XVal x; if (!xv_number((const uint8_t *)v->u.s, v->n, 1, &x)) return MQ_NO(VU_E_DATA, "'%s' is no number", t); }
        else if (to == M_DOUBLE) n = mv_f(strtod(t, &e)); else n = mv_l(strtoll(t, &e, 10));
        if (to != M_DEC && (*e || errno || isspace((uint8_t)*t))) return MQ_NO(VU_E_DATA, "'%s' is no number", t);
    } else if (v->t == M_BOOL) n = mv_i(v->u.i);
    else if (v->t == M_DATE && to != M_INT) n = mv_l(v->u.i);
    else if (!mv_num(v)) return MQ_NO(VU_E_DATA, "a value of the type %s cannot become a number", mv_type(v));
    if (to == M_DOUBLE) { *o = mv_f(mv_d(&n)); return VU_OK; }
    if (to == M_DEC) { if (n.t != M_DEC) { MV s; int rc = me_text(q, &n, &s); if (rc) return rc; n = s; n.t = M_DEC; } *o = n; return VU_OK; }
    if (n.t == M_DOUBLE || n.t == M_DEC) { double f = trunc(mv_d(&n)); if (!(fabs(f) < 9.2e18)) return MQ_NO(VU_E_DATA, "the number is too large"); i = (int64_t)f; } else i = n.u.i;
    if (to == M_INT && (i < INT32_MIN || i > INT32_MAX)) return MQ_NO(VU_E_DATA, "the number is too large for an int");
    *o = mv_l(i); o->t = (uint8_t)to;
    return VU_OK;
}
static int me_date(MQ *q, const MV *v, struct tm *t, int *ms) {      /* the parts of a date, UTC */
    int64_t x, y; unsigned m, d; MV w = *v;
    if (v->t == M_OID) { int rc = me_conv(q, M_DATE, v, &w); if (rc) return rc; }
    else if (v->t == M_TS) w.u.i = (int64_t)((uint64_t)v->u.i >> 32) * 1000;
    else if (v->t != M_DATE) return MQ_NO(VU_E_DATA, "a date was expected, not a value of the type %s", mv_type(v));
    x = floordiv(w.u.i, 1000); *ms = (int)(w.u.i - x * 1000);
    int64_t days = floordiv(x, 86400), s = x - days * 86400;
    days_civil(days, &y, &m, &d);
    memset(t, 0, sizeof *t);
    t->tm_year = (int)y; t->tm_mon = (int)m; t->tm_mday = (int)d; t->tm_hour = (int)(s / 3600); t->tm_min = (int)(s / 60 % 60); t->tm_sec = (int)(s % 60);
    t->tm_wday = (int)(((days + 4) % 7 + 7) % 7); t->tm_yday = (int)(days - days_from_civil(y, 1, 1)) + 1;
    return VU_OK;
}
static void me_week(const struct tm *t, int *year, int *week) {      /* ISO 8601 */
    int wd = (t->tm_wday + 6) % 7, w = (t->tm_yday - 1 - wd + 10) / 7; *year = t->tm_year;
    if (w < 1) { int64_t p = days_from_civil(t->tm_year - 1, 1, 1), n = days_from_civil(t->tm_year, 1, 1); int jd = (int)(((p + 3) % 7 + 7) % 7); (void)n; *year = t->tm_year - 1; w = jd == 3 || (jd == 2 && n - p == 366) ? 53 : 52; }
    else if (w == 53) { int64_t p = days_from_civil(t->tm_year, 1, 1), n = days_from_civil(t->tm_year + 1, 1, 1); int jd = (int)(((p + 3) % 7 + 7) % 7); if (!(jd == 3 || (jd == 2 && n - p == 366))) { w = 1; *year = t->tm_year + 1; } }
    *week = w;
}
static int me_format(MQ *q, const MV *date, const char *f, uint32_t n, MV *o) {
    struct tm t; int ms, rc = me_date(q, date, &t, &ms), y, w; WJBuf b = {0};
    if (rc) return rc;
    me_week(&t, &y, &w);
    for (uint32_t k = 0; k < n; k++) {
        if (f[k] != '%' || k + 1 == n) { wjb_put(&b, f + k, 1); continue; }
        switch (f[++k]) {
        case 'Y': vu_f(&b, "%04d", t.tm_year); break; case 'm': vu_f(&b, "%02d", t.tm_mon); break; case 'd': vu_f(&b, "%02d", t.tm_mday); break; case 'H': vu_f(&b, "%02d", t.tm_hour); break; case 'M': vu_f(&b, "%02d", t.tm_min); break;
        case 'S': vu_f(&b, "%02d", t.tm_sec); break; case 'L': vu_f(&b, "%03d", ms); break; case 'j': vu_f(&b, "%03d", t.tm_yday); break; case 'u': vu_f(&b, "%d", t.tm_wday ? t.tm_wday : 7); break; case 'w': vu_f(&b, "%d", t.tm_wday + 1); break;
        case 'G': vu_f(&b, "%04d", y); break; case 'V': vu_f(&b, "%02d", w); break; case 'U': vu_f(&b, "%02d", (t.tm_yday - 1 + 7 - t.tm_wday) / 7); break; case 'z': vu_s(&b, "+0000"); break; case 'Z': vu_s(&b, "0"); break; case '%': vu_s(&b, "%"); break;
        default: free(b.p); return MQ_NO(VU_E_ARG, "$dateToString: the format '%%%c' is not known", f[k]);
        }
    }
    *o = mv_s(mv_dup(q, b.p, b.n), b.n); free(b.p);
    return o->u.s ? VU_OK : MQ_BIG();
}
static __thread const MV *me_by; static __thread uint32_t me_nby;    /* $sortArray, $push with $sort: paths and 1 or -1 */
static void me_key(const MV *v, const char *p, int down, MV *best, int *any) {      /* of a list its smallest value, or the largest */
    static const MV none = {0}; size_t n = strcspn(p, ".");
    if (!*p) {
        if (v->t == M_ARR && v->n) { for (uint32_t k = 0; k < v->n; k++) { int c = *any ? mv_cmp(&v->u.v[k], best) : 0; if (!*any || (down ? c > 0 : c < 0)) *best = v->u.v[k]; *any = 1; } return; }
        static const MV empty = {.t = M_UNDEF};
        if (v->t == M_ARR) v = &empty;
        int c = *any ? mv_cmp(v, best) : 0; if (!*any || (down ? c > 0 : c < 0)) *best = *v; *any = 1; return;
    }
    const char *rest = p[n] ? p + n + 1 : p + n; uint64_t i;
    if (v->t == M_OBJ) { const MV *w = mv_get(v, p, (uint32_t)n); me_key(w ? w : &none, w ? rest : "", down, best, any); return; }
    if (v->t == M_ARR) { if (mm_index(p, n, &i) && i < v->n) { me_key(&v->u.v[i], rest, down, best, any); return; } for (uint32_t k = 0; k < v->n; k++) if (v->u.v[k].t == M_OBJ) me_key(&v->u.v[k], p, down, best, any); if (*any) return; }
    me_key(&none, "", down, best, any);
}
static int me_order(const MV *a, const MV *b) {
    for (uint32_t k = 0; k < me_nby; k++) { int down = mv_d(&me_by[k]) < 0, x = 0, y = 0, c; MV p, r; me_key(a, me_by[k].k, down, &p, &x); me_key(b, me_by[k].k, down, &r, &y); if ((c = mv_cmp(&p, &r))) return down ? -c : c; }
    return 0;
}
/* The keys are looked up once for every document, then only numbers of documents are moved. Equal ones keep their order */
typedef struct { const MV *key, *by; uint32_t nby; } MSort;
static int me_falls(const MV *by) { return by->t == M_OBJ || mv_d(by) < 0; }      /* an object: {$meta: "searchScore"}, the best first */
static int ms_cmp(const void *x, const void *y, void *own) {
    const MSort *s = (const MSort *)own; const uint64_t a = *(const uint64_t *)x, b = *(const uint64_t *)y;
    for (uint32_t k = 0; k < s->nby; k++) { const int c = mv_cmp(&s->key[a * s->nby + k], &s->key[b * s->nby + k]); if (c) return me_falls(&s->by[k]) ? -c : c; }
    return (a > b) - (a < b);
}
static void ms_sink(MSort *s, uint64_t *i, uint64_t n, uint64_t at) {      /* the last one is on top */
    for (const uint64_t x = i[at];;) {
        uint64_t c = 2 * at + 1;
        if (c + 1 < n && ms_cmp(&i[c + 1], &i[c], s) > 0) c++;
        if (c >= n || ms_cmp(&i[c], &x, s) <= 0) { i[at] = x; return; }
        i[at] = i[c]; at = c;
    }
}
/* by NULL: the values themselves, up or down as nby says. top: only so many of the first are needed; what stands behind them is then not defined. 0: all */
static void me_sort_top(MV *v, uint64_t n, const MV *by, uint32_t nby, uint64_t top) {
    if (n < 2) return;
    MV one = mv_i(nby ? 1 : -1); one.k = "";
    MSort s = {NULL, by ? by : &one, by ? nby : 1};
    MV *key = NULL;
    if (by) {
        s.key = key = (MV *)edit_xmalloc((size_t)(n * nby + 1) * sizeof *key);
        for (uint64_t k = 0; k < n; k++) for (uint32_t z = 0; z < nby; z++) { int any = 0; if (by[z].t == M_OBJ) { key[k * nby + z] = v[k].t == M_OBJ && v[k].o ? mv_f(*(const double *)(const void *)v[k].o) : mv(M_NULL); continue; } me_key(&v[k], by[z].k, mv_d(&by[z]) < 0, &key[k * nby + z], &any); }
    } else s.key = v;
    uint64_t *i = (uint64_t *)edit_xmalloc((size_t)n * 8), m = n;
    for (uint64_t k = 0; k < n; k++) i[k] = k;
    if (top && top < n / 4) {                                         /* few of many: a heap of the best so far */
        m = top;
        for (uint64_t k = m / 2; k-- > 0;) ms_sink(&s, i, m, k);
        for (uint64_t k = m; k < n; k++) if (ms_cmp(&i[k], &i[0], &s) < 0) { i[0] = i[k]; ms_sink(&s, i, m, 0); }
    }
    v9_qsort_r(i, (size_t)m, 8, ms_cmp, &s);
    MV *t = (MV *)edit_xmalloc((size_t)m * sizeof *t);
    for (uint64_t k = 0; k < m; k++) t[k] = v[i[k]];
    memcpy(v, t, (size_t)m * sizeof *t);
    free(t); free(i); free(key);
}
static void me_sort(MV *v, uint64_t n, const MV *by, uint32_t nby) { me_sort_top(v, n, by, nby, 0); }
static uint32_t me_cps(const char *s, uint32_t n) { uint32_t c = 0; for (uint32_t k = 0; k < n; k++) c += ((uint8_t)s[k] & 0xc0) != 0x80; return c; }
static uint32_t me_cpat(const char *s, uint32_t n, uint64_t c) { uint32_t k = 0; while (k < n && c) { k++; while (k < n && ((uint8_t)s[k] & 0xc0) == 0x80) k++; c--; } return k; }
static const char *me_mem(const char *h, uint32_t hn, const char *n, uint32_t nn) { if (!nn) return h; for (uint32_t k = 0; k + nn <= hn; k++) if (!memcmp(h + k, n, nn)) return h + k; return NULL; }
static int me_has(const MV *a, const MV *v) { for (uint32_t k = 0; k < a->n; k++) if (!mv_cmp(&a->u.v[k], v)) return 1; return 0; }
static int me_in(MQ *q, const char *name, const MV *v, const MV *e, MV *o) { MVar w = {name, (uint32_t)strlen(name), *v, q->vars}; q->vars = &w; int rc = me_eval(q, e, o); q->vars = w.up; return rc; }
static int me_field(MQ *q, const MV *e, const char *k, MV *o, int need) { const MV *a = mv_at(e, k); if (!a) { *o = mv(M_GONE); return need ? MQ_NO(VU_E_ARG, "%.*s needs '%s'", (int)e->kn, e->k, k) : VU_OK; } return me_eval(q, a, o); }
enum { E_ADD = 1, E_SUB, E_MUL, E_DIV, E_MOD, E_ABS, E_CEIL, E_FLOOR, E_ROUND, E_TRUNC, E_SQRT, E_POW, E_EXP, E_LN, E_LOG10, E_LOG, E_EQ, E_NE, E_GT, E_GTE, E_LT, E_LTE, E_CMP, E_AND, E_OR, E_NOT, E_COND, E_IFNULL, E_SWITCH, E_CONCAT, E_LOWER, E_UPPER, E_SUBCP, E_SUBB, E_LENCP, E_LENB, E_SPLIT, E_TRIM, E_LTRIM, E_RTRIM,
       E_IDXCP, E_IDXB, E_REPONE, E_REPALL, E_REMATCH, E_CASECMP, E_SIZE, E_AT, E_FIRST, E_LAST, E_SLICE, E_CATARR, E_IN, E_IDXARR, E_ISARR, E_RANGE, E_REV, E_MAP, E_FILTER, E_REDUCE, E_A2O, E_O2A, E_UNION, E_INTER, E_DIFF, E_SUBSET, E_SETEQ, E_ALL, E_ANY, E_SUM, E_AVG, E_MIN, E_MAX, E_MERGE, E_SORTARR, E_TYPE,
       E_ISNUM, E_STR, E_INT, E_LONG, E_DBL, E_BOOLE, E_DATE, E_OIDE, E_DECE, E_YEAR, E_MONTH, E_DAY, E_HOUR, E_MIN2, E_SEC, E_MS, E_DOW, E_DOY, E_ISOW, E_ISOY, E_ISOD, E_WEEK, E_D2S, E_DFROM, E_DADD, E_DSUB, E_DDIFF, E_LET, E_LIT, E_GETF, E_SETF, E_RAND, E_CONVERT, E_ZIP };
static const struct { const char *n; int op, lo, hi; } me_op[] = {      /* lo, hi: values it takes; -1: it reads its argument itself */
    {"$add", E_ADD, 0, 1000}, {"$subtract", E_SUB, 2, 2}, {"$multiply", E_MUL, 0, 1000}, {"$divide", E_DIV, 2, 2}, {"$mod", E_MOD, 2, 2}, {"$abs", E_ABS, 1, 1}, {"$ceil", E_CEIL, 1, 1}, {"$floor", E_FLOOR, 1, 1}, {"$round", E_ROUND, 1, 2}, {"$trunc", E_TRUNC, 1, 2}, {"$sqrt", E_SQRT, 1, 1}, {"$pow", E_POW, 2, 2}, {"$exp", E_EXP, 1, 1}, {"$ln", E_LN, 1, 1}, {"$log10", E_LOG10, 1, 1}, {"$log", E_LOG, 2, 2},
    {"$eq", E_EQ, 2, 2}, {"$ne", E_NE, 2, 2}, {"$gt", E_GT, 2, 2}, {"$gte", E_GTE, 2, 2}, {"$lt", E_LT, 2, 2}, {"$lte", E_LTE, 2, 2}, {"$cmp", E_CMP, 2, 2}, {"$and", E_AND, 0, 1000}, {"$or", E_OR, 0, 1000}, {"$not", E_NOT, 1, 1}, {"$cond", E_COND, -1, 0}, {"$ifNull", E_IFNULL, 2, 1000}, {"$switch", E_SWITCH, -1, 0},
    {"$concat", E_CONCAT, 0, 1000}, {"$toLower", E_LOWER, 1, 1}, {"$toUpper", E_UPPER, 1, 1}, {"$substrCP", E_SUBCP, 3, 3}, {"$substrBytes", E_SUBB, 3, 3}, {"$substr", E_SUBB, 3, 3}, {"$strLenCP", E_LENCP, 1, 1}, {"$strLenBytes", E_LENB, 1, 1}, {"$split", E_SPLIT, 2, 2}, {"$trim", E_TRIM, -1, 0}, {"$ltrim", E_LTRIM, -1, 0}, {"$rtrim", E_RTRIM, -1, 0},
    {"$indexOfCP", E_IDXCP, 2, 4}, {"$indexOfBytes", E_IDXB, 2, 4}, {"$replaceOne", E_REPONE, -1, 0}, {"$replaceAll", E_REPALL, -1, 0}, {"$regexMatch", E_REMATCH, -1, 0}, {"$strcasecmp", E_CASECMP, 2, 2},
    {"$size", E_SIZE, 1, 1}, {"$arrayElemAt", E_AT, 2, 2}, {"$first", E_FIRST, 1, 1}, {"$last", E_LAST, 1, 1}, {"$slice", E_SLICE, 2, 3}, {"$concatArrays", E_CATARR, 0, 1000}, {"$in", E_IN, 2, 2}, {"$indexOfArray", E_IDXARR, 2, 4}, {"$isArray", E_ISARR, 1, 1}, {"$range", E_RANGE, 2, 3}, {"$reverseArray", E_REV, 1, 1}, {"$map", E_MAP, -1, 0}, {"$filter", E_FILTER, -1, 0}, {"$reduce", E_REDUCE, -1, 0}, {"$arrayToObject", E_A2O, 1, 1}, {"$objectToArray", E_O2A, 1, 1},
    {"$setUnion", E_UNION, 0, 1000}, {"$setIntersection", E_INTER, 0, 1000}, {"$setDifference", E_DIFF, 2, 2}, {"$setIsSubset", E_SUBSET, 2, 2}, {"$setEquals", E_SETEQ, 2, 1000}, {"$allElementsTrue", E_ALL, 1, 1}, {"$anyElementTrue", E_ANY, 1, 1}, {"$sum", E_SUM, 0, 1000}, {"$avg", E_AVG, 0, 1000}, {"$min", E_MIN, 0, 1000}, {"$max", E_MAX, 0, 1000}, {"$mergeObjects", E_MERGE, 0, 1000}, {"$sortArray", E_SORTARR, -1, 0},
    {"$type", E_TYPE, 1, 1}, {"$isNumber", E_ISNUM, 1, 1}, {"$toString", E_STR, 1, 1}, {"$toInt", E_INT, 1, 1}, {"$toLong", E_LONG, 1, 1}, {"$toDouble", E_DBL, 1, 1}, {"$toBool", E_BOOLE, 1, 1}, {"$toDate", E_DATE, 1, 1}, {"$toObjectId", E_OIDE, 1, 1}, {"$toDecimal", E_DECE, 1, 1}, {"$convert", E_CONVERT, -1, 0},
    {"$year", E_YEAR, 1, 1}, {"$month", E_MONTH, 1, 1}, {"$dayOfMonth", E_DAY, 1, 1}, {"$hour", E_HOUR, 1, 1}, {"$minute", E_MIN2, 1, 1}, {"$second", E_SEC, 1, 1}, {"$millisecond", E_MS, 1, 1}, {"$dayOfWeek", E_DOW, 1, 1}, {"$dayOfYear", E_DOY, 1, 1}, {"$isoWeek", E_ISOW, 1, 1}, {"$isoWeekYear", E_ISOY, 1, 1}, {"$isoDayOfWeek", E_ISOD, 1, 1}, {"$week", E_WEEK, 1, 1}, {"$dateToString", E_D2S, -1, 0}, {"$dateFromString", E_DFROM, -1, 0}, {"$dateAdd", E_DADD, -1, 0}, {"$dateSubtract", E_DSUB, -1, 0}, {"$dateDiff", E_DDIFF, -1, 0},
    {"$let", E_LET, -1, 0}, {"$literal", E_LIT, -1, 0}, {"$getField", E_GETF, -1, 0}, {"$setField", E_SETF, -1, 0}, {"$rand", E_RAND, -1, 0}, {"$zip", E_ZIP, -1, 0}};
static int me_unit(const MV *v, int64_t *ms) { static const struct { const char *n; int64_t ms; } u[] = {{"millisecond", 1}, {"second", 1000}, {"minute", 60000}, {"hour", 3600000}, {"day", 86400000}, {"week", 604800000}, {"month", -1}, {"quarter", -3}, {"year", -12}}; if (v->t == M_STR) for (size_t k = 0; k < sizeof u / sizeof *u; k++) if (strlen(u[k].n) == v->n && !memcmp(u[k].n, v->u.s, v->n)) { *ms = u[k].ms; return 1; } return 0; }
static int me_wants(MQ *q, const MV *e, const MV *v, int t) { return v->t == t ? VU_OK : MQ_NO(VU_E_DATA, "%.*s needs a value of the type %s, not %s", (int)e->kn, e->k, t == M_STR ? "string" : t == M_ARR ? "array" : t == M_OBJ ? "object" : "date", mv_type(v)); }
static int me_own(MQ *q, int op, const MV *e, MV *o) {               /* the operators with named arguments */
    MV a, b, c; int rc;
    switch (op) {
    case E_LIT: *o = *e; return VU_OK;
    case E_RAND: { uint64_t z = 0; v9_random_bytes(&z, 8); *o = mv_f((double)(z >> 11) / 9007199254740992.0); return VU_OK; }
    case E_COND: {
        const MV *i, *t, *f;
        if (e->t == M_ARR && e->n == 3) { i = &e->u.v[0]; t = &e->u.v[1]; f = &e->u.v[2]; } else { i = mv_at(e, "if"); t = mv_at(e, "then"); f = mv_at(e, "else"); }
        if (!i || !t || !f) return MQ_NO(VU_E_ARG, "$cond needs if, then and else");
        return (rc = me_eval(q, i, &a)) ? rc : me_eval(q, mv_true(&a) ? t : f, o);
    }
    case E_SWITCH: {
        const MV *w = mv_at(e, "branches"), *d = mv_at(e, "default");
        if (!w || w->t != M_ARR) return MQ_NO(VU_E_ARG, "$switch needs branches");
        for (uint32_t k = 0; k < w->n; k++) { const MV *i = mv_at(&w->u.v[k], "case"), *t = mv_at(&w->u.v[k], "then"); if (!i || !t) return MQ_NO(VU_E_ARG, "$switch: a branch needs case and then"); if ((rc = me_eval(q, i, &a))) return rc; if (mv_true(&a)) return me_eval(q, t, o); }
        return d ? me_eval(q, d, o) : MQ_NO(VU_E_DATA, "$switch could not find a matching branch and no default was specified");
    }
    case E_TRIM: case E_LTRIM: case E_RTRIM: {
        if ((rc = me_field(q, e, "input", &a, 1)) || (rc = me_field(q, e, "chars", &b, 0))) return rc;
        if (mv_nil(&a) || b.t == M_NULL) { *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_STR))) return rc;
        const char *set = b.t == M_STR ? b.u.s : " \t\n\r\f\v"; size_t sn = b.t == M_STR ? b.n : 7;
        while (op != E_RTRIM && a.n && memchr(set, *a.u.s, sn)) { a.u.s++; a.n--; }
        while (op != E_LTRIM && a.n && memchr(set, a.u.s[a.n - 1], sn)) a.n--;
        *o = a; return VU_OK;
    }
    case E_REPONE: case E_REPALL: {
        if ((rc = me_field(q, e, "input", &a, 1)) || (rc = me_field(q, e, "find", &b, 1)) || (rc = me_field(q, e, "replacement", &c, 1))) return rc;
        if (mv_nil(&a) || mv_nil(&b) || mv_nil(&c)) { *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_STR)) || (rc = me_wants(q, e, &b, M_STR)) || (rc = me_wants(q, e, &c, M_STR))) return rc;
        WJBuf w = {0}; uint32_t at = 0; const char *h;
        while (b.n && at < a.n && (h = me_mem(a.u.s + at, a.n - at, b.u.s, b.n))) { wjb_put(&w, a.u.s + at, (uint64_t)(h - a.u.s) - at); wjb_put(&w, c.u.s, c.n); at = (uint32_t)(h - a.u.s) + b.n; if (op == E_REPONE) break; }
        wjb_put(&w, a.u.s + at, a.n - at); *o = mv_s(mv_dup(q, w.p, w.n), w.n); free(w.p);
        return o->u.s ? VU_OK : MQ_BIG();
    }
    case E_REMATCH: {
        if ((rc = me_field(q, e, "input", &a, 1)) || (rc = me_field(q, e, "options", &c, 0))) return rc;
        MV *re = mv_at(e, "regex");
        if (!re) return MQ_NO(VU_E_ARG, "$regexMatch needs regex");
        if (mv_nil(&a)) { *o = mv_b(0); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_STR))) return rc;
        if (re->t != M_RE && re->t != M_STR) return MQ_NO(VU_E_UNSUPPORTED, "$regexMatch: the pattern has to be written out");
        if (re->t == M_STR && *re->u.s == '$') return MQ_NO(VU_E_UNSUPPORTED, "$regexMatch: the pattern has to be written out");
        int hit = mr_match(q, re, c.t == M_STR ? c.u.s : NULL, &a); if (hit < 0) return VU_E_ARG;
        *o = mv_b(hit); return VU_OK;
    }
    case E_MAP: case E_FILTER: {
        const MV *as = mv_at(e, "as"), *in = mv_at(e, op == E_MAP ? "in" : "cond"); int64_t most = INT64_MAX;
        if ((rc = me_field(q, e, "input", &a, 1)) || (rc = me_field(q, e, "limit", &b, 0))) return rc;
        if (!in) return MQ_NO(VU_E_ARG, "%.*s needs '%s'", (int)e->kn, e->k, op == E_MAP ? "in" : "cond");
        if (mv_nil(&a)) { *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_ARR))) return rc;
        if (b.t != M_GONE && b.t != M_NULL && (!mv_whole(&b, &most) || most < 1)) return MQ_NO(VU_E_ARG, "$filter: limit has to be above 0");
        *o = mv(M_ARR);
        for (uint32_t k = 0; k < a.n && o->n < most; k++) { if ((rc = me_in(q, as && as->t == M_STR ? as->u.s : "this", &a.u.v[k], in, &c))) return rc; if (op == E_MAP ? !mv_push(q, o, c.t == M_GONE ? mv(M_NULL) : c) : mv_true(&c) && !mv_push(q, o, a.u.v[k])) return MQ_BIG(); }
        return VU_OK;
    }
    case E_REDUCE: {
        const MV *in = mv_at(e, "in");
        if ((rc = me_field(q, e, "input", &a, 1)) || (rc = me_field(q, e, "initialValue", &b, 1))) return rc;
        if (!in) return MQ_NO(VU_E_ARG, "$reduce needs 'in'");
        if (mv_nil(&a)) { *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_ARR))) return rc;
        for (uint32_t k = 0; k < a.n; k++) { MVar v = {"value", 5, b, q->vars}; q->vars = &v; rc = me_in(q, "this", &a.u.v[k], in, &c); q->vars = v.up; if (rc) return rc; b = c; }
        *o = b; return VU_OK;
    }
    case E_SORTARR: {
        const MV *by = mv_at(e, "sortBy");
        if ((rc = me_field(q, e, "input", &a, 1))) return rc;
        if (!by) return MQ_NO(VU_E_ARG, "$sortArray needs 'sortBy'");
        if (mv_nil(&a)) { *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_ARR)) || (rc = mv_copy(q, &a, o))) return rc;
        if (by->t == M_OBJ) me_sort(o->u.v, o->n, by->u.v, by->n); else me_sort(o->u.v, o->n, NULL, mv_d(by) > 0);
        return VU_OK;
    }
    case E_CONVERT: {
        const MV *to = mv_at(e, "to"); static const struct { const char *n; int t; } w[] = {{"double", M_DOUBLE}, {"string", M_STR}, {"objectId", M_OID}, {"bool", M_BOOL}, {"date", M_DATE}, {"int", M_INT}, {"long", M_LONG}, {"decimal", M_DEC}};
        if ((rc = me_field(q, e, "input", &a, 1))) return rc;
        if (mv_nil(&a)) { if (mv_at(e, "onNull")) return me_field(q, e, "onNull", o, 0); *o = mv(M_NULL); return VU_OK; }
        for (size_t k = 0; to && to->t == M_STR && k < sizeof w / sizeof *w; k++) if (strlen(w[k].n) == to->n && !memcmp(w[k].n, to->u.s, to->n)) { rc = me_conv(q, w[k].t, &a, o); if (rc && mv_at(e, "onError")) { q->r->err[0] = 0; return me_field(q, e, "onError", o, 0); } return rc; }
        return MQ_NO(VU_E_ARG, "$convert: into which type?");
    }
    case E_D2S: {
        if ((rc = me_field(q, e, "date", &a, 1)) || (rc = me_field(q, e, "format", &b, 0)) || (rc = me_field(q, e, "timezone", &c, 0))) return rc;
        int64_t off; if ((rc = mx_zone(q, &c, &off))) return rc;
        if (mv_nil(&a)) { if (mv_at(e, "onNull")) return me_field(q, e, "onNull", o, 0); *o = mv(M_NULL); return VU_OK; }
        if (b.t != M_STR) b = mv_z("%Y-%m-%dT%H:%M:%S.%LZ");
        if (off) { if ((rc = me_conv(q, M_DATE, &a, &a))) return rc; a.u.i += off; if (me_mem(b.u.s, b.n, "%z", 2) || me_mem(b.u.s, b.n, "%Z", 2)) return MQ_NO(VU_E_UNSUPPORTED, "$dateToString: %%z with another time zone than UTC"); if (!mv_at(e, "format")) return me_format(q, &a, "%Y-%m-%dT%H:%M:%S.%L", 20, o); }
        if (mv_at(e, "format") == NULL) { MV s; if ((rc = me_format(q, &a, "%Y-%m-%dT%H:%M:%S.%L", 20, &s))) return rc; WJBuf w = {0}; wjb_put(&w, s.u.s, s.n); vu_s(&w, "Z"); *o = mv_s(mv_dup(q, w.p, w.n), w.n); free(w.p); return o->u.s ? VU_OK : MQ_BIG(); }
        return me_format(q, &a, b.u.s, b.n, o);
    }
    case E_DFROM: {
        if ((rc = me_field(q, e, "dateString", &a, 1))) return rc;
        int64_t off; if ((rc = me_field(q, e, "format", &b, 0)) || (rc = me_field(q, e, "timezone", &c, 0)) || (rc = mx_zone(q, &c, &off))) return rc;
        if (mv_nil(&a)) { if (mv_at(e, "onNull")) return me_field(q, e, "onNull", o, 0); *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_STR))) return rc;
        rc = b.t == M_STR ? mx_read(q, &a, &b, off, o) : me_conv(q, M_DATE, &a, o); if (!rc && b.t != M_STR) o->u.i -= off;
        if (rc && mv_at(e, "onError")) { q->r->err[0] = 0; return me_field(q, e, "onError", o, 0); } return rc;
    }
    case E_DADD: case E_DSUB: {
        int64_t ms, n; if ((rc = me_field(q, e, "startDate", &a, 1)) || (rc = me_field(q, e, "unit", &b, 1)) || (rc = me_field(q, e, "amount", &c, 1))) return rc;
        if (mv_nil(&a) || mv_nil(&b) || mv_nil(&c)) { *o = mv(M_NULL); return VU_OK; }
        if (!me_unit(&b, &ms) || !mv_whole(&c, &n)) return MQ_NO(VU_E_ARG, "%.*s needs a unit and a whole amount", (int)e->kn, e->k);
        if (op == E_DSUB) n = -n;
        *o = mv(M_DATE);
        if (ms > 0) { MV t; if ((rc = me_conv(q, M_DATE, &a, &t))) return rc; if (__builtin_mul_overflow(n, ms, &n) || __builtin_add_overflow(t.u.i, n, &o->u.i)) return MQ_NO(VU_E_DATA, "the date is too far away"); return VU_OK; }
        struct tm t; int f; static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; if ((rc = me_date(q, &a, &t, &f))) return rc;
        int64_t m = (int64_t)t.tm_year * 12 + t.tm_mon - 1 - ms * n, y = floordiv(m, 12); int mo = (int)(m - y * 12), last = dm[mo] + (mo == 1 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
        if (t.tm_mday > last) t.tm_mday = last;
        o->u.i = (days_from_civil(y, (unsigned)mo + 1, (unsigned)t.tm_mday) * 86400 + t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec) * 1000 + f;
        return VU_OK;
    }
    case E_DDIFF: {
        int64_t ms; if ((rc = me_field(q, e, "startDate", &a, 1)) || (rc = me_field(q, e, "endDate", &b, 1)) || (rc = me_field(q, e, "unit", &c, 1))) return rc;
        if (mv_nil(&a) || mv_nil(&b) || mv_nil(&c)) { *o = mv(M_NULL); return VU_OK; }
        if (!me_unit(&c, &ms)) return MQ_NO(VU_E_ARG, "$dateDiff: this unit is not known");
        struct tm x, y; int f; if ((rc = me_date(q, &a, &x, &f)) || (rc = me_date(q, &b, &y, &f)) || (rc = me_conv(q, M_DATE, &a, &a)) || (rc = me_conv(q, M_DATE, &b, &b))) return rc;
        if (ms < 0) { int64_t p = (int64_t)x.tm_year * 12 + x.tm_mon - 1, r = (int64_t)y.tm_year * 12 + y.tm_mon - 1; *o = mv_l(floordiv(r, -ms) - floordiv(p, -ms)); return VU_OK; }
        int64_t off = ms == 604800000 ? 4 * 86400000ll : 0;          /* weeks begin on Sunday */
        *o = mv_l(floordiv(b.u.i + off, ms) - floordiv(a.u.i + off, ms)); return VU_OK;
    }
    case E_LET: {
        const MV *vs = mv_at(e, "vars"), *in = mv_at(e, "in"); MVar *was = q->vars;
        if (!vs || vs->t != M_OBJ || !in) return MQ_NO(VU_E_ARG, "$let needs vars and in");
        MVar *w = (MVar *)xm_get(q->m, ((uint64_t)vs->n + 1) * sizeof *w); if (!w) return MQ_BIG();
        for (uint32_t k = 0; k < vs->n; k++) { if ((rc = me_eval(q, &vs->u.v[k], &w[k].v))) return rc; w[k].name = vs->u.v[k].k; w[k].n = vs->u.v[k].kn; w[k].up = k ? &w[k - 1] : was; }
        if (vs->n) q->vars = &w[vs->n - 1];
        rc = me_eval(q, in, o); q->vars = was;
        return rc;
    }
    case E_GETF: case E_SETF: {
        const MV *f = e->t == M_OBJ ? mv_at(e, "field") : NULL;
        if (f && f->t == M_OBJ && f->n == 1 && mv_is(&f->u.v[0], "$literal")) f = &f->u.v[0];
        if (e->t == M_STR) f = e;
        if (!f || f->t != M_STR) return MQ_NO(VU_E_ARG, "%.*s needs the name of a field", (int)e->kn, e->k);
        if (e->t == M_OBJ && mv_at(e, "input")) { if ((rc = me_field(q, e, "input", &a, 0))) return rc; } else if ((rc = me_var(q, "ROOT", 4, &a))) return rc;
        if (op == E_GETF) { const MV *w = mv_get(&a, f->u.s, f->n); *o = w ? *w : mv(mv_nil(&a) && a.t == M_NULL ? M_NULL : M_GONE); return VU_OK; }
        if ((rc = me_field(q, e, "value", &b, 1))) return rc;
        if (mv_nil(&a)) { *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_OBJ)) || (rc = mv_copy(q, &a, o))) return rc;
        if (b.t == M_GONE) { MV *w = mv_get(o, f->u.s, f->n); if (w) mv_drop(o, w); return VU_OK; }
        return mv_set(q, o, f->u.s, f->n, b) ? VU_OK : MQ_BIG();
    }
    case E_ZIP: {
        const MV *in = mv_at(e, "inputs"), *lg = mv_at(e, "useLongestLength"); uint32_t most = 0, least = UINT32_MAX;
        if (!in || in->t != M_ARR || !in->n) return MQ_NO(VU_E_ARG, "$zip needs inputs");
        if ((rc = me_field(q, e, "defaults", &c, 0)) || (rc = me_eval(q, in, &a))) return rc;
        for (uint32_t k = 0; k < a.n; k++) { if (mv_nil(&a.u.v[k])) { *o = mv(M_NULL); return VU_OK; } if ((rc = me_wants(q, e, &a.u.v[k], M_ARR))) return rc; if (a.u.v[k].n > most) most = a.u.v[k].n; if (a.u.v[k].n < least) least = a.u.v[k].n; }
        *o = mv(M_ARR); if (!lg || !mv_true(lg)) most = least;
        for (uint32_t z = 0; z < most; z++) { MV row = mv(M_ARR); for (uint32_t k = 0; k < a.n; k++) if (!mv_push(q, &row, z < a.u.v[k].n ? a.u.v[k].u.v[z] : c.t == M_ARR && k < c.n ? c.u.v[k] : mv(M_NULL))) return MQ_BIG(); if (!mv_push(q, o, row)) return MQ_BIG(); }
        return VU_OK;
    }
    }
    return MQ_NO(VU_E_UNSUPPORTED, "%.*s is not supported", (int)e->kn, e->k);
}
static int me_do(MQ *q, int op, const MV *e, MV *a, uint32_t n, MV *o) {      /* a: the values of the arguments */
    int rc = VU_OK, ms, c; struct tm t; int64_t i, j; MV w;
    *o = mv(M_NULL);
    switch (op) {
    case E_ADD: case E_MUL: {
        MV s = mv_i(op == E_MUL); int date = 0;
        for (uint32_t k = 0; k < n; k++) { if (mv_nil(&a[k])) return VU_OK; if (a[k].t == M_DATE && op == E_ADD && !date) { date = 1; a[k].t = M_LONG; } else if (!mv_num(&a[k])) return MQ_NO(VU_E_DATA, "%.*s only supports numeric or date types, not %s", (int)e->kn, e->k, mv_type(&a[k])); if ((rc = me_math(q, op == E_ADD ? '+' : '*', &s, &a[k], &w))) return rc; s = w; }
        if (date) { if (s.t == M_DOUBLE) s = mv_l((int64_t)llround(s.u.f)); s.t = M_DATE; }
        *o = s; return VU_OK;
    }
    case E_SUB: case E_DIV: case E_MOD:
        if (mv_nil(&a[0]) || mv_nil(&a[1])) return VU_OK;
        if (op == E_SUB && a[0].t == M_DATE) { if (a[1].t == M_DATE) { *o = mv_l(a[0].u.i - a[1].u.i); return VU_OK; } if (mv_num(&a[1])) { *o = mv(M_DATE); o->u.i = a[0].u.i - (int64_t)mv_d(&a[1]); return VU_OK; } }
        if (!mv_num(&a[0]) || !mv_num(&a[1])) return MQ_NO(VU_E_DATA, "%.*s only supports numeric types, not %s and %s", (int)e->kn, e->k, mv_type(&a[0]), mv_type(&a[1]));
        if ((rc = me_math(q, op == E_SUB ? '-' : op == E_DIV ? '/' : '%', &a[0], &a[1], o))) return rc;
        if (op == E_DIV && o->t != M_DEC) *o = mv_f(mv_d(o));
        return VU_OK;
    case E_ABS: case E_CEIL: case E_FLOOR: case E_ROUND: case E_TRUNC: case E_SQRT: case E_POW: case E_EXP: case E_LN: case E_LOG10: case E_LOG: {
        for (uint32_t k = 0; k < n; k++) { if (mv_nil(&a[k])) return VU_OK; if (!mv_num(&a[k])) return MQ_NO(VU_E_DATA, "%.*s only supports numeric types, not %s", (int)e->kn, e->k, mv_type(&a[k])); if (a[k].t == M_DEC) return MQ_NO(VU_E_UNSUPPORTED, "%.*s of a Decimal128 is not supported", (int)e->kn, e->k); }
        double f = mv_d(&a[0]), g = n > 1 ? mv_d(&a[1]) : 0; int whole = a[0].t != M_DOUBLE;
        if (op == E_ABS && whole) { if (a[0].u.i == INT64_MIN) return MQ_NO(VU_E_DATA, "can't take $abs of long long min"); *o = a[0]; o->u.i = llabs(a[0].u.i); if (o->t == M_INT && o->u.i > INT32_MAX) o->t = M_LONG; return VU_OK; }
        if ((op == E_CEIL || op == E_FLOOR || ((op == E_ROUND || op == E_TRUNC) && g >= 0)) && whole) { *o = a[0]; return VU_OK; }
        if (op == E_POW) { if (f == 0 && g < 0) return MQ_NO(VU_E_DATA, "$pow cannot take a base of 0 and a negative exponent"); double p = pow(f, g); MV r = mv_f(p); if (whole && a[1].t != M_DOUBLE && g >= 0 && fabs(p) < 9e15) { int64_t z = (int64_t)p; r = a[0].t == M_LONG || a[1].t == M_LONG ? mv_l(z) : mv_i(z); } *o = r; return VU_OK; }
        if ((op == E_LN || op == E_LOG10 || op == E_LOG) && f <= 0) return MQ_NO(VU_E_DATA, "%.*s's argument must be a positive number", (int)e->kn, e->k);
        if (op == E_SQRT && f < 0) return MQ_NO(VU_E_DATA, "$sqrt's argument must be greater than or equal to 0");
        if (op == E_ROUND || op == E_TRUNC) { double p = pow(10, g), z = f * p, r = op == E_TRUNC ? trunc(z) : nearbyint(z); char s[64]; if (g > 0 && op == E_ROUND) { snprintf(s, sizeof s, "%.*f", (int)g, f); r = strtod(s, NULL); } else r /= p; if (whole) { *o = mv_i((int64_t)r); if (a[0].t == M_LONG) o->t = M_LONG; } else *o = mv_f(r); return VU_OK; }
        *o = mv_f(op == E_ABS ? fabs(f) : op == E_CEIL ? ceil(f) : op == E_FLOOR ? floor(f) : op == E_SQRT ? sqrt(f) : op == E_EXP ? exp(f) : op == E_LN ? log(f) : op == E_LOG10 ? log10(f) : log(f) / log(g));
        return VU_OK;
    }
    case E_EQ: case E_NE: case E_GT: case E_GTE: case E_LT: case E_LTE: case E_CMP:
        c = a[0].t == M_GONE && a[1].t == M_GONE ? 0 : a[0].t == M_GONE ? -1 : a[1].t == M_GONE ? 1 : mv_cmp(&a[0], &a[1]);
        *o = op == E_CMP ? mv_i(c < 0 ? -1 : c > 0) : mv_b(op == E_EQ ? !c : op == E_NE ? c != 0 : op == E_GT ? c > 0 : op == E_GTE ? c >= 0 : op == E_LT ? c < 0 : c <= 0); return VU_OK;
    case E_NOT: *o = mv_b(!mv_true(&a[0])); return VU_OK;
    case E_CONCAT: { WJBuf b = {0}; for (uint32_t k = 0; k < n; k++) { if (mv_nil(&a[k])) { free(b.p); return VU_OK; } if (a[k].t != M_STR) { free(b.p); return MQ_NO(VU_E_DATA, "$concat only supports strings, not %s", mv_type(&a[k])); } wjb_put(&b, a[k].u.s, a[k].n); } *o = mv_s(mv_dup(q, b.p, b.n), b.n); free(b.p); return o->u.s ? VU_OK : MQ_BIG(); }
    case E_LOWER: case E_UPPER: { if (mv_nil(&a[0])) { *o = mv_z(""); return VU_OK; } if ((rc = me_text(q, &a[0], &w))) return rc; char *z = (char *)(uintptr_t)mv_dup(q, w.u.s, w.n); if (!z) return MQ_BIG(); for (uint32_t k = 0; k < w.n; k++) if ((uint8_t)z[k] < 128) z[k] = (char)(op == E_LOWER ? tolower(z[k]) : toupper(z[k])); *o = mv_s(z, w.n); return VU_OK; }
    case E_SUBCP: case E_SUBB: {
        if (mv_nil(&a[0])) { *o = mv_z(""); return VU_OK; }
        if ((rc = me_text(q, &a[0], &w))) return rc;
        if (!mv_whole(&a[1], &i) || !mv_whole(&a[2], &j)) return MQ_NO(VU_E_DATA, "%.*s: start and length have to be whole numbers", (int)e->kn, e->k);
        if (i < 0) { if (op == E_SUBCP) return MQ_NO(VU_E_DATA, "$substrCP: the start cannot be negative"); *o = mv_z(""); return VU_OK; }
        uint32_t x = op == E_SUBCP ? me_cpat(w.u.s, w.n, (uint64_t)i) : i > w.n ? w.n : (uint32_t)i, y = j < 0 ? w.n : op == E_SUBCP ? x + me_cpat(w.u.s + x, w.n - x, (uint64_t)j) : j > w.n - x ? w.n : x + (uint32_t)j;
        if (op == E_SUBB && ((x < w.n && ((uint8_t)w.u.s[x] & 0xc0) == 0x80) || (y < w.n && ((uint8_t)w.u.s[y] & 0xc0) == 0x80))) return MQ_NO(VU_E_DATA, "$substrBytes: this cuts a character");
        *o = mv_s(w.u.s + x, y - x); return VU_OK;
    }
    case E_LENCP: case E_LENB: if ((rc = me_wants(q, e, &a[0], M_STR))) return rc; *o = mv_i(op == E_LENB ? a[0].n : me_cps(a[0].u.s, a[0].n)); return VU_OK;
    case E_SPLIT: {
        if (mv_nil(&a[0]) || mv_nil(&a[1])) return VU_OK;
        if ((rc = me_wants(q, e, &a[0], M_STR)) || (rc = me_wants(q, e, &a[1], M_STR))) return rc;
        if (!a[1].n) return MQ_NO(VU_E_DATA, "$split requires a non-empty separator");
        *o = mv(M_ARR); uint32_t at = 0; const char *h;
        while ((h = me_mem(a[0].u.s + at, a[0].n - at, a[1].u.s, a[1].n))) { uint32_t p = (uint32_t)(h - a[0].u.s); if (!mv_push(q, o, mv_s(a[0].u.s + at, p - at))) return MQ_BIG(); at = p + a[1].n; }
        return mv_push(q, o, mv_s(a[0].u.s + at, a[0].n - at)) ? VU_OK : MQ_BIG();
    }
    case E_IDXCP: case E_IDXB: {
        if (mv_nil(&a[0])) return VU_OK;
        if ((rc = me_wants(q, e, &a[0], M_STR)) || (rc = me_wants(q, e, &a[1], M_STR))) return rc;
        i = 0; j = INT64_MAX; if ((n > 2 && !mv_whole(&a[2], &i)) || (n > 3 && !mv_whole(&a[3], &j)) || i < 0 || j < 0) return MQ_NO(VU_E_DATA, "%.*s: the limits have to be whole numbers", (int)e->kn, e->k);
        uint32_t x = op == E_IDXCP ? me_cpat(a[0].u.s, a[0].n, (uint64_t)i) : i > a[0].n ? a[0].n : (uint32_t)i, y = j >= a[0].n ? a[0].n : op == E_IDXCP ? me_cpat(a[0].u.s, a[0].n, (uint64_t)j) : (uint32_t)j;
        const char *h = y >= x ? me_mem(a[0].u.s + x, y - x, a[1].u.s, a[1].n) : NULL;
        *o = mv_i(!h ? -1 : op == E_IDXB ? h - a[0].u.s : (int64_t)me_cps(a[0].u.s, (uint32_t)(h - a[0].u.s))); return VU_OK;
    }
    case E_CASECMP: { MV x, y; if (mv_nil(&a[0])) x = mv_z(""); else if ((rc = me_text(q, &a[0], &x))) return rc; if (mv_nil(&a[1])) y = mv_z(""); else if ((rc = me_text(q, &a[1], &y))) return rc; c = 0; for (uint32_t k = 0; k < x.n && k < y.n && !c; k++) c = toupper((uint8_t)x.u.s[k]) - toupper((uint8_t)y.u.s[k]); if (!c) c = (x.n > y.n) - (x.n < y.n); *o = mv_i(c < 0 ? -1 : c > 0); return VU_OK; }
    case E_SIZE: if ((rc = me_wants(q, e, &a[0], M_ARR))) return rc; *o = mv_i(a[0].n); return VU_OK;
    case E_AT: case E_FIRST: case E_LAST:
        if (mv_nil(&a[0]) || (op == E_AT && mv_nil(&a[1]))) return VU_OK;
        if ((rc = me_wants(q, e, &a[0], M_ARR))) return rc;
        i = op == E_LAST ? -1 : 0; if (op == E_AT && !mv_whole(&a[1], &i)) return MQ_NO(VU_E_DATA, "$arrayElemAt needs a whole number");
        if (i < 0) i += a[0].n;
        *o = i < 0 || i >= a[0].n ? mv(M_GONE) : a[0].u.v[i]; return VU_OK;
    case E_SLICE: {
        if (mv_nil(&a[0]) || mv_nil(&a[1])) return VU_OK;
        if ((rc = me_wants(q, e, &a[0], M_ARR))) return rc;
        int64_t len = a[0].n; if (!mv_whole(&a[1], &i) || (n > 2 && (!mv_whole(&a[2], &j) || j <= 0))) return MQ_NO(VU_E_DATA, "$slice needs whole numbers, the last one above 0");
        if (n == 2) { j = i < 0 ? -i : i; i = i < 0 ? i : 0; }
        if (i < 0) { i += len; if (i < 0) i = 0; }
        if (i > len) i = len;
        if (j > len - i) j = len - i;
        *o = mv(M_ARR); o->n = (uint32_t)j; o->u.v = a[0].u.v + i; return VU_OK;
    }
    case E_CATARR: { MV r = mv(M_ARR); for (uint32_t k = 0; k < n; k++) { if (mv_nil(&a[k])) return VU_OK; if ((rc = me_wants(q, e, &a[k], M_ARR))) return rc; for (uint32_t z = 0; z < a[k].n; z++) if (!mv_push(q, &r, a[k].u.v[z])) return MQ_BIG(); } *o = r; return VU_OK; }
    case E_IN: if ((rc = me_wants(q, e, &a[1], M_ARR))) return rc; *o = mv_b(me_has(&a[1], &a[0])); return VU_OK;
    case E_IDXARR: { if (mv_nil(&a[0])) return VU_OK; if ((rc = me_wants(q, e, &a[0], M_ARR))) return rc; i = 0; j = a[0].n; if ((n > 2 && !mv_whole(&a[2], &i)) || (n > 3 && !mv_whole(&a[3], &j))) return MQ_NO(VU_E_DATA, "$indexOfArray: the limits have to be whole numbers"); *o = mv_i(-1); for (; i >= 0 && i < j && i < a[0].n; i++) if (!mv_cmp(&a[0].u.v[i], &a[1])) { *o = mv_i(i); break; } return VU_OK; }
    case E_ISARR: *o = mv_b(a[0].t == M_ARR); return VU_OK;
    case E_RANGE: { int64_t s = 1; if (!mv_whole(&a[0], &i) || !mv_whole(&a[1], &j) || (n > 2 && !mv_whole(&a[2], &s)) || !s) return MQ_NO(VU_E_DATA, "$range needs whole numbers and a step that is not 0"); *o = mv(M_ARR); for (; s > 0 ? i < j : i > j; i += s) if (o->n > 10000000 || !mv_push(q, o, mv_i(i))) return MQ_BIG(); return VU_OK; }
    case E_REV: if (mv_nil(&a[0])) return VU_OK; if ((rc = me_wants(q, e, &a[0], M_ARR))) return rc; *o = mv(M_ARR); for (uint32_t k = a[0].n; k-- > 0;) if (!mv_push(q, o, a[0].u.v[k])) return MQ_BIG(); return VU_OK;
    case E_A2O:
        if (mv_nil(&a[0])) return VU_OK;
        if ((rc = me_wants(q, e, &a[0], M_ARR))) return rc;
        *o = mv(M_OBJ);
        for (uint32_t k = 0; k < a[0].n; k++) { const MV *p = &a[0].u.v[k], *x = p->t == M_ARR && p->n == 2 ? &p->u.v[0] : mv_at(p, "k"), *y = p->t == M_ARR && p->n == 2 ? &p->u.v[1] : mv_at(p, "v"); if (!x || !y || x->t != M_STR) return MQ_NO(VU_E_DATA, "$arrayToObject needs pairs, or objects with k and v"); if (!mv_set(q, o, x->u.s, x->n, *y)) return MQ_BIG(); }
        return VU_OK;
    case E_O2A: if (mv_nil(&a[0])) return VU_OK; if ((rc = me_wants(q, e, &a[0], M_OBJ))) return rc; *o = mv(M_ARR); for (uint32_t k = 0; k < a[0].n; k++) { const MV *p = &a[0].u.v[k]; MV x = mv(M_OBJ); if (!mv_setz(q, &x, "k", mv_s(p->k, p->kn)) || !mv_setz(q, &x, "v", *p) || !mv_push(q, o, x)) return MQ_BIG(); } return VU_OK;
    case E_UNION: case E_INTER: case E_DIFF: case E_SUBSET: case E_SETEQ: {
        for (uint32_t k = 0; k < n; k++) { if (mv_nil(&a[k]) && op != E_SUBSET && op != E_SETEQ) return VU_OK; if ((rc = me_wants(q, e, &a[k], M_ARR))) return rc; }
        MV s = mv(M_ARR);
        if (op == E_SUBSET || op == E_SETEQ) { int yes = 1; for (uint32_t k = 1; k < n && yes; k++) { for (uint32_t z = 0; z < a[0].n && yes; z++) yes = me_has(&a[k], &a[0].u.v[z]); for (uint32_t z = 0; op == E_SETEQ && z < a[k].n && yes; z++) yes = me_has(&a[0], &a[k].u.v[z]); } *o = mv_b(yes); return VU_OK; }
        for (uint32_t k = 0; k < (op == E_UNION ? n : n ? 1 : 0); k++) for (uint32_t z = 0; z < a[k].n; z++) { const MV *x = &a[k].u.v[z]; int in = !me_has(&s, x); for (uint32_t y = 1; op != E_UNION && y < n && in; y++) in = me_has(&a[y], x) == (op == E_INTER); if (in && !mv_push(q, &s, *x)) return MQ_BIG(); }
        if (op != E_DIFF) me_sort(s.u.v, s.n, NULL, 1);
        *o = s; return VU_OK;
    }
    case E_ALL: case E_ANY: { if ((rc = me_wants(q, e, &a[0], M_ARR))) return rc; int all = 1, any = 0; for (uint32_t k = 0; k < a[0].n; k++) { int y = mv_true(&a[0].u.v[k]); all &= y; any |= y; } *o = mv_b(op == E_ALL ? all : any); return VU_OK; }
    case E_SUM: case E_AVG: case E_MIN: case E_MAX: {
        const MV *v = a; uint32_t m = n; MV s = mv(M_NULL); int64_t cnt = 0; MSum t2; memset(&t2, 0, sizeof t2);
        if (n == 1 && a[0].t == M_ARR) { v = a[0].u.v; m = a[0].n; }
        for (uint32_t k = 0; k < m; k++) {
            if (op == E_SUM || op == E_AVG) { if ((rc = ms_add(q, &t2, &v[k]))) return rc; continue; }
            if (mv_nil(&v[k])) continue;
            c = cnt ? mv_cmp(&v[k], &s) : 0; if (!cnt++ || (op == E_MIN ? c < 0 : c > 0)) s = v[k];
        }
        if (op == E_SUM || op == E_AVG) return ms_end(q, &t2, op == E_AVG, o);
        *o = s; return VU_OK;
    }
    case E_MERGE: *o = mv(M_OBJ); { const MV *v = a; uint32_t m = n; if (n == 1 && a[0].t == M_ARR) { v = a[0].u.v; m = a[0].n; } for (uint32_t k = 0; k < m; k++) { if (mv_nil(&v[k])) continue; if ((rc = me_wants(q, e, &v[k], M_OBJ))) return rc; for (uint32_t z = 0; z < v[k].n; z++) if (!mv_set(q, o, v[k].u.v[z].k, v[k].u.v[z].kn, v[k].u.v[z])) return MQ_BIG(); } } return VU_OK;
    case E_TYPE: *o = mv_z(mv_type(&a[0])); return VU_OK;
    case E_ISNUM: *o = mv_b(mv_num(&a[0])); return VU_OK;
    case E_STR: return me_conv(q, M_STR, &a[0], o); case E_INT: return me_conv(q, M_INT, &a[0], o); case E_LONG: return me_conv(q, M_LONG, &a[0], o); case E_DBL: return me_conv(q, M_DOUBLE, &a[0], o);
    case E_BOOLE: return me_conv(q, M_BOOL, &a[0], o); case E_DATE: return me_conv(q, M_DATE, &a[0], o); case E_OIDE: return me_conv(q, M_OID, &a[0], o); case E_DECE: return me_conv(q, M_DEC, &a[0], o);
    default: {                                                        /* a part of a date */
        int y, wk; w = a[0];
        if (w.t == M_OBJ && mv_at(&w, "date")) { const MV *z = mv_at(&w, "timezone"); int64_t off = 0; if (z && (rc = mx_zone(q, z, &off))) return rc; w = *mv_at(&w, "date"); if (off && !mv_nil(&w)) { if ((rc = me_conv(q, M_DATE, &w, &w))) return rc; w.u.i += off; } }
        if (mv_nil(&w)) return VU_OK;
        if ((rc = me_date(q, &w, &t, &ms))) return rc;
        me_week(&t, &y, &wk);
        *o = mv_i(op == E_YEAR ? t.tm_year : op == E_MONTH ? t.tm_mon : op == E_DAY ? t.tm_mday : op == E_HOUR ? t.tm_hour : op == E_MIN2 ? t.tm_min : op == E_SEC ? t.tm_sec : op == E_MS ? ms : op == E_DOW ? t.tm_wday + 1 : op == E_DOY ? t.tm_yday : op == E_ISOW ? wk : op == E_ISOY ? y : op == E_ISOD ? (t.tm_wday ? t.tm_wday : 7) : (t.tm_yday - 1 + 7 - t.tm_wday) / 7);
        if (op == E_ISOY) o->t = M_LONG;
        return VU_OK;
    }
    }
}
static int me_eval(MQ *q, const MV *e, MV *o) {
    int rc = VU_OK; const char *k = o->k; uint32_t kn = o->kn; (void)k; (void)kn;
    memset(o, 0, sizeof *o);
    if (++q->deep > 200) { q->deep--; return MQ_NO(VU_E_LIMIT, "the expression is nested too deep"); }
    if (e->t == M_STR && e->n && *e->u.s == '$') rc = e->n > 1 && e->u.s[1] == '$' ? me_var(q, e->u.s + 2, e->n - 2, o) : e->n == 1 ? MQ_NO(VU_E_ARG, "'$' by itself is not a valid field path") : me_rooted(q, e->u.s + 1, o);
    else if (e->t == M_ARR) { *o = mv(M_ARR); for (uint32_t z = 0; z < e->n && !rc; z++) { MV v; if (!(rc = me_eval(q, &e->u.v[z], &v)) && !mv_push(q, o, v.t == M_GONE ? mv(M_NULL) : v)) rc = MQ_BIG(); } }
    else if (e->t == M_OBJ && e->n && *e->u.v[0].k == '$') {
        const MV *a = &e->u.v[0]; int hit = 0;
        if (e->n != 1) rc = MQ_NO(VU_E_ARG, "an object representing an expression must have exactly one field");
        for (size_t z = 0; z < sizeof me_op / sizeof *me_op && !hit && !rc; z++) if (mv_is(a, me_op[z].n)) {
            int op = me_op[z].op; hit = 1;
            if (me_op[z].lo < 0) { if (a->t != M_OBJ && op != E_LIT && op != E_COND && op != E_GETF) rc = MQ_NO(VU_E_ARG, "%s needs an object", me_op[z].n); else rc = me_own(q, op, a, o); break; }
            uint32_t n = a->t == M_ARR ? a->n : 1; const MV *arg = a->t == M_ARR ? a->u.v : a; MV *v = mv_list(q, n);
            if ((int)n < me_op[z].lo || (int)n > me_op[z].hi) { rc = MQ_NO(VU_E_ARG, "Expression %s takes %d arguments. %u were passed in.", me_op[z].n, me_op[z].hi, n); break; }
            if (!v) { rc = MQ_BIG(); break; }
            if (op == E_AND || op == E_OR || op == E_IFNULL) {        /* these stop early */
                if (op != E_IFNULL) *o = mv_b(op == E_AND);
                for (uint32_t y = 0; y < n && !rc; y++) { if ((rc = me_eval(q, &arg[y], &v[y]))) break; if (op == E_IFNULL) { *o = v[y]; if (!mv_nil(&v[y])) break; } else if (mv_true(&v[y]) == (op == E_OR)) { *o = mv_b(op == E_OR); break; } }
                break;
            }
            for (uint32_t y = 0; y < n && !rc; y++) rc = me_eval(q, &arg[y], &v[y]);
            if (!rc) rc = me_do(q, op, a, v, n, o);
        }
        if (!rc && !hit) rc = mx_eval(q, a, o, &hit);
        if (!rc && !hit) rc = MQ_NO(mv_is(a, "$function") || mv_is(a, "$accumulator") ? VU_E_UNSUPPORTED : VU_E_ARG, "Unrecognized expression '%.*s'", (int)a->kn, a->k);
    } else if (e->t == M_OBJ) { *o = mv(M_OBJ); for (uint32_t z = 0; z < e->n && !rc; z++) { MV v; if (!(rc = me_eval(q, &e->u.v[z], &v)) && v.t != M_GONE && !mv_set(q, o, e->u.v[z].k, e->u.v[z].kn, v)) rc = MQ_BIG(); } }
    else *o = *e;
    q->deep--;
    if (!rc) { o->k = NULL; o->kn = 0; }
    return rc;
}
static int me_root(MQ *q, const MV *doc, const MV *e, MV *o) { MVar v = {"ROOT", 4, *doc, q->vars}; q->vars = &v; int rc = me_eval(q, e, o); q->vars = v.up; return rc; }

/* ================================================================ 5. projections */

/* {"a.b": 1, c: {d: 0}} -> {a: {b: 1}, c: {d: 0}} */
static int mp_tree(MQ *q, const MV *spec, MV *o, int deep) {
    int rc;
    for (uint32_t k = 0; k < spec->n; k++) {
        const MV *s = &spec->u.v[k]; MV *at = o; const char *p = s->k, *e = s->k + s->kn;
        if (!s->kn || deep > 100) return MQ_NO(VU_E_ARG, "a field needs a name");
        for (;;) {
            const char *d = (const char *)memchr(p, '.', (size_t)(e - p)); uint32_t n = (uint32_t)((d ? d : e) - p);
            if (!n) return MQ_NO(VU_E_ARG, "'%.*s' is no path", (int)s->kn, s->k);
            MV *w = mv_get(at, p, n);
            int nest = !d && s->t == M_OBJ && s->n && *s->u.v[0].k != '$';
            if (w && (!d && !nest)) return MQ_NO(VU_E_ARG, "Invalid $project :: Path collision at %.*s", (int)s->kn, s->k);
            if (w && w->t != M_OBJ) return MQ_NO(VU_E_ARG, "Invalid $project :: Path collision at %.*s", (int)s->kn, s->k);
            if (w && w->n && *w->u.v[0].k == '$') return MQ_NO(VU_E_ARG, "Invalid $project :: Path collision at %.*s", (int)s->kn, s->k);
            if (!w && !(w = mv_set(q, at, p, n, d || nest ? mv(M_OBJ) : *s))) return MQ_BIG();
            if (!d) { if (nest && (rc = mp_tree(q, s, w, deep + 1))) return rc; break; }
            at = w; p = d + 1;
        }
    }
    return VU_OK;
}
static int mp_leaf(const MV *t) { return t->t == M_BOOL || mv_num(t); }      /* takes the field or leaves it out; anything else is worked out */
static int mp_calc(const MV *t) { return !mp_leaf(t) && !(t->t == M_OBJ && (!t->n || *t->u.v[0].k != '$')); }
static int mp_any(const MV *t) { for (uint32_t k = 0; k < t->n; k++) if (mp_calc(&t->u.v[k]) || (!mp_leaf(&t->u.v[k]) && mp_any(&t->u.v[k]))) return 1; return 0; }
static int mp_mode(const MV *t, int top) {                           /* 1 takes, 0 leaves out, -1: only _id was named, -2: both */
    int m = -1;
    for (uint32_t k = 0; k < t->n; k++) { const MV *w = &t->u.v[k]; if (top && mv_is(w, "_id") && mp_leaf(w)) continue; int x = mp_leaf(w) ? mv_true(w) : mp_calc(w) ? (w->t == M_OBJ && mv_is(&w->u.v[0], "$slice") && top == 2 ? -1 : 1) : mp_mode(w, 0); if (x == -2 || (m >= 0 && x >= 0 && x != m)) return -2; if (x >= 0) m = x; }
    return m;
}
static int mp_apply(MQ *q, const MV *v, const MV *t, int take, int top, const MV *root, MV *o);
static int mp_sub(MQ *q, const MV *v, const MV *t, int take, const MV *root, MV *o) {      /* into a value: objects in lists too. GONE: nothing is left of it */
    if (v->t == M_OBJ) return mp_apply(q, v, t, take, 0, root, o);
    if (v->t == M_ARR) { *o = mv(M_ARR); for (uint32_t k = 0; k < v->n; k++) { MV w; int rc = mp_sub(q, &v->u.v[k], t, take, root, &w); if (rc) return rc; if (w.t != M_GONE && !mv_push(q, o, w)) return MQ_BIG(); } return VU_OK; }
    *o = take ? mv(M_GONE) : *v;
    return VU_OK;
}
static int mp_apply(MQ *q, const MV *v, const MV *t, int take, int top, const MV *root, MV *o) {      /* take: 1 only what is named, 0 all but that, 2 adding fields */
    int rc; MV w;
    *o = mv(M_OBJ);
    for (uint32_t k = 0; k < v->n; k++) {
        const MV *f = &v->u.v[k], *s = mv_get(t, f->k, f->kn);
        if (top && take == 1 && !s && mv_is(f, "_id")) { if (!mv_set(q, o, f->k, f->kn, *f)) return MQ_BIG(); continue; }
        if (!s) { if (take != 1 && !mv_set(q, o, f->k, f->kn, *f)) return MQ_BIG(); continue; }
        if (mp_leaf(s) && take != 2) { if (mv_true(s) && !mv_set(q, o, f->k, f->kn, *f)) return MQ_BIG(); continue; }
        if (mp_calc(s) || (take == 2 && mp_leaf(s))) { if (take == 1) continue; if ((rc = me_root(q, root, s, &w))) return rc; if (w.t != M_GONE && !mv_set(q, o, f->k, f->kn, w)) return MQ_BIG(); continue; }
        if (take == 2 && f->t != M_OBJ && f->t != M_ARR) { MV none = mv(M_OBJ); rc = mp_apply(q, &none, s, take, 0, root, &w); }
        else if (take == 2 && f->t == M_ARR) { w = mv(M_ARR); rc = VU_OK; for (uint32_t z = 0; z < f->n && !rc; z++) { MV x, none = mv(M_OBJ); rc = mp_apply(q, f->u.v[z].t == M_OBJ ? &f->u.v[z] : &none, s, take, 0, root, &x); if (!rc && !mv_push(q, &w, x)) rc = MQ_BIG(); } }
        else rc = mp_sub(q, f, s, take, root, &w);
        if (rc) return rc;
        if (w.t != M_GONE && !mv_set(q, o, f->k, f->kn, w)) return MQ_BIG();
    }
    for (uint32_t k = 0; k < t->n && take; k++) {                    /* what is worked out, in the order it was asked for */
        const MV *s = &t->u.v[k]; int had = mv_get(v, s->k, s->kn) != NULL;
        if (mp_calc(s) || (take == 2 && mp_leaf(s))) { if (take == 2 && had) continue; if ((rc = me_root(q, root, s, &w))) return rc; if (w.t != M_GONE && !mv_set(q, o, s->k, s->kn, w)) return MQ_BIG(); }
        else if (!mp_leaf(s) && !had) { MV none = mv(M_OBJ); if ((rc = mp_apply(q, &none, s, take, 0, root, &w))) return rc; if ((w.n || take == 2 || mp_any(s)) && !mv_set(q, o, s->k, s->kn, w)) return MQ_BIG(); }
    }
    return VU_OK;
}
/* the projection of find, which knows $slice, $elemMatch and the place that the filter has found */
static int mp_find(MQ *q, const MV *doc, const MV *spec, const MV *filter, MV *o) {
    MV t = mv(M_OBJ), plain = mv(M_OBJ), extra = mv(M_OBJ), w; int rc, m;
    for (uint32_t k = 0; k < spec->n; k++) {
        const MV *s = &spec->u.v[k]; int own = s->t == M_OBJ && s->n == 1 && (mv_is(&s->u.v[0], "$slice") || mv_is(&s->u.v[0], "$elemMatch")), pos = s->kn > 2 && !memcmp(s->k + s->kn - 2, ".$", 2);
        if (own && mv_is(&s->u.v[0], "$slice") && s->u.v[0].t == M_ARR && s->u.v[0].n && s->u.v[0].u.v[0].t == M_STR) own = 0;
        if (!mv_set(q, own || pos ? &extra : &plain, s->k, pos ? s->kn - 2 : s->kn, own ? s->u.v[0] : *s)) return MQ_BIG();
        if (pos) extra.u.v[extra.n - 1].t = M_GONE;
        if (own) extra.u.v[extra.n - 1].o = mv_is(&s->u.v[0], "$slice") ? "s" : "e";
    }
    if ((rc = mp_tree(q, &plain, &t, 0))) return rc;
    if ((m = mp_mode(&t, 1)) == -2) return MQ_NO(VU_E_ARG, "Cannot do exclusion and inclusion in one projection");
    int need = 0; for (uint32_t k = 0; k < extra.n; k++) need |= !extra.u.v[k].o || *extra.u.v[k].o == 'e';
    if (m < 0) { const MV *id = mv_at(&t, "_id"); m = need || (id && mv_true(id)); }
    if (m) for (uint32_t k = 0; k < extra.n; k++) if (!mv_get(&t, extra.u.v[k].k, extra.u.v[k].kn) && !memchr(extra.u.v[k].k, '.', extra.u.v[k].kn) && !mv_set(q, &t, extra.u.v[k].k, extra.u.v[k].kn, mv_i(1))) return MQ_BIG();
    if ((rc = mp_apply(q, doc, &t, m, 1, doc, o))) return rc;
    for (uint32_t k = 0; k < extra.n; k++) {
        const MV *x = &extra.u.v[k]; MV *f = mv_get(o, x->k, x->kn); char *path = (char *)(uintptr_t)mv_dup(q, x->k, x->kn);
        if (memchr(x->k, '.', x->kn)) return MQ_NO(VU_E_UNSUPPORTED, "'%s': $slice, $elemMatch and $ work on a field at the top only", path);
        if (!f || f->t != M_ARR) { if (f && x->o && *x->o == 'e') mv_drop(o, f); continue; }
        if (!x->o) {                                                  /* a.$ */
            q->pos = -1; if (mm_doc(q, doc, filter) < 0) return VU_E_ARG;
            if (q->pos < 0 || q->pos >= f->n) return MQ_NO(VU_E_ARG, "the positional operator did not find the match needed from the query");
            w = mv(M_ARR); if (!mv_push(q, &w, f->u.v[q->pos])) return MQ_BIG();
        } else if (*x->o == 'e') { w = mv(M_ARR); MV one = mv(M_ARR); one.u.v = f->u.v; one.n = f->n; q->pos = -1; int hit = mm_leaf(q, &one, MM_ELEM, x); if (hit < 0) return VU_E_ARG; if (!hit) { mv_drop(o, f); continue; } if (!mv_push(q, &w, f->u.v[q->pos])) return MQ_BIG(); }
        else { MV a[3]; a[0] = *f; uint32_t n = 2; if (x->t == M_ARR && x->n == 2) { a[1] = x->u.v[0]; a[2] = x->u.v[1]; n = 3; } else a[1] = *x; MV e = mv(M_INT); e.k = "$slice"; e.kn = 6; if ((rc = me_do(q, E_SLICE, &e, a, n, &w))) return rc; }
        w.k = f->k; w.kn = f->kn; *f = w;
    }
    return VU_OK;
}

/* ================================================================ 6. updates */

typedef struct { const char *op; const char *path; uint32_t n; const MV *a; MV was; } MUp;      /* was: for $rename, what moves */
typedef struct { MQ *q; const MV *filters; int64_t pos; int fresh; } MU;      /* fresh: the document is being made by an upsert */
static int mu_gone(const char *op) { return !strcmp(op, "$unset") || !strncmp(op, "$pull", 5) || !strcmp(op, "$pop"); }
static int mu_push(MQ *q, MV *v, const MV *a, const char *path) {
    const MV *each = a->t == M_OBJ ? mv_at(a, "$each") : NULL, *slice = each ? mv_at(a, "$slice") : NULL, *sort = each ? mv_at(a, "$sort") : NULL, *pos = each ? mv_at(a, "$position") : NULL;
    int64_t at, cut = 0; int rc; MV w, one = mv(M_ARR);
    if (v->t != M_GONE && v->t != M_ARR) return MQ_NO(VU_E_DATA, "The field '%s' must be an array but is of type %s", path, mv_type(v));
    if (each && each->t != M_ARR) return MQ_NO(VU_E_ARG, "The argument to $each in $push must be an array");
    for (uint32_t k = 0; each && k < a->n; k++) if (!mv_is(&a->u.v[k], "$each") && !mv_is(&a->u.v[k], "$slice") && !mv_is(&a->u.v[k], "$sort") && !mv_is(&a->u.v[k], "$position")) return MQ_NO(VU_E_ARG, "Unrecognized clause in $push: %.*s", (int)a->u.v[k].kn, a->u.v[k].k);
    if (!each) { if (!mv_push(q, &one, *a)) return MQ_BIG(); each = &one; }
    uint32_t have = v->t == M_ARR ? v->n : 0;
    at = have;
    if (pos) { if (!mv_whole(pos, &at)) return MQ_NO(VU_E_ARG, "$position has to be a whole number"); if (at < 0) at += have; if (at < 0) at = 0; if (at > have) at = have; }
    w = mv(M_ARR); if (!(w.u.v = mv_list(q, (uint64_t)have + each->n))) return MQ_BIG();
    if (have) memcpy(w.u.v, v->u.v, (size_t)at * sizeof(MV));
    for (uint32_t k = 0; k < each->n; k++) { if ((rc = mv_copy(q, &each->u.v[k], &w.u.v[at + k]))) return rc; w.u.v[at + k].k = NULL; w.u.v[at + k].kn = 0; }
    if (have > at) memcpy(w.u.v + at + each->n, v->u.v + at, (size_t)(have - at) * sizeof(MV));
    w.n = have + each->n;
    if (sort) { if (sort->t == M_OBJ) me_sort(w.u.v, w.n, sort->u.v, sort->n); else if (mv_num(sort) && fabs(mv_d(sort)) == 1) me_sort(w.u.v, w.n, NULL, mv_d(sort) > 0); else return MQ_NO(VU_E_ARG, "$sort has to be 1, -1 or an object"); }
    if (slice) { if (!mv_whole(slice, &cut)) return MQ_NO(VU_E_ARG, "$slice has to be a whole number"); if (cut >= 0 && w.n > cut) w.n = (uint32_t)cut; else if (cut < 0 && w.n > -cut) { w.u.v += w.n + cut; w.n = (uint32_t)-cut; } }
    w.k = v->k; w.kn = v->kn; *v = w;
    return VU_OK;
}
static int mu_op(MU *u, MV *v, const MUp *p) {                       /* on the place itself; GONE: it is not there, or shall not be there */
    MQ *q = u->q; const char *op = p->op, *k = v->k; uint32_t kn = v->kn; const MV *a = p->a; MV w = *v; int rc = VU_OK, c;
    if (!strcmp(op, "$set") || !strcmp(op, "$setOnInsert")) rc = mv_copy(q, a, &w);
    else if (!strcmp(op, "$rename")) w = p->was;
    else if (!strcmp(op, "$unset")) w = mv(M_GONE);
    else if (!strcmp(op, "$inc") || !strcmp(op, "$mul")) {
        if (!mv_num(a)) return MQ_NO(VU_E_DATA, "Cannot %s with non-numeric argument: {%s: ..}", op[1] == 'i' ? "increment" : "multiply", p->path);
        if (v->t == M_GONE) { w = *a; if (op[1] == 'm') { if (a->t == M_DOUBLE) w.u.f = 0; else if (a->t == M_DEC) { w.u.s = "0"; w.n = 1; } else w.u.i = 0; } }
        else if (!mv_num(v)) return MQ_NO(VU_E_DATA, "Cannot apply %s to a value of non-numeric type. The field '%s' has non-numeric type %s", op, p->path, mv_type(v));
        else { rc = me_math(q, op[1] == 'i' ? '+' : '*', v, a, &w); if (!rc && w.t == M_DOUBLE && v->t <= M_LONG && a->t <= M_LONG) return MQ_NO(VU_E_DATA, "Failed to apply %s operations to current value of '%s': the number is too large", op, p->path); }
    }
    else if (!strcmp(op, "$min") || !strcmp(op, "$max")) { c = v->t == M_GONE ? 0 : mv_cmp(a, v); if (v->t == M_GONE || (op[2] == 'i' ? c < 0 : c > 0)) rc = mv_copy(q, a, &w); }
    else if (!strcmp(op, "$currentDate")) { const MV *t = a->t == M_OBJ ? mv_at(a, "$type") : NULL; if (!(a->t == M_BOOL || (t && t->t == M_STR && (!strcmp(t->u.s, "date") || !strcmp(t->u.s, "timestamp"))))) return MQ_NO(VU_E_ARG, "$currentDate needs true, or {$type: 'date'} or {$type: 'timestamp'}"); w = mv(t && !strcmp(t->u.s, "timestamp") ? M_TS : M_DATE); w.u.i = w.t == M_TS ? (int64_t)((uint64_t)(q->now / 1000) << 32 | 1) : q->now; }
    else if (!strcmp(op, "$bit")) {
        int64_t x = 0, y; if (v->t != M_GONE && v->t != M_INT && v->t != M_LONG) return MQ_NO(VU_E_DATA, "Cannot apply $bit to a value of the type %s", mv_type(v));
        if (a->t != M_OBJ || !a->n) return MQ_NO(VU_E_ARG, "$bit needs and, or, xor");
        int t = v->t == M_GONE ? M_INT : v->t; if (v->t != M_GONE) x = v->u.i;
        for (uint32_t z = 0; z < a->n; z++) { const MV *b = &a->u.v[z]; if (b->t != M_INT && b->t != M_LONG) return MQ_NO(VU_E_ARG, "$bit needs whole numbers"); y = b->u.i; if (b->t == M_LONG) t = M_LONG; if (mv_is(b, "and")) x &= y; else if (mv_is(b, "or")) x |= y; else if (mv_is(b, "xor")) x ^= y; else return MQ_NO(VU_E_ARG, "$bit knows and, or, xor"); }
        w = mv_l(x); w.t = (uint8_t)t;
    }
    else if (!strcmp(op, "$push")) rc = mu_push(q, &w, a, p->path);
    else if (!strcmp(op, "$addToSet")) {
        const MV *each = a->t == M_OBJ ? mv_at(a, "$each") : NULL; MV one = mv(M_ARR);
        if (v->t != M_GONE && v->t != M_ARR) return MQ_NO(VU_E_DATA, "Cannot apply $addToSet to non-array field. Field named '%s' has non-array type %s", p->path, mv_type(v));
        if (each && (each->t != M_ARR || a->n != 1)) return MQ_NO(VU_E_ARG, "$addToSet: $each needs an array and stands alone");
        if (!each) { if (!mv_push(q, &one, *a)) return MQ_BIG(); each = &one; }
        if (v->t == M_GONE) w = mv(M_ARR);
        for (uint32_t z = 0; z < each->n && !rc; z++) if (!me_has(&w, &each->u.v[z])) { MV x; if (!(rc = mv_copy(q, &each->u.v[z], &x)) && !mv_push(q, &w, x)) rc = MQ_BIG(); }
    }
    else if (!strcmp(op, "$pop")) { if (v->t != M_ARR) return MQ_NO(VU_E_DATA, "Path '%s' contains an element of non-array type '%s'", p->path, mv_type(v)); if (!mv_num(a) || fabs(mv_d(a)) != 1) return MQ_NO(VU_E_ARG, "$pop expects 1 or -1"); if (w.n) { if (mv_d(a) < 0) w.u.v++; w.n--; w.sub = 0; } }
    else if (!strcmp(op, "$pull") || !strcmp(op, "$pullAll")) {
        if (v->t != M_ARR) return MQ_NO(VU_E_DATA, "Cannot apply %s to a non-array value", op);
        if (op[5] && a->t != M_ARR) return MQ_NO(VU_E_ARG, "$pullAll requires an array argument");
        w = mv(M_ARR);
        for (uint32_t z = 0; z < v->n; z++) {
            const MV *e = &v->u.v[z]; int hit;
            if (op[5]) hit = me_has(a, e);
            else if (a->t == M_OBJ && a->n && *a->u.v[0].k == '$' && !mv_is(&a->u.v[0], "$and") && !mv_is(&a->u.v[0], "$or") && !mv_is(&a->u.v[0], "$nor")) hit = mm_ops(q, e, "", a);
            else if (a->t == M_OBJ) hit = e->t == M_OBJ ? mm_doc(q, e, a) : 0;
            else if (a->t == M_RE) hit = mm_one(q, e, MM_RE, a);
            else hit = !mv_cmp(e, a);
            if (hit < 0) return VU_E_ARG;
            if (!hit && !mv_push(q, &w, *e)) return MQ_BIG();
        }
    }
    if (!rc) { w.k = k; w.kn = kn; *v = w; }
    return rc;
}
static int mu_go(MU *u, MV *v, const char *p, const MUp *up, int deep) {
    MQ *q = u->q; int rc;
    if (!*p) return mu_op(u, v, up);
    if (deep > 150) return MQ_NO(VU_E_LIMIT, "the path '%s' is too deep", up->path);
    size_t n = strcspn(p, "."); const char *rest = p[n] ? p + n + 1 : p + n; uint64_t i;
    if (!n) return MQ_NO(VU_E_ARG, "The update path '%s' contains an empty field name, which is not allowed.", up->path);
    if (v->t == M_ARR) {
        if (*p == '$' && n == 1) {
            if (u->pos < 0) return MQ_NO(VU_E_ARG, "The positional operator did not find the match needed from the query.");
            if (u->pos >= v->n) return MQ_NO(VU_E_ARG, "The positional operator found a place that is not in '%s'", up->path);
            return mu_go(u, &v->u.v[u->pos], rest, up, deep + 1);
        }
        if (*p == '$' && n > 2 && p[1] == '[' && p[n - 1] == ']') {
            const MV *f = NULL; size_t w = n - 3;
            for (uint32_t k = 0; w && u->filters && u->filters->t == M_ARR && k < u->filters->n && !f; k++) { const MV *x = &u->filters->u.v[k]; if (x->t == M_OBJ && x->n && x->u.v[0].kn >= w && !memcmp(x->u.v[0].k, p + 2, w) && (x->u.v[0].kn == w || x->u.v[0].k[w] == '.')) f = x; }
            if (w && !f) return MQ_NO(VU_E_ARG, "No array filter found for identifier '%.*s' in path '%s'", (int)w, p + 2, up->path);
            for (uint32_t k = 0; k < v->n; k++) {
                if (f) { MV o = mv(M_OBJ), *m = mv_add(q, &o, NULL, 0); if (!m) return MQ_BIG(); *m = v->u.v[k]; m->k = mv_dup(q, p + 2, w); m->kn = (uint32_t)w; int hit = mm_doc(q, &o, f); if (hit < 0) return VU_E_ARG; if (!hit) continue; }
                if ((rc = mu_go(u, &v->u.v[k], rest, up, deep + 1))) return rc;
                if (v->u.v[k].t == M_GONE) v->u.v[k].t = M_NULL;
            }
            return VU_OK;
        }
        if (!mm_index(p, n, &i)) { if (!strcmp(up->op, "$unset")) return VU_OK; return MQ_NO(VU_E_DATA, "Cannot create field '%.*s' in element {%.*s: [ .. ]}", (int)n, p, (int)v->kn, v->k ? v->k : ""); }
        if (i >= v->n) {
            if (mu_gone(up->op)) return VU_OK;
            if (i > 1500000) return MQ_NO(VU_E_LIMIT, "'%s': a list that long is not made by one update", up->path);
            while (v->n <= i) if (!mv_push(q, v, mv(M_NULL))) return MQ_BIG();
            v->u.v[i].t = M_GONE;
        }
        rc = mu_go(u, &v->u.v[i], rest, up, deep + 1);
        if (v->u.v[i].t == M_GONE) v->u.v[i].t = M_NULL;
        return rc;
    }
    if (*p == '$' && (n == 1 || p[1] == '[')) return MQ_NO(VU_E_ARG, n == 1 && u->pos < 0 ? "The positional operator did not find the match needed from the query." : "Cannot apply array updates to non-array element in '%s'", up->path);
    if (v->t == M_GONE) { if (mu_gone(up->op)) return VU_OK; const char *k = v->k; uint32_t kn = v->kn; *v = mv(M_OBJ); v->k = k; v->kn = kn; }
    if (v->t != M_OBJ) { if (!strcmp(up->op, "$unset")) return VU_OK; return MQ_NO(VU_E_DATA, "Cannot create field '%.*s' in element {%.*s: %s}", (int)n, p, (int)v->kn, v->k ? v->k : "", mv_type(v)); }
    MV *m = mv_get(v, p, (uint32_t)n);
    if (!m) { if (mu_gone(up->op)) return VU_OK; const char *k = mv_dup(q, p, n); if (!k || !(m = mv_add(q, v, k, (uint32_t)n))) return MQ_BIG(); }
    rc = mu_go(u, m, rest, up, deep + 1);
    if (m->t == M_GONE) mv_drop(v, m);
    return rc;
}
static int mu_order(const char *a, const char *b) {                  /* by parts, numbers as numbers */
    for (;;) {
        size_t n = strcspn(a, "."), m = strcspn(b, "."); uint64_t x, y; int c;
        if (mm_index(a, n, &x) && mm_index(b, m, &y)) c = (x > y) - (x < y); else c = mv_bytes(a, (uint32_t)n, b, (uint32_t)m);
        if (c) return c;
        if (!a[n] || !b[m]) return (a[n] != 0) - (b[m] != 0);
        a += n + 1; b += m + 1;
    }
}
static int mu_sort(const void *a, const void *b) { return mu_order(((const MUp *)a)->path, ((const MUp *)b)->path); }
static int mg_stages(MQ *q, const MV *pipe, MV *docs, uint64_t *n, uint64_t *cap, MV **out, int one);
/* doc is ours to change. up: operators, a whole new document, or a pipeline */
static int mu_apply(MQ *q, MV *doc, const MV *up, const MV *filters, int64_t pos, int fresh) {
    static const char *const known[] = {"$set", "$unset", "$inc", "$mul", "$min", "$max", "$rename", "$setOnInsert", "$push", "$addToSet", "$pull", "$pullAll", "$pop", "$currentDate", "$bit"};
    MU u = {q, filters, pos, fresh}; int rc = VU_OK; uint32_t n = 0, m = 0; MV id = mv(M_GONE), *w;
    if ((w = mv_at(doc, "_id"))) id = *w;
    if (up->t == M_ARR) {
        uint64_t one = 1, cap = 1; MV *docs = mv_list(q, 1), *out; if (!docs) return MQ_BIG();
        docs[0] = *doc;
        if ((rc = mg_stages(q, up, docs, &one, &cap, &out, 1))) return rc;
        if (one != 1 || (rc = mv_copy(q, &out[0], doc))) return rc ? rc : MQ_NO(VU_E_OTHER, "the pipeline lost the document");
    } else if (!up->n || *up->u.v[0].k != '$') {
        for (uint32_t k = 0; k < up->n; k++) if (up->u.v[k].kn && *up->u.v[k].k == '$') return MQ_NO(VU_E_ARG, "The dollar ($) prefixed field '%.*s' is not allowed in a replacement", (int)up->u.v[k].kn, up->u.v[k].k);
        MV r = mv(M_OBJ), c; if ((rc = mv_copy(q, up, &c))) return rc;
        if (!mv_at(&c, "_id") && id.t != M_GONE && !mv_setz(q, &r, "_id", id)) return MQ_BIG();
        for (uint32_t k = 0; k < c.n; k++) if (!mv_set(q, &r, c.u.v[k].k, c.u.v[k].kn, c.u.v[k])) return MQ_BIG();
        *doc = r;
    } else {
        for (uint32_t k = 0; k < up->n; k++) { int hit = 0; for (size_t z = 0; z < sizeof known / sizeof *known; z++) hit |= mv_is(&up->u.v[k], known[z]); if (!hit) return MQ_NO(VU_E_ARG, "Unknown modifier: %.*s", (int)up->u.v[k].kn, up->u.v[k].k); if (up->u.v[k].t != M_OBJ) return MQ_NO(VU_E_ARG, "Modifiers operate on fields but we found another type for %.*s", (int)up->u.v[k].kn, up->u.v[k].k); m += 2 * up->u.v[k].n; }
        MUp *a = (MUp *)xm_get(q->m, ((uint64_t)m + 1) * sizeof *a); if (!a) return MQ_BIG();
        for (uint32_t k = 0; k < up->n; k++) for (uint32_t z = 0; z < up->u.v[k].n; z++) {
            const char *op = up->u.v[k].k; const MV *x = &up->u.v[k].u.v[z];
            if (!strcmp(op, "$setOnInsert") && !fresh) continue;
            MUp *e = &a[n++]; memset(e, 0, sizeof *e); e->op = op; e->path = x->k; e->n = x->kn; e->a = x;
            if (!strcmp(op, "$rename")) {
                const MV *at = doc; const char *p = x->k;
                if (x->t != M_STR || !x->n) return MQ_NO(VU_E_ARG, "The 'to' field for $rename must be a string: %s", x->k);
                for (;;) { size_t l = strcspn(p, "."); if (at->t != M_OBJ) return MQ_NO(VU_E_DATA, "The source field of $rename cannot be inside a list or a value: '%s'", x->k); at = mv_get(at, p, (uint32_t)l); if (!at || !p[l]) break; p += l + 1; }
                if (!at) { n--; continue; }
                e->op = "$unset"; a[n] = *e; a[n].op = "$rename"; a[n].path = x->u.s; a[n].n = x->n; a[n].was = *at; n++;
            }
        }
        if (n) qsort(a, n, sizeof *a, mu_sort);
        for (uint32_t k = 1; k < n; k++) { size_t l = strlen(a[k - 1].path); if (!strncmp(a[k - 1].path, a[k].path, l) && (!a[k].path[l] || a[k].path[l] == '.')) return MQ_NO(VU_E_ARG, "Updating the path '%s' would create a conflict at '%s'", a[k].path, a[k - 1].path); }
        for (uint32_t k = 0; k < n && !rc; k++) rc = mu_go(&u, doc, a[k].path, &a[k], 0);
        if (rc) return rc;
    }
    w = mv_at(doc, "_id");
    if (id.t != M_GONE && (!w || mv_cmp(w, &id) || w->t != id.t)) return MQ_NO(VU_E_ARG, "Performing an update on the path '_id' would modify the immutable field '_id'");
    if (w && w->t == M_ARR) return MQ_NO(VU_E_ARG, "The '_id' value cannot be of type array");
    return VU_OK;
}
/* what an upsert begins with: the equalities of the filter */
static int mu_seed(MQ *q, const MV *f, MV *doc) {
    int rc = VU_OK; MU u = {q, NULL, -1, 1};
    for (uint32_t k = 0; k < f->n && !rc; k++) {
        const MV *a = &f->u.v[k], *v = a;
        if (mv_is(a, "$and") && a->t == M_ARR) { for (uint32_t z = 0; z < a->n && !rc; z++) rc = mu_seed(q, &a->u.v[z], doc); continue; }
        if (mv_is(a, "$or") && a->t == M_ARR && a->n == 1) { rc = mu_seed(q, &a->u.v[0], doc); continue; }
        if (*a->k == '$' || a->t == M_RE) continue;
        if (a->t == M_OBJ && a->n && *a->u.v[0].k == '$') { if (!(v = mv_at(a, "$eq"))) { const MV *in = mv_at(a, "$in"); if (!(in && in->t == M_ARR && in->n == 1 && in->u.v[0].t != M_RE)) continue; v = &in->u.v[0]; } }
        MUp e = {"$set", a->k, a->kn, v, {0}};
        rc = mu_go(&u, doc, a->k, &e, 0);
    }
    return rc;
}

/* ================================================================ 7. pipelines */

enum { G_SUM, G_AVG, G_MIN, G_MAX, G_FIRST, G_LAST, G_PUSH, G_SET, G_COUNT, G_MERGE, G_SDP, G_SDS, G_FIRSTN, G_LASTN };
static const struct { const char *n; int k; } mg_acc[] = {{"$sum", G_SUM}, {"$avg", G_AVG}, {"$min", G_MIN}, {"$max", G_MAX}, {"$first", G_FIRST}, {"$last", G_LAST}, {"$push", G_PUSH}, {"$addToSet", G_SET}, {"$count", G_COUNT}, {"$mergeObjects", G_MERGE}, {"$stdDevPop", G_SDP}, {"$stdDevSamp", G_SDS}, {"$firstN", G_FIRSTN}, {"$lastN", G_LASTN}};
typedef struct { MSum s; MV v; uint64_t n, most; double mean, m2; } MAcc;
typedef struct { const char *name; uint32_t nn; int k; const MV *arg, *cnt, *spec; } MAgg;
static int mx_agg(MQ *q, MAgg *g);
static int mx_acc(MQ *q, const MAgg *g, MAcc *a, const MV *doc, const MV *v);
static int mx_acc_end(MQ *q, const MAgg *g, const MAcc *a, MV *o);
static int ma_read(MQ *q, const MV *f, MAgg *g) {                    /* {total: {$sum: "$x"}} */
    if (f->t != M_OBJ || f->n < 1) return MQ_NO(VU_E_ARG, "The field '%.*s' must be an accumulator object", (int)f->kn, f->k);
    g->name = f->k; g->nn = f->kn; g->arg = &f->u.v[0]; g->cnt = NULL;
    for (size_t z = 0; z < sizeof mg_acc / sizeof *mg_acc; z++) if (mv_is(g->arg, mg_acc[z].n)) {
        g->k = mg_acc[z].k;
        if (g->k == G_FIRSTN || g->k == G_LASTN) { const MV *a = g->arg; if (a->t != M_OBJ || !(g->arg = mv_at(a, "input")) || !(g->cnt = mv_at(a, "n"))) return MQ_NO(VU_E_ARG, "%s needs input and n", mg_acc[z].n); }
        return VU_OK;
    }
    const int more = mx_agg(q, g); if (more) return more < 0 ? VU_E_ARG : VU_OK;
    return MQ_NO(VU_E_ARG, "unknown group operator '%.*s'", (int)g->arg->kn, g->arg->k);
}
static int ma_add(MQ *q, const MAgg *g, MAcc *a, const MV *doc, W5Map *seen, uint64_t slot) {
    MV v; int rc, c;
    if (g->k == G_COUNT) { a->n++; return VU_OK; }
    if ((rc = me_root(q, doc, g->arg, &v))) return rc;
    if (g->cnt && !a->most) { MV n; int64_t i; if ((rc = me_root(q, doc, g->cnt, &n))) return rc; if (!mv_whole(&n, &i) || i < 1) return MQ_NO(VU_E_ARG, "n has to be a whole number above 0"); a->most = (uint64_t)i; }
    if (g->k >= 100) return mx_acc(q, g, a, doc, &v);
    switch (g->k) {
    case G_SUM: case G_AVG: return ms_add(q, &a->s, &v);
    case G_MIN: case G_MAX: if (mv_nil(&v)) return VU_OK; c = a->n ? mv_cmp(&v, &a->v) : 0; if (!a->n++ || (g->k == G_MIN ? c < 0 : c > 0)) a->v = v; return VU_OK;
    case G_FIRST: if (!a->n++) a->v = v; return VU_OK;
    case G_LAST: a->v = v; a->n++; return VU_OK;
    case G_FIRSTN: case G_LASTN: case G_PUSH:
        if (!a->n++) a->v = mv(M_ARR);
        if (v.t == M_GONE) { if (g->k == G_PUSH) return VU_OK; v = mv(M_NULL); }
        if (g->k == G_FIRSTN && a->v.n >= a->most) return VU_OK;
        return mv_push(q, &a->v, v) ? VU_OK : MQ_BIG();
    case G_SET: { if (!a->n++) a->v = mv(M_ARR); if (v.t == M_GONE) return VU_OK; WJBuf b = {0}; int new = 0; wjb_put(&b, &slot, 8); mv_key(&b, &v); w5map_put(seen, b.p, b.n, &new); free(b.p); return !new || mv_push(q, &a->v, v) ? VU_OK : MQ_BIG(); }
    case G_MERGE: if (!a->n++) a->v = mv(M_OBJ); if (mv_nil(&v)) return VU_OK; if (v.t != M_OBJ) return MQ_NO(VU_E_DATA, "$mergeObjects requires object inputs, not %s", mv_type(&v)); for (uint32_t k = 0; k < v.n; k++) if (!mv_set(q, &a->v, v.u.v[k].k, v.u.v[k].kn, v.u.v[k])) return MQ_BIG(); return VU_OK;
    default: if (mv_num(&v)) { double x = mv_d(&v), d = x - a->mean; a->mean += d / (double)++a->n; a->m2 += d * (x - a->mean); } return VU_OK;
    }
}
static int ma_end(MQ *q, const MAgg *g, const MAcc *a, MV *o) {
    if (g->k >= 100) return mx_acc_end(q, g, a, o);
    switch (g->k) {
    case G_SUM: case G_AVG: return ms_end(q, &a->s, g->k == G_AVG, o);
    case G_COUNT: *o = mv_i((int64_t)a->n); return VU_OK;
    case G_SDP: case G_SDS: *o = a->n > (uint64_t)(g->k == G_SDS) ? mv_f(sqrt(a->m2 / (double)(a->n - (g->k == G_SDS)))) : mv(M_NULL); return VU_OK;
    case G_PUSH: case G_SET: case G_FIRSTN: *o = a->n ? a->v : mv(M_ARR); return VU_OK;
    case G_LASTN: *o = a->n ? a->v : mv(M_ARR); if (o->n > a->most) { o->u.v += o->n - a->most; o->n = (uint32_t)a->most; o->sub = 0; } return VU_OK;
    default: *o = a->n ? a->v : mv(g->k == G_MERGE ? M_OBJ : M_NULL); if (o->t == M_GONE) *o = mv(M_NULL); return VU_OK;
    }
}
typedef struct { MV *v; uint64_t n, cap; } MDocs;
static int mx_search(MQ *q, const MV *st, MDocs *d, int meta);      /* find.c */
static int mw_run(MQ *q, const MV *cmd, const MV *pipe, const char *name, MV *o);      /* stream.c */
static int md_add(MQ *q, MDocs *d, const MV *v) { if (d->n == d->cap) { uint64_t c = d->cap ? 2 * d->cap : 16; MV *w = mv_list(q, c); if (!w) return MQ_BIG(); if (d->n) memcpy(w, d->v, (size_t)d->n * sizeof *w); d->v = w; d->cap = c; } d->v[d->n] = *v; d->v[d->n].k = NULL; d->v[d->n++].kn = 0; return VU_OK; }
static int mc_docs(MQ *q, const char *coll, const MV *filter, uint64_t most, uint64_t version, MDocs *o);
static int mc_out(MQ *q, const MV *st, const MDocs *d);
static int mg_run(MQ *q, const MV *pipe, uint32_t from, MDocs *d, int one);
static int mg_group(MQ *q, const MV *st, MDocs *d) {
    uint32_t na = 0; int rc = VU_OK; const MV *id = mv_at(st, "_id"); MAgg *g = (MAgg *)xm_get(q->m, ((uint64_t)st->n + 1) * sizeof *g);
    if (!g) return MQ_BIG();
    if (!id) return MQ_NO(VU_E_ARG, "a group specification must include an _id");
    for (uint32_t k = 0; k < st->n; k++) if (&st->u.v[k] != id && (rc = ma_read(q, &st->u.v[k], &g[na++]))) return rc;
    W5Map m, seen; w5map_init(&m); w5map_init(&seen); WJBuf b = {0}; MAcc *a = NULL; uint64_t cap = 0; MDocs keys = {0};
    for (uint64_t k = 0; k < d->n && !rc; k++) {
        MV v; int new = 0;
        if (!(k & 1023) && (rc = qr_stop(q->r))) break;
        if ((rc = me_root(q, &d->v[k], id, &v))) break;
        if (v.t == M_GONE) v.t = M_NULL;
        b.n = 0; mv_key(&b, &v);
        uint64_t s = w5map_put(&m, b.p, b.n, &new);
        if (new) { if ((rc = md_add(q, &keys, &v))) break; if (s >= cap) { uint64_t c = cap ? 2 * cap : 16; MAcc *w = (MAcc *)xm_get(q->m, (c * na + 1) * sizeof *w); if (!w) { rc = MQ_BIG(); break; } memset(w, 0, (size_t)(c * na + 1) * sizeof *w); if (cap) memcpy(w, a, (size_t)(cap * na) * sizeof *w); a = w; cap = c; } }
        for (uint32_t z = 0; z < na && !rc; z++) rc = ma_add(q, &g[z], &a[s * na + z], &d->v[k], &seen, s * na + z);
    }
    MDocs out = {0};
    for (uint64_t k = 0; k < keys.n && !rc; k++) { MV o = mv(M_OBJ), v; if (!mv_setz(q, &o, "_id", keys.v[k])) rc = MQ_BIG(); for (uint32_t z = 0; z < na && !rc; z++) if (!(rc = ma_end(q, &g[z], &a[k * na + z], &v)) && !mv_set(q, &o, g[z].name, g[z].nn, v)) rc = MQ_BIG(); if (!rc) rc = md_add(q, &out, &o); }
    w5map_free(&m); w5map_free(&seen); free(b.p);
    if (!rc) *d = out;
    return rc;
}
static int mg_unwind(MQ *q, const MV *st, MDocs *d) {
    const MV *p = st->t == M_OBJ ? mv_at(st, "path") : st, *idx = st->t == M_OBJ ? mv_at(st, "includeArrayIndex") : NULL, *keep = st->t == M_OBJ ? mv_at(st, "preserveNullAndEmptyArrays") : NULL; int rc = VU_OK; MDocs out = {0};
    if (!p || p->t != M_STR || p->n < 2 || *p->u.s != '$') return MQ_NO(VU_E_ARG, "path option to $unwind stage should be prefixed with a '$'");
    for (uint64_t k = 0; k < d->n && !rc; k++) {
        const MV *v = &d->v[k]; const char *s = p->u.s + 1; MV o;
        for (;;) { size_t n = strcspn(s, "."); v = v->t == M_OBJ ? mv_get(v, s, (uint32_t)n) : NULL; if (!v || !s[n]) break; s += n + 1; }
        int none = !v || v->t == M_NULL || (v->t == M_ARR && !v->n);
        if (none && !(keep && mv_true(keep))) continue;
        uint32_t m = v && v->t == M_ARR && v->n ? v->n : 1;
        for (uint32_t z = 0; z < m && !rc; z++) {
            if ((rc = mv_copy(q, &d->v[k], &o))) break;
            MV x = none ? mv(v && v->t == M_NULL ? M_NULL : M_GONE) : v->t == M_ARR ? v->u.v[z] : *v; MU u = {q, NULL, -1, 1}; MUp e = {x.t == M_GONE ? "$unset" : "$set", p->u.s + 1, p->n - 1, &x, {0}};
            if ((rc = mu_go(&u, &o, e.path, &e, 0))) break;
            if (idx && idx->t == M_STR) { MV i = !none && v->t == M_ARR ? mv_l(z) : mv(M_NULL); MUp f = {"$set", idx->u.s, idx->n, &i, {0}}; if ((rc = mu_go(&u, &o, f.path, &f, 0))) break; }
            rc = md_add(q, &out, &o);
        }
    }
    if (!rc) *d = out;
    return rc;
}
static void mg_values(const MV *v, const char *p, void (*f)(void *, const MV *), void *own) {      /* the values on a path as a filter sees them */
    static const MV none = {0};
    if (!*p) { if (v->t == M_ARR) for (uint32_t k = 0; k < v->n; k++) f(own, &v->u.v[k]); f(own, v); return; }
    size_t n = strcspn(p, "."); const char *rest = p[n] ? p + n + 1 : p + n; uint64_t i;
    if (v->t == M_OBJ) { const MV *w = mv_get(v, p, (uint32_t)n); if (w) mg_values(w, rest, f, own); else f(own, &none); }
    else if (v->t == M_ARR) { if (mm_index(p, n, &i) && i < v->n) mg_values(&v->u.v[i], rest, f, own); for (uint32_t k = 0; k < v->n; k++) if (v->u.v[k].t == M_OBJ) mg_values(&v->u.v[k], p, f, own); }
    else f(own, &none);
}
typedef struct { W5Map *m; WJBuf b; uint32_t *next, *doc, *head; uint64_t n, cap, hcap; uint32_t at; uint32_t *hit; uint64_t nhit, hitcap; uint32_t *mark; } MLook;      /* the documents that have a value */
static void ml_put(void *own, const MV *v) {
    MLook *l = (MLook *)own; int new = 0; l->b.n = 0; mv_key(&l->b, v);
    uint64_t s = w5map_put(l->m, l->b.p, l->b.n, &new);
    if (s >= l->hcap) { l->hcap = l->hcap ? 2 * l->hcap : 64; l->head = (uint32_t *)conv_xrealloc(l->head, l->hcap * 4); }
    if (new) l->head[s] = UINT32_MAX;
    if (l->head[s] != UINT32_MAX && l->doc[l->head[s]] == l->at) return;
    if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 64; l->next = (uint32_t *)conv_xrealloc(l->next, l->cap * 4); l->doc = (uint32_t *)conv_xrealloc(l->doc, l->cap * 4); }
    l->doc[l->n] = l->at; l->next[l->n] = l->head[s]; l->head[s] = (uint32_t)l->n++;
}
static void ml_get(void *own, const MV *v) {
    MLook *l = (MLook *)own; l->b.n = 0; mv_key(&l->b, v); int64_t s = w5map_get(l->m, l->b.p, l->b.n);
    if (s >= 0) for (uint32_t e = l->head[s]; e != UINT32_MAX; e = l->next[e]) if (l->mark[l->doc[e]] != l->at) { l->mark[l->doc[e]] = l->at; if (l->nhit == l->hitcap) { l->hitcap = l->hitcap ? 2 * l->hitcap : 64; l->hit = (uint32_t *)conv_xrealloc(l->hit, l->hitcap * 4); } l->hit[l->nhit++] = l->doc[e]; }
}
static int ml_cmp(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return (x > y) - (x < y); }
static int mg_lookup(MQ *q, const MV *st, MDocs *d) {
    const MV *from = mv_at(st, "from"), *lf = mv_at(st, "localField"), *ff = mv_at(st, "foreignField"), *as = mv_at(st, "as"), *pipe = mv_at(st, "pipeline"), *let = mv_at(st, "let"); int rc; MDocs all = {0};
    if (!from || from->t != M_STR || !as || as->t != M_STR || !lf != !ff || (!lf && !pipe)) return MQ_NO(VU_E_ARG, "$lookup needs from, as, and localField with foreignField or a pipeline");
    if ((lf && (lf->t != M_STR || ff->t != M_STR)) || (pipe && pipe->t != M_ARR)) return MQ_NO(VU_E_ARG, "$lookup: a field has to be a string, a pipeline an array");
    if ((rc = mc_docs(q, from->u.s, NULL, UINT64_MAX, 0, &all))) return rc;
    W5Map m; w5map_init(&m); MLook l; memset(&l, 0, sizeof l); l.m = &m; l.mark = (uint32_t *)edit_xcalloc((size_t)all.n * 4 + 4);
    if (lf) for (uint64_t k = 0; k < all.n; k++) { l.at = (uint32_t)k; mg_values(&all.v[k], ff->u.s, ml_put, &l); if (mv_get(&all.v[k], ff->u.s, ff->n) == NULL) { MV z = mv(M_NULL); (void)z; } }
    for (uint64_t k = 0; k < d->n && !rc; k++) {
        MDocs in = {0}; MV o, r = mv(M_ARR);
        if (!(k & 255) && (rc = qr_stop(q->r))) break;
        if (lf) { l.nhit = 0; l.at = (uint32_t)k + 1; MV x; const MV *v = &d->v[k]; rc = me_path(q, v, lf->u.s, &x); if (rc) break; if (x.t == M_GONE) x.t = M_NULL; if (x.t == M_ARR) for (uint32_t z = 0; z < x.n; z++) ml_get(&l, &x.u.v[z]); ml_get(&l, &x); if (l.nhit) qsort(l.hit, (size_t)l.nhit, 4, ml_cmp); for (uint64_t z = 0; z < l.nhit && !rc; z++) rc = md_add(q, &in, &all.v[l.hit[z]]); }
        else { in.v = mv_list(q, all.n); if (!in.v) rc = MQ_BIG(); else { memcpy(in.v, all.v, (size_t)all.n * sizeof(MV)); in.n = in.cap = all.n; } }
        if (!rc && pipe) {
            MVar *was = q->vars, *w = let && let->t == M_OBJ ? (MVar *)xm_get(q->m, ((uint64_t)let->n + 1) * sizeof *w) : NULL; uint32_t nv = w ? let->n : 0;
            for (uint32_t z = 0; z < nv && !rc; z++) { rc = me_root(q, &d->v[k], &let->u.v[z], &w[z].v); w[z].name = let->u.v[z].k; w[z].n = let->u.v[z].kn; w[z].up = z ? &w[z - 1] : was; }
            if (nv) q->vars = &w[nv - 1];
            if (!rc) rc = mg_run(q, pipe, 0, &in, 0);
            q->vars = was;
        }
        if (rc || (rc = mv_copy(q, &d->v[k], &o))) break;
        r.u.v = in.v; r.n = (uint32_t)in.n;
        MU u = {q, NULL, -1, 1}; MUp e = {"$set", as->u.s, as->n, &r, {0}};
        if (!(rc = mu_go(&u, &o, e.path, &e, 0))) { o.k = NULL; o.kn = 0; d->v[k] = o; }
    }
    w5map_free(&m); free(l.b.p); free(l.next); free(l.doc); free(l.head); free(l.hit); free(l.mark);
    return rc;
}
static int mg_bucket(MQ *q, const MV *st, MDocs *d) {
    const MV *by = mv_at(st, "groupBy"), *bo = mv_at(st, "boundaries"), *def = mv_at(st, "default"), *out = mv_at(st, "output"); int rc = VU_OK; uint32_t na = 0; MAgg one = {"count", 5, G_COUNT, NULL, NULL}, *g = &one;
    if (!by || !bo || bo->t != M_ARR || bo->n < 2) return MQ_NO(VU_E_ARG, "$bucket requires 'groupBy' and 'boundaries' with at least two values");
    for (uint32_t k = 1; k < bo->n; k++) if (mv_cmp(&bo->u.v[k - 1], &bo->u.v[k]) >= 0) return MQ_NO(VU_E_ARG, "$bucket: the boundaries have to go up");
    if (out) { if (!(g = (MAgg *)xm_get(q->m, ((uint64_t)out->n + 1) * sizeof *g))) return MQ_BIG(); for (; na < out->n; na++) if ((rc = ma_read(q, &out->u.v[na], &g[na]))) return rc; } else na = 1;
    uint32_t nb = bo->n; MAcc *a = (MAcc *)xm_get(q->m, ((uint64_t)nb * na + 1) * sizeof *a); uint8_t *used = (uint8_t *)xm_get(q->m, nb); W5Map seen;
    if (!a || !used) return MQ_BIG();
    memset(a, 0, ((size_t)nb * na + 1) * sizeof *a); memset(used, 0, nb); w5map_init(&seen);
    for (uint64_t k = 0; k < d->n && !rc; k++) {
        MV v; uint32_t s = 0; if ((rc = me_root(q, &d->v[k], by, &v))) break;
        if (mv_cmp(&v, &bo->u.v[0]) < 0 || mv_cmp(&v, &bo->u.v[nb - 1]) >= 0) s = nb - 1;
        else for (uint32_t hi = nb - 1; hi - s > 1;) { const uint32_t mid = s + (hi - s) / 2; if (mv_cmp(&v, &bo->u.v[mid]) >= 0) s = mid; else hi = mid; }      /* v is in s .. hi */
        if (s + 1 == nb && !def) { rc = MQ_NO(VU_E_DATA, "$bucket: a value is in no bucket, and there is no default"); break; }
        used[s] = 1; for (uint32_t z = 0; z < na && !rc; z++) rc = ma_add(q, &g[z], &a[(uint64_t)s * na + z], &d->v[k], &seen, (uint64_t)s * na + z);
    }
    w5map_free(&seen); MDocs r = {0};
    int first = def && mv_cmp(def, &bo->u.v[0]) < 0;
    for (uint32_t x = 0; x < nb && !rc; x++) { uint32_t s = first ? (x ? x - 1 : nb - 1) : x; MV o = mv(M_OBJ), v; if (!used[s]) continue; if (!mv_setz(q, &o, "_id", s + 1 == nb ? *def : bo->u.v[s])) rc = MQ_BIG(); for (uint32_t z = 0; z < na && !rc; z++) if (!(rc = ma_end(q, &g[z], &a[(uint64_t)s * na + z], &v)) && !mv_set(q, &o, g[z].name, g[z].nn, v)) rc = MQ_BIG(); if (!rc) rc = md_add(q, &r, &o); }
    if (!rc) *d = r;
    return rc;
}
static int mg_edge(MQ *q, const MV *v, int hi, int64_t *o, int *un) { *un = 0; if (v->t == M_STR && !strcmp(v->u.s, "unbounded")) { *un = 1; *o = 0; return VU_OK; } if (v->t == M_STR && !strcmp(v->u.s, "current")) { *o = 0; return VU_OK; } (void)hi; return mv_whole(v, o) ? VU_OK : MQ_NO(VU_E_ARG, "a window goes from and to a whole number, 'current' or 'unbounded'"); }
typedef struct { double ema; int any; MV last; uint64_t next; } MWin;      /* what a window function keeps from one document to the next */
static int mx_window(const MV *fn);
static int mx_slide(MQ *q, int kind, const MV *fn, const MV *sort, const MV *v, uint64_t n, uint64_t k, int64_t from, int64_t to, MWin *w, MV *x);
static int mx_range(MQ *q, const MV *win, const MV *sort, const MV *v, uint64_t n, uint64_t k, int64_t *from, int64_t *to);
static int mg_windows(MQ *q, const MV *st, MDocs *d) {
    const MV *by = mv_at(st, "partitionBy"), *sort = mv_at(st, "sortBy"), *out = mv_at(st, "output"); int rc = VU_OK; MDocs pk = {0};
    if (!out || out->t != M_OBJ || (sort && sort->t != M_OBJ)) return MQ_NO(VU_E_ARG, "$setWindowFields needs an output, and sortBy as an object");
    MV *w = mv_list(q, d->n); if (!w) return MQ_BIG();               /* [the partition, the document] pairs, sorted */
    for (uint64_t k = 0; k < d->n && !rc; k++) { MV p = mv(M_NULL); if (by && (rc = me_root(q, &d->v[k], by, &p))) break; if (p.t == M_GONE) p.t = M_NULL; w[k] = mv(M_OBJ); if (!mv_setz(q, &w[k], "p", p) || !mv_setz(q, &w[k], "d", d->v[k])) rc = MQ_BIG(); }
    MV *keys = mv_list(q, (sort ? sort->n : 0u) + 1u); if (!keys) return MQ_BIG();
    keys[0] = mv_i(1); keys[0].k = "p"; keys[0].kn = 1;
    if (!rc) me_sort(w, d->n, keys, 1);
    for (uint64_t lo = 0, hi; lo < d->n && !rc; lo = hi) {
        for (hi = lo + 1; hi < d->n && !mv_cmp(mv_at(&w[lo], "p"), mv_at(&w[hi], "p")); hi++) {}
        uint64_t n = hi - lo; MV *v = mv_list(q, n), *res = mv_list(q, n); if (!v || !res) return MQ_BIG();
        for (uint64_t k = 0; k < n; k++) v[k] = *mv_at(&w[lo + k], "d");
        if (sort) me_sort(v, n, sort->u.v, sort->n);
        for (uint64_t k = 0; k < n && !rc; k++) rc = mv_copy(q, &v[k], &res[k]);
        for (uint32_t f = 0; f < out->n && !rc; f++) {
            const MV *o = &out->u.v[f], *fn = o->t == M_OBJ && o->n ? &o->u.v[0] : NULL, *win = o->t == M_OBJ ? mv_at(o, "window") : NULL, *docs = win ? mv_at(win, "documents") : NULL; MAgg g; int64_t a = 0, b = 0; int ua = 1, ub = 1; uint64_t rank = 0, dense = 0;
            if (fn && fn == win) fn = o->n > 1 ? &o->u.v[1] : NULL;
            if (!fn) { rc = MQ_NO(VU_E_ARG, "$setWindowFields: '%.*s' needs a function", (int)o->kn, o->k); break; }
            int kind = mv_is(fn, "$rank") ? 1 : mv_is(fn, "$denseRank") ? 2 : mv_is(fn, "$documentNumber") ? 3 : mv_is(fn, "$shift") ? 4 : mx_window(fn), range = win && mv_at(win, "range"); int64_t r0 = 0, r1 = -1; MWin mw; memset(&mw, 0, sizeof mw);
            if (range) { const MV *w0 = mv_at(win, "range"); if (docs) { rc = MQ_NO(VU_E_ARG, "a window goes by documents or by range"); break; } ua = w0->t == M_ARR && w0->n && w0->u.v[0].t == M_STR && !strcmp(w0->u.v[0].u.s, "unbounded"); }
            if (docs) { if (docs->t != M_ARR || docs->n != 2) rc = MQ_NO(VU_E_ARG, "a window has two ends"); else if (!(rc = mg_edge(q, &docs->u.v[0], 0, &a, &ua))) rc = mg_edge(q, &docs->u.v[1], 1, &b, &ub); }
            if (!rc && kind && kind != 8 && !sort) rc = MQ_NO(VU_E_ARG, "%.*s needs sortBy", (int)fn->kn, fn->k);
            if (!rc && !kind) { memset(&g, 0, sizeof g); MV z = mv(M_OBJ); z.u.v = (MV *)(uintptr_t)fn; z.n = 1; z.k = o->k; z.kn = o->kn; rc = ma_read(q, &z, &g); }
            MAcc run; memset(&run, 0, sizeof run); W5Map seen; w5map_init(&seen); MU u = {q, NULL, -1, 1}; uint64_t did = 0;
            for (uint64_t k = 0; k < n && !rc; k++) {
                MV x; if (!(k & 255) && (rc = qr_stop(q->r))) break;
                if (kind && kind < 4) { int same = 0; if (k) { me_by = sort->u.v; me_nby = sort->n; same = !me_order(&v[k - 1], &v[k]); } if (!same) { rank = k + 1; dense++; } x = mv_i((int64_t)(kind == 1 ? rank : kind == 2 ? dense : k + 1)); }
                else if (kind == 4) { const MV *by1 = mv_at(fn, "by"), *ou = mv_at(fn, "output"), *de = mv_at(fn, "default"); int64_t s; if (!by1 || !ou || !mv_whole(by1, &s)) { rc = MQ_NO(VU_E_ARG, "$shift needs output and by"); break; } s += (int64_t)k; if (s >= 0 && s < (int64_t)n) rc = me_root(q, &v[s], ou, &x); else if (de) rc = me_root(q, &v[k], de, &x); else x = mv(M_NULL); if (x.t == M_GONE) x.t = M_NULL; }
                else {
                    int64_t from = ua ? 0 : (int64_t)k + a, to = ub ? (int64_t)n - 1 : (int64_t)k + b;
                    if (from < 0) from = 0;
                    if (to > (int64_t)n - 1) to = (int64_t)n - 1;
                    if (range) { if ((rc = mx_range(q, win, sort, v, n, k, &r0, &r1))) break; from = r0; to = r1; }
                    if (kind) rc = mx_slide(q, kind, fn, sort, v, n, k, from, to, &mw, &x);
                    else if (ua) { for (; (int64_t)did <= to && !rc; did++) rc = ma_add(q, &g, &run, &v[did], &seen, 0); if (!rc) { rc = ma_end(q, &g, &run, &x); if (!rc && (x.t == M_ARR || x.t == M_OBJ)) { MV y; rc = mv_copy(q, &x, &y); x = y; } } }
                    else { MAcc one; memset(&one, 0, sizeof one); W5Map s1; w5map_init(&s1); for (int64_t z = from; z <= to && !rc; z++) rc = ma_add(q, &g, &one, &v[z], &s1, 0); if (!rc) rc = ma_end(q, &g, &one, &x); w5map_free(&s1); }
                }
                if (rc) break;
                char *path = (char *)(uintptr_t)mv_dup(q, o->k, o->kn); MUp e = {"$set", path, o->kn, &x, {0}};
                if (!path) rc = MQ_BIG(); else rc = mu_go(&u, &res[k], path, &e, 0);
            }
            w5map_free(&seen);
        }
        for (uint64_t k = 0; k < n && !rc; k++) rc = md_add(q, &pk, &res[k]);
    }
    if (!rc) *d = pk;
    return rc;
}
static int mx_stage(MQ *q, const MV *st, MDocs *d, int *hit);
static int mx_view(MQ *q, const char *name, const MV *f, uint64_t most, MDocs *d);
static int mg_stage(MQ *q, const MV *st, MDocs *d, int one) {
    int rc = VU_OK; int64_t i; uint64_t n = 0; MV w;
#define MS(s) mv_is(st, s)
    if (one && !MS("$set") && !MS("$addFields") && !MS("$unset") && !MS("$project") && !MS("$replaceRoot") && !MS("$replaceWith")) return MQ_NO(VU_E_ARG, "%.*s is not allowed to be used within an update", (int)st->kn, st->k);
    if (MS("$match")) {
        if (st->t != M_OBJ) return MQ_NO(VU_E_ARG, "the match filter must be an expression in an object");
        for (uint64_t k = 0; k < d->n; k++) { if (!(k & 1023) && (rc = qr_stop(q->r))) return rc; int hit = mm_doc(q, &d->v[k], st); if (hit < 0) return VU_E_ARG; if (hit) d->v[n++] = d->v[k]; }
        d->n = n; return VU_OK;
    }
    if (MS("$project") || MS("$addFields") || MS("$set") || MS("$unset")) {
        MV spec = *st, t = mv(M_OBJ); int m = 2;
        if (MS("$unset")) { spec = mv(M_OBJ); uint32_t c = st->t == M_ARR ? st->n : 1; for (uint32_t k = 0; k < c; k++) { const MV *f = st->t == M_ARR ? &st->u.v[k] : st; if (f->t != M_STR) return MQ_NO(VU_E_ARG, "$unset needs the names of fields"); if (!mv_set(q, &spec, f->u.s, f->n, mv_i(0))) return MQ_BIG(); } }
        if (spec.t != M_OBJ || !spec.n) return MQ_NO(VU_E_ARG, "%.*s needs an object with at least one field", (int)st->kn, st->k);
        if ((rc = mp_tree(q, &spec, &t, 0))) return rc;
        if (MS("$project") || MS("$unset")) { if ((m = mp_mode(&t, 1)) == -2) return MQ_NO(VU_E_ARG, "Invalid $project :: Cannot do exclusion and inclusion in one projection"); if (m < 0) { const MV *id = mv_at(&t, "_id"); m = id && mv_true(id); } }
        for (uint64_t k = 0; k < d->n; k++) { if (!(k & 1023) && (rc = qr_stop(q->r))) return rc; if ((rc = mp_apply(q, &d->v[k], &t, m, MS("$project"), &d->v[k], &w))) return rc; w.k = NULL; w.kn = 0; w.o = d->v[k].o; d->v[k] = w; }
        return VU_OK;
    }
    if (MS("$replaceRoot") || MS("$replaceWith")) { const MV *e = MS("$replaceWith") ? st : mv_at(st, "newRoot"); if (!e) return MQ_NO(VU_E_ARG, "$replaceRoot needs newRoot"); for (uint64_t k = 0; k < d->n; k++) { if ((rc = me_root(q, &d->v[k], e, &w))) return rc; if (w.t != M_OBJ) return MQ_NO(VU_E_DATA, "'%s' expression must evaluate to an object, but resulting value was %s", MS("$replaceRoot") ? "newRoot" : "replacement document", mv_type(&w)); d->v[k] = w; } return VU_OK; }
    if (MS("$limit") || MS("$skip")) { if (!mv_whole(st, &i) || i < (MS("$limit") ? 1 : 0)) return MQ_NO(VU_E_ARG, "%.*s needs a whole number above it", (int)st->kn, st->k); if (MS("$limit")) { if (d->n > (uint64_t)i) d->n = (uint64_t)i; } else { n = (uint64_t)i < d->n ? (uint64_t)i : d->n; d->v += n; d->n -= n; d->cap = d->n; } return VU_OK; }
    if (MS("$sort")) { if (st->t != M_OBJ || !st->n) return MQ_NO(VU_E_ARG, "$sort needs at least one field"); for (uint32_t k = 0; k < st->n; k++) if (st->u.v[k].t == M_OBJ && st->u.v[k].n == 1 && mv_is(&st->u.v[k].u.v[0], "$meta")) { if ((rc = mx_meta(q, &st->u.v[k].u.v[0], &w))) return rc; } else if (!mv_num(&st->u.v[k]) || fabs(mv_d(&st->u.v[k])) != 1) return MQ_NO(VU_E_ARG, "$sort key ordering must be 1 (for ascending) or -1 (for descending)"); n = q->top; q->top = 0; me_sort_top(d->v, d->n, st->u.v, st->n, n); return VU_OK; }
    if (MS("$count")) { if (st->t != M_STR || !st->n || *st->u.s == '$' || strchr(st->u.s, '.')) return MQ_NO(VU_E_ARG, "$count needs the name of a field"); n = d->n; MDocs o = {0}; if (n) { w = mv(M_OBJ); if (!mv_set(q, &w, st->u.s, st->n, mv_i((int64_t)n))) return MQ_BIG(); if ((rc = md_add(q, &o, &w))) return rc; } *d = o; return VU_OK; }
    if (MS("$group")) return st->t == M_OBJ ? mg_group(q, st, d) : MQ_NO(VU_E_ARG, "a group's fields must be specified in an object");
    if (MS("$sortByCount")) {
        MV g = mv(M_OBJ), c = mv(M_OBJ), by = mv(M_OBJ); if (!mv_setz(q, &c, "$sum", mv_i(1)) || !mv_setz(q, &g, "_id", *st) || !mv_setz(q, &g, "count", c) || !mv_setz(q, &by, "count", mv_i(-1))) return MQ_BIG();
        if ((rc = mg_group(q, &g, d))) return rc;
        me_sort(d->v, d->n, by.u.v, 1); return VU_OK;
    }
    if (MS("$unwind")) return mg_unwind(q, st, d);
    if (MS("$lookup")) return st->t == M_OBJ ? mg_lookup(q, st, d) : MQ_NO(VU_E_ARG, "$lookup needs an object");
    if (MS("$bucket")) return st->t == M_OBJ ? mg_bucket(q, st, d) : MQ_NO(VU_E_ARG, "$bucket needs an object");
    if (MS("$setWindowFields")) return st->t == M_OBJ ? mg_windows(q, st, d) : MQ_NO(VU_E_ARG, "$setWindowFields needs an object");
    if (MS("$facet")) {
        MV o = mv(M_OBJ); if (st->t != M_OBJ || !st->n) return MQ_NO(VU_E_ARG, "$facet needs an object with pipelines");
        for (uint32_t k = 0; k < st->n; k++) {
            MDocs c = {0}; const MV *p = &st->u.v[k]; if (p->t != M_ARR) return MQ_NO(VU_E_ARG, "arguments to $facet must be arrays, %.*s is type %s", (int)p->kn, p->k, mv_type(p));
            for (uint32_t z = 0; z < p->n; z++) if (p->u.v[z].t == M_OBJ && p->u.v[z].n && (mv_is(&p->u.v[z].u.v[0], "$facet") || mv_is(&p->u.v[z].u.v[0], "$out") || mv_is(&p->u.v[z].u.v[0], "$merge"))) return MQ_NO(VU_E_ARG, "%.*s is not allowed to be used within a $facet stage", (int)p->u.v[z].u.v[0].kn, p->u.v[z].u.v[0].k);
            if (!(c.v = mv_list(q, d->n))) return MQ_BIG();
            if (d->n) memcpy(c.v, d->v, (size_t)d->n * sizeof(MV));
            c.n = c.cap = d->n;
            if ((rc = mg_run(q, p, 0, &c, 0))) return rc;
            w = mv(M_ARR); w.u.v = c.v; w.n = (uint32_t)c.n; if (!mv_set(q, &o, p->k, p->kn, w)) return MQ_BIG();
        }
        MDocs r = {0}; rc = md_add(q, &r, &o); *d = r; return rc;
    }
    if (MS("$unionWith")) {
        const MV *c = st->t == M_STR ? st : mv_at(st, "coll"), *p = st->t == M_OBJ ? mv_at(st, "pipeline") : NULL; MDocs o = {0};
        if (!c || c->t != M_STR) return MQ_NO(VU_E_ARG, "$unionWith needs the name of a collection");
        if ((rc = mc_docs(q, c->u.s, NULL, UINT64_MAX, 0, &o)) || (p && (rc = mg_run(q, p, 0, &o, 0)))) return rc;
        for (uint64_t k = 0; k < o.n && !rc; k++) rc = md_add(q, d, &o.v[k]);
        return rc;
    }
    if (MS("$sample")) { const MV *s = st->t == M_OBJ ? mv_at(st, "size") : NULL; if (!s || !mv_whole(s, &i) || i < 1) return MQ_NO(VU_E_ARG, "$sample needs a size above 0"); for (uint64_t k = 0; k < d->n && k < (uint64_t)i; k++) { uint64_t z = 0; if (v9_random_bytes(&z, 8)) return MQ_NO(VU_E_OTHER, "no random numbers"); z = k + z % (d->n - k); w = d->v[k]; d->v[k] = d->v[z]; d->v[z] = w; } if (d->n > (uint64_t)i) d->n = (uint64_t)i; return VU_OK; }
    if (MS("$out") || MS("$merge")) return MQ_NO(VU_E_ARG, "%.*s can only be the final stage in the pipeline", (int)st->kn, st->k);
    int hit; rc = mx_stage(q, st, d, &hit); if (hit) return rc;
    return MQ_NO(MS("$search") || MS("$changeStream") ? VU_E_UNSUPPORTED : VU_E_ARG, "Unrecognized pipeline stage name: '%.*s'", (int)st->kn, st->k);
}
static uint64_t mg_top(const MV *pipe, uint32_t at) {                /* so many of the first are needed of what goes into stage at: $limit, or $skip and $limit. 0: all */
    uint64_t skip = 0; int64_t i;
    for (; at < pipe->n; at++) {
        const MV *s = &pipe->u.v[at], *w;
        if (s->t != M_OBJ || s->n != 1) return 0;
        w = &s->u.v[0];
        if (!mv_whole(w, &i) || i < 1) return 0;
        if (mv_is(w, "$limit")) return skip + (uint64_t)i;
        if (!mv_is(w, "$skip") || skip) return 0;
        skip = (uint64_t)i;
    }
    return 0;
}
static int mg_run(MQ *q, const MV *pipe, uint32_t from, MDocs *d, int one) {
    int rc = VU_OK;
    if (++q->deep > 100) { q->deep--; return MQ_NO(VU_E_LIMIT, "pipelines inside pipelines, too many"); }
    for (uint32_t k = from; k < pipe->n && !rc; k++) {
        const MV *s = &pipe->u.v[k];
        if (s->t != M_OBJ || s->n != 1) rc = MQ_NO(VU_E_ARG, "A pipeline stage specification object must contain exactly one field.");
        else if (!(rc = qr_stop(q->r))) {
            q->top = 0;
            if (mv_is(&s->u.v[0], "$sort")) q->top = mg_top(pipe, k + 1);
            if (mv_is(&s->u.v[0], "$search") || mv_is(&s->u.v[0], "$searchMeta")) rc = k || one ? MQ_NO(VU_E_ARG, "%.*s has to be the first stage of a pipeline", (int)s->u.v[0].kn, s->u.v[0].k) : mx_search(q, &s->u.v[0], d, !mv_is(&s->u.v[0], "$search"));
            else rc = mg_stage(q, &s->u.v[0], d, one);
        }
    }
    q->deep--;
    return rc;
}
static int mg_stages(MQ *q, const MV *pipe, MV *docs, uint64_t *n, uint64_t *cap, MV **out, int one) { MDocs d = {docs, *n, *cap}; int rc = mg_run(q, pipe, 0, &d, one); *n = d.n; *cap = d.cap; *out = d.v; return rc; }

/* ================================================================ 8. commands */

typedef struct { uint64_t no; MV doc; int st, mine; } MRow;                 /* st: 0 as in the file, 1 changed, 2 goes, 3 new */
typedef struct { const char *name; MV key, partial; int sparse; } MUniq;
typedef struct { const char *path; int64_t secs; } MOld;
typedef struct {
    MOld *old; uint32_t nold; const char *time; uint64_t most, many; int tidy, only_old;      /* age.c. time: the date of a time series; most, many: bytes and documents of a capped one; tidy: old documents that are met are taken out */
    MQ *q; const char *name; QTab t; int parted; int64_t at_id, at_doc;
    MUniq *u; uint32_t nu; MV app;                                    /* unique indexes and the rest of what the collection knows about itself */
    MRow **ed; uint64_t ned, cap; W5Map by_no;                        /* rows that the command has changed so far: they stand for those in the file */
    W5Map want; MRow **pre; uint64_t npre, precap; int fetched;       /* many statements that each name an _id: these rows were read in one pass */
} MColl;

static int mc_body(MQ *q, const VRules *ru, const char *key, MV *o) { WJBuf b = {0}; int64_t x = ov_get(&ru->d, ru->root, key); *o = mv(M_GONE); if (x < 0) return VU_OK; wj_dump(&ru->d, (uint64_t)x, 0, &b); int rc = mv_parse(q, b.p, b.n, o); free(b.p); return rc; }
static int mc_ages(MColl *c);
static int mc_old(MColl *c, const MV *doc, int *old);
static int mc_tab(MQ *q, const char *name, MColl *c) {               /* mc_done after it */
    QRun *r = q->r; Vdb *d = r->d; QTab *o = &c->t; int rc;
    memset(c, 0, sizeof *c); c->q = q; c->name = name; w5map_init(&c->by_no); w5map_init(&c->want);
    if (!d->use) return MQ_NO(VU_E_ARG, "which database?");
    if ((rc = vr_need(d->was, d->use, name, &o->b, &o->t, r->err, r->errlen))) return rc;
    const VSnap *was = vt_snap;
    vt_snap = &d->snap;
    if (!(rc = vr_head(d->was, o->t, r->err, r->errlen)) && !(rc = vt_rules(d->was, o->t, &o->ru, r->err, r->errlen))) rc = vt_fields(d->file, d->was, o->b, o->t, &o->c, r->err, r->errlen);
    vt_snap = was;
    if (rc) return rc;
    o->db = d->use; o->name = o->t->name;
    c->at_id = vu_schema_find(&o->c, "_id", 3); c->at_doc = vu_schema_find(&o->c, "doc", 3);
    int64_t as = c->at_id < 0 ? -1 : qw_rule(o, &o->c.f[c->at_id], "as");
    if (o->c.n != 2 || c->at_id < 0 || c->at_doc < 0 || !ov_is(&o->ru->d, as, "extjson") || strcmp(o->c.f[c->at_doc].type, "json")) return MQ_NO(VU_E_SCHEMA, "'%s' is a table with columns, not a collection", name);
    c->parted = o->t->parent == VR_NONE && vt_parted(o->t);
    if ((rc = mc_body(q, o->ru, "app", &c->app))) return rc;
    const MV *ix = mv_at(&c->app, "indexes");
    if (ix && ix->t == M_ARR && (c->u = (MUniq *)xm_get(q->m, ((uint64_t)ix->n + 1) * sizeof *c->u))) for (uint32_t k = 0; k < ix->n; k++) {
        const MV *x = &ix->u.v[k], *u = mv_at(x, "unique"), *key = mv_at(x, "key"), *nm = mv_at(x, "name"), *sp = mv_at(x, "sparse"), *pa = mv_at(x, "partialFilterExpression");
        if (!u || !mv_true(u) || !key || key->t != M_OBJ) continue;
        MUniq *w = &c->u[c->nu++]; w->name = nm && nm->t == M_STR ? nm->u.s : "?"; w->key = *key; w->partial = pa ? *pa : mv(M_GONE); w->sparse = sp && mv_true(sp);
    }
    return mc_ages(c);
}
static void mc_done(MColl *c) { vu_schema_free(&c->t.c); w5map_free(&c->by_no); w5map_free(&c->want); }
static MRow *mc_ed(const MColl *c, uint64_t no) { int64_t x = c->ned ? w5map_get(&c->by_no, &no, 8) : -1; return x < 0 ? NULL : c->ed[x]; }
static int mc_edit(MColl *c, MRow *w) {                              /* this row has changed, or is new */
    int new = 0; uint64_t x;
    if (w->st == 3 && w->no < UINT64_MAX / 2) w->no = UINT64_MAX - c->ned;      /* a number that no row of the file has */
    x = w5map_put(&c->by_no, &w->no, 8, &new);
    if (!new) { c->ed[x] = w; return VU_OK; }
    if (c->ned == c->cap) { uint64_t n = c->cap ? 2 * c->cap : 16; MRow **e = (MRow **)xm_get(c->q->m, n * sizeof *e); MQ *q = c->q; if (!e) return MQ_BIG(); if (c->ned) memcpy(e, c->ed, (size_t)c->ned * sizeof *e); c->ed = e; c->cap = n; }
    c->ed[c->ned++] = w;
    return VU_OK;
}
static const MV *mc_id_eq(const MV *f) {                             /* the filter names one _id, by value */
    const MV *a = f && f->t == M_OBJ ? mv_at(f, "_id") : NULL;
    if (a && a->t == M_OBJ && a->n && *a->u.v[0].k == '$') { if (a->n != 1 || !(a = mv_at(a, "$eq"))) return NULL; }
    return a && a->t != M_RE && a->t != M_ARR && a->t != M_NULL && a->t != M_GONE ? a : NULL;
}
static int mc_join(MQ *q, const MV *id, const char *doc, uint64_t n, MV *o) {      /* {_id, ..} */
    MV d; int rc = mv_parse(q, doc, n, &d);
    if (rc) return rc;
    if (d.t != M_OBJ) return MQ_NO(VU_E_CORRUPT, "a document is no object");
    *o = mv(M_OBJ); if (!(o->u.v = mv_list(q, (uint64_t)d.n + 1))) return MQ_BIG();
    o->u.v[0] = *id; o->u.v[0].k = "_id"; o->u.v[0].kn = 3; if (d.n) memcpy(o->u.v + 1, d.u.v, d.n * sizeof(MV)); o->n = d.n + 1;
    return VU_OK;
}
typedef int (*McTake)(void *own, MRow *w);                           /* 0 go on, 1 enough, < 0 an error. The row stays */
static int mc_give(MColl *c, const MV *f, MRow *w, McTake take, void *own) {
    MQ *q = c->q; if (w->st == 2 || c->only_old) return 0;
    if (c->nold) { int old, rc = mc_old(c, &w->doc, &old); if (rc || old) return rc; }
    q->pos = -1; int hit = f ? mm_doc(q, &w->doc, f) : 1;
    return hit < 0 ? VU_E_ARG : hit ? take(own, w) : 0;
}
/* the rows that a filter takes, in the order of the file, then the new ones. wanted: only the _id in it, others are not even read (mc_fetch) */
static int mc_scan(MColl *c, const MV *f, const W5Map *wanted, uint64_t version, McTake take, void *own) {
    MQ *q = c->q; QRun *r = q->r; XMem tmp = {0}, *keep = q->m; int rc = VU_OK; W5Many *s = NULL; const MV *idf = f ? mv_at(f, "_id") : NULL, *eq = mc_id_eq(f); MV only = mv(M_OBJ), one; WJBuf kb = {0};
    if (idf) { one = *idf; only.u.v = &one; only.n = 1; }
    const int simple = eq && (eq->t == M_INT || eq->t == M_LONG || eq->t == M_STR || eq->t == M_OID);      /* a value that is compared as it is */
    if (c->fetched && eq && !wanted) {
        mv_key(&kb, eq); int64_t x = w5map_get(&c->want, kb.p, kb.n); free(kb.p);
        if (x >= 0) {
            for (uint64_t k = 0; k < c->npre && !rc; k++) { MRow *w = c->pre[k], *e = mc_ed(c, w->no); rc = mv_cmp(&w->doc.u.v[0], eq) ? 0 : mc_give(c, f, e ? e : w, take, own); }
            for (uint64_t k = 0; k < c->ned && !rc; k++) if (c->ed[k]->st == 3) rc = mc_give(c, f, c->ed[k], take, own);
            return rc > 0 ? VU_OK : rc;
        }
        kb = (WJBuf){0};
    }
    tmp.max = r->mem->max;
    uint32_t np = 1; const char **part = NULL, *self = c->t.name;
    if (c->parted) { if (!(part = (const char **)qr_get(r, (uint64_t)c->t.b->nt * sizeof *part))) return MQ_BIG(); np = 0; for (uint32_t k = 0; k < c->t.b->nt; k++) { VrTab *y = &c->t.b->t[k]; if (y->parent == c->t.t->no && !vr_head(r->d->was, y, r->err, r->errlen)) part[np++] = y->name; } }
    for (uint32_t p = 0; p < np && !rc; p++) {
        r->err[0] = 0;
        if ((rc = rg_need(r->d, r->d->use, self, RG_SELECT, r->err, r->errlen))) break;
        if (version) { if (c->parted) { rc = MQ_NO(VU_E_UNSUPPORTED, "old versions of a partitioned collection are not read"); break; } char *a = vdb_address(r->d->file, r->d->use, self); s = w5set_open_at(a, 2, version, r->err, r->errlen); free(a); if (!s) { rc = vu_classify(0, r->err); break; } }
        else if (!(s = vdb_table(r->d, part ? part[p] : self, r->err, r->errlen))) { if (r->err[0]) rc = vu_classify(0, r->err); continue; }      /* else: no rows */
        int64_t ci = w5set_find_name(s, (const uint8_t *)"_id", 3), cd = w5set_find_name(s, (const uint8_t *)"doc", 3); uint64_t rows = w5set_rows(s);
        if (ci < 0 || cd < 0) rc = MQ_NO(VU_E_SCHEMA, "the columns of '%s' are gone", c->name);
        uint32_t col[2] = {(uint32_t)ci, (uint32_t)cd}; uint8_t *ok = (uint8_t *)edit_xmalloc(4096);
        for (uint64_t a = 0; a < rows && !rc; a += 4096) {
            uint64_t n = rows - a < 4096 ? rows - a : 4096, any = 0, o1 = 0, o2 = 0, lo = n, hi = 0; W5Val v[2]; XVal x, y; int both = !idf && !wanted;
            memset(v, 0, sizeof v);
            if ((rc = qr_stop(r))) break;
            if (w5set_read_columns(s, col, both ? 2 : 1, a, n, 1, v, r->err, r->errlen)) { rc = vu_classify(0, r->err); break; }
            memset(ok, 1, (size_t)n);
            q->m = &tmp;
            if (!both) {                                              /* first by _id alone: most documents are then never read */
                for (uint64_t k = 0; k < n && !rc; k++) {
                    MV id; if ((rc = qx_cell(r, &tmp, &v[0], k, &o1, &x))) break;
                    if (!mv_fast(x.v.p, x.n, &id)) { if ((rc = mv_parse(q, x.v.p, x.n, &id))) break; }
                    else if (!wanted && simple) { ok[k] = !mv_cmp(&id, eq) || (c->ned && mc_ed(c, a + k)); if (ok[k]) { any++; hi = k; if (lo == n) lo = k; } continue; }
                    if (wanted) { kb.n = 0; mv_key(&kb, &id); ok[k] = w5map_get(wanted, kb.p, kb.n) >= 0; }
                    else { MV d = mv(M_OBJ); MV i1 = id; i1.k = "_id"; i1.kn = 3; d.u.v = &i1; d.n = 1; int hit = mm_doc(q, &d, &only); if (hit < 0) rc = VU_E_ARG; ok[k] = hit > 0; }
                    if (c->ned && mc_ed(c, a + k)) ok[k] = 1;
                    any += ok[k]; if (ok[k]) { hi = k; if (lo == n) lo = k; } xm_clear(&tmp);
                }
                o1 = 0;
                if (v[0].kind == W5V_ARRAY) { lo = 0; hi = n - 1; }     /* its cells are found one after the other */
                if (!rc && any && w5set_read_columns(s, col + 1, 1, a + lo, hi - lo + 1, 1, v + 1, r->err, r->errlen)) rc = vu_classify(0, r->err);      /* from the first hit to the last */
            } else { any = 1; lo = 0; hi = n - 1; }
            for (uint64_t k = lo; k <= hi && !rc && any; k++) {
                MRow *e;
                if ((rc = qx_cell(r, &tmp, &v[0], k, &o1, &x)) || (rc = qx_cell(r, &tmp, &v[1], k - lo, &o2, &y))) break;
                if (!ok[k]) continue;
                if ((e = mc_ed(c, a + k))) { q->m = keep; rc = mc_give(c, f, e, take, own); q->m = &tmp; continue; }
                MV id; MRow w; memset(&w, 0, sizeof w); w.no = a + k;
                if ((rc = mv_id(q, x.v.p, x.n, &id)) || (rc = mc_join(q, &id, (const char *)y.v.p, y.n, &w.doc))) break;
                if (c->nold && !version) {
                    int old; if ((rc = mc_old(c, &w.doc, &old))) break;
                    if (old && c->tidy) { MRow *z = (MRow *)xm_get(keep, sizeof *z); if (!z) { rc = MQ_BIG(); break; } memset(z, 0, sizeof *z); z->no = a + k; z->st = 2; q->m = keep; rc = mc_edit(c, z); q->m = &tmp; }
                    if (old || c->only_old) { xm_clear(&tmp); continue; }
                }
                q->pos = -1; int hit = f ? mm_doc(q, &w.doc, f) : 1;
                if (hit < 0) { rc = VU_E_ARG; break; }
                if (hit) {                                            /* once more, where it stays */
                    MRow *z = (MRow *)xm_get(keep, sizeof *z); int64_t pos = q->pos; q->m = keep;
                    if (!z) rc = MQ_BIG(); else { memset(z, 0, sizeof *z); z->no = a + k; if (!(rc = mv_id(q, x.v.p, x.n, &id)) && !(rc = mc_join(q, &id, (const char *)y.v.p, y.n, &z->doc))) { q->pos = pos; rc = take(own, z); } }
                    q->m = &tmp;
                }
                xm_clear(&tmp);
            }
            w5v_free(&v[0]); w5v_free(&v[1]); xm_clear(&tmp); q->m = keep;
        }
        free(ok); w5set_close(s);
    }
    q->m = keep; xm_free(&tmp); free(kb.p);
    for (uint64_t k = 0; k < c->ned && !rc && !version; k++) if (c->ed[k]->st == 3) rc = mc_give(c, f, c->ed[k], take, own);
    return rc > 0 ? VU_OK : rc;
}
typedef struct { MColl *c; MRow **w; uint64_t n, cap, most; int64_t *pos; } MTake;
static int mt_all(void *own, MRow *w) {
    MTake *t = (MTake *)own; MQ *q = t->c->q;
    if (t->n == t->cap) { uint64_t n = t->cap ? 2 * t->cap : 16; MRow **e = (MRow **)xm_get(q->m, n * sizeof *e); int64_t *p = (int64_t *)xm_get(q->m, n * 8); if (!e || !p) return MQ_BIG(); if (t->n) { memcpy(e, t->w, (size_t)t->n * sizeof *e); memcpy(p, t->pos, (size_t)t->n * 8); } t->w = e; t->pos = p; t->cap = n; }
    t->pos[t->n] = q->pos; t->w[t->n++] = w;
    return t->n >= t->most;
}
static int mt_count(void *own, MRow *w) { MTake *t = (MTake *)own; (void)w; return ++t->n >= t->most; }
static int mt_pre(void *own, MRow *w) { MColl *c = (MColl *)own; MQ *q = c->q; if (c->npre == c->precap) { uint64_t n = c->precap ? 2 * c->precap : 16; MRow **e = (MRow **)xm_get(q->m, n * sizeof *e); if (!e) return MQ_BIG(); if (c->npre) memcpy(e, c->pre, (size_t)c->npre * sizeof *e); c->pre = e; c->precap = n; } c->pre[c->npre++] = w; return 0; }
/* the rows that many statements name by _id, in one pass */
static int mc_fetch(MColl *c, const MV *list, const char *key) {
    WJBuf b = {0}; uint32_t n = 0; int rc;
    for (uint32_t k = 0; k < list->n; k++) { const MV *f = mv_at(&list->u.v[k], key), *id = mc_id_eq(f); if (id) { b.n = 0; mv_key(&b, id); w5map_put(&c->want, b.p, b.n, NULL); n++; } }
    free(b.p);
    if (n < 2) return VU_OK;
    if (!(rc = mc_scan(c, NULL, &c->want, 0, mt_pre, c))) c->fetched = 1;
    return rc;
}
static int mc_docs(MQ *q, const char *name, const MV *f, uint64_t most, uint64_t version, MDocs *o) {      /* a collection that does not exist is empty */
    MColl c; MTake t; int rc = mc_tab(q, name, &c); memset(&t, 0, sizeof t); t.c = &c; t.most = most;
    if (rc == VU_E_NOTFOUND) { mc_done(&c); q->r->err[0] = 0; vt_code = 0; rc = version ? 0 : mx_view(q, name, f, most, o); return rc < 0 ? rc : VU_OK; }
    if (!rc) rc = mc_scan(&c, f, NULL, version, mt_all, &t);
    mc_done(&c);
    if (rc) return rc;
    if (!(o->v = mv_list(q, t.n))) return MQ_BIG();
    for (uint64_t k = 0; k < t.n; k++) o->v[k] = t.w[k]->doc;
    o->n = o->cap = t.n;
    return VU_OK;
}

/* ---- keys that may be there only once */

typedef struct { W5Map m; uint32_t *who; uint64_t cap; WJBuf b; } MKeys;
typedef struct { MColl *c; MRow **w; uint64_t n; int id; MKeys *k; int64_t bad; uint32_t which; W5Map has; uint64_t *hit, nhit; uint32_t *by; } MUniqAll;      /* id: _id too. has: rows of the file among w. hit, by: when an old row was seen with key e, 0: never, and in which index */
static int mk_add(MQ *q, const MUniq *u, const MV *doc, uint32_t at, WJBuf *out, uint64_t **ends, uint32_t *n) {      /* the keys of a document in one index, a list gives many */
    MV part[32]; int any = 0, many = -1;
    *n = 0;
    if (u->key.n > 32) return MQ_NO(VU_E_LIMIT, "an index has 32 fields at most");
    if (u->partial.t == M_OBJ) { int hit = mm_doc(q, doc, &u->partial); if (hit <= 0) return hit < 0 ? VU_E_ARG : VU_OK; }
    for (uint32_t k = 0; k < u->key.n; k++) { int rc = me_path(q, doc, u->key.u.v[k].k, &part[k]); if (rc) return rc; if (part[k].t != M_GONE) any = 1; else part[k].t = M_NULL; if (part[k].t == M_ARR && part[k].n) { if (many >= 0) return MQ_NO(VU_E_DATA, "cannot index parallel arrays"); many = (int)k; } }
    if (u->sparse && !any) return VU_OK;
    uint32_t c = many < 0 ? 1 : part[many].n;
    if (!(*ends = (uint64_t *)xm_get(q->m, ((uint64_t)c + 1) * 8))) return MQ_BIG();
    out->n = 0;
    for (uint32_t z = 0; z < c; z++) { wjb_put(out, &at, 4); for (uint32_t k = 0; k < u->key.n; k++) mv_key(out, (int)k == many ? &part[k].u.v[z] : &part[k]); (*ends)[(*n)++] = out->n; }
    return VU_OK;
}
static int mk_keys(MUniqAll *a, const MV *doc, uint32_t z, uint64_t **ends, uint32_t *n) {      /* of a document in index z, 0: its _id. *ends has room for one */
    MKeys *k = a->k;
    if (z) return mk_add(a->c->q, &a->c->u[z - 1], doc, z, &k->b, ends, n);
    k->b.n = 0; wjb_put(&k->b, &z, 4); mv_key(&k->b, mv_at(doc, "_id")); **ends = k->b.n; *n = 1;
    return VU_OK;
}
static int mk_seen(MUniqAll *a, const MV *doc) {                     /* an old row: which keys of the new ones does it have? */
    int rc = VU_OK;
    for (uint32_t z = a->id ? 0 : 1; z <= a->c->nu; z++) {
        uint64_t one, *ends = &one, from = 0; uint32_t n = 0;
        if ((rc = mk_keys(a, doc, z, &ends, &n))) return rc;
        for (uint32_t y = 0; y < n; from = ends[y++]) { const int64_t e = w5map_get(&a->k->m, a->k->b.p + from, ends[y] - from); if (e >= 0 && !a->hit[e]) { a->hit[e] = ++a->nhit; a->by[e] = z; } }
    }
    return rc;
}
static int mk_row(MUniqAll *a, const MV *doc, uint32_t who, int put) {      /* put: a new one, else: is it in the way? */
    MQ *q = a->c->q; MKeys *k = a->k; int rc;
    for (uint32_t z = a->id ? 0 : 1; z <= a->c->nu; z++) {
        uint64_t one, *ends = &one, from = 0; uint32_t n = 0;
        if (!z) { k->b.n = 0; wjb_put(&k->b, &z, 4); mv_key(&k->b, mv_at(doc, "_id")); one = k->b.n; n = 1; }
        else if ((rc = mk_add(q, &a->c->u[z - 1], doc, z, &k->b, &ends, &n))) return rc;
        for (uint32_t y = 0; y < n; from = ends[y++]) {
            if (!put) { int64_t e = w5map_get(&k->m, k->b.p + from, ends[y] - from); if (e >= 0 && (a->bad < 0 || k->who[e] < a->bad)) { a->bad = k->who[e]; a->which = z; } continue; }
            int new = 0; uint64_t e = w5map_put(&k->m, k->b.p + from, ends[y] - from, &new);
            if (new) { if (e >= k->cap) { k->cap = k->cap ? 2 * k->cap : 64; k->who = (uint32_t *)conv_xrealloc(k->who, k->cap * 4); } k->who[e] = who; }
            else if (k->who[e] != who && (a->bad < 0 || who < a->bad)) { a->bad = who; a->which = z; }
        }
    }
    return VU_OK;
}
static int mk_old(void *own, MRow *w) {
    MUniqAll *a = (MUniqAll *)own;
    if (w->mine || (w->st != 3 && a->has.n && w5map_get(&a->has, &w->no, 8) >= 0)) return 0;      /* one of the rows that are tested */
    return a->hit ? mk_seen(a, &w->doc) : mk_row(a, &w->doc, 0, 0);
}
static int mk_scan(MUniqAll *a) {                                    /* every other row */
    MColl *c = a->c; int rc = VU_OK; const int tidy = c->tidy; c->tidy = !c->parted;      /* a document past its time gives its key free */
    for (uint64_t z = 0; z < a->n; z++) { a->w[z]->mine = 1; if (a->w[z]->st != 3) w5map_put(&a->has, &a->w[z]->no, 8, NULL); }
    if (c->nu) rc = mc_scan(c, NULL, NULL, 0, mk_old, a);
    else if (a->id) {                                                 /* only _id: the documents need not be read */
        W5Map m; w5map_init(&m); WJBuf b = {0};
        for (uint64_t z = 0; z < a->n; z++) { b.n = 0; mv_key(&b, mv_at(&a->w[z]->doc, "_id")); w5map_put(&m, b.p, b.n, NULL); }
        rc = mc_scan(c, NULL, &m, 0, mk_old, a);
        w5map_free(&m); free(b.p);
    }
    for (uint64_t z = 0; z < a->n; z++) a->w[z]->mine = 0;
    c->tidy = tidy;
    return rc;
}
/* bad: the first of these rows whose key another row, or one before it, has already; -1: none. ids: the texts of all _id are enough */
static int mc_unique(MColl *c, MRow **w, uint64_t n, int id, int64_t *bad, uint32_t *which) {
    MKeys k; MUniqAll a; int rc = VU_OK; memset(&k, 0, sizeof k); w5map_init(&k.m);
    memset(&a, 0, sizeof a); a.c = c; a.w = w; a.n = n; a.id = id; a.k = &k; a.bad = -1; w5map_init(&a.has);
    for (uint64_t z = 0; z < n && !rc; z++) if (w[z]->st != 2) rc = mk_row(&a, &w[z]->doc, (uint32_t)z, 1);
    if (!rc) rc = mk_scan(&a);
    w5map_free(&k.m); w5map_free(&a.has); free(k.who); free(k.b.p);
    *bad = a.bad; *which = a.which;
    return rc;
}
/* the same for all of them in one pass: why[z] is 0, or 1 + the index in which new row z meets another one. Rows that are refused do not stand in the way of later ones */
static int mc_unique_all(MColl *c, MRow **w, uint64_t n, int id, uint32_t *why) {
    MKeys k; MUniqAll a; int rc = VU_OK; memset(&k, 0, sizeof k); w5map_init(&k.m);
    memset(&a, 0, sizeof a); a.c = c; a.w = w; a.n = n; a.id = id; a.k = &k; a.bad = -1; w5map_init(&a.has);
    for (uint64_t z = 0; z < n && !rc; z++) rc = mk_row(&a, &w[z]->doc, (uint32_t)z, 1);
    a.hit = (uint64_t *)edit_xcalloc((size_t)(k.m.n + 1) * 8); a.by = (uint32_t *)edit_xcalloc((size_t)(k.m.n + 1) * 4);
    if (!rc) rc = mk_scan(&a);
    for (uint64_t e = 0; e < k.m.n; e++) k.who[e] = UINT32_MAX;      /* from here on: the row that was taken with this key */
    for (uint64_t z = 0; z < n && !rc; z++) {
        why[z] = 0;
        uint64_t first = UINT64_MAX;
        for (int put = 0; put < 2 && !rc && !why[z]; put++) for (uint32_t x = id ? 0 : 1; x <= c->nu && !rc; x++) {
            uint64_t one, *ends = &one, from = 0; uint32_t m = 0;
            if ((rc = mk_keys(&a, &w[z]->doc, x, &ends, &m))) break;
            for (uint32_t y = 0; y < m; from = ends[y++]) {
                const int64_t e = w5map_get(&k.m, k.b.p + from, ends[y] - from);
                if (e < 0) continue;
                if (put) { k.who[e] = (uint32_t)z; continue; }
                if (k.who[e] != UINT32_MAX) { if (first) { first = 0; why[z] = x + 1; } }      /* another new one comes before those in the file */
                else if (a.hit[e] && a.hit[e] < first) { first = a.hit[e]; why[z] = a.by[e] + 1; }
            }
        }
    }
    w5map_free(&k.m); w5map_free(&a.has); free(k.who); free(k.b.p); free(a.hit); free(a.by);
    return rc;
}
static int mc_twice(MQ *q, const MColl *c, uint32_t which, const MV *doc) {      /* which key, and its value */
    WJBuf b = {0}; vu_f(&b, "duplicate key: collection %s.%s, index %s: { ", q->r->d->use, c->name, which ? c->u[which - 1].name : "_id_");
    static const char *const id[] = {"_id"}; uint32_t n = which ? c->u[which - 1].key.n : 1;
    for (uint32_t k = 0; k < n; k++) { MV v; const char *p = which ? c->u[which - 1].key.u.v[k].k : id[0]; if (k) vu_s(&b, ", "); vu_f(&b, "%.200s: ", p); MV t; if (!me_path(q, doc, p, &v)) { if ((v.t >= M_INT && v.t <= M_DEC) || v.t == M_OID) { if (!me_text(q, &v, &t)) wjb_put(&b, t.u.s, t.n); } else mv_put(&b, &v); } }
    vu_s(&b, " }"); wjb_put(&b, "", 1);
    int rc = MQ_NO(VU_E_EXISTS, "%.400s", (const char *)b.p); free(b.p);
    return rc;
}

/* ---- writing */

#include "age.c"

static int mc_check(MColl *c, const MV *doc) {                       /* the validator */
    MQ *q = c->q; const MV *v = mv_at(&c->app, "validator"); int hit;
    if (v && v->t == M_OBJ && v->n) { if ((hit = mm_doc(q, doc, v)) < 0) return VU_E_ARG; if (!hit) return MQ_NO(VU_E_DATA, "Document failed validation"); }
    return mc_fits(c, doc);
}
static int mc_text(MQ *q, const MV *v, int no_id, XVal *o) {
    WJBuf b = {0}; MV w = *v;
    if (no_id) { if (!(w.u.v = mv_list(q, v->n))) return MQ_BIG(); w.n = 0; for (uint32_t k = 0; k < v->n; k++) if (!mv_is(&v->u.v[k], "_id")) w.u.v[w.n++] = v->u.v[k]; }
    mv_put(&b, &w);
    if (b.n > (64u << 20)) { free(b.p); return MQ_NO(VU_E_LIMIT, "a document can have 64 MiB"); }
    *o = xv_bytes(no_id ? XV_JSON : XV_TEXT, mv_dup(q, b.p, b.n), b.n); free(b.p);
    return o->v.p ? VU_OK : MQ_BIG();
}
static int mc_byno(const void *a, const void *b) { uint64_t x = (*(MRow *const *)a)->no, y = (*(MRow *const *)b)->no; return (x > y) - (x < y); }
static int mc_may(const MColl *c, uint32_t need) { QRun *r = c->q->r; return rg_need(r->d, r->d->use, c->name, need, r->err, r->errlen); }
static int mc_write_go(MColl *c, const QCmd *kc);
static int mc_write(MColl *c, const QCmd *kc) { Vdb *d = c->q->r->d; d->sys++; const int rc = mc_write_go(c, kc); d->sys--; return rc; }      /* what the command may do was asked where it was collected; old documents go with the writes of anybody */
static int mc_write_go(MColl *c, const QCmd *kc) {                   /* what was collected, as one change */
    MQ *q = c->q; QRun *r = q->r; int rc = VU_OK; W5Op op[3]; uint32_t no = 0; uint64_t n[4] = {0}; W5In in[3]; W5Keep keep = {0};
    if (!c->ned) return VU_OK;
    if ((rc = mc_tidy(c))) return rc;
    if (c->parted) for (uint64_t k = 0; k < c->ned; k++) if (c->ed[k]->st != 3) return MQ_NO(VU_E_UNSUPPORTED, "documents of a partitioned collection are not changed by commands");
    XVal *id = (XVal *)xm_get(q->m, c->ned * sizeof *id + 1), *up = (XVal *)xm_get(q->m, c->ned * sizeof *up + 1), *add = (XVal *)xm_get(q->m, c->ned * sizeof *add + 1); uint64_t *ur = (uint64_t *)xm_get(q->m, c->ned * 8 + 8), *dr = (uint64_t *)xm_get(q->m, c->ned * 8 + 8); MRow **e = (MRow **)xm_get(q->m, c->ned * sizeof *e + 1);
    if (!id || !up || !add || !ur || !dr || !e) return MQ_BIG();
    uint64_t m = 0; memset(op, 0, sizeof op);
    for (uint64_t k = 0; k < c->ned; k++) if (c->ed[k]->st != 3) e[m++] = c->ed[k];
    if (m) qsort(e, (size_t)m, sizeof *e, mc_byno);
    for (uint64_t k = 0; k < c->ned; k++) if (c->ed[k]->st == 3) e[m++] = c->ed[k];
    for (uint64_t k = 0; k < m && !rc; k++) {
        if (e[k]->st == 1) { ur[n[1]] = e[k]->no; rc = mc_text(q, &e[k]->doc, 1, &up[n[1]++]); }
        else if (e[k]->st == 2) { if (e[k]->no < UINT64_MAX / 2) dr[n[2]++] = e[k]->no; }
        else if (e[k]->st == 3) { if (!(rc = mc_text(q, mv_at(&e[k]->doc, "_id"), 0, &id[n[3]]))) rc = mc_text(q, &e[k]->doc, 1, &add[n[3]]); n[3]++; }
    }
    if (!rc && n[1] && !(rc = qw_in(r, &c->t, (uint32_t)c->at_doc, up, 1, n[1], &in[0], &keep))) { op[no].op = W5OP_UPDATE; op[no].rows = ur; op[no].nrows = n[1]; op[no].in = in; op[no++].ncols = 1; }
    if (!rc && n[2]) { op[no].op = W5OP_DELETE; op[no].rows = dr; op[no++].nrows = n[2]; }
    if (!rc && n[3] && !(rc = qw_in(r, &c->t, (uint32_t)c->at_id, id, 1, n[3], &in[1], &keep)) && !(rc = qw_in(r, &c->t, (uint32_t)c->at_doc, add, 1, n[3], &in[2], &keep))) { op[no].op = W5OP_APPEND; op[no].in = in + 1; op[no++].ncols = 2; }
    const int flow = c->tidy && c->t.ru->flow;
    const uint32_t mark = r->d->nev;
    if (!rc && no) rc = qw_send(r, kc, c->t.db, c->t.name, op, no);
    w5b_keep_free(&keep);
    if (!rc) rc = tg_flush(r->d, mark, r->err, r->errlen); else tg_drop(r->d, mark);
    if (!rc && flow) {                                                /* what is old in the log of changes goes with the writes of others */
        MColl l; rc = mc_tab(q, FL_LOG, &l); l.tidy = 1;
        if (rc == VU_E_NOTFOUND) { rc = VU_OK; r->err[0] = 0; vt_code = 0; } else if (!rc && !(rc = mc_sweep(&l))) rc = mc_write(&l, kc);
        mc_done(&l);
    }
    return rc;
}
static int mc_new_id(MQ *q, MV *o) {                                 /* seconds, five random bytes of this process, a counter */
    static __thread uint8_t mine[8]; static __thread uint32_t count; static __thread int ready; char h[25]; uint32_t t = (uint32_t)(q->now / 1000);
    if (!ready || !(count & 0xffff)) { if (v9_random_bytes(mine, 8)) return MQ_NO(VU_E_OTHER, "no random numbers"); if (!ready) count = (uint32_t)mine[5] << 8 | mine[6]; ready = 1; }
    count++;
    snprintf(h, sizeof h, "%08x%02x%02x%02x%02x%02x%06x", t, mine[0], mine[1], mine[2], mine[3], mine[4], count & 0xffffff);
    *o = mv_s(mv_dup(q, h, 24), 24); o->t = M_OID;
    return o->u.s ? VU_OK : MQ_BIG();
}
static int mc_first_id(MQ *q, MV *doc) {                             /* a document gets its _id, and it stands first */
    MV *w = mv_at(doc, "_id"), id; int rc;
    if (!w) { if ((rc = mc_new_id(q, &id))) return rc; } else { id = *w; mv_drop(doc, w); }
    if (id.t == M_ARR || id.t == M_RE) return MQ_NO(VU_E_ARG, "The '_id' value cannot be of type %s", mv_type(&id));
    if (!mv_add(q, doc, NULL, 0)) return MQ_BIG();
    memmove(doc->u.v + 1, doc->u.v, (doc->n - 1) * sizeof(MV));
    id.k = "_id"; id.kn = 3; doc->u.v[0] = id;
    return VU_OK;
}
typedef struct { MV errs; int ordered, stop; } MErrs;
static int mc_said(MQ *q, MErrs *e, uint32_t at, int rc) {           /* a statement failed: the answer says so, the command goes on */
    int code = rc == VU_E_EXISTS ? 11000 : rc == VU_E_DATA && !strcmp(q->r->err, "Document failed validation") ? 121 : rc == VU_E_ARG ? 9 : rc == VU_E_DATA ? 2 : 0;
    if (!code || !q->r->d->use) return rc;
    MV x = mv(M_OBJ); if (!mv_setz(q, &x, "index", mv_i(at)) || !mv_setz(q, &x, "code", mv_i(code)) || !mv_setz(q, &x, "errmsg", mv_z(mv_dup(q, q->r->err, strlen(q->r->err)))) || !mv_push(q, &e->errs, x)) return MQ_BIG();
    q->r->err[0] = 0; e->stop = e->ordered;
    return VU_OK;
}
static const char *mc_name(MQ *q, const MV *v) { if (v->t != M_STR || !v->n || strlen(v->u.s) != v->n) { MQ_NO(VU_E_ARG, "collection name has invalid type %s", mv_type(v)); return NULL; } return v->u.s; }
static int mc_make(MQ *q, const char *name, const MV *app) {         /* outside of a transaction */
    WJBuf view = {0}; int bad = qm_note(q->r, "views", name, NULL, 0, 0, &view); const int is = view.n != 0; free(view.p); if (bad) return bad;
    if (is) return MQ_NO(VU_E_UNSUPPORTED, "'%s' is a view: nothing is written to it", name);
    QRun *r = q->r; VuField f[2]; VuBuild b[2]; W5In in[2]; W5Keep keep = {0}; WJBuf body = {0};
    memset(f, 0, sizeof f); memset(b, 0, sizeof b); memset(in, 0, sizeof in);
    f[0].name = (char *)(uintptr_t)"_id"; f[0].name_len = 3; strcpy(f[0].type, "text"); f[1].name = (char *)(uintptr_t)"doc"; f[1].name_len = 3; strcpy(f[1].type, "json");
    for (int k = 0; k < 2; k++) vu_build_done(&b[k], &f[k], &in[k], &keep);
    vu_s(&body, "{\"columns\":{\"_id\":{\"not_null\":true,\"as\":\"extjson\"}},\"key\":[\"_id\"]");
    if (app && app->n) { vu_s(&body, ",\"app\":"); mv_put(&body, app); }
    vu_s(&body, "}");
    VdbTable t; memset(&t, 0, sizeof t); t.name = name; t.cols = in; t.ncols = 2;
    t.block.form = VDB_NOSQL; t.block.outer = VDB_STREAM; t.block.inner = VDB_BOTH; t.block.body = (char *)body.p; t.block.len = body.n;
    int rc = vdb_create(r->d, &t, r->err, r->errlen);
    w5b_keep_free(&keep); free(body.p);
    return rc;
}
/* a collection has rules that need all documents: then nobody else may write meanwhile */
static int mc_lock(MColl *c, int *again) {
    MQ *q = c->q; Vdb *d = q->r->d;
    c->tidy = !c->parted && (d->now || *again >= 0);                 /* in a transaction of several commands another writer could be in the way of it */
    if ((!c->nu && ((!c->most && !c->many) || *again < 0)) || d->now) return VU_OK;
    if (*again >= 0) { *again = 2; return MQ_NO(VU_E_CONFLICT, "once more, with the lock"); }
    return MQ_NO(VU_E_UNSUPPORTED, "'%s' has a unique index: a transaction that writes to it has to begin with {startTransaction: 1, immediate: true}", c->name);
}
static int mc_insert(MQ *q, MColl *c, const MV *docs, int ordered, MV *o) {
    MErrs e = {mv(M_ARR), ordered, 0}; int rc = VU_OK; uint32_t n = 0, done = 0; MRow **w = (MRow **)xm_get(q->m, (uint64_t)docs->n * sizeof *w + 1); uint32_t *at = (uint32_t *)xm_get(q->m, (uint64_t)docs->n * 4 + 4); int any = 0;
    if (!w || !at) return MQ_BIG();
    for (uint32_t k = 0; k < docs->n && !e.stop; k++) {
        MRow *x = (MRow *)xm_get(q->m, sizeof *x); if (!x) return MQ_BIG();
        memset(x, 0, sizeof *x); x->st = 3;
        if (!k && (rc = mc_may(c, RG_INSERT))) return rc;
        if (docs->u.v[k].t != M_OBJ) return MQ_NO(VU_E_ARG, "documents: entry %u is no object", k);
        if ((rc = mv_copy(q, &docs->u.v[k], &x->doc))) return rc;
        x->doc.k = NULL; x->doc.kn = 0; any |= mv_at(&x->doc, "_id") != NULL;
        if ((rc = mc_first_id(q, &x->doc)) || (rc = mc_check(c, &x->doc))) { if ((rc = mc_said(q, &e, k, rc))) return rc; continue; }
        at[n] = k; w[n++] = x;
    }
    if (n && (any || c->nu)) {                                       /* those that are there already, and the later ones of the others */
        uint32_t *why = (uint32_t *)xm_get(q->m, (uint64_t)n * 4), left = 0; MV all = mv(M_ARR); uint32_t p = 0;
        if (!why) return MQ_BIG();
        q->r->d->sys++; rc = mc_unique_all(c, w, n, any, why); q->r->d->sys--; if (rc) return rc;      /* that a key is there already is said to whoever may add one */
        for (uint32_t k = 0; k < n; k++) {
            if (!why[k]) { w[left] = w[k]; at[left++] = at[k]; continue; }
            MErrs mine = {mv(M_ARR), ordered, 0};
            mc_twice(q, c, why[k] - 1, &w[k]->doc);
            if ((rc = mc_said(q, &mine, at[k], VU_E_EXISTS))) return rc;
            for (; p < e.errs.n && mv_at(&e.errs.u.v[p], "index")->u.i < at[k]; p++) if (!mv_push(q, &all, e.errs.u.v[p])) return MQ_BIG();      /* in the order of the documents */
            if (!mv_push(q, &all, mine.errs.u.v[0])) return MQ_BIG();
            if (ordered) { p = e.errs.n; break; }
        }
        for (; p < e.errs.n; p++) if (!mv_push(q, &all, e.errs.u.v[p])) return MQ_BIG();
        if (all.n) e.errs = all;
        n = left;
    }
    for (; done < n; done++) if ((rc = mc_edit(c, w[done]))) return rc;
    if (!mv_setz(q, o, "n", mv_i(n)) || (e.errs.n && !mv_setz(q, o, "writeErrors", e.errs))) return MQ_BIG();
    return VU_OK;
}
static int mc_same(const MV *a, const MV *b) { WJBuf x = {0}, y = {0}; mv_put(&x, a); mv_put(&y, b); int s = x.n == y.n && !memcmp(x.p, y.p, x.n); free(x.p); free(y.p); return s; }
typedef struct { uint64_t hit, changed; MV before, after, id; int made; } MDid;
static int mc_update(MColl *c, const MV *f, const MV *up, const MV *filters, const MV *sort, int multi, int upsert, MDid *did) {
    MQ *q = c->q; int rc; MTake t; memset(&t, 0, sizeof t); memset(did, 0, sizeof *did);
    if (up->t != M_OBJ && up->t != M_ARR) return MQ_NO(VU_E_ARG, "Update argument must be either an object or an array");
    if (multi && up->t == M_OBJ && (!up->n || *up->u.v[0].k != '$')) return MQ_NO(VU_E_ARG, "multi update is not supported for replacement-style update");
    if (filters && filters->t != M_ARR) return MQ_NO(VU_E_ARG, "arrayFilters has to be an array");
    t.c = c; t.most = multi || sort ? UINT64_MAX : 1;
    if ((rc = mc_may(c, RG_UPDATE)) || (rc = mc_scan(c, f, NULL, 0, mt_all, &t))) return rc;
    if (sort && t.n > 1) { uint64_t best = 0; me_by = sort->u.v; me_nby = sort->n; for (uint64_t k = 1; k < t.n; k++) if (me_order(&t.w[k]->doc, &t.w[best]->doc) < 0) best = k; t.w[0] = t.w[best]; t.pos[0] = t.pos[best]; t.n = 1; }
    MRow **w = (MRow **)xm_get(q->m, (t.n + 1) * sizeof *w); uint64_t n = 0; if (!w) return MQ_BIG();
    did->hit = t.n;
    for (uint64_t k = 0; k < t.n; k++) {
        MRow *x = (MRow *)xm_get(q->m, sizeof *x); if (!x) return MQ_BIG();
        *x = *t.w[k];
        if (!(k & 1023) && (rc = qr_stop(q->r))) return rc;
        if ((rc = mv_copy(q, &t.w[k]->doc, &x->doc)) || (rc = mu_apply(q, &x->doc, up, filters, t.pos[k], 0))) return rc;
        if (!k) { did->before = t.w[k]->doc; did->after = x->doc; }
        if (mc_same(&x->doc, &t.w[k]->doc)) continue;
        if ((rc = mc_check(c, &x->doc))) return rc;
        if (!x->st) x->st = 1;
        w[n++] = x;
    }
    if (!t.n && upsert) {
        if ((rc = mc_may(c, RG_INSERT))) return rc;
        MRow *x = (MRow *)xm_get(q->m, sizeof *x); if (!x) return MQ_BIG();
        memset(x, 0, sizeof *x); x->st = 3; x->doc = mv(M_OBJ);
        int ops = up->t == M_ARR || (up->n && *up->u.v[0].k == '$');
        if (ops) rc = mu_seed(q, f, &x->doc);
        else { const MV *id = mc_id_eq(f); if (id && !mv_at(up, "_id") && !mv_setz(q, &x->doc, "_id", *id)) rc = MQ_BIG(); }
        if (rc || (rc = mu_apply(q, &x->doc, up, filters, -1, 1)) || (rc = mc_first_id(q, &x->doc)) || (rc = mc_check(c, &x->doc))) return rc;
        w[n++] = x; did->made = 1; did->id = x->doc.u.v[0]; did->after = x->doc;
    }
    if (n && (c->nu || did->made)) { int64_t bad; uint32_t which; if ((rc = mc_unique(c, w, n, did->made, &bad, &which))) return rc; if (bad >= 0) return mc_twice(q, c, which, &w[bad]->doc); }
    for (uint64_t k = 0; k < n; k++) if ((rc = mc_edit(c, w[k]))) return rc;
    did->changed = did->made ? 0 : n;
    return VU_OK;
}
static int mc_remove(MColl *c, const MV *f, const MV *sort, int one, MDid *did) {
    MQ *q = c->q; MTake t; int rc; memset(&t, 0, sizeof t); memset(did, 0, sizeof *did); t.c = c; t.most = one && !sort ? 1 : UINT64_MAX;
    if ((rc = mc_may(c, RG_DELETE)) || (rc = mc_scan(c, f, NULL, 0, mt_all, &t))) return rc;
    if (sort && t.n > 1) { uint64_t best = 0; me_by = sort->u.v; me_nby = sort->n; for (uint64_t k = 1; k < t.n; k++) if (me_order(&t.w[k]->doc, &t.w[best]->doc) < 0) best = k; t.w[0] = t.w[best]; }
    if (one && t.n > 1) t.n = 1;
    for (uint64_t k = 0; k < t.n; k++) { MRow *x = (MRow *)xm_get(q->m, sizeof *x); if (!x) return MQ_BIG(); *x = *t.w[k]; if (!k) did->before = x->doc; x->st = 2; if ((rc = mc_edit(c, x))) return rc; }
    did->hit = did->changed = t.n;
    return VU_OK;
}

/* ---- answers */

#define MO_SET(key, val) do { if (!mv_setz(q, o, (key), (val))) return MQ_BIG(); } while (0)
static int mr_cursor(MQ *q, MV *o, const char *ns, const MV *v, uint64_t n) {      /* all of it in the first batch: a library has no reason to come back */
    MV c = mv(M_OBJ), b = mv(M_ARR); WJBuf s = {0}; if (n > UINT32_MAX) return MQ_BIG();
    b.u.v = (MV *)(uintptr_t)v; b.n = (uint32_t)n; vu_f(&s, "%s.%s", q->r->d->use ? q->r->d->use : "", ns);
    const char *z = mv_dup(q, s.p, s.n); free(s.p);
    if (!z || !mv_setz(q, &c, "firstBatch", b) || !mv_setz(q, &c, "id", mv_l(0)) || !mv_setz(q, &c, "ns", mv_z(z)) || !mv_setz(q, o, "cursor", c)) return MQ_BIG();
    return VU_OK;
}
static int mr_known(MQ *q, const MV *cmd, const char *const *k) {    /* nothing is accepted and silently ignored. "-x": allowed, and it changes nothing here */
    static const char *const all[] = {"$db", "lsid", "txnNumber", "autocommit", "startTransaction", "immediate", "$clusterTime", "$readPreference", "readConcern", "writeConcern", "comment", "maxTimeMS", "apiVersion", "apiStrict", "apiDeprecationErrors", "hint", "batchSize", "cursor", "allowDiskUse", "noCursorTimeout", "allowPartialResults", "singleBatch", "bypassDocumentValidation", NULL};
    for (uint32_t z = 1; z < cmd->n; z++) {
        const MV *f = &cmd->u.v[z]; int hit = 0;
        for (const char *const *a = all; *a && !hit; a++) hit = mv_is(f, *a);
        for (const char *const *a = k; a && *a && !hit; a++) hit = mv_is(f, *a);
        if (mv_is(f, "bypassDocumentValidation") && mv_true(f)) hit = 0;
        if (!hit) return MQ_NO(mv_is(f, "collation") && f->t == M_OBJ ? VU_E_UNSUPPORTED : VU_E_ARG, "BSON field '%.*s.%.*s' is an unknown field, or not supported.", (int)cmd->u.v[0].kn, cmd->u.v[0].k, (int)f->kn, f->k);
    }
    return VU_OK;
}
static int mr_whole(MQ *q, const MV *cmd, const char *k, uint64_t none, uint64_t *o) { const MV *v = mv_at(cmd, k); int64_t i; *o = none; if (!v || v->t == M_NULL) return VU_OK; if (!mv_whole(v, &i) || i < 0) return MQ_NO(VU_E_ARG, "'%s' has to be a whole number that is not negative", k); *o = (uint64_t)i; return VU_OK; }
static int mr_object(MQ *q, const MV *cmd, const char *k, const MV **o) { static const MV none = {.t = M_OBJ}; const MV *v = mv_at(cmd, k); *o = v && v->t != M_NULL ? v : &none; return (*o)->t == M_OBJ ? VU_OK : MQ_NO(VU_E_ARG, "'%s' has to be an object", k); }
static int mr_let(MQ *q, const MV *cmd) { const MV *l = mv_at(cmd, "let"); if (!l) return VU_OK; if (l->t != M_OBJ) return MQ_NO(VU_E_ARG, "let has to be an object"); MVar *w = (MVar *)xm_get(q->m, ((uint64_t)l->n + 1) * sizeof *w); if (!w) return MQ_BIG(); for (uint32_t k = 0; k < l->n; k++) { int rc = me_eval(q, &l->u.v[k], &w[k].v); if (rc) return rc; w[k].name = l->u.v[k].k; w[k].n = l->u.v[k].kn; w[k].up = q->vars; q->vars = &w[k]; } return VU_OK; }
static int mr_sort(MQ *q, const MV *s) { for (uint32_t k = 0; k < s->n; k++) if (!mv_num(&s->u.v[k]) || fabs(mv_d(&s->u.v[k])) != 1) return MQ_NO(VU_E_ARG, "$sort key ordering must be 1 (for ascending) or -1 (for descending)"); return VU_OK; }

/* ---- reading commands; a transaction is open */

static int mx_explain(MQ *q, const MV *cmd, MV *o);
static int mc_read(MQ *q, const MV *cmd, MV *o) {
    const MV *f, *s, *p, *c0 = &cmd->u.v[0]; int rc; uint64_t skip, most, ver; MDocs d = {0}; const char *name;
#define MC(s) mv_is(c0, s)
    if (MC("explain")) return mx_explain(q, cmd, o);
    if (MC("find")) {
        static const char *const k[] = {"filter", "sort", "projection", "skip", "limit", "let", "atVersion", NULL};
        if (!(name = mc_name(q, c0))) return VU_E_ARG;
        if ((rc = mr_known(q, cmd, k)) || (rc = mr_object(q, cmd, "filter", &f)) || (rc = mr_object(q, cmd, "sort", &s)) || (rc = mr_object(q, cmd, "projection", &p)) || (rc = mr_whole(q, cmd, "skip", 0, &skip)) || (rc = mr_whole(q, cmd, "limit", 0, &most)) || (rc = mr_whole(q, cmd, "atVersion", 0, &ver)) || (rc = mr_let(q, cmd)) || (rc = mr_sort(q, s))) return rc;
        if (!most) most = UINT64_MAX;
        uint64_t need = s->n || most > UINT64_MAX - skip ? UINT64_MAX : skip + most;
        if ((rc = mc_docs(q, name, f, need, ver, &d))) return rc;
        if (s->n) me_sort_top(d.v, d.n, s->u.v, s->n, most > UINT64_MAX - skip ? 0 : skip + most);
        if (skip > d.n) skip = d.n;
        d.v += skip; d.n -= skip; if (d.n > most) d.n = most;
        if (p->n) for (uint64_t z = 0; z < d.n; z++) { MV w; if ((rc = mp_find(q, &d.v[z], p, f, &w))) return rc; d.v[z] = w; }
        return mr_cursor(q, o, name, d.v, d.n);
    }
    if (MC("aggregate")) {
        static const char *const k[] = {"pipeline", "let", "atVersion", "explain", "maxAwaitTimeMS", NULL}; uint32_t from = 0; const MV *out = NULL;
        if ((rc = mr_known(q, cmd, k)) || (rc = mr_whole(q, cmd, "atVersion", 0, &ver)) || (rc = mr_let(q, cmd))) return rc;
        if (!(p = mv_at(cmd, "pipeline")) || p->t != M_ARR) return MQ_NO(VU_E_ARG, "'pipeline' option must be specified as an array");
        MV pipe = *p; const MV *last = p->n ? &p->u.v[p->n - 1] : NULL, *ex = mv_at(cmd, "explain");
        if (ex && mv_true(ex)) { MV c = mv(M_OBJ), w = mv(M_OBJ); for (uint32_t z = 0; z < cmd->n; z++) if (&cmd->u.v[z] != ex && !mv_set(q, &c, cmd->u.v[z].k, cmd->u.v[z].kn, cmd->u.v[z])) return MQ_BIG(); if (!mv_setz(q, &w, "explain", c) || !mv_setz(q, &w, "verbosity", mv_z("queryPlanner"))) return MQ_BIG(); return mx_explain(q, &w, o); }
        if (last && last->t == M_OBJ && last->n == 1 && (mv_is(&last->u.v[0], "$out") || mv_is(&last->u.v[0], "$merge"))) { out = &last->u.v[0]; pipe.n--; }
        if (pipe.n && pipe.u.v[0].t == M_OBJ && pipe.u.v[0].n == 1 && mv_is(&pipe.u.v[0].u.v[0], "$changeStream")) { if (out || ver) return MQ_NO(VU_E_ARG, "$changeStream: not with $out, $merge or atVersion"); if (c0->t == M_STR && !(name = mc_name(q, c0))) return VU_E_ARG; return mw_run(q, cmd, &pipe, c0->t == M_STR ? name : NULL, o); }
        name = "$cmd.aggregate";
        if (c0->t == M_STR) {
            if (!(name = mc_name(q, c0))) return VU_E_ARG;
            f = NULL; most = UINT64_MAX; int64_t i;
            if (pipe.n && pipe.u.v[0].t == M_OBJ && pipe.u.v[0].n == 1 && mv_is(&pipe.u.v[0].u.v[0], "$match") && pipe.u.v[0].u.v[0].t == M_OBJ) { f = &pipe.u.v[0].u.v[0]; from = 1; }
            if (pipe.n > from && pipe.u.v[from].t == M_OBJ && pipe.u.v[from].n == 1 && mv_is(&pipe.u.v[from].u.v[0], "$limit") && mv_whole(&pipe.u.v[from].u.v[0], &i) && i > 0) most = (uint64_t)i;
            if ((rc = mc_docs(q, name, f, most, ver, &d))) return rc;
        } else if (pipe.n && pipe.u.v[0].t == M_OBJ && pipe.u.v[0].n == 1 && mv_is(&pipe.u.v[0].u.v[0], "$documents")) {
            MV v; if ((rc = me_eval(q, &pipe.u.v[0].u.v[0], &v))) return rc; if (v.t != M_ARR) return MQ_NO(VU_E_ARG, "$documents needs an array"); d.v = v.u.v; d.n = d.cap = v.n; from = 1;
        } else return MQ_NO(VU_E_ARG, "a pipeline without a collection begins with $documents");
        if ((rc = mg_run(q, &pipe, from, &d, 0))) return rc;
        if (out) { if ((rc = mc_out(q, out, &d))) return rc; d.n = 0; }
        return mr_cursor(q, o, name, d.v, d.n);
    }
    if (MC("count")) {
        static const char *const k[] = {"query", "skip", "limit", "fields", NULL}; MColl c; MTake t; memset(&t, 0, sizeof t);
        if (!(name = mc_name(q, c0))) return VU_E_ARG;
        if ((rc = mr_known(q, cmd, k)) || (rc = mr_object(q, cmd, "query", &f)) || (rc = mr_whole(q, cmd, "skip", 0, &skip)) || (rc = mr_whole(q, cmd, "limit", 0, &most))) return rc;
        t.most = !most || most > UINT64_MAX - skip ? UINT64_MAX : most + skip; t.c = &c;
        rc = mc_tab(q, name, &c);
        if (rc == VU_E_NOTFOUND) { q->r->err[0] = 0; vt_code = 0; rc = mx_view(q, name, f, t.most, &d); if (rc > 0) { t.n = d.n; rc = VU_OK; } }
        else if (!rc && !f->n && !c.parted && !c.nold) { W5Many *w = vdb_table(q->r->d, name, q->r->err, q->r->errlen); if (!w && q->r->err[0]) rc = vu_classify(0, q->r->err); if (w) { t.n = w5set_rows(w); w5set_close(w); } if (t.n > t.most) t.n = t.most; }
        else if (!rc) rc = mc_scan(&c, f, NULL, 0, mt_count, &t);
        mc_done(&c);
        if (rc) return rc;
        MO_SET("n", mv_i((int64_t)(t.n > skip ? t.n - skip : 0)));
        return VU_OK;
    }
    /* distinct */
    static const char *const k[] = {"key", "query", NULL}; const MV *key = mv_at(cmd, "key"); MV a = mv(M_ARR); W5Map m; WJBuf b = {0};
    if (!(name = mc_name(q, c0))) return VU_E_ARG;
    if ((rc = mr_known(q, cmd, k)) || (rc = mr_object(q, cmd, "query", &f))) return rc;
    if (!key || key->t != M_STR || !key->n) return MQ_NO(VU_E_ARG, "distinct needs a key");
    if ((rc = mc_docs(q, name, f, UINT64_MAX, 0, &d))) return rc;
    w5map_init(&m);
    for (uint64_t z = 0; z < d.n && !rc; z++) { MV v; if ((rc = me_path(q, &d.v[z], key->u.s, &v)) || v.t == M_GONE) continue; uint32_t n = v.t == M_ARR ? v.n : 1; const MV *x = v.t == M_ARR ? v.u.v : &v; for (uint32_t y = 0; y < n && !rc; y++) { int new = 0; b.n = 0; mv_key(&b, &x[y]); w5map_put(&m, b.p, b.n, &new); if (new && !mv_push(q, &a, x[y])) rc = MQ_BIG(); } }
    w5map_free(&m); free(b.p);
    if (rc) return rc;
    me_sort(a.u.v, a.n, NULL, 1);
    MO_SET("values", a);
    return VU_OK;
}

/* ---- commands that change documents; a transaction is open */

static int mr_keep(MQ *q, const MV *cmd, QCmd *k) { const MV *v = mv_at(cmd, "keepVersion"), *s = mv_at(cmd, "scope"); memset(k, 0, sizeof *k); if (!v || (v->t == M_BOOL && !v->u.i)) return s ? MQ_NO(VU_E_ARG, "scope needs keepVersion") : VU_OK; if (v->t != M_STR && v->t != M_BOOL) return MQ_NO(VU_E_ARG, "keepVersion has to be true or a label"); k->keep = 1; if (v->t == M_STR) k->label = v->u.s; if (s) { if (s->t != M_STR) return MQ_NO(VU_E_ARG, "scope has to be a name"); k->scope = s->u.s; } return VU_OK; }
static int mx_bulk(MQ *q, const MV *cmd, MV *o);
static int mc_change(MQ *q, const MV *cmd, MV *o, int *again) {
    if (mv_is(&cmd->u.v[0], "bulkWrite")) return mx_bulk(q, cmd, o);
    const MV *c0 = &cmd->u.v[0], *list, *or1 = mv_at(cmd, "ordered"); int rc, ordered = !or1 || mv_true(or1); MColl c; QCmd kc; const char *name = mc_name(q, c0); MDid did;
    if (!name || (rc = mr_keep(q, cmd, &kc)) || (rc = mr_let(q, cmd))) return name ? rc : VU_E_ARG;
    if (MC("insert")) {
        static const char *const k[] = {"documents", "ordered", "keepVersion", "scope", NULL};
        if ((rc = mr_known(q, cmd, k))) return rc;
        if (!(list = mv_at(cmd, "documents")) || list->t != M_ARR || !list->n) return MQ_NO(VU_E_ARG, "Write batch sizes must be 1 or more: documents is empty");
        if (!(rc = mc_tab(q, name, &c)) && !(rc = mc_lock(&c, again)) && !(rc = mc_insert(q, &c, list, ordered, o))) rc = mc_write(&c, &kc);
        mc_done(&c);
        return rc;
    }
    if (MC("update") || MC("delete")) {
        static const char *const k[] = {"updates", "deletes", "ordered", "let", "keepVersion", "scope", NULL}; int up = MC("update"); MErrs e = {mv(M_ARR), ordered, 0}; uint64_t n = 0, mod = 0; MV ups = mv(M_ARR);
        static const char *const ku[] = {"q", "u", "multi", "upsert", "arrayFilters", "hint", "c", "sort", NULL}, *const kd[] = {"q", "limit", "hint", NULL};
        if ((rc = mr_known(q, cmd, k))) return rc;
        if (!(list = mv_at(cmd, up ? "updates" : "deletes")) || list->t != M_ARR || !list->n) return MQ_NO(VU_E_ARG, "Write batch sizes must be 1 or more: %s is empty", up ? "updates" : "deletes");
        for (uint32_t z = 0; z < list->n; z++) { const MV *x = &list->u.v[z]; if (x->t != M_OBJ || !mv_at(x, "q") || mv_at(x, "q")->t != M_OBJ || (up && !mv_at(x, "u"))) return MQ_NO(VU_E_ARG, "statement %u needs %s", z, up ? "q and u" : "q"); for (uint32_t y = 0; y < x->n; y++) { int hit = 0; for (const char *const *a = up ? ku : kd; *a; a++) hit |= mv_is(&x->u.v[y], *a); if (!hit) return MQ_NO(mv_is(&x->u.v[y], "collation") ? VU_E_UNSUPPORTED : VU_E_ARG, "statement %u: '%.*s' is not known here", z, (int)x->u.v[y].kn, x->u.v[y].k); } }
        if (!(rc = mc_tab(q, name, &c)) && !(rc = mc_lock(&c, again)) && list->n > 1) rc = mc_fetch(&c, list, "q");
        for (uint32_t z = 0; z < list->n && !rc && !e.stop; z++) {
            const MV *x = &list->u.v[z], *lim = mv_at(x, "limit"), *mu = mv_at(x, "multi"), *us = mv_at(x, "upsert"), *cs = mv_at(x, "c"), *so = mv_at(x, "sort"); MVar *was = q->vars; int bad;
            if (cs && cs->t == M_OBJ) { MVar *w = (MVar *)xm_get(q->m, ((uint64_t)cs->n + 1) * sizeof *w); if (!w) { rc = MQ_BIG(); break; } for (uint32_t y = 0; y < cs->n; y++) { w[y].name = cs->u.v[y].k; w[y].n = cs->u.v[y].kn; w[y].v = cs->u.v[y]; w[y].up = q->vars; q->vars = &w[y]; } }
            bad = up ? mc_update(&c, mv_at(x, "q"), mv_at(x, "u"), mv_at(x, "arrayFilters"), so && so->t == M_OBJ && so->n ? so : NULL, mu && mv_true(mu), us && mv_true(us), &did) : mc_remove(&c, mv_at(x, "q"), NULL, lim && mv_true(lim), &did);
            q->vars = was;
            if (bad) { rc = mc_said(q, &e, z, bad); continue; }
            n += did.hit + (did.made != 0); mod += did.changed;
            if (up && did.made) { MV w = mv(M_OBJ); if (!mv_setz(q, &w, "index", mv_i(z)) || !mv_setz(q, &w, "_id", did.id) || !mv_push(q, &ups, w)) rc = MQ_BIG(); }
        }
        if (!rc) rc = mc_write(&c, &kc);
        mc_done(&c);
        if (rc) return rc;
        MO_SET("n", mv_i((int64_t)n));
        if (ups.n) MO_SET("upserted", ups);
        if (e.errs.n) MO_SET("writeErrors", e.errs);
        if (up) MO_SET("nModified", mv_i((int64_t)mod));
        return VU_OK;
    }
    /* findAndModify */
    static const char *const k[] = {"query", "sort", "remove", "update", "new", "fields", "upsert", "arrayFilters", "let", "keepVersion", "scope", NULL}; const MV *f, *s, *p, *rem = mv_at(cmd, "remove"), *up = mv_at(cmd, "update"), *nw = mv_at(cmd, "new"), *us = mv_at(cmd, "upsert");
    if ((rc = mr_known(q, cmd, k)) || (rc = mr_object(q, cmd, "query", &f)) || (rc = mr_object(q, cmd, "sort", &s)) || (rc = mr_object(q, cmd, "fields", &p)) || (rc = mr_sort(q, s))) return rc;
    int gone = rem && mv_true(rem), after = nw && mv_true(nw);
    if (gone == (up != NULL)) return MQ_NO(VU_E_ARG, "Either an update or remove=true must be specified, and not both");
    if (!(rc = mc_tab(q, name, &c)) && !(rc = mc_lock(&c, again)) && !(rc = gone ? mc_remove(&c, f, s->n ? s : NULL, 1, &did) : mc_update(&c, f, up, mv_at(cmd, "arrayFilters"), s->n ? s : NULL, 0, us && mv_true(us), &did))) rc = mc_write(&c, &kc);
    mc_done(&c);
    if (rc) return rc;
    MV le = mv(M_OBJ), v = after ? did.after : did.before, w;
    if (v.t == M_OBJ && p->n) { if ((rc = mp_find(q, &v, p, f, &w))) return rc; v = w; }
    if (v.t == M_GONE) v = mv(M_NULL);
    if (!mv_setz(q, &le, "n", mv_i((int64_t)did.hit + (did.made != 0))) || (!gone && !mv_setz(q, &le, "updatedExisting", mv_b(did.hit != 0))) || (did.made && !mv_setz(q, &le, "upserted", did.id))) return MQ_BIG();
    MO_SET("lastErrorObject", le); MO_SET("value", v);
    return VU_OK;
}
static int mc_out(MQ *q, const MV *st, const MDocs *d) {             /* $out, $merge: the collection is there, vdb_doc has seen to it */
    const MV *to = mv_is(st, "$out") ? (st->t == M_OBJ ? mv_at(st, "coll") : st) : st->t == M_OBJ ? mv_at(st, "into") : st; int rc, out = mv_is(st, "$out"); MColl c; QCmd kc; memset(&kc, 0, sizeof kc); int again = -1;
    if (to && to->t == M_OBJ) to = mv_at(to, "coll");
    if (!to || to->t != M_STR) return MQ_NO(VU_E_ARG, "%.*s needs the name of a collection", (int)st->kn, st->k);
    rc = mc_tab(q, to->u.s, &c);
    if (!rc) rc = mc_lock(&c, &again);
    if (!rc && out) {
        MTake t; memset(&t, 0, sizeof t); t.c = &c; t.most = UINT64_MAX; MV all = mv(M_ARR), r = mv(M_OBJ);
        if (!(rc = mc_may(&c, RG_DELETE)) && !(rc = mc_scan(&c, NULL, NULL, 0, mt_all, &t))) for (uint64_t k = 0; k < t.n && !rc; k++) { t.w[k]->st = 2; rc = mc_edit(&c, t.w[k]); }
        all.u.v = d->v; all.n = (uint32_t)d->n;
        if (!rc && d->n) rc = mc_insert(q, &c, &all, 1, &r);
        const MV *e = mv_at(&r, "writeErrors"); if (!rc && e) rc = MQ_NO(VU_E_EXISTS, "%s", mv_at(&e->u.v[0], "errmsg")->u.s);
    } else if (!rc) {
        const MV *on = mv_at(st, "on"), *wm = mv_at(st, "whenMatched"), *wn = mv_at(st, "whenNotMatched"); MV idn = mv_z("_id"); if (!on) on = &idn;
        for (uint32_t k = 0; st->t == M_OBJ && k < st->n; k++) if (!mv_is(&st->u.v[k], "into") && !mv_is(&st->u.v[k], "on") && !mv_is(&st->u.v[k], "whenMatched") && !mv_is(&st->u.v[k], "whenNotMatched")) rc = MQ_NO(VU_E_UNSUPPORTED, "$merge: '%.*s' is not supported", (int)st->u.v[k].kn, st->u.v[k].k);
        const char *m = wm && wm->t == M_STR ? wm->u.s : "merge", *n = wn && wn->t == M_STR ? wn->u.s : "insert";
        for (uint64_t k = 0; k < d->n && !rc; k++) {
            MV f = mv(M_OBJ), v; uint32_t nf = on->t == M_ARR ? on->n : 1; MDid did; MTake t; memset(&t, 0, sizeof t); t.c = &c; t.most = 1;
            for (uint32_t z = 0; z < nf && !rc; z++) { const MV *x = on->t == M_ARR ? &on->u.v[z] : on; if (x->t != M_STR) rc = MQ_NO(VU_E_ARG, "$merge: 'on' names fields"); else if (!(rc = me_path(q, &d->v[k], x->u.s, &v))) { MV e = mv(M_OBJ); if (v.t == M_GONE) v.t = M_NULL; if (!mv_setz(q, &e, "$eq", v) || !mv_set(q, &f, x->u.s, x->n, e)) rc = MQ_BIG(); } }
            if (rc || (rc = mc_scan(&c, &f, NULL, 0, mt_count, &t))) break;
            if (!t.n) { if (!strcmp(n, "discard")) continue; if (strcmp(n, "insert")) { rc = MQ_NO(VU_E_DATA, "$merge could not find a matching document in the target collection"); break; } MV one = mv(M_ARR), r = mv(M_OBJ); one.u.v = &d->v[k]; one.n = 1; rc = mc_insert(q, &c, &one, 1, &r); const MV *e = mv_at(&r, "writeErrors"); if (!rc && e) rc = MQ_NO(VU_E_EXISTS, "%s", mv_at(&e->u.v[0], "errmsg")->u.s); continue; }
            if (!strcmp(m, "keepExisting")) continue;
            if (!strcmp(m, "fail")) { rc = MQ_NO(VU_E_EXISTS, "$merge: a document is there already"); break; }
            if (wm && wm->t == M_ARR) { MVar nw = {"new", 3, d->v[k], q->vars}; q->vars = &nw; rc = mc_update(&c, &f, wm, NULL, NULL, 0, 0, &did); q->vars = nw.up; continue; }
            if (!strcmp(m, "replace")) { rc = mc_update(&c, &f, &d->v[k], NULL, NULL, 0, 0, &did); continue; }
            if (strcmp(m, "merge")) { rc = MQ_NO(VU_E_ARG, "$merge: whenMatched '%s' is not known", m); break; }
            MV set = mv(M_OBJ), up = mv(M_OBJ); for (uint32_t z = 0; z < d->v[k].n && !rc; z++) if (!mv_is(&d->v[k].u.v[z], "_id") && !mv_set(q, &set, d->v[k].u.v[z].k, d->v[k].u.v[z].kn, d->v[k].u.v[z])) rc = MQ_BIG();
            if (rc || !set.n) continue;
            if (!mv_setz(q, &up, "$set", set)) rc = MQ_BIG(); else rc = mc_update(&c, &f, &up, NULL, NULL, 0, 0, &did);
        }
    }
    if (!rc) rc = mc_write(&c, &kc);
    mc_done(&c);
    return rc;
}

/* ---- commands about collections; each does its own locking, no transaction is open */

static int md_app(MQ *q, const char *name, MV *app, VdbBlock *b) {   /* what a collection knows about itself. vdb_block_free after it */
    QRun *r = q->r; WJDoc d; int rc = vdb_block(r->d, name, b, r->err, r->errlen); *app = mv(M_OBJ);
    if (rc) return rc;
    wj_init(&d); int64_t x = wj_parse(&d, (const uint8_t *)b->body, b->len), a = ov_get(&d, x, "app");
    if (a >= 0) { MV v; WJBuf t = {0}; wj_dump(&d, (uint64_t)a, 0, &t); if (!(rc = mv_parse(q, t.p, t.n, &v)) && v.t == M_OBJ) rc = mv_copy(q, &v, app); free(t.p); }
    wj_free(&d);
    return rc;
}
static int md_save(MQ *q, const char *name, const MV *app, const VdbBlock *b) {
    QRun *r = q->r; WJBuf t = {0}, body = {0}; mv_put(&t, app); wjb_put(&body, b->body, b->len); if (!b->len) vu_s(&body, "{}");
    qd_put(&body, "app", (const char *)t.p, t.n);
    VdbBlock n = *b; n.body = (char *)body.p; n.len = body.n; int rc = vdb_alter(r->d, name, &n, b->version, r->err, r->errlen);
    free(t.p); free(body.p);
    return rc;
}
static int md_index(MQ *q, const MV *cmd, MV *o) {
    static const char *const kn[] = {"indexes", "commitQuorum", NULL}; const MV *c0 = &cmd->u.v[0], *l = mv_at(cmd, "indexes"); const char *name = mc_name(q, c0); int rc, plain = 0; VdbBlock b; MV app; uint32_t had, uniq = 0; Vdb *d = q->r->d; int made = 0;
    if (!name || (rc = mr_known(q, cmd, kn))) return name ? rc : VU_E_ARG;
    if (!l || l->t != M_ARR || !l->n) return MQ_NO(VU_E_ARG, "Must specify at least one index to create");
    rc = md_app(q, name, &app, &b);
    if (rc == VU_E_NOTFOUND) { q->r->err[0] = 0; if ((rc = mc_make(q, name, NULL)) && rc != VU_E_EXISTS) return rc; made = !rc; rc = md_app(q, name, &app, &b); }
    if (rc) return rc;
    MV *ix = mv_at(&app, "indexes"); if (!ix && !(ix = mv_setz(q, &app, "indexes", mv(M_ARR)))) rc = MQ_BIG();
    had = ix ? ix->n : 0;
    for (uint32_t k = 0; k < l->n && !rc; k++) {
        const MV *x = &l->u.v[k], *key = mv_at(x, "key"), *nm = mv_at(x, "name"), *un = mv_at(x, "unique"); int there = 0; WJBuf t = {0};
        if (x->t != M_OBJ || !key || key->t != M_OBJ || !key->n) { rc = MQ_NO(VU_E_ARG, "an index needs a key"); break; }
        if ((rc = mc_ages_index(q, x, key))) break;
        if (mv_at(x, "collation")) { rc = MQ_NO(VU_E_UNSUPPORTED, "collation is not supported"); break; }
        MV e; if ((rc = mv_copy(q, x, &e))) break;
        if (!nm) { for (uint32_t z = 0; z < key->n; z++) { MV v; vu_f(&t, "%s%.*s_", z ? "_" : "", (int)key->u.v[z].kn, key->u.v[z].k); if (!me_text(q, &key->u.v[z], &v)) wjb_put(&t, v.u.s, v.n); } if (!mv_setz(q, &e, "name", mv_s(mv_dup(q, t.p, t.n), t.n))) rc = MQ_BIG(); free(t.p); nm = mv_at(&e, "name"); }
        for (uint32_t z = 0; z < ix->n && !rc && !there; z++) { const MV *w = &ix->u.v[z], *wk = mv_at(w, "key"), *wn = mv_at(w, "name"); int same = wk && !mv_cmp(wk, key), named = wn && !mv_cmp(wn, nm); if (same && named) { const MV *wu = mv_at(w, "unique"); const MV *we = mv_at(w, "expireAfterSeconds"), *xe = mv_at(x, "expireAfterSeconds"); if ((wu && mv_true(wu)) != (un && mv_true(un)) || !we != !xe || (we && mv_cmp(we, xe))) rc = MQ_NO(VU_E_EXISTS, "An existing index has the same name as the requested index, but other options: %s", nm->u.s); there = 1; } else if (named) rc = MQ_NO(VU_E_EXISTS, "An existing index has the same name as the requested index: %s", nm->u.s); }
        if (rc || there || mv_is(&key->u.v[0], "_id")) continue;
        if (un && mv_true(un)) uniq++; else if (!mv_at(x, "expireAfterSeconds")) plain = 1;
        if (!mv_at(&e, "v") && !mv_setz(q, &e, "v", mv_i(2))) rc = MQ_BIG();
        if (!rc && !mv_push(q, ix, e)) rc = MQ_BIG();
    }
    if (!rc && ix->n > had) {
        if (uniq) {                                                   /* the documents that are there have to keep to it, and nobody may add one meanwhile: the rules are read again after the lock */
            MColl c; int64_t bad = -1; uint32_t which = 0; MTake t; memset(&t, 0, sizeof t);
            if (!(rc = vdb_begin(d, 1, q->r->err, q->r->errlen))) {
                if (!(rc = mc_tab(q, name, &c))) {
                    c.nu = 0; c.u = (MUniq *)xm_get(q->m, ((uint64_t)ix->n + 1) * sizeof *c.u); if (!c.u) rc = MQ_BIG();
                    for (uint32_t z = had; z < ix->n && !rc; z++) { const MV *x = &ix->u.v[z], *u = mv_at(x, "unique"), *sp = mv_at(x, "sparse"), *pa = mv_at(x, "partialFilterExpression"); if (!u || !mv_true(u)) continue; MUniq *w = &c.u[c.nu++]; w->name = mv_at(x, "name")->u.s; w->key = *mv_at(x, "key"); w->partial = pa ? *pa : mv(M_GONE); w->sparse = sp && mv_true(sp); }
                    t.c = &c; t.most = UINT64_MAX;
                    if (!rc && !(rc = mc_scan(&c, NULL, NULL, 0, mt_all, &t))) { MKeys k; MUniqAll a = {&c, t.w, t.n, 0, &k, -1, 0}; memset(&k, 0, sizeof k); w5map_init(&k.m); for (uint64_t z = 0; z < t.n && !rc; z++) rc = mk_row(&a, &t.w[z]->doc, (uint32_t)z, 1); w5map_free(&k.m); free(k.who); free(k.b.p); bad = a.bad; which = a.which; }
                    if (!rc && bad >= 0) rc = mc_twice(q, &c, which, &t.w[bad]->doc);
                }
                mc_done(&c); char e[8]; vdb_rollback(d, NULL, e, sizeof e);
            }
        }
        if (!rc) rc = md_save(q, name, &app, &b);
    }
    vdb_block_free(&b);
    if (rc) return rc;
    MO_SET("numIndexesBefore", mv_i(had + 1)); MO_SET("numIndexesAfter", mv_i(ix->n + 1)); MO_SET("createdCollectionAutomatically", mv_b(made));
    if (ix->n == had) MO_SET("note", mv_z("all indexes already exist")); else if (plain) MO_SET("note", mv_z("kept by name, but nothing was built: this format has no indexes"));
    return VU_OK;
}
static int md_cut(MQ *q, const char *name) {                          /* a collection has just been capped: what is too much goes now */
    Vdb *d = q->r->d; MColl c; QCmd kc; MV none = mv(M_OBJ); int rc = mr_keep(q, &none, &kc);
    if (rc || (rc = vdb_begin(d, 1, q->r->err, q->r->errlen))) return rc;
    if (!(rc = mc_tab(q, name, &c)) && !(rc = mc_trim(&c))) rc = mc_write(&c, &kc);
    mc_done(&c);
    if (!rc) return vdb_commit(d, q->r->err, q->r->errlen);
    char e[8]; if (d->in) vdb_rollback(d, NULL, e, sizeof e);
    return rc;
}
#include "stream.c"
#include "doc2.c"
static int mw_switch(MQ *q, const char *name, const MV *a, MV *app);
static int md_schema(MQ *q, const MV *cmd, MV *o, int *hit) {
    const MV *c0 = &cmd->u.v[0], *a; QRun *r = q->r; Vdb *d = r->d; int rc; const char *name; WJBuf t = {0}; MV v;
    *hit = 1;
    if (MC("create")) {
        static const char *const k[] = {"validator", "validationLevel", "validationAction", NULL}; MV app = mv(M_OBJ);
        if (!(name = mc_name(q, c0))) return VU_E_ARG;
        for (const char *const *x = (const char *const[]){"collation", NULL}; *x; x++) if ((a = mv_at(cmd, *x)) && mv_true(a)) return MQ_NO(VU_E_UNSUPPORTED, "create: '%s' is not supported", *x);
        static const char *const more[] = {"validator", "validationLevel", "validationAction", "capped", "size", "max", "viewOn", "pipeline", "timeseries", "collation", "expireAfterSeconds", "changeStreamPreAndPostImages", NULL}; (void)k;
        if ((rc = mr_known(q, cmd, more))) return rc;
        if ((a = mv_at(cmd, "viewOn"))) return mx_view_make(q, name, a, mv_at(cmd, "pipeline"));
        if ((a = mv_at(cmd, "validator"))) { if (a->t != M_OBJ) return MQ_NO(VU_E_ARG, "a validator is a filter"); MV e = mv(M_OBJ); if (mm_doc(q, &e, a) < 0) return VU_E_ARG; if (!mv_setz(q, &app, "validator", *a)) return MQ_BIG(); }
        if ((rc = mc_ages_make(q, cmd, &app)) || ((a = mv_at(cmd, "changeStreamPreAndPostImages")) && (rc = mw_switch(q, name, a, &app)))) return rc;
        return mc_make(q, name, &app);
    }
    if (MC("collMod")) {
        static const char *const k[] = {"validator", "validationLevel", "validationAction", "index", "expireAfterSeconds", "cappedSize", "cappedMax", "changeStreamPreAndPostImages", NULL}; VdbBlock b; MV app; int did = 0;
        if (!(name = mc_name(q, c0))) return VU_E_ARG;
        if ((rc = mr_known(q, cmd, k)) || (rc = md_app(q, name, &app, &b))) return rc;
        a = mv_at(cmd, "validator");
        if (a && a->t != M_OBJ) rc = MQ_NO(VU_E_ARG, "a validator is a filter"); else if (a) { MV e = mv(M_OBJ); if (mm_doc(q, &e, a) < 0) rc = VU_E_ARG; else if (!mv_setz(q, &app, "validator", *a)) rc = MQ_BIG(); else did = 1; }
        if (!rc) rc = mc_ages_mod(q, cmd, &app, o, &did);
        if (!rc && (a = mv_at(cmd, "changeStreamPreAndPostImages"))) { rc = mw_switch(q, name, a, &app); did = 1; }
        if (!rc && did) rc = md_save(q, name, &app, &b);
        vdb_block_free(&b); return rc ? rc : mv_at(cmd, "cappedSize") || mv_at(cmd, "cappedMax") ? md_cut(q, name) : VU_OK;
    }
    if (MC("convertToCapped")) {
        static const char *const k[] = {"size", "max", NULL}; VdbBlock b; MV app, yes = mv(M_OBJ);
        if (!(name = mc_name(q, c0))) return VU_E_ARG;
        if ((rc = mr_known(q, cmd, k)) || (rc = md_app(q, name, &app, &b))) return rc;
        if (!mv_setz(q, &yes, "capped", mv_b(1)) || ((a = mv_at(cmd, "size")) && !mv_setz(q, &yes, "size", *a)) || ((a = mv_at(cmd, "max")) && !mv_setz(q, &yes, "max", *a))) rc = MQ_BIG();
        if (!rc && mv_at(&app, "timeseries")) rc = MQ_NO(VU_E_ARG, "a time series cannot be capped");
        if (!rc && !(rc = mc_ages_make(q, &yes, &app))) rc = md_save(q, name, &app, &b);
        vdb_block_free(&b); return rc ? rc : md_cut(q, name);
    }
    if (MC("drop")) { if (!(name = mc_name(q, c0))) return VU_E_ARG; if ((rc = mr_known(q, cmd, NULL))) return rc; rc = vdb_drop(d, name, r->err, r->errlen); if (rc == VU_E_NOTFOUND) { WJBuf had = {0}; r->err[0] = 0; vt_code = 0; if (!(rc = qm_note(r, "views", name, NULL, 0, 0, &had)) && had.n) rc = qm_note(r, "views", name, NULL, 0, -1, NULL); free(had.p); } return rc; }
    if (MC("getMore")) return MQ_NO(VU_E_NOTFOUND, "cursor id not found: every answer is whole, its cursor has the id 0");
    if (MC("killCursors")) { const MV *cs = mv_at(cmd, "cursors"); MV none = mv(M_ARR); if (!cs || cs->t != M_ARR) return MQ_NO(VU_E_ARG, "killCursors needs cursors"); MO_SET("cursorsKilled", none); MO_SET("cursorsNotFound", *cs); return VU_OK; }
    if (MC("dropDatabase")) { if ((rc = mr_known(q, cmd, NULL))) return rc; char *db = v9_strdup(d->use ? d->use : ""); rc = vdb_db_drop(d, db, r->err, r->errlen); const char *z = mv_dup(q, db, strlen(db)); free(db); if (rc == VU_E_NOTFOUND) { r->err[0] = 0; return VU_OK; } if (!rc) MO_SET("dropped", mv_z(z ? z : "")); return rc; }
    if (MC("renameCollection")) {
        static const char *const k[] = {"to", "dropTarget", NULL}; const MV *to = mv_at(cmd, "to"), *dt = mv_at(cmd, "dropTarget"); const char *x, *y;
        if ((rc = mr_known(q, cmd, k))) return rc;
        if (c0->t != M_STR || !to || to->t != M_STR || !(x = strchr(c0->u.s, '.')) || !(y = strchr(to->u.s, '.'))) return MQ_NO(VU_E_ARG, "renameCollection needs database.collection twice");
        if (x - c0->u.s != y - to->u.s || memcmp(c0->u.s, to->u.s, (size_t)(x - c0->u.s))) return MQ_NO(VU_E_UNSUPPORTED, "a collection stays in its database: copy it");
        char *db = (char *)(uintptr_t)mv_dup(q, c0->u.s, (uint64_t)(x - c0->u.s)); if (!db) return MQ_BIG();
        if ((rc = vdb_use(d, db, r->err, r->errlen))) return rc;
        if (dt && mv_true(dt) && (rc = vdb_drop(d, y + 1, r->err, r->errlen)) && rc != VU_E_NOTFOUND) return rc;
        r->err[0] = 0; return vdb_rename(d, x + 1, y + 1, r->err, r->errlen);
    }
    if (MC("createIndexes")) return md_index(q, cmd, o);
    if (MC("listIndexes") || MC("dropIndexes")) {
        VdbBlock b; MV app, l = mv(M_ARR), id = mv(M_OBJ), key = mv(M_OBJ); int drop = MC("dropIndexes"); static const char *const k[] = {"index", NULL};
        if (!(name = mc_name(q, c0))) return VU_E_ARG;
        if ((rc = mr_known(q, cmd, drop ? k : NULL)) || (rc = md_app(q, name, &app, &b))) return rc;
        MV *ix = mv_at(&app, "indexes");
        if (!drop) {
            if (!mv_setz(q, &id, "v", mv_i(2)) || !mv_setz(q, &key, "_id", mv_i(1)) || !mv_setz(q, &id, "key", key) || !mv_setz(q, &id, "name", mv_z("_id_")) || !mv_push(q, &l, id)) rc = MQ_BIG();
            for (uint32_t z = 0; ix && ix->t == M_ARR && z < ix->n && !rc; z++) if (!mv_push(q, &l, ix->u.v[z])) rc = MQ_BIG();
            vdb_block_free(&b); return rc ? rc : mr_cursor(q, o, name, l.u.v, l.n);
        }
        a = mv_at(cmd, "index"); uint32_t was = ix ? ix->n : 0;
        if (!a) rc = MQ_NO(VU_E_ARG, "dropIndexes needs index");
        else if (a->t == M_STR && !strcmp(a->u.s, "*")) { if (ix) ix->n = 0; }
        else { uint32_t to = 0; for (uint32_t z = 0; ix && z < was; z++) { const MV *w = &ix->u.v[z], *n1 = mv_at(w, "name"), *k1 = mv_at(w, "key"); int go = 0; for (uint32_t y = 0; y < (a->t == M_ARR ? a->n : 1); y++) { const MV *e = a->t == M_ARR ? &a->u.v[y] : a; go |= e->t == M_STR ? n1 && !mv_cmp(n1, e) : k1 && !mv_cmp(k1, e); } if (!go) ix->u.v[to++] = *w; } if (ix) ix->n = to; if (to == was) rc = MQ_NO(VU_E_NOTFOUND, "index not found with name [%s]", a->t == M_STR ? a->u.s : "?"); }
        if (!rc && ix && ix->n != was) rc = md_save(q, name, &app, &b);
        vdb_block_free(&b);
        if (!rc) MO_SET("nIndexesWas", mv_i(was + 1));
        return rc;
    }
    if (MC("listCollections") || MC("listDatabases")) {
        static const char *const k[] = {"filter", "nameOnly", "authorizedCollections", "authorizedDatabases", NULL}; const MV *f; MV l = mv(M_ARR); double total = 0; int dbs = MC("listDatabases");
        if ((rc = mr_known(q, cmd, k)) || (rc = mr_object(q, cmd, "filter", &f))) return rc;
        a = mv_at(cmd, "nameOnly"); int names = a && mv_true(a);
        if (!(rc = dbs ? vdb_db_list(d, &t, r->err, r->errlen) : vdb_tables(d, &t, r->err, r->errlen))) rc = mv_parse(q, t.p, t.n, &v);
        free(t.p);
        for (uint32_t z = 0; !rc && z < v.n; z++) {
            const MV *x = &v.u.v[z], *nm = mv_at(x, "name"), *by = mv_at(x, "bytes"), *fo = mv_at(x, "form"); MV e = mv(M_OBJ), none = mv(M_OBJ);
            if (!nm || strchr(nm->u.s, '#') || (!dbs && fo && fo->t == M_STR && !strcmp(fo->u.s, "sql"))) continue;
            if (!mv_setz(q, &e, "name", *nm)) return MQ_BIG();
            if (dbs) { double s = by ? mv_d(by) : 0; total += s; if (!names && (!mv_setz(q, &e, "sizeOnDisk", mv_l((int64_t)s)) || !mv_setz(q, &e, "empty", mv_b(s == 0)))) return MQ_BIG(); }
            else { const MV *ru = mv_at(x, "rules"), *app = ru && ru->t == M_OBJ ? mv_at(ru, "app") : NULL; if (!mv_setz(q, &e, "type", mv_z(app && app->t == M_OBJ && mv_at(app, "timeseries") ? "timeseries" : "collection")) || mc_ages_say(q, app, &none) || (!names && (!mv_setz(q, &e, "options", none)))) return MQ_BIG(); }
            int hits = mm_doc(q, &e, f); if (hits < 0) return VU_E_ARG;
            if (hits && !mv_push(q, &l, e)) return MQ_BIG();
        }
        if (!rc && !dbs) {                                            /* the views of documents */
            WJBuf note = {0}; char e1[300]; MV w; if (vdb_note_get(d, NULL, &note, NULL, e1, sizeof e1) == 1 && !mv_parse(q, note.p, note.n, &w)) { const MV *vs = w.t == M_OBJ ? mv_at(&w, "views") : NULL; for (uint32_t z = 0; vs && vs->t == M_OBJ && z < vs->n; z++) { const MV *x = &vs->u.v[z], *on = x->t == M_OBJ ? mv_at(x, "on") : NULL, *pp = on ? mv_at(x, "pipeline") : NULL; MV e2 = mv(M_OBJ), op = mv(M_OBJ); if (!pp) continue; if (!mv_setz(q, &op, "viewOn", *on) || !mv_setz(q, &op, "pipeline", *pp) || !mv_setz(q, &e2, "name", mv_s(x->k, x->kn)) || !mv_setz(q, &e2, "type", mv_z("view")) || (!names && !mv_setz(q, &e2, "options", op))) rc = MQ_BIG(); int hits = rc ? 0 : mm_doc(q, &e2, f); if (hits < 0) rc = VU_E_ARG; if (hits > 0 && !mv_push(q, &l, e2)) rc = MQ_BIG(); } }
            free(note.p);
        }
        if (rc) return rc;
        if (!dbs) return mr_cursor(q, o, "$cmd.listCollections", l.u.v, l.n);
        MO_SET("databases", l); if (!names) { MO_SET("totalSize", mv_l((int64_t)total)); }
        return VU_OK;
    }
    if (MC("collStats") || MC("dbStats")) {                          /* from the list of tables; nothing is read for it */
        static const char *const k[] = {"scale", "freeStorage", NULL}; int one = MC("collStats"), hit = 0; double n = 0, bytes = 0, idx = 0; int64_t many = 0; uint64_t scale;
        name = NULL;
        if ((rc = mr_known(q, cmd, k)) || (rc = mr_whole(q, cmd, "scale", 1, &scale))) return rc;
        if (one && !(name = mc_name(q, c0))) return VU_E_ARG;
        if (!scale) return MQ_NO(VU_E_ARG, "scale has to be 1 or more");
        if (!(rc = vdb_tables(d, &t, r->err, r->errlen))) rc = mv_parse(q, t.p, t.n, &v);
        free(t.p);
        if (rc) return rc;
        for (uint32_t z = 0; z < v.n; z++) {
            const MV *x = &v.u.v[z], *nm = mv_at(x, "name"), *ro = mv_at(x, "rows"), *by = mv_at(x, "bytes"), *ru = mv_at(x, "rules"), *app = ru && ru->t == M_OBJ ? mv_at(ru, "app") : NULL, *ix = app && app->t == M_OBJ ? mv_at(app, "indexes") : NULL;
            if (!nm || nm->t != M_STR || (one && strcmp(nm->u.s, name))) continue;
            hit = 1; many++; n += ro ? mv_d(ro) : 0; bytes += by ? mv_d(by) : 0; idx += 1 + (ix && ix->t == M_ARR ? ix->n : 0);
        }
        if (one && !hit) return MQ_NO(VU_E_NOTFOUND, "collection '%s' does not exist", name);
        if (one) {
            WJBuf s = {0}; vu_s(&s, d->use ? d->use : ""); vu_s(&s, "."); vu_s(&s, name); const char *ns = mv_dup(q, s.p, s.n); free(s.p); if (!ns) return MQ_BIG();
            MO_SET("ns", mv_z(ns)); MO_SET("count", mv_l((int64_t)n));
        } else { const char *z = mv_dup(q, d->use ? d->use : "", strlen(d->use ? d->use : "")); if (!z) return MQ_BIG(); MO_SET("db", mv_z(z)); MO_SET("collections", mv_l(many)); MO_SET("objects", mv_l((int64_t)n)); }
        MO_SET(one ? "size" : "dataSize", mv_l((int64_t)(bytes / (double)scale))); MO_SET("storageSize", mv_l((int64_t)(bytes / (double)scale)));
        if (n > 0) { MO_SET("avgObjSize", mv_l((int64_t)(bytes / n))); }
        MO_SET(one ? "nindexes" : "indexes", mv_l((int64_t)idx)); MO_SET("scaleFactor", mv_l((int64_t)scale));
        return VU_OK;
    }
    if (MC("validate")) { int64_t n; if (!(name = mc_name(q, c0))) return VU_E_ARG; static const char *const k[] = {"full", NULL}; if ((rc = mr_known(q, cmd, k))) return rc; n = vdb_verify(d, name, &t, r->err, r->errlen); rc = n < 0 ? (int)n : mv_parse(q, t.p, t.n, &v); free(t.p); if (rc) return rc; MO_SET("valid", mv_b(n == 0)); MO_SET("errors", v); return VU_OK; }
    /* versions, scopes, dumps and copies of databases */
    if (MC("versions") || MC("diffVersions") || MC("restoreVersion") || MC("dropVersions") || MC("createScope") || MC("dropScope") || MC("scopes")) {
        static const char *const k[] = {"from", "to", "version", "scope", "before", "name", "fields", NULL}; uint64_t x, y; int64_t rows; int bad = 0; const MV *sc = mv_at(cmd, "scope"), *nm = mv_at(cmd, "name"); W5Write w; w5_write_defaults(&w); const char *scope = sc && sc->t == M_STR ? sc->u.s : NULL;
        if (!(name = mc_name(q, c0))) return VU_E_ARG;
        if ((rc = mr_known(q, cmd, k))) return rc;
        if ((rows = vdb_rows(d, name, r->err, r->errlen)) < 0) return (int)rows;
        if (!MC("versions") && !MC("diffVersions") && !MC("scopes") && (rc = rg_need(d, d->use, name, RG_ALTER, r->err, r->errlen))) return rc;
        char *at = vdb_address(d->file, d->use, name); vt_code = 0;
        if (MC("versions")) { W5VersionInfo *vi; uint32_t n; MV l = mv(M_ARR); if (!(bad = w5_versions(at, &vi, &n, r->err, r->errlen))) { for (uint32_t z = 0; z < n && !rc; z++) { MV e = mv(M_OBJ), tm = mv(M_DATE); tm.u.i = vi[z].time; if (!mv_setz(q, &e, "version", mv_l((int64_t)vi[z].version)) || !mv_setz(q, &e, "time", tm) || !mv_setz(q, &e, "count", mv_l((int64_t)vi[z].rows)) || !mv_setz(q, &e, "bytes", mv_l((int64_t)vi[z].bytes)) || (vi[z].what && !mv_setz(q, &e, "what", mv_z(mv_dup(q, vi[z].what, strlen(vi[z].what))))) || (vi[z].label && !mv_setz(q, &e, "label", mv_z(mv_dup(q, vi[z].label, strlen(vi[z].label))))) || (vi[z].scope && !mv_setz(q, &e, "scope", mv_z(mv_dup(q, vi[z].scope, strlen(vi[z].scope))))) || !mv_push(q, &l, e)) rc = MQ_BIG(); } w5_versions_free(vi, n); if (!rc) rc = mr_cursor(q, o, name, l.u.v, l.n); } }
        else if (MC("diffVersions")) { if (!(rc = mr_whole(q, cmd, "from", 0, &x)) && !(rc = mr_whole(q, cmd, "to", 0, &y)) && !(bad = w5_diff(at, x, y, scope, &t, r->err, r->errlen)) && !(rc = mv_parse(q, t.p, t.n, &v)) && !mv_setz(q, o, "diff", v)) rc = MQ_BIG(); }
        else if (MC("restoreVersion")) { if (!mv_at(cmd, "version")) rc = MQ_NO(VU_E_ARG, "restoreVersion needs version"); else if (!(rc = mr_whole(q, cmd, "version", 0, &x))) bad = vt_restore(d, at, x, scope, &w, r->err, r->errlen); }
        else if (MC("dropVersions")) { if (!(rc = mr_whole(q, cmd, "before", INT64_MAX, &x))) bad = w5_versions_drop(at, x, &w, r->err, r->errlen); }
        else if (MC("scopes")) { if (!(bad = w5_scopes(at, &t, r->err, r->errlen)) && !(rc = mv_parse(q, t.p, t.n, &v)) && !mv_setz(q, o, "scopes", v)) rc = MQ_BIG(); }
        else if (!nm || nm->t != M_STR) rc = MQ_NO(VU_E_ARG, "%.*s needs a name", (int)c0->kn, c0->k);
        else if (MC("dropScope")) bad = w5_scope_drop(at, nm->u.s, r->err, r->errlen);
        else { static const char *const all[] = {"_id", "doc"}; const char *cols[2]; const MV *f = mv_at(cmd, "fields"); W5ScopePart pt; memset(&pt, 0, sizeof pt); W5Scope s = {&pt, 1}; pt.cols = all; pt.ncols = 2; if (f) { if (f->t != M_ARR || f->n > 2 || !f->n) rc = MQ_NO(VU_E_ARG, "fields of a scope: _id, doc"); for (uint32_t z = 0; !rc && z < f->n; z++) { if (f->u.v[z].t != M_STR || (strcmp(f->u.v[z].u.s, "_id") && strcmp(f->u.v[z].u.s, "doc"))) rc = MQ_NO(VU_E_ARG, "fields of a scope: _id, doc"); else cols[z] = f->u.v[z].u.s; } pt.cols = cols; pt.ncols = f->n; } if (!rc) bad = w5_scope_save(at, nm->u.s, &s, r->err, r->errlen); }
        free(at); free(t.p);
        if (bad) rc = vu_classify(0, r->err);
        return rc;
    }
    if (MC("copyDatabase") || MC("importDump") || MC("exportDatabase")) {
        static const char *const k[] = {"from", "to", "as", "into", "for", NULL}; const MV *fr = mv_at(cmd, "from"), *to = mv_at(cmd, "to"), *as = mv_at(cmd, "as"), *in = mv_at(cmd, "into"), *ki = mv_at(cmd, "for"); VdbConvert cv; memset(&cv, 0, sizeof cv);
        if ((rc = mr_known(q, cmd, k))) return rc;
        for (uint32_t z = 0; z < cmd->n; z++) if (*cmd->u.v[z].k != '$' && cmd->u.v[z].t != M_STR) return MQ_NO(VU_E_ARG, "'%.*s' has to be a string", (int)cmd->u.v[z].kn, cmd->u.v[z].k);
        if (d->no_files) return MQ_NO(VU_E_PERM, "commands that name files are not allowed here");
        if (d->trial) return MQ_NO(VU_E_UNSUPPORTED, "a test run writes and reads no other files");
        if (MC("copyDatabase")) { if (!fr == !to) return MQ_NO(VU_E_ARG, "copyDatabase needs a file: from or to"); return fr ? vdb_db_attach(d, fr->u.s, c0->u.s, as ? as->u.s : NULL, r->err, r->errlen) : vdb_db_detach(d, c0->u.s, to->u.s, 1, r->err, r->errlen); }
        if (ki) { static const char *const n[] = {"postgres", "mysql", "sqlite", "mongodb", "redis"}; for (int z = 0; z < 5; z++) if (!strcasecmp(ki->u.s, n[z])) cv.kind = VDB_POSTGRES + z; if (!cv.kind) return MQ_NO(VU_E_ARG, "for: postgres, mysql, sqlite, mongodb or redis"); }
        if ((rc = MC("importDump") ? rg_need(d, NULL, NULL, RG_ALL | RG_GRANT, r->err, r->errlen) : MC("exportDatabase") ? rg_need(d, c0->u.s, NULL, RG_SELECT, r->err, r->errlen) : VU_OK)) return rc;
        if (MC("importDump")) { cv.target = in ? in->u.s : NULL; rc = vdb_import(c0->u.s, d->file, &cv, &t, r->err, r->errlen); }
        else { if (!to) return MQ_NO(VU_E_ARG, "exportDatabase needs to"); cv.database = c0->u.s; if (!cv.kind) return MQ_NO(VU_E_ARG, "exportDatabase needs for: postgres, mysql, sqlite, mongodb or redis"); rc = vdb_export(d->file, to->u.s, &cv, &t, r->err, r->errlen); }
        if (!rc && !(rc = mv_parse(q, t.p, t.n, &v)) && !mv_setz(q, o, "report", v)) rc = MQ_BIG();
        free(t.p); return rc;
    }
    if (MC("ping")) return VU_OK;
    if (MC("hello")) { MV tm = mv(M_DATE); tm.u.i = q->now; MO_SET("server", mv_z("vcol")); MO_SET("version", mv_z(VCOL_RELEASE)); MO_SET("writable", mv_b(!d->o.read_only)); MO_SET("maxBsonObjectSize", mv_i(16777216)); MO_SET("maxMessageSizeBytes", mv_i(48000000)); MO_SET("maxWriteBatchSize", mv_i(100000)); MO_SET("localTime", tm); return VU_OK; }
    if (MC("buildInfo") || MC("buildinfo")) { MO_SET("server", mv_z("vcol")); MO_SET("version", mv_z(VCOL_RELEASE)); MO_SET("bits", mv_i(64)); MO_SET("maxBsonObjectSize", mv_i(16777216)); return VU_OK; }
    *hit = 0;
    return VU_OK;
}

/* ---- one command */

static const char *const mc_names[] = {"BadValue", "NamespaceNotFound", "NamespaceExists", "Unauthorized", "OtherError", "MaxTimeMSExpired", "OutOfDiskSpace", "DataCorruptionDetected", "InvalidNamespace", "TypeMismatch", "ExceededMemoryLimit", "WriteConflict", "NotWritablePrimary", "CommandNotSupported", "InternalError"};
static int mc_code(int rc, const char *msg) { static const int c[] = {2, 26, 48, 13, 8, 50, 14031, 9001, 73, 14, 146, 112, 10107, 115, 1}; if (!strncmp(msg, "E11000", 6)) return 11000; if (!strncmp(msg, "no such command", 15)) return 59; return rc < 0 && rc >= -15 ? c[-rc - 1] : 1; }
static int mc_one(Vdb *d, const char *json, uint64_t n, int hard, int *again, WJBuf *reply, char *err, size_t errlen) {
    XMem mem = {0}; mem.max = d->mem_max ? d->mem_max : 256ull << 20;
    QRun run, *r = &run; memset(r, 0, sizeof *r); r->d = d; r->mem = &mem; r->now = vu_now_ms() * 1000; r->err = err; r->errlen = errlen; r->stop = d->stop;
    MQ mq, *q = &mq; memset(q, 0, sizeof *q); q->r = r; q->m = &mem; q->pos = -1; q->now = r->now / 1000;
    MV cmd, o = mv(M_OBJ), *x; int rc = mv_parse(q, json, n, &cmd), own = !d->in, begun = 0; char *was = NULL; int moved = 0;
    if (!rc && (cmd.t != M_OBJ || !cmd.n)) rc = MQ_NO(VU_E_ARG, "a command is an object, its first field is the name");
    if (!rc && (x = mv_at(&cmd, "$db")) && x->t == M_STR && strcmp(x->u.s, d->use ? d->use : "")) { was = d->use; d->use = v9_strdup(x->u.s); moved = 1; }
    if (!rc && (x = mv_at(&cmd, "maxTimeMS"))) { int64_t ms; if (!mv_whole(x, &ms) || ms < 0) rc = MQ_NO(VU_E_ARG, "maxTimeMS has to be a whole number that is not negative"); else if (ms) r->until = mono_now() + (double)ms / 1e3; }
    const MV *c0 = rc ? NULL : &cmd.u.v[0]; int ends = 0, asked = *again;
    *again = 0;
    if (!rc) {
        int read = MC("find") || MC("aggregate") || MC("count") || MC("distinct") || MC("explain"), change = MC("insert") || MC("bulkWrite") || MC("update") || MC("delete") || MC("findAndModify") || MC("findandmodify"); const char *into = NULL; const MV *imm = mv_at(&cmd, "immediate");
        const MV *st = mv_at(&cmd, "startTransaction"), *p = mv_at(&cmd, "pipeline");
        if (d->broken && !MC("abortTransaction") && !MC("commitTransaction")) rc = MQ_NO(VU_E_OTHER, "an earlier command of this transaction failed: abortTransaction");
        else if (MC("startTransaction") || (st && mv_true(st))) { if (d->in) rc = MQ_NO(VU_E_ARG, "a transaction is open already"); else { rc = vdb_begin(d, imm && mv_true(imm), err, errlen); own = 0; begun = !rc; } }
        if (rc) {}
        else if (MC("startTransaction") || MC("endSessions")) {}
        else if (MC("startSession")) { if (!mv_setz(q, &o, "timeoutMinutes", mv_i(30))) rc = MQ_BIG(); }
        else if (MC("commitTransaction") || MC("abortTransaction")) { ends = 1; if (!d->in) rc = MQ_NO(VU_E_NOTFOUND, "no transaction is open"); else if (MC("commitTransaction") && !d->broken) rc = vdb_commit(d, err, errlen); else { int b = d->broken; d->broken = 0; rc = vdb_rollback(d, NULL, err, errlen); if (!rc && b && MC("commitTransaction")) rc = MQ_NO(VU_E_OTHER, "a command of this transaction failed: nothing was kept"); } }
        else if (read || change) {
            if (change && c0->t == M_STR) into = c0->u.s;
            if (MC("aggregate") && p && p->t == M_ARR && p->n && p->u.v[p->n - 1].t == M_OBJ && p->u.v[p->n - 1].n) { const MV *l = &p->u.v[p->n - 1].u.v[0], *t = l; if (mv_is(l, "$out") || mv_is(l, "$merge")) { change = 1; if (t->t == M_OBJ) t = mv_at(t, mv_is(l, "$out") ? "coll" : "into"); if (t && t->t == M_OBJ) t = mv_at(t, "coll"); into = t && t->t == M_STR && t->n ? t->u.s : NULL; hard = 1; } }
            if (into && !MC("delete") && !(d->in && d->only)) {                       /* a collection is made by the first command that writes to it */
                const MV *us = mv_at(&cmd, "upsert"), *ul = mv_at(&cmd, "updates"); int may = MC("insert") || MC("aggregate") || (us && mv_true(us));
                for (uint32_t k = 0; ul && ul->t == M_ARR && k < ul->n; k++) { const MV *u1 = mv_at(&ul->u.v[k], "upsert"); may |= u1 && mv_true(u1); }
                if (may && d->use) { char e[300] = ""; d->sys++; const int64_t is = vdb_rows(d, into, e, sizeof e); d->sys--; if (is == VU_E_NOTFOUND) { if (own && (rc = vdb_db_create(d, d->use, NULL, err, errlen)) == VU_E_EXISTS) rc = VU_OK; if (!rc && (rc = mc_make(q, into, NULL)) == VU_E_EXISTS) rc = VU_OK; if (!rc) err[0] = 0; else if (!err[0]) vu_fail(err, errlen, rc, "collection '%s' cannot be made", into); } }
                vt_code = 0;
            }
            if (MC("bulkWrite") && d->use) {                   /* and by bulkWrite: all that its inserts and upserts name */
                const MV *ops = mv_at(&cmd, "ops"), *ns = mv_at(&cmd, "nsInfo"); hard = 1;
                for (uint32_t k = 0; !rc && ops && ops->t == M_ARR && ns && ns->t == M_ARR && k < ops->n; k++) {
                    const MV *w = &ops->u.v[k], *us = w->t == M_OBJ ? mv_at(w, "upsert") : NULL, *nm; int64_t at; char e[300]; const char *dot;
                    if (w->t != M_OBJ || !w->n || !(mv_is(&w->u.v[0], "insert") || (us && mv_true(us))) || !mv_whole(&w->u.v[0], &at) || at < 0 || at >= ns->n || ns->u.v[at].t != M_OBJ || !(nm = mv_at(&ns->u.v[at], "ns")) || nm->t != M_STR || !(dot = strchr(nm->u.s, '.'))) continue;
                    d->sys++; const int64_t is = vdb_rows(d, dot + 1, e, sizeof e); d->sys--;
                    if (is == VU_E_NOTFOUND && ((rc = mc_make(q, dot + 1, NULL)) == VU_E_EXISTS)) rc = VU_OK;
                }
                vt_code = 0;
            }
            vd_pack(d);
            const uint32_t had = d->nchg, floor = d->floor;
            d->floor = had;
            if (!rc && own) rc = vdb_begin(d, change && hard, err, errlen);
            if (!rc) {
                int redo = own ? 0 : -1;
                rc = read ? mc_read(q, &cmd, &o) : mc_change(q, &cmd, &o, &redo);
                if (rc == VU_E_NOTFOUND && change && !read && (MC("delete") || MC("update") || MC("findAndModify") || MC("findandmodify"))) {      /* no such collection: nothing to do */
                    if (own || !d->nchg || 1) { rc = VU_OK; err[0] = 0; vt_code = 0; o = mv(M_OBJ); if (MC("findAndModify") || MC("findandmodify")) { if (!mv_setz(q, &o, "value", mv(M_NULL))) rc = MQ_BIG(); } else if (!mv_setz(q, &o, "n", mv_i(0)) || (MC("update") && !mv_setz(q, &o, "nModified", mv_i(0)))) rc = MQ_BIG(); }
                } else if (rc == VU_E_NOTFOUND && !own && into) rc = MQ_NO(VU_E_NOTFOUND, "collection '%s' does not exist: inside a transaction none is made", into);
                if (redo == 2) *again = 2;
                if (!rc && own && change) { rc = vdb_commit(d, err, errlen); *again = rc == VU_E_CONFLICT ? 1 : rc == VU_E_EXISTS && !hard ? asked < 1 ? 1 : 2 : 0; }      /* somebody else may have put the same _id there meanwhile: once more, then with the lock, where it is true */
            }
            if (own && d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
            else if (!own && rc) { vd_cut(d, had); if (d->in) d->broken = 1; }
            d->floor = floor;
        } else {
            int hit;
            const int makes = MC("create") || MC("drop") || MC("collMod") || MC("convertToCapped") || MC("renameCollection") || MC("createIndexes") || MC("dropIndexes"), looks = MC("listCollections") || MC("listIndexes") || MC("collStats") || MC("dbStats");
            if (d->in && makes) {                                     /* collections and their rules, as tables */
                if (d->only) rc = MQ_NO(VU_E_PERM, "the transaction may only read");
                else if (d->live || !(rc = vd_go_live(d, err, errlen))) { d->nest = 1; if (!(rc = md_schema(q, &cmd, &o, &hit)) && !hit) rc = MQ_NO(VU_E_UNSUPPORTED, "no such command"); d->nest = 0; }
                if (rc) d->broken = 1;
            } else if (d->in && !looks && !MC("ping") && !MC("hello") && !MC("buildInfo")) rc = MQ_NO(VU_E_ARG, "'%.*s' cannot be done inside a transaction", (int)c0->kn, c0->k);
            else if (!(rc = md_schema(q, &cmd, &o, &hit)) && !hit) rc = MQ_NO(VU_E_UNSUPPORTED, "no such command: '%.*s'", (int)(c0->kn < 60 ? c0->kn : 60), c0->k);
        }
    }
    (void)begun; (void)ends;
    if (rc > 0) rc = VU_E_OTHER;
    if (rc && !err[0]) vu_fail(err, errlen, rc, "the command failed");
    if (moved) { free(d->use); d->use = was; }
    vt_code = 0; mr_done();
    if (reply) {
        reply->n = 0;
        if (!rc) { if (!mv_setz(q, &o, "ok", mv_f(1))) rc = MQ_BIG(); else mv_put(reply, &o); }
        if (rc) { int c = mc_code(rc, err); reply->n = 0; vu_s(reply, "{\"ok\":{\"$numberDouble\":\"0.0\"},\"errmsg\":"); vu_q(reply, err); vu_f(reply, ",\"code\":{\"$numberInt\":\"%d\"},\"codeName\":\"%s\"", c, c == 11000 ? "DuplicateKey" : c == 59 ? "CommandNotFound" : mc_names[rc < 0 && rc >= -15 ? -rc - 1 : 14]); if (rc == VU_E_CONFLICT) vu_s(reply, ",\"errorLabels\":[\"TransientTransactionError\"]"); vu_s(reply, "}"); }
        wjb_put(reply, "", 1); reply->n--;
    }
    xm_free(&mem);
    return rc;
}
/* the name of a command for the log: its first key. Nothing else of it is written there */
static const char *mc_shape(const char *s, uint64_t n, char *out, size_t cap) {
    uint64_t k = 0; size_t m = 0;
    while (s && k < n && (s[k] == ' ' || s[k] == '\t' || s[k] == '\n' || s[k] == '\r' || s[k] == '{')) k++;
    if (!s || k >= n || (s[k] != '"' && s[k] != '\'')) return NULL;
    for (k++; k < n && isalpha((unsigned char)s[k]) && m + 1 < cap; k++) out[m++] = s[k];
    out[m] = 0;
    return m && k < n && (s[k] == '"' || s[k] == '\'') ? out : NULL;
}
static int vdb_doc_go(Vdb *d, const char *command, uint64_t n, WJBuf *reply, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!command || !reply) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (n > (64u << 20)) return vu_fail(err, errlen, VU_E_LIMIT, "a command can have 64 MiB");
    if (vd_gate) { const int no = vd_gate(2, command, n, err, errlen); if (no) return no; }
    char own[512] = "";
    if (errlen < 2) { err = own; errlen = sizeof own; }
    int hard = 0, turn = 0; double until = -1;
    for (int k = 0;; k++) {                                           /* as in vdb_exec */
        d->run++; md_empty = 0;
        int again = k, rc = mc_one(d, command, n, hard || k >= 5, &again, reply, err, errlen);
        if (!--d->run) vd_old_free(d);
        if (!rc && md_empty && !d->in && k < 9) {                    /* a stream without news */
            if (until < 0) { const char *w = strstr(command, "\"maxAwaitTimeMS\""); long ms = 0; if (w) { w += 16; while (*w == ':' || isspace((uint8_t)*w)) w++; if (!strncmp(w, "{\"$number", 9)) { w = strchr(w, ':'); while (w && (*w == ':' || *w == '"' || isspace((uint8_t)*w))) w++; } ms = w ? strtol(w, NULL, 10) : 0; } until = mono_now() + (ms > 0 ? (ms < 86400000 ? ms : 86400000) / 1000.0 : 0); }
            if (mono_now() < until && !v9_told(d->stop)) { v9_sleep_ms(turn < 10 ? 2 : turn < 100 ? 10 : 50); turn++; k--; reply->n = 0; continue; }
        }
        if (!rc || !again || k >= 8) return rc;
        uint8_t z = 0;
        if (again == 2) hard = 1; else { if (v9_random_bytes(&z, 1)) z = 7; v9_sleep_ms((1u << k) + z % (1u << k)); }
        err[0] = 0;
    }
}
int vdb_doc(Vdb *d, const char *command, uint64_t n, WJBuf *reply, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(VCOL_OP_STATEMENT, VCOL_SUB_DOC, err, errlen);
    uint64_t at_ = vd_at(d); const uint64_t had_ = reply ? reply->n : 0;
    HST_ENTER(d, NULL, 'D');
    int rc_ = vdb_doc_go(d, command, n, reply, err, errlen);
    for (int k = 0; k < 20 && vd_anew(d, &at_, rc_); k++) { if (reply) reply->n = had_; rc_ = vdb_doc_go(d, command, n, reply, err, errlen); }
    HST_LEAVE();
    if (d && !d->run && !d->frame) pg_let_go(d);
    char shape[48];
    if (c_.on && !c_.was && VCOL_LOG_ON(VCOL_SUB_DOC, rc_ < 0 ? VCOL_LVL_ERROR : VCOL_LVL_DEBUG)) c_.what = mc_shape(command, n, shape, sizeof shape);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
