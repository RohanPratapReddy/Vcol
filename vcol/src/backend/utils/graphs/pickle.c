/* utils/graphs/pickle.c: objects that other programs have written as bytes -> a graph of objects. Part of vcol.c, after files.c.
 *   pickle    Python, protocols 0 to 5 (Lib/pickletools.py)          marshal   Python, .pyc files and marshal.dumps
 *   java      ObjectOutputStream (Object Serialization, chapter 6)   v8        JavaScript: v8.serialize of Node
 *   gob       Go: encoding/gob
 * Such bytes are a list of steps that the usual loader does: it imports what they name and calls it, and so whoever made them can start any program. HERE EVERY STEP IS ONLY WRITTEN DOWN. A class
 * or a function is a name, a call is an object of the kind "call" with its arguments, a state is fields. There is no table of functions, nothing is looked up by a name from the bytes, and
 * nothing may be added that does (tests/forbidden.py). Instructions of a method are not taken over at all, only their number of bytes.
 * Sizes that the bytes state are compared with the bytes that are there before anything is made; every value and reference is counted against the limit of memory; nothing goes deeper than
 * SO_DEEP. Only an import that asks for it comes here: opening a .vcol file never does, and none of these formats is ever stored.
 *
 * Nodes: kind, class, value (a plain value), items, entries, fields, args, state (JSON), array and shape and order (type of the numbers), data (bytes). An object that is used once and holds plain
 * values only stands inside of the one that uses it. Every other one is a node, there is an edge to it, and a null where it belongs: edge: kind (item, entry, key, field, arg, state, class),
 * at (its place there) and name. Node 0 is the whole. Circles and objects that are used twice stay what they are. */

#define SO_DEEP 1000
#define SO_SHORT 256                                                   /* a longer text or number that is used twice is a node, so that few bytes cannot become many */
#define SO_INSIDE 50
enum { S_NULL, S_NO, S_YES, S_INT, S_FLOAT, S_TEXT, S_BYTES, S_RAW, S_NAME, S_HOLDS, S_ARRAY };      /* RAW: ready JSON; NAME: of a class or function */
enum { K_LIST, K_TUPLE, K_SET, K_FROZEN, K_DICT, K_MAP, K_OBJECT, K_CALL, K_ENUM, K_CODE, K_OUTSIDE, K_ERROR };
static const char *const SO_KIND[] = {"list", "tuple", "set", "frozenset", "dict", "map", "object", "call", "enum", "code", "outside", "error"};
enum { L_ITEM, L_ENTRY, L_FIELD, L_ARG, L_STATE, L_CLASS, L_KEY, L_GROUPS = L_CLASS };
static const char *const SO_EDGE[] = {"item", "entry", "field", "arg", "state", "class", "key"}, *const SO_CELL[] = {"items", "entries", "fields", "args", "state"};
/* a, b: b bytes at a, of the input or (own) of the text made here. name: a value, 0 none; head: links */
typedef struct { uint8_t t, kind, own, in, high; uint32_t refs, name, head, tail, num; uint64_t a, b; } SoV;
typedef struct { uint32_t val, name, next; uint8_t role; } SoL;
/* n: the end of what may be read now, a message of gob ends earlier than the input (all) */
typedef struct { const uint8_t *s; uint64_t n, at, all; SoV *v; uint64_t nv, capv; SoL *l; uint64_t nl, capl; WJBuf own; int bad, level; uint64_t left, most; char *err; size_t errlen; } So;

static uint32_t so_fail(So *o, const char *what) { if (!o->bad) { o->bad = 1; edit_fail(o->err, o->errlen, "byte %llu: %s", (unsigned long long)o->at, what); } return 0; }
static uint32_t so_new(So *o, int t, int kind) {
    if (o->bad) return 0;
    if (o->nv >= UINT32_MAX - 1 || o->nv * sizeof(SoV) + o->nl * sizeof(SoL) + o->own.n > o->most) return so_fail(o, "more objects than the limit of memory allows");
    if (o->nv == o->capv) { o->capv = o->capv * 2 + 64; o->v = (SoV *)nj_grow(o->v, o->capv * sizeof *o->v); }
    memset(&o->v[o->nv], 0, sizeof *o->v);
    o->v[o->nv].t = (uint8_t)t; o->v[o->nv].kind = (uint8_t)kind;
    return (uint32_t)o->nv++;
}
static void so_link(So *o, uint32_t to, int role, uint32_t name, uint32_t val) {
    if (o->bad) return;
    if (o->nl >= UINT32_MAX - 1 || o->nv * sizeof(SoV) + o->nl * sizeof(SoL) + o->own.n > o->most) { so_fail(o, "more references than the limit of memory allows"); return; }
    if (o->nl + 1 >= o->capl) { o->capl = o->capl * 2 + 64; o->l = (SoL *)nj_grow(o->l, o->capl * sizeof *o->l); }
    if (!o->nl) o->nl = 1;                                             /* 0 is the end of a list */
    SoV *v = &o->v[to];
    o->l[o->nl] = (SoL){val, name, 0, (uint8_t)role};
    if (v->tail) o->l[v->tail].next = (uint32_t)o->nl; else v->head = (uint32_t)o->nl;
    v->tail = (uint32_t)o->nl++;
}
static const uint8_t *so_p(const So *o, const SoV *v) { return v->own ? o->own.p + v->a : o->s + v->a; }
static uint32_t so_in_place(So *o, int t, uint64_t at, uint64_t n) { const uint32_t v = so_new(o, t, 0); if (v) { o->v[v].a = at; o->v[v].b = n; } return v; }
static uint32_t so_own(So *o, int t, const void *p, uint64_t n) {
    if (o->own.n + n > o->most) return so_fail(o, "texts larger than the limit of memory");
    const uint32_t v = so_new(o, t, 0);
    if (v) { wjb_put(&o->own, "", 0); o->v[v].own = 1; o->v[v].a = o->own.n; o->v[v].b = n; wjb_put(&o->own, p, n); }
    return v;
}
static uint32_t so_say(So *o, int t, const char *fmt, ...) {
    char b[400]; va_list a; va_start(a, fmt); const int n = vsnprintf(b, sizeof b, fmt, a); va_end(a);
    return so_own(o, t, b, n < 0 ? 0 : n >= (int)sizeof b ? sizeof b - 1 : (uint64_t)n);
}
static uint32_t so_int(So *o, int64_t x) { const uint32_t v = so_new(o, S_INT, 0); if (v) o->v[v].a = (uint64_t)x; return v; }
static uint32_t so_float(So *o, double x) {
    if (!isfinite(x)) return so_say(o, S_RAW, "{\"float\": \"%s\"}", isnan(x) ? "nan" : x < 0 ? "-inf" : "inf");
    const uint32_t v = so_new(o, S_FLOAT, 0); if (v) memcpy(&o->v[v].a, &x, 8); return v;
}
static uint32_t so_flag(So *o, int x) { return so_new(o, x ? S_YES : S_NO, 0); }
/* a whole number from the bytes of its size, the lowest first */
static uint32_t so_whole(So *o, const uint8_t *p, uint64_t n, int neg) {
    while (n && !p[n - 1]) n--;
    uint64_t m = 0;
    for (uint64_t k = n < 8 ? n : 8; k--;) m = m << 8 | p[k];
    if (n <= 8 && m <= (uint64_t)INT64_MAX + (neg != 0)) return so_int(o, neg ? (int64_t)(0 - m) : (int64_t)m);
    if (n <= 128) {                                                    /* JSON numbers up to 1024 bits; the way to ten digits costs the square of the length */
        uint32_t w[32] = {0}, part[40]; int np = 0, nw = 32; char t[400]; int l = 0;
        for (uint64_t k = 0; k < n; k++) w[k / 4] |= (uint32_t)p[k] << 8 * (k % 4);
        while (nw && !w[nw - 1]) nw--;
        while (nw) { uint64_t r = 0; for (int k = nw; k--;) { r = r << 32 | w[k]; w[k] = (uint32_t)(r / 1000000000u); r %= 1000000000u; } part[np++] = (uint32_t)r; while (nw && !w[nw - 1]) nw--; }
        l = snprintf(t, sizeof t, "%s%u", neg ? "-" : "", part[np - 1]);
        while (--np > 0) l += snprintf(t + l, sizeof t - (size_t)l, "%09u", part[np - 1]);
        return so_own(o, S_RAW, t, (uint64_t)l);
    }
    if (o->own.n + 2 * n > o->most) return so_fail(o, "a number larger than the limit of memory");
    const uint32_t v = so_own(o, S_RAW, neg ? "{\"int\": \"-0x" : "{\"int\": \"0x", neg ? 12 : 11);
    if (!v) return 0;
    char h[3];
    for (uint64_t k = n; k--;) { const int l = snprintf(h, 3, k == n - 1 ? "%x" : "%02x", p[k]); wjb_put(&o->own, h, (uint64_t)l); }
    wjb_put(&o->own, "\"}", 2);
    o->v[v].b = o->own.n - o->v[v].a;
    return v;
}
static uint32_t so_signed(So *o, const uint8_t *p, uint64_t n) {       /* two's complement, the lowest byte first */
    if (!n || !(p[n - 1] & 0x80)) return so_whole(o, p, n, 0);
    uint8_t *q = (uint8_t *)edit_xmalloc(n); int c = 1;
    for (uint64_t k = 0; k < n; k++) { c += (uint8_t)~p[k]; q[k] = (uint8_t)c; c >>= 8; }
    const uint32_t v = so_whole(o, q, n, 1);
    free(q);
    return v;
}
static uint32_t so_u64(So *o, uint64_t x) { uint8_t b[8]; for (int k = 0; k < 8; k++) b[k] = (uint8_t)(x >> 8 * k); return so_whole(o, b, 8, 0); }

/* ---- the bytes */
static const uint8_t *so_take(So *o, uint64_t n) {
    if (o->bad) return NULL;
    if (n > o->n - o->at) { so_fail(o, "it states more bytes than there are"); return NULL; }
    o->at += n;
    return o->s + (o->at - n);
}
static uint64_t so_le(So *o, int n) { const uint8_t *p = so_take(o, (uint64_t)n); uint64_t x = 0; for (int k = n; p && k--;) x = x << 8 | p[k]; return x; }
static uint64_t so_be(So *o, int n) { const uint8_t *p = so_take(o, (uint64_t)n); uint64_t x = 0; for (int k = 0; p && k < n; k++) x = x << 8 | p[k]; return x; }
static int so_byte(So *o) { const uint8_t *p = so_take(o, 1); return p ? *p : 0; }
static uint32_t so_part(So *o, int t, uint64_t n) { const uint64_t at = o->at; return so_take(o, n) ? so_in_place(o, t, at, n) : 0; }
static double so_real(uint64_t x) { double d; memcpy(&d, &x, 8); return d; }
static double so_real4(uint32_t x) { float d; memcpy(&d, &x, 4); return (double)d; }
/* a count of things of at least one byte each */
static uint64_t so_count(So *o, uint64_t n) { if (!o->bad && n > o->n - o->at) so_fail(o, "it states more values than there are bytes"); return o->bad ? 0 : n; }
static int so_deeper(So *o) { if (++o->level > SO_DEEP) so_fail(o, "nested deeper than 1,000 levels"); return !o->bad; }
static void so_utf8(WJBuf *b, uint32_t c) {
    uint8_t t[4]; int n;
    if (c < 0x80) { t[0] = (uint8_t)c; n = 1; } else if (c < 0x800) { t[0] = (uint8_t)(0xC0 | c >> 6); t[1] = (uint8_t)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { t[0] = (uint8_t)(0xE0 | c >> 12); t[1] = (uint8_t)(0x80 | (c >> 6 & 63)); t[2] = (uint8_t)(0x80 | (c & 63)); n = 3; }
    else { t[0] = (uint8_t)(0xF0 | c >> 18); t[1] = (uint8_t)(0x80 | (c >> 12 & 63)); t[2] = (uint8_t)(0x80 | (c >> 6 & 63)); t[3] = (uint8_t)(0x80 | (c & 63)); n = 4; }
    wjb_put(b, t, (uint64_t)n);
}
static uint32_t so_made(So *o, int t, WJBuf *b) { const uint32_t v = so_own(o, t, b->p ? (const char *)b->p : "", b->n); free(b->p); return v; }
static uint32_t so_latin(So *o, const uint8_t *p, uint64_t n) { WJBuf b = {0}; for (uint64_t k = 0; p && k < n; k++) so_utf8(&b, p[k]); return so_made(o, S_TEXT, &b); }
static int so_is(const So *o, uint32_t v, int t, const char *s) { return o->v[v].t == t && o->v[v].b == strlen(s) && !memcmp(so_p(o, &o->v[v]), s, o->v[v].b); }
static int so_any(const So *o, uint32_t v, int t, const char *const *s) { for (; *s; s++) if (so_is(o, v, t, *s)) return 1; return 0; }
static uint32_t so_dotted(So *o, uint32_t m, uint32_t q) {
    if (o->bad) return 0;
    if (o->v[m].t != S_TEXT || o->v[q].t != S_TEXT) return so_fail(o, "a name that is not a text");
    WJBuf b = {0};
    wjb_put(&b, so_p(o, &o->v[m]), o->v[m].b); wjb_put(&b, ".", 1); wjb_put(&b, so_p(o, &o->v[q]), o->v[q].b);
    return so_made(o, S_NAME, &b);
}
/* the k-th link with this role -> its value, 0: none. Both look at the first 64 links only: what is known by its form is small, and bytes can ask for this again and again */
static uint32_t so_nth(const So *o, uint32_t v, int role, uint32_t k) { int most = 64; for (uint32_t l = o->v[v].head; l && most--; l = o->l[l].next) if (o->l[l].role == role && !k--) return o->l[l].val; return 0; }
static uint64_t so_many(const So *o, uint32_t v, int role) { uint64_t n = 0; int most = 64; for (uint32_t l = o->v[v].head; l && most--; l = o->l[l].next) n += o->l[l].role == role; return n; }
static uint32_t so_holds(So *o, int kind) { return so_new(o, S_HOLDS, kind); }
/* the state of a value that is there already is replaced: whoever refers to it sees the new one */
static void so_become(So *o, uint32_t v, uint32_t from) { if (!o->bad) o->v[v] = o->v[from]; }
static uint32_t so_left_out(So *o, uint64_t n) { o->left += n; return so_say(o, S_RAW, "{\"left out\": %llu}", (unsigned long long)n); }

/* ================================================================ pickle: well known things by fixed rules, all others as they are */

static uint32_t so_when(So *o, int y, int mo, int d, int h, int mi, int s, int us, int what) {      /* what: 1 date, 2 time, 3 both */
    if ((what & 1 && (mo < 1 || mo > 12 || d < 1 || d > 31)) || (what & 2 && (h > 23 || mi > 59 || s > 59 || us > 999999))) return 0;
    char t[80]; int l = 0;
    if (what & 1) l = snprintf(t, sizeof t, "%04d-%02d-%02d%s", y, mo, d, what & 2 ? "T" : "");
    if (what & 2) l += snprintf(t + l, sizeof t - (size_t)l, "%02d:%02d:%02d", h, mi, s);
    if (what & 2 && us) snprintf(t + l, sizeof t - (size_t)l, ".%06d", us);
    return so_say(o, S_RAW, "{\"%s\": \"%s\"}", what == 1 ? "date" : what == 2 ? "time" : "datetime", t);
}
/* "<f8" of a call numpy.dtype('f8', ..) with its state (3, '<', ..). -> bytes of one number, 0: none of the plain types */
static uint32_t so_dtype(const So *o, uint32_t v, char out[16]) {
    static const char *const names[] = {"numpy.dtype", "numpy.dtypes.dtype", NULL};
    if (o->v[v].t != S_HOLDS || o->v[v].kind != K_CALL || !so_any(o, o->v[v].name, S_NAME, names)) return 0;
    const uint32_t c = so_nth(o, v, L_ARG, 0), s = so_nth(o, v, L_STATE, 0), e = s ? so_nth(o, s, L_ITEM, 1) : 0;
    if (!c || (o->v[c].t != S_TEXT && o->v[c].t != S_BYTES) || o->v[c].b < 2 || o->v[c].b > 3) return 0;
    const uint8_t *p = so_p(o, &o->v[c]);
    uint32_t w = 0;
    for (uint64_t k = 1; k < o->v[c].b; k++) { if (p[k] < '0' || p[k] > '9') return 0; w = w * 10 + (uint32_t)(p[k] - '0'); }
    if (!strchr("biufcmM", p[0]) || (w != 1 && w != 2 && w != 4 && w != 8 && !(w == 16 && p[0] == 'c'))) return 0;
    const char end = w == 1 ? '|' : e && (o->v[e].t == S_TEXT || o->v[e].t == S_BYTES) && o->v[e].b == 1 ? (char)so_p(o, &o->v[e])[0] : '<';
    if (!strchr("<>|=", end) || p[0] == 'm' || p[0] == 'M') return 0;        /* dates have a unit in the state: they stay as they are */
    snprintf(out, 16, "%c%c%u", end == '=' ? '<' : end, p[0], w);
    return w;
}
/* numbers: type, shape (a tuple), bytes. 0: they do not fit together */
static uint32_t so_array(So *o, const char *type, uint32_t w, uint32_t shape, uint32_t data, int fortran) {
    if (o->bad || o->v[shape].t != S_HOLDS || o->v[data].t != S_BYTES || !w) return 0;
    uint64_t n = w; int zero = 0;
    for (uint32_t l = o->v[shape].head; l; l = o->l[l].next) {
        const SoV *x = &o->v[o->l[l].val];
        if (x->t != S_INT || (int64_t)x->a < 0) return 0;
        if (!x->a) zero = 1; else if (n > UINT64_MAX / x->a) return 0; else n *= x->a;
    }
    if ((zero ? 0 : n) != o->v[data].b) return 0;
    const uint32_t a = so_new(o, S_ARRAY, fortran != 0), t = so_say(o, S_TEXT, "%s", type);
    if (!t) return 0;
    o->v[a].name = t; o->v[a].own = o->v[data].own; o->v[a].a = o->v[data].a; o->v[a].b = o->v[data].b;
    for (uint32_t l = o->v[shape].head; l; l = o->l[l].next) so_link(o, a, L_ITEM, 0, o->l[l].val);
    return a;
}
static uint32_t so_number(So *o, const char *type, uint32_t w, const uint8_t *p) {      /* one number with its type */
    uint64_t x = 0; char t[40];
    for (uint32_t k = 0; k < w; k++) x = x << 8 | p[type[0] == '>' ? k : w - 1 - k];
    const char c = type[1];
    if (c == 'f' && w >= 4) {
        const double d = w == 8 ? so_real(x) : so_real4((uint32_t)x);
        if (!isfinite(d)) snprintf(t, sizeof t, "\"%s\"", isnan(d) ? "nan" : d < 0 ? "-inf" : "inf"); else snprintf(t, sizeof t, "%.17g", d);
    } else if (c == 'i') snprintf(t, sizeof t, "%lld", (long long)((int64_t)(x << (64 - 8 * w)) >> (64 - 8 * w)));
    else if (c == 'u') snprintf(t, sizeof t, "%llu", (unsigned long long)x);
    else if (c == 'b') snprintf(t, sizeof t, "%s", x ? "true" : "false");
    else return 0;
    return so_say(o, S_RAW, "{\"number\": [\"%s\", %s]}", type, t);
}
/* what the bytes would have called -> a value. Compared with a few names, which mean plain data; no name leads to anything that could run */
static uint32_t so_called(So *o, uint32_t f, uint32_t args, int make) {
    static const char *const again[] = {"copyreg._reconstructor", "copy_reg._reconstructor", NULL}, *const encode[] = {"_codecs.encode", NULL}, *const sets[] = {"builtins.set", "__builtin__.set", NULL},
        *const frozen[] = {"builtins.frozenset", "__builtin__.frozenset", NULL}, *const raw[] = {"builtins.bytearray", "__builtin__.bytearray", "builtins.bytes", "__builtin__.bytes", NULL},
        *const cx[] = {"builtins.complex", "__builtin__.complex", NULL}, *const scalar[] = {"numpy.core.multiarray.scalar", "numpy._core.multiarray.scalar", NULL},
        *const buffer[] = {"numpy.core.numeric._frombuffer", "numpy._core.numeric._frombuffer", NULL}, *const code[] = {"types.CodeType", "builtins.code", "__builtin__.code", "dill._dill._create_code", "code.code", NULL};
    if (o->bad) return 0;
    if (o->v[args].t != S_HOLDS || o->v[args].kind != K_TUPLE) return so_fail(o, "arguments that are not a tuple");
    const uint64_t n = so_many(o, args, L_ITEM);
    const uint32_t a = so_nth(o, args, L_ITEM, 0), b = so_nth(o, args, L_ITEM, 1);
    const SoV A = o->v[a], B = o->v[b];                               /* copies: so_new moves the values */
    uint32_t v = 0; int is_code = so_any(o, f, S_NAME, code);
    if (!is_code && o->v[f].t == S_HOLDS && o->v[f].kind == K_CALL) { const uint32_t w = so_nth(o, f, L_ARG, 0); is_code = w && (so_is(o, w, S_TEXT, "CodeType") || so_any(o, w, S_NAME, code)); }
    if (make == K_CALL && !is_code && o->v[f].t == S_NAME) {
        if (so_any(o, f, S_NAME, again) && n == 3) {
            v = so_holds(o, K_OBJECT);
            if (v) { o->v[v].name = a; const uint32_t s = so_nth(o, args, L_ITEM, 2); if (o->v[s].t != S_NULL) so_link(o, v, L_ARG, 0, s); }
            return v;
        }
        if (so_any(o, f, S_NAME, encode) && n == 2 && A.t == S_TEXT && (so_is(o, b, S_TEXT, "latin1") || so_is(o, b, S_TEXT, "latin-1")) && wj_utf8(so_p(o, &A), A.b)) {
            WJBuf t = {0}; const uint8_t *p = so_p(o, &A); int fits = 1;
            for (uint64_t k = 0; k < A.b && fits; k++) { uint8_t c = p[k]; if (c >= 0x80) { fits = c <= 0xC3; if (fits) c = (uint8_t)(c << 6 | (p[++k] & 63)); } wjb_put(&t, &c, 1); }
            if (fits) return so_made(o, S_BYTES, &t);
            free(t.p);
        }
        const int set = so_any(o, f, S_NAME, sets), fr = !set && so_any(o, f, S_NAME, frozen);
        if ((set || fr) && n < 2 && (!n || (A.t == S_HOLDS && (A.kind == K_LIST || A.kind == K_TUPLE)))) {
            v = so_holds(o, set ? K_SET : K_FROZEN);
            for (uint32_t l = n ? A.head : 0; l && !o->bad; l = o->l[l].next) so_link(o, v, L_ITEM, 0, o->l[l].val);
            return v;
        }
        if (so_any(o, f, S_NAME, raw) && (!n || (n == 1 && A.t == S_BYTES))) return n ? a : so_own(o, S_BYTES, "", 0);
        if (so_any(o, f, S_NAME, cx) && n == 2 && A.t == S_FLOAT && B.t == S_FLOAT) return so_say(o, S_RAW, "{\"complex\": [%.17g, %.17g]}", so_real(A.a), so_real(B.a));
        if (n == 1 && A.t == S_BYTES) {
            const uint8_t *p = so_p(o, &A);
            if (so_is(o, f, S_NAME, "datetime.datetime") && A.b == 10) v = so_when(o, p[0] << 8 | p[1], p[2], p[3], p[4], p[5], p[6], p[7] << 16 | p[8] << 8 | p[9], 3);
            else if (so_is(o, f, S_NAME, "datetime.date") && A.b == 4) v = so_when(o, p[0] << 8 | p[1], p[2], p[3], 0, 0, 0, 0, 1);
            else if (so_is(o, f, S_NAME, "datetime.time") && A.b == 6) v = so_when(o, 0, 0, 0, p[0], p[1], p[2], p[3] << 16 | p[4] << 8 | p[5], 2);
            if (v || o->bad) return v;
        }
        if (so_is(o, f, S_NAME, "datetime.timedelta") && n == 3 && A.t == S_INT && B.t == S_INT && o->v[so_nth(o, args, L_ITEM, 2)].t == S_INT)
            return so_say(o, S_RAW, "{\"timedelta\": [%lld, %lld, %lld]}", (long long)A.a, (long long)B.a, (long long)o->v[so_nth(o, args, L_ITEM, 2)].a);
        const int dec = so_is(o, f, S_NAME, "decimal.Decimal"), fra = !dec && so_is(o, f, S_NAME, "fractions.Fraction");
        if ((dec || fra) && n == 1 && A.t == S_TEXT && A.b && A.b < 300) {
            char t[300]; memcpy(t, so_p(o, &A), A.b); t[A.b] = 0;
            if (strspn(t, "0123456789+-./eEINafintysNQ") == A.b) return so_say(o, S_RAW, "{\"%s\": \"%s\"}", dec ? "decimal" : "fraction", t);
        }
        if (fra && n == 2 && A.t == S_INT && B.t == S_INT) return so_say(o, S_RAW, "{\"fraction\": \"%lld/%lld\"}", (long long)A.a, (long long)B.a);
        char type[16]; uint32_t w;
        if (so_any(o, f, S_NAME, scalar) && n == 2 && (w = so_dtype(o, a, type)) && B.t == S_BYTES && B.b == w && w <= 8) { v = so_number(o, type, w, so_p(o, &B)); if (v || o->bad) return v; }
        if (so_any(o, f, S_NAME, buffer) && n == 4 && (w = so_dtype(o, b, type))) {
            const uint32_t order = so_nth(o, args, L_ITEM, 3);
            v = so_array(o, type, w, so_nth(o, args, L_ITEM, 2), a, so_is(o, order, S_TEXT, "F"));
            if (v || o->bad) return v;
        }
    }
    v = so_holds(o, is_code ? K_CODE : make);
    if (!v) return 0;
    o->v[v].name = f;
    for (uint32_t l = o->v[args].head; l && !o->bad; l = o->l[l].next) {
        const uint32_t x = o->l[l].val;
        so_link(o, v, L_ARG, 0, is_code && o->v[x].t == S_BYTES ? so_left_out(o, o->v[x].b) : x);
    }
    return v;
}
static void so_build(So *o, uint32_t v, uint32_t s) {
    static const char *const again[] = {"numpy.core.multiarray._reconstruct", "numpy._core.multiarray._reconstruct", NULL};
    if (o->bad) return;
    if (o->v[v].t != S_HOLDS) { so_fail(o, "a state for something that has none"); return; }
    if (o->v[v].kind == K_CALL && so_any(o, o->v[v].name, S_NAME, again) && so_is(o, so_nth(o, v, L_ARG, 0), S_NAME, "numpy.ndarray") && o->v[s].t == S_HOLDS && so_many(o, s, L_ITEM) == 5) {
        char type[16]; const uint32_t w = so_dtype(o, so_nth(o, s, L_ITEM, 2), type);
        const uint32_t a = so_array(o, type, w, so_nth(o, s, L_ITEM, 1), so_nth(o, s, L_ITEM, 4), o->v[so_nth(o, s, L_ITEM, 3)].t == S_YES);
        if (a) { so_become(o, v, a); return; }
    }
    so_link(o, v, L_STATE, 0, s);
}
typedef struct { uint32_t *p; uint64_t n, cap; } SoList;
static void so_push(SoList *l, uint32_t v) { if (l->n == l->cap) { l->cap = l->cap * 2 + 64; l->p = (uint32_t *)nj_grow(l->p, l->cap * 4); } l->p[l->n++] = v; }
static const uint8_t *so_line(So *o, uint64_t *n) {
    const uint8_t *p = o->s + o->at, *e = o->bad ? NULL : (const uint8_t *)memchr(p, '\n', o->n - o->at);
    *n = 0;
    if (!e) { so_fail(o, "a line without an end"); return NULL; }
    *n = (uint64_t)(e - p); o->at += *n + 1;
    if (*n && p[*n - 1] == '\r') --*n;
    return p;
}
static uint32_t so_hex(const uint8_t *p, uint64_t n, uint64_t want, uint32_t *c) {
    *c = 0;
    if (n < want) return 0;
    for (uint64_t k = 0; k < want; k++) { const uint8_t h = p[k]; const int x = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1; if (x < 0) return 0; *c = *c << 4 | (uint32_t)x; }
    return 1;
}
static uint32_t so_quoted(So *o, const uint8_t *p, uint64_t n) {       /* 'text' of Python 2, a str of bytes: a text when it is plain ASCII */
    if (n < 2 || (p[0] != '\'' && p[0] != '"') || p[n - 1] != p[0]) return so_fail(o, "a text without quotation marks");
    WJBuf b = {0}; int plain = 1, bad = 0;
    for (uint64_t k = 1; k < n - 1 && !bad; k++) {
        uint8_t c = p[k]; uint32_t x;
        if (c == '\\') {
            static const char from[] = "\\'\"nrtabfv", to[] = "\\'\"\n\r\t\a\b\f\v";
            if (++k >= n - 1) { bad = 1; break; }
            const char *q = p[k] ? strchr(from, p[k]) : NULL;
            if (q) c = (uint8_t)to[q - from];
            else if (p[k] == 'x' && so_hex(p + k + 1, n - 1 - (k + 1), 2, &x)) { c = (uint8_t)x; k += 2; }
            else if (p[k] >= '0' && p[k] <= '7') { x = 0; for (int z = 0; z < 3 && k < n - 1 && p[k] >= '0' && p[k] <= '7'; z++) x = x * 8 + (uint32_t)(p[k++] - '0'); k--; c = (uint8_t)x; }
            else { wjb_put(&b, "\\", 1); c = p[k]; }
        }
        plain &= c < 0x80; wjb_put(&b, &c, 1);
    }
    if (bad) { free(b.p); return so_fail(o, "a text that ends in the middle"); }
    return so_made(o, plain ? S_TEXT : S_BYTES, &b);
}
static uint32_t so_unicode(So *o, const uint8_t *p, uint64_t n) {      /* raw-unicode-escape */
    WJBuf b = {0};
    for (uint64_t k = 0; k < n; k++) {
        uint32_t c = p[k], x;
        if (c == '\\' && k + 1 < n && (p[k + 1] == 'u' || p[k + 1] == 'U')) { const uint64_t w = p[k + 1] == 'u' ? 4 : 8; if (!so_hex(p + k + 2, n - k - 2, w, &x) || x > 0x10FFFF) { free(b.p); return so_fail(o, "a character that is none"); } c = x; k += w + 1; }
        so_utf8(&b, c);
    }
    return so_made(o, S_TEXT, &b);
}
static uint32_t so_pickle(So *o, int *protocol) {
    SoList st = {0}, marks = {0}, memo = {0};
    W5Map at; w5map_init(&at);                                         /* number in the pickle -> place in memo. The number is only compared, it can be anything */
    uint32_t out = 0; uint64_t auto_ = 0;
    *protocol = 0;
#define TOP(k) (st.n >= (k) + (marks.n ? marks.p[marks.n - 1] : 0) ? st.p[st.n - (k)] : so_fail(o, "a step that takes more than there is"))
#define POP() (st.n > (marks.n ? marks.p[marks.n - 1] : 0) ? st.p[--st.n] : so_fail(o, "a step that takes more than there is"))
#define MARKED() (marks.n ? marks.p[--marks.n] : so_fail(o, "a step that needs a mark"))
    while (!o->bad && !out) {
        const int op = so_byte(o); uint64_t n; const uint8_t *p; uint32_t v = 0, x, y, z, from; int pushes = 1;
        if (o->bad) break;
        switch (op) {
        case 0x80: *protocol = so_byte(o); if (*protocol > 5) so_fail(o, "a pickle of a protocol after 5"); pushes = 0; break;
        case 0x95: n = so_le(o, 8); so_count(o, n); pushes = 0; break;      /* a frame: only says how much to read at once */
        case '.': v = POP(); if (!o->bad && (st.n || marks.n)) so_fail(o, "values are left over at the end"); out = v; pushes = 0; break;
        case '(': so_push(&marks, (uint32_t)st.n); pushes = 0; break;
        case '0': if (marks.n && marks.p[marks.n - 1] == st.n) marks.n--; else (void)POP(); pushes = 0; break;
        case '1': from = MARKED(); if (!o->bad) st.n = from; pushes = 0; break;
        case '2': v = TOP(1); break;
        case 'N': v = so_new(o, S_NULL, 0); break;
        case 0x88: case 0x89: v = so_flag(o, op == 0x88); break;
        case 'J': v = so_int(o, (int32_t)so_le(o, 4)); break;
        case 'K': v = so_int(o, so_byte(o)); break;
        case 'M': v = so_int(o, (int64_t)so_le(o, 2)); break;
        case 0x8A: n = (uint64_t)so_byte(o); if ((p = so_take(o, n))) v = so_signed(o, p, n); break;
        case 0x8B: n = so_le(o, 4); if ((p = so_take(o, n))) v = so_signed(o, p, n); break;
        case 'I': case 'L': {
            WJBuf t = {0}; int64_t i;
            p = so_line(o, &n);
            if (!p) break;
            if (op == 'I' && n == 2 && p[0] == '0' && (p[1] == '0' || p[1] == '1')) { v = so_flag(o, p[1] == '1'); break; }
            if (op == 'L' && n && p[n - 1] == 'L') n--;
            const int w = n > 5000 ? 0 : nf_whole(p, n, &i, &t);
            v = w == 1 ? so_int(o, i) : w == 2 ? so_own(o, S_RAW, t.p, t.n) : so_fail(o, "this is no whole number");
            free(t.p);
        } break;
        case 'F': { double d; p = so_line(o, &n); if (p) v = nf_real(p, n, &d) ? so_float(o, d) : so_fail(o, "this is no number"); } break;
        case 'G': v = so_float(o, so_real(so_be(o, 8))); break;
        case 'S': p = so_line(o, &n); if (p) v = so_quoted(o, p, n); break;
        case 'V': p = so_line(o, &n); if (p) v = so_unicode(o, p, n); break;
        case 'T': case 'U': {                                          /* str of Python 2 */
            n = op == 'U' ? (uint64_t)so_byte(o) : so_le(o, 4);
            v = so_part(o, S_BYTES, n);
            if (v) { int plain = 1; p = so_p(o, &o->v[v]); for (uint64_t k = 0; k < n && plain; k++) plain = p[k] < 0x80; if (plain) o->v[v].t = S_TEXT; }
        } break;
        case 0x8C: v = so_part(o, S_TEXT, (uint64_t)so_byte(o)); break;
        case 'X': n = so_le(o, 4); v = so_part(o, S_TEXT, n); break;
        case 0x8D: n = so_le(o, 8); v = so_part(o, S_TEXT, n); break;
        case 'C': v = so_part(o, S_BYTES, (uint64_t)so_byte(o)); break;
        case 'B': n = so_le(o, 4); v = so_part(o, S_BYTES, n); break;
        case 0x8E: case 0x96: n = so_le(o, 8); v = so_part(o, S_BYTES, n); break;
        case 0x97: v = so_holds(o, K_OUTSIDE); so_link(o, v, L_FIELD, so_say(o, S_TEXT, "buffer"), so_new(o, S_NULL, 0)); break;
        case 0x98: (void)TOP(1); pushes = 0; break;
        case ']': case '}': case ')': case 0x8F: v = so_holds(o, op == ']' ? K_LIST : op == '}' ? K_DICT : op == ')' ? K_TUPLE : K_SET); break;
        case 'l': case 't': case 0x91:
            from = MARKED(); v = so_holds(o, op == 'l' ? K_LIST : op == 't' ? K_TUPLE : K_FROZEN);
            for (uint64_t k = from; k < st.n && !o->bad; k++) so_link(o, v, L_ITEM, 0, st.p[k]);
            if (!o->bad) st.n = from;
            break;
        case 0x85: case 0x86: case 0x87:
            n = (uint64_t)op - 0x84; (void)TOP(n); v = so_holds(o, K_TUPLE);
            for (uint64_t k = st.n - (o->bad ? st.n : n); k < st.n && !o->bad; k++) so_link(o, v, L_ITEM, 0, st.p[k]);
            if (!o->bad) st.n -= n;
            break;
        case 'a': x = POP(); y = TOP(1); if (!o->bad && o->v[y].t != S_HOLDS) so_fail(o, "an item for something that holds none"); so_link(o, y, L_ITEM, 0, x); pushes = 0; break;
        case 's': x = POP(); z = POP(); y = TOP(1); if (!o->bad && o->v[y].t != S_HOLDS) so_fail(o, "an entry for something that holds none"); so_link(o, y, L_ENTRY, z, x); pushes = 0; break;
        case 'd': case 'u': case 'e': case 0x90:
            from = MARKED();
            if (o->bad) break;
            if (op == 'd') v = so_holds(o, K_DICT); else { n = marks.n ? marks.p[marks.n - 1] : 0; v = from > n ? st.p[from - 1] : so_fail(o, "a step that takes more than there is"); pushes = 0; }
            if (!o->bad && o->v[v].t != S_HOLDS) so_fail(o, "items for something that holds none");
            if ((op == 'd' || op == 'u') && (st.n - from) % 2) so_fail(o, "a key without a value");
            for (uint64_t k = from; k < st.n && !o->bad; k++) { if (op == 'd' || op == 'u') { so_link(o, v, L_ENTRY, st.p[k], st.p[k + 1]); k++; } else so_link(o, v, L_ITEM, 0, st.p[k]); }
            if (!o->bad) st.n = from;
            break;
        case 'p': case 'q': case 'r': case 0x94: case 'g': case 'h': case 'j': {
            uint64_t no = 0; int added = 0;
            if (op == 'p' || op == 'g') { int64_t i = -1; WJBuf t = {0}; p = so_line(o, &n); if (p && (nf_whole(p, n, &i, &t) != 1 || i < 0)) so_fail(o, "a place in the memo that is none"); free(t.p); no = (uint64_t)i; }
            else no = op == 0x94 ? auto_ : so_le(o, op == 'q' || op == 'h' ? 1 : 4);
            if (o->bad) break;
            if (op == 'g' || op == 'h' || op == 'j') { const int64_t i = w5map_get(&at, &no, 8); v = i < 0 ? so_fail(o, "something that was never kept is used") : memo.p[i]; break; }
            x = TOP(1); pushes = 0;
            if (o->bad) break;
            const uint64_t i = w5map_put(&at, &no, 8, &added);
            if (added) { so_push(&memo, x); auto_++; } else memo.p[i] = x;
        } break;
        case 'c': case 'i': {
            uint64_t m; const uint8_t *q;
            p = so_line(o, &n); q = so_line(o, &m);
            if (o->bad) break;
            v = so_dotted(o, so_own(o, S_TEXT, p, n), so_own(o, S_TEXT, q, m));
            if (op == 'c') break;
            from = MARKED(); x = so_holds(o, K_TUPLE);
            for (uint64_t k = from; k < st.n && !o->bad; k++) so_link(o, x, L_ITEM, 0, st.p[k]);
            if (!o->bad) st.n = from;
            v = so_called(o, v, x, K_OBJECT);
        } break;
        case 0x93: x = POP(); y = POP(); v = so_dotted(o, y, x); break;
        case 'o':
            from = MARKED(); x = so_holds(o, K_TUPLE);
            if (!o->bad && from >= st.n) so_fail(o, "an object without a class");
            for (uint64_t k = from + 1ull; k < st.n && !o->bad; k++) so_link(o, x, L_ITEM, 0, st.p[k]);
            if (o->bad) break;
            v = st.p[from]; st.n = from; v = so_called(o, v, x, K_OBJECT);
            break;
        case 'R': case 0x81: x = POP(); y = POP(); v = so_called(o, y, x, op == 'R' ? K_CALL : K_OBJECT); break;
        case 0x92:
            z = POP(); x = POP(); y = POP(); v = so_called(o, y, x, K_OBJECT);
            if (!o->bad && o->v[z].t != S_HOLDS) so_fail(o, "named arguments that are none");
            for (uint32_t l = o->bad ? 0 : o->v[z].head; l && !o->bad; l = o->l[l].next) so_link(o, v, L_ARG, o->l[l].name, o->l[l].val);
            break;
        case 'b': x = POP(); y = TOP(1); so_build(o, y, x); pushes = 0; break;
        case 0x82: case 0x83: case 0x84: v = so_say(o, S_NAME, "copyreg.extension:%u", (unsigned)so_le(o, op == 0x82 ? 1 : op == 0x83 ? 2 : 4)); break;
        case 'P': p = so_line(o, &n); v = so_holds(o, K_OUTSIDE); if (p) so_link(o, v, L_ARG, 0, so_latin(o, p, n)); break;
        case 'Q': x = POP(); v = so_holds(o, K_OUTSIDE); so_link(o, v, L_ARG, 0, x); break;
        default: o->at--; so_fail(o, "a step that no protocol from 0 to 5 has");
        }
        if (pushes && !o->bad) { if (st.n >= UINT32_MAX - 1) so_fail(o, "too many values"); else so_push(&st, v); }
    }
#undef TOP
#undef POP
#undef MARKED
    free(st.p); free(marks.p); free(memo.p); w5map_free(&at);
    return out;
}

/* ================================================================ marshal: Python */

typedef struct { SoList refs; int old; } SoMarshal;                    /* old: code objects as before Python 3.11 */
static uint32_t so_marshal(So *o, SoMarshal *m, int *null) {
    static const char *const now[] = {"instructions", "constants", "names", "variables", "variable kinds", "file", "name", "id", "line", "lines", "catches"},
        *const then[] = {"instructions", "constants", "names", "variables", "free", "cells", "file", "name", "line", "lines"};
    static const char *const count[2][6] = {{"arguments", "positional only", "keyword only", "pile", "flags", NULL}, {"arguments", "positional only", "keyword only", "locals", "pile", "flags"}};
    *null = 0;
    if (!so_deeper(o)) return 0;
    const int tag = so_byte(o), keep = tag & 0x80, t = tag & 0x7F; const uint64_t slot = m->refs.n;
    uint64_t n; const uint8_t *p; uint32_t v = 0; int none = 0;
    if (keep) so_push(&m->refs, 0);
#define KEEP() do { if (keep) m->refs.p[slot] = v; } while (0)
    switch (t) {
    case '0': *null = 1; break;
    case 'N': v = so_new(o, S_NULL, 0); break;
    case 'F': case 'T': v = so_flag(o, t == 'T'); break;
    case 'S': v = so_say(o, S_NAME, "StopIteration"); break;
    case '.': v = so_say(o, S_NAME, "Ellipsis"); break;
    case 'i': v = so_int(o, (int32_t)so_le(o, 4)); break;
    case 'I': v = so_int(o, (int64_t)so_le(o, 8)); break;
    case 'g': v = so_float(o, so_real(so_le(o, 8))); break;
    case 'y': { const double a = so_real(so_le(o, 8)), b = so_real(so_le(o, 8)); v = so_holds(o, K_OBJECT); if (v) { const uint32_t c = so_say(o, S_NAME, "builtins.complex"); o->v[v].name = c; so_link(o, v, L_ARG, 0, so_float(o, a)); so_link(o, v, L_ARG, 0, so_float(o, b)); } } break;
    case 'f': { double d; n = (uint64_t)so_byte(o); p = so_take(o, n); if (p) v = nf_real(p, n, &d) ? so_float(o, d) : so_fail(o, "this is no number"); } break;
    case 'l': {
        const int32_t s = (int32_t)so_le(o, 4); n = s < 0 ? 0 - (uint64_t)(int64_t)s : (uint64_t)s;
        p = so_take(o, 2 * n);
        if (!p) break;
        uint8_t *b = (uint8_t *)edit_xmalloc(2 * n + 8); memset(b, 0, 2 * n + 8);
        for (uint64_t k = 0; k < n; k++) {                             /* 15 bits each */
            const uint32_t d = (uint32_t)(p[2 * k] | p[2 * k + 1] << 8); const uint64_t bit = 15 * k;
            if (d > 0x7FFF) { so_fail(o, "a digit that is none"); break; }
            const uint32_t w = d << (bit & 7);
            b[bit >> 3] |= (uint8_t)w; b[(bit >> 3) + 1] |= (uint8_t)(w >> 8); b[(bit >> 3) + 2] |= (uint8_t)(w >> 16);
        }
        if (!o->bad) v = so_whole(o, b, 2 * n + 1, s < 0);
        free(b);
    } break;
    case 's': n = so_le(o, 4); v = so_part(o, S_BYTES, n); break;
    case 't': case 'u': n = so_le(o, 4); v = so_part(o, S_TEXT, n); break;
    case 'a': case 'A': n = so_le(o, 4); p = so_take(o, n); if (p) v = so_latin(o, p, n); break;
    case 'z': case 'Z': n = (uint64_t)so_byte(o); p = so_take(o, n); if (p) v = so_latin(o, p, n); break;
    case '(': case ')': case '[': case '<': case '>':
        n = so_count(o, t == ')' ? (uint64_t)so_byte(o) : so_le(o, 4));
        v = so_holds(o, t == '[' ? K_LIST : t == '<' ? K_SET : t == '>' ? K_FROZEN : K_TUPLE); KEEP();
        for (uint64_t k = 0; k < n && !o->bad; k++) { const uint32_t x = so_marshal(o, m, &none); if (none) so_fail(o, "an item is missing"); so_link(o, v, L_ITEM, 0, x); }
        break;
    case '{':
        v = so_holds(o, K_DICT); KEEP();
        while (!o->bad) { const uint32_t k = so_marshal(o, m, &none); if (none) break; const uint32_t x = so_marshal(o, m, &none); if (none) so_fail(o, "a key without a value"); so_link(o, v, L_ENTRY, k, x); }
        none = 0;
        break;
    case ':':
        v = so_holds(o, K_OBJECT); KEEP();
        if (v) { const uint32_t c = so_say(o, S_NAME, "builtins.slice"); o->v[v].name = c; }
        for (int k = 0; k < 3 && !o->bad; k++) { const uint32_t x = so_marshal(o, m, &none); if (none) so_fail(o, "a part is missing"); so_link(o, v, L_ARG, 0, x); }
        break;
    case 'r': n = so_le(o, 4); v = o->bad ? 0 : n < m->refs.n && m->refs.p[n] ? m->refs.p[n] : so_fail(o, "a reference to nothing"); break;
    case 'c': {
        v = so_holds(o, K_CODE); KEEP();
        const char *const *part = m->old ? then : now; const int parts = m->old ? 10 : 11, line = 8;
        for (int k = 0; k < (m->old ? 6 : 5) && !o->bad; k++) { const uint32_t x = so_int(o, (int32_t)so_le(o, 4)); so_link(o, v, L_FIELD, so_say(o, S_TEXT, "%s", count[m->old][k]), x); }
        for (int k = 0; k < parts && !o->bad; k++) {
            uint32_t x = k == line ? so_int(o, (int32_t)so_le(o, 4)) : so_marshal(o, m, &none);
            if (o->bad) break;
            if (none) { so_fail(o, "a part of a method is missing"); break; }
            const int tables = !k || k > line || (!m->old && k == 4), text = m->old ? k == 6 || k == 7 : k >= 5 && k <= 7;
            if (tables ? o->v[x].t != S_BYTES : text ? o->v[x].t != S_TEXT : k == line ? 0 : o->v[x].t != S_HOLDS || o->v[x].kind != K_TUPLE) { so_fail(o, "a method in a form that is not known"); break; }
            if (tables && k) continue;                                 /* tables that say something about the instructions only */
            if (!k) x = so_left_out(o, o->v[x].b);
            so_link(o, v, L_FIELD, so_say(o, S_TEXT, "%s", part[k]), x);
            if (k == 7) { const uint32_t c = so_in_place(o, S_NAME, o->v[x].a, o->v[x].b); if (c) { o->v[c].own = o->v[x].own; o->v[v].name = c; } }
        }
    } break;
    default: o->at--; so_fail(o, "a type that marshal does not have");
    }
    if (*null && keep) so_fail(o, "a mark on nothing");
    if (!o->bad) KEEP();
#undef KEEP
    o->level--;
    return v;
}
static uint32_t so_marshal_in(So *o) {
    const uint64_t from = o->at, nv = o->nv, nl = o->nl, on = o->own.n, left = o->left; uint32_t v = 0; int none = 0;
    for (int old = 0; old < 2; old++) {                                /* marshal does not say which Python it is from: as it is written now, else as it was before 3.11 */
        SoMarshal m = {{0}, old};
        v = so_marshal(o, &m, &none);
        free(m.refs.p);
        if (none) so_fail(o, "there is nothing");
        if (!o->bad || old) break;
        o->bad = o->level = 0; o->at = from; o->nv = nv; o->nl = nl; o->own.n = on; o->left = left;
    }
    return v;
}

/* ================================================================ java: ObjectOutputStream */

typedef struct { uint32_t name, field, nf; int32_t up; uint8_t flags; } SoClass;
typedef struct { uint32_t name; char type; } SoField;
typedef struct { uint32_t *ref; uint8_t *is; uint64_t n, cap; SoClass *c; uint64_t nc, capc; SoField *f; uint64_t nf, capf; } SoJava;      /* is: 1 a class, 0 a value */
static uint32_t so_java(So *o, SoJava *j, int *end);
static uint64_t so_handle(SoJava *j, uint32_t v, int is) { if (j->n == j->cap) { j->cap = j->cap * 2 + 64; j->ref = (uint32_t *)nj_grow(j->ref, j->cap * 4); j->is = (uint8_t *)nj_grow(j->is, j->cap); } j->ref[j->n] = v; j->is[j->n] = (uint8_t)is; return j->n++; }
static uint32_t so_mutf8(So *o, uint64_t n) {                          /* UTF-8 of Java: 0 as C0 80, characters behind FFFF as two halves */
    const uint8_t *p = so_take(o, n); WJBuf b = {0};
    if (!p) return 0;
    for (uint64_t k = 0; k < n;) {
        uint32_t c = p[k], w = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : 0;
        if (!w || k + w > n || (w > 1 && p[k + 1] >> 6 != 2) || (w > 2 && p[k + 2] >> 6 != 2)) { free(b.p); return so_fail(o, "a text that is none"); }
        if (w == 2) c = (c & 31) << 6 | (p[k + 1] & 63); else if (w == 3) c = (c & 15) << 12 | (uint32_t)(p[k + 1] & 63) << 6 | (p[k + 2] & 63);
        k += w;
        if (c >> 10 == 0x36 && k + 3 <= n && p[k] == 0xED && p[k + 1] >> 4 == 11 && p[k + 2] >> 6 == 2) { c = 0x10000 + ((c & 1023) << 10 | (uint32_t)(p[k + 1] & 15) << 6 | (p[k + 2] & 63)); k += 3; }
        so_utf8(&b, c);
    }
    return so_made(o, S_TEXT, &b);
}
static uint32_t so_java_more(So *o, SoJava *j, uint32_t to) {          /* what a class wrote by itself, up to its end */
    for (int end = 0; !o->bad;) { const uint32_t x = so_java(o, j, &end); if (end) break; if (to) so_link(o, to, L_ITEM, 0, x); }
    return to;
}
/* a description of a class -> its number, -1: null */
static int64_t so_java_class(So *o, SoJava *j) {
    if (!so_deeper(o)) return -1;
    const int tag = so_byte(o); int64_t c = -1;
    if (tag == 0x71) {
        const uint64_t h = so_be(o, 4) - 0x7E0000;
        if (!o->bad && (h >= j->n || !j->is[h])) so_fail(o, "a reference to a class that is none");
        c = o->bad ? -1 : (int64_t)j->ref[h];
    } else if (tag == 0x72 || tag == 0x7D) {
        SoClass k = {0}; k.up = -1; uint32_t count = 0;
        if (tag == 0x72) { k.name = so_mutf8(o, so_be(o, 2)); so_be(o, 8); if (k.name) o->v[k.name].t = S_NAME; }
        if (j->nc == j->capc) { j->capc = j->capc * 2 + 16; j->c = (SoClass *)nj_grow(j->c, j->capc * sizeof *j->c); }
        c = (int64_t)j->nc++; j->c[c] = k; so_handle(j, (uint32_t)c, 1);
        if (tag == 0x72) {
            k.flags = (uint8_t)so_byte(o); count = (uint32_t)so_count(o, so_be(o, 2)); k.field = (uint32_t)j->nf; k.nf = count;
            if (j->nf + count > j->capf) { j->capf = j->capf * 2 + count + 16; j->f = (SoField *)nj_grow(j->f, j->capf * sizeof *j->f); }
            j->nf += count;                                            /* their place is taken before anything inside of them is read */
            for (uint32_t q = 0; q < count; q++) j->f[k.field + q] = (SoField){0, 'I'};
            for (uint32_t q = 0; q < count && !o->bad; q++) {
                const int t = so_byte(o); int end = 0;
                if (!o->bad && (!t || !strchr("BCDFIJSZL[", t))) so_fail(o, "a field of a type that there is not");
                const uint32_t name = so_mutf8(o, so_be(o, 2));
                if (t == 'L' || t == '[') { so_java(o, j, &end); if (end) so_fail(o, "a field without a type"); }
                j->f[k.field + q] = (SoField){name, (char)t};
            }
        } else {
            WJBuf b = {0}; count = (uint32_t)so_count(o, so_be(o, 4)); wjb_put(&b, "proxy", 5);
            for (uint32_t q = 0; q < count && !o->bad; q++) { const uint32_t x = so_mutf8(o, so_be(o, 2)); if (x) { wjb_put(&b, " ", 1); wjb_put(&b, so_p(o, &o->v[x]), o->v[x].b); } }
            k.name = so_made(o, S_NAME, &b); k.flags = 2;
        }
        j->c[c] = k;
        so_java_more(o, j, 0);
        const int64_t up = so_java_class(o, j);
        j->c[c].up = (int32_t)up;                                      /* these bytes can say that a class stands above itself: who follows them counts */
    } else if (tag != 0x70) { o->at--; so_fail(o, "a class was expected"); }
    o->level--;
    return o->bad ? -1 : c;
}
static uint32_t so_java_value(So *o, SoJava *j, char t) {
    int end = 0; uint32_t v;
    switch (t) {
    case 'B': return so_int(o, (int8_t)so_byte(o));
    case 'C': { const uint32_t c = (uint32_t)so_be(o, 2); WJBuf b = {0}; so_utf8(&b, c); return so_made(o, S_TEXT, &b); }
    case 'D': return so_float(o, so_real(so_be(o, 8)));
    case 'F': return so_float(o, so_real4((uint32_t)so_be(o, 4)));
    case 'I': return so_int(o, (int32_t)so_be(o, 4));
    case 'J': return so_int(o, (int64_t)so_be(o, 8));
    case 'S': return so_int(o, (int16_t)so_be(o, 2));
    case 'Z': return so_flag(o, so_byte(o) != 0);
    default: v = so_java(o, j, &end); return end ? so_fail(o, "a value is missing") : v;
    }
}
static uint32_t so_java_name(So *o, SoJava *j, int64_t c) { if (o->bad) return 0; return c < 0 ? so_fail(o, "an object without a class") : j->c[c].name; }
/* lists and maps of Java: what they wrote by themselves are a few numbers, then their items */
static void so_java_known(So *o, uint32_t v) {
    static const char *const lists[] = {"java.util.ArrayList", "java.util.LinkedList", "java.util.ArrayDeque", "java.util.HashSet", "java.util.LinkedHashSet", "java.util.TreeSet", "java.util.CollSer", NULL}, *const maps[] = {"java.util.HashMap", "java.util.LinkedHashMap", "java.util.Hashtable", "java.util.TreeMap", NULL},
        *const boxes[] = {"java.lang.Integer", "java.lang.Long", "java.lang.Short", "java.lang.Byte", "java.lang.Boolean", "java.lang.Double", "java.lang.Float", "java.lang.Character", NULL};
    if (o->bad) return;
    const uint32_t name = o->v[v].name; const int map = so_any(o, name, S_NAME, maps);
    if (so_any(o, name, S_NAME, boxes) && o->v[v].head && o->v[v].head == o->v[v].tail) {
        const SoV x = o->v[o->l[o->v[v].head].val]; WJBuf b = {0}; char t[40]; double d;
        if (x.t == S_HOLDS || x.t > S_TEXT) return;
        nf_s(&b, "{\"number\": ["); wj_quote(so_p(o, &o->v[name]), o->v[name].b, 1, &b); nf_s(&b, ", ");
        if (x.t == S_INT) { snprintf(t, sizeof t, "%lld", (long long)x.a); nf_s(&b, t); } else if (x.t == S_FLOAT) { memcpy(&d, &x.a, 8); wj_float(d, &b); } else if (x.t == S_TEXT) wj_quote(so_p(o, &x), x.b, 1, &b); else nf_s(&b, x.t == S_YES ? "true" : x.t == S_NO ? "false" : "null");
        nf_s(&b, "]}");
        const uint32_t r = so_made(o, S_RAW, &b);
        if (r) so_become(o, v, r);
        return;
    }
    if (!map && !so_any(o, name, S_NAME, lists)) return;
    if (so_is(o, name, S_NAME, "java.util.TreeSet")) for (uint32_t l = o->v[v].head; l; l = o->l[l].next) if (o->l[l].role == L_ITEM) {      /* what sorts it comes before the number of items */
        const uint32_t word = so_say(o, S_TEXT, "comparator");
        if (o->v[o->l[l].val].t != S_BYTES) { o->l[l].role = L_FIELD; o->l[l].name = word; }
        break;
    }
    uint32_t first = 0; uint64_t n = 0;
    for (uint32_t l = o->v[v].head; l; l = o->l[l].next) if (o->l[l].role == L_ITEM) { if (!first) first = l; else if (o->v[o->l[l].val].t == S_BYTES) return; n++; }
    if (!first || o->v[o->l[first].val].t != S_BYTES || (map && !(n & 1))) return;
    uint32_t head = 0, tail = 0, key = 0; int half = 0;                /* the same links again, without the first one, and for a map two as one */
    for (uint32_t l = o->v[v].head, next; l; l = next) {
        next = o->l[l].next;
        if (l == first) continue;
        if (map && o->l[l].role == L_ITEM) { if (!half) { key = o->l[l].val; half = 1; continue; } half = 0; o->l[l].role = L_ENTRY; o->l[l].name = key; }
        o->l[l].next = 0;
        if (tail) o->l[tail].next = l; else head = l;
        tail = l;
    }
    o->v[v].head = head; o->v[v].tail = tail;
}
static uint32_t so_java(So *o, SoJava *j, int *end) {
    *end = 0;
    if (!so_deeper(o)) return 0;
    int tag = so_byte(o); uint32_t v = 0; uint64_t n;
    while (tag == 0x79 && o->level == 1 && !o->bad) { j->n = 0; tag = so_byte(o); }      /* a new beginning, only between objects */
    switch (tag) {
    case 0x70: v = so_new(o, S_NULL, 0); break;
    case 0x71: { const uint64_t h = so_be(o, 4) - 0x7E0000; if (o->bad) break; v = h >= j->n ? so_fail(o, "a reference to nothing") : j->is[h] ? j->c[j->ref[h]].name : j->ref[h]; if (!v) so_fail(o, "a reference to something that is not there yet"); } break;
    case 0x74: v = so_mutf8(o, so_be(o, 2)); so_handle(j, v, 0); break;
    case 0x7C: v = so_mutf8(o, so_be(o, 8)); so_handle(j, v, 0); break;
    case 0x72: case 0x7D: o->at--; v = so_java_name(o, j, so_java_class(o, j)); break;
    case 0x76: v = so_java_name(o, j, so_java_class(o, j)); so_handle(j, v, 0); break;
    case 0x77: n = (uint64_t)so_byte(o); v = so_part(o, S_BYTES, n); break;
    case 0x7A: n = so_be(o, 4); v = so_part(o, S_BYTES, n); break;
    case 0x78: *end = 1; break;
    case 0x7E: {
        const int64_t c = so_java_class(o, j); int e = 0; const uint32_t name = so_java_name(o, j, c);
        if (!(v = so_holds(o, K_ENUM))) break;
        o->v[v].name = name; so_handle(j, v, 0);
        const uint32_t x = so_java(o, j, &e);
        if (e) so_fail(o, "an enum without its name");
        so_link(o, v, L_FIELD, so_say(o, S_TEXT, "name"), x);
    } break;
    case 0x73: {
        const int64_t c = so_java_class(o, j); const uint32_t name = so_java_name(o, j, c);
        if (!(v = so_holds(o, K_OBJECT))) break;
        o->v[v].name = name; so_handle(j, v, 0);
        SoList up = {0};
        for (int64_t k = c; k >= 0 && !o->bad; k = j->c[k].up) { if (up.n >= 100) so_fail(o, "too many classes above each other"); so_push(&up, (uint32_t)k); }
        while (up.n && !o->bad) {
            const SoClass k = j->c[up.p[--up.n]];
            if (k.flags & 2) {
                for (uint32_t q = 0; q < k.nf && !o->bad; q++) { const SoField f = j->f[k.field + q]; if (!f.name) { so_fail(o, "a class that is not complete"); break; } so_link(o, v, L_FIELD, f.name, so_java_value(o, j, f.type)); }
                if (k.flags & 1) so_java_more(o, j, v);
            } else if (k.flags & 4) { if (k.flags & 8) so_java_more(o, j, v); else so_fail(o, "an object in a form of its own, which only its class can read"); }
        }
        free(up.p);
        so_java_known(o, v);
    } break;
    case 0x75: {
        const int64_t c = so_java_class(o, j); const uint32_t name = so_java_name(o, j, c);
        if (o->bad) break;
        const uint64_t h = so_handle(j, 0, 0);
        const char t = o->v[name].b >= 2 && so_p(o, &o->v[name])[0] == '[' ? (char)so_p(o, &o->v[name])[1] : 0;
        static const char prim[] = "BCDFIJSZ"; static const char *const type[] = {"|i1", ">u2", ">f8", ">f4", ">i4", ">i8", ">i2", "|b1"}; static const uint8_t wide[] = {1, 2, 8, 4, 4, 8, 2, 1};
        n = so_be(o, 4);
        const char *q = t ? strchr(prim, t) : NULL;
        if (!t) so_fail(o, "an array of a class that is none");
        else if (q) {
            const uint32_t w = wide[q - prim], d = so_part(o, S_BYTES, n * w);
            if (t == 'B') v = d; else if (d) { const uint32_t s = so_holds(o, K_TUPLE); so_link(o, s, L_ITEM, 0, so_int(o, (int64_t)n)); v = so_array(o, type[q - prim], w, s, d, 0); }
            j->ref[h] = v;
        } else {
            n = so_count(o, n); v = so_holds(o, K_LIST);
            if (!v) break;
            o->v[v].name = name; j->ref[h] = v;
            for (uint64_t k = 0; k < n && !o->bad; k++) so_link(o, v, L_ITEM, 0, so_java_value(o, j, 'L'));
        }
    } break;
    case 0x7B: so_fail(o, "writing it was broken off by an exception"); break;
    default: o->at--; so_fail(o, "a mark that Java does not have");
    }
    o->level--;
    return v;
}

/* ================================================================ v8: JavaScript */

typedef struct { SoList ids; uint64_t version; } SoV8;
static uint64_t so_var(So *o) { uint64_t x = 0; for (int s = 0; s < 64; s += 7) { const int b = so_byte(o); x |= (uint64_t)(b & 127) << s; if (!(b & 128)) return x; } so_fail(o, "a number that does not end"); return 0; }
static uint32_t so_two(So *o, uint64_t n) {                            /* UTF-16, the lower byte first */
    const uint8_t *p = so_take(o, n); WJBuf b = {0};
    if (!p) return 0;
    if (n & 1) return so_fail(o, "half a character");
    for (uint64_t k = 0; k < n; k += 2) {
        uint32_t c = (uint32_t)(p[k] | p[k + 1] << 8);
        if (c >> 10 == 0x36 && k + 3 < n && p[k + 3] >> 2 == 0x37) { c = 0x10000 + ((c & 1023) << 10 | (uint32_t)((p[k + 3] & 3) << 8 | p[k + 2])); k += 2; }
        so_utf8(&b, c);
    }
    return so_made(o, S_TEXT, &b);
}
static uint32_t so_view(So *o, uint64_t kind, uint64_t at, uint64_t n) {      /* n bytes at `at` of the input as numbers. kind: the number Node has for it */
    static const char *const type[] = {"|i1", "|u1", "|u1", "<i2", "<u2", "<i4", "<u4", "<f4", "<f8", NULL, NULL, "<i8", "<u8", "<f2"};
    static const uint8_t wide[] = {1, 1, 1, 2, 2, 4, 4, 4, 8, 1, 1, 8, 8, 2};
    if (o->bad) return 0;
    if (kind >= sizeof wide || n % wide[kind]) return so_fail(o, "a view of numbers that there is not");
    const uint32_t d = so_in_place(o, S_BYTES, at, n);
    if (!type[kind] || !d) return d;
    const uint32_t s = so_holds(o, K_TUPLE); so_link(o, s, L_ITEM, 0, so_int(o, (int64_t)(n / wide[kind])));
    return so_array(o, type[kind], wide[kind], s, d, 0);
}
static uint32_t so_v8(So *o, SoV8 *j);
static void so_v8_members(So *o, SoV8 *j, uint32_t v, int end) {       /* names and values up to the mark, then how many there were */
    uint64_t n = 0;
    while (!o->bad) {
        while (o->at < o->n && !o->s[o->at]) o->at++;
        if (o->at < o->n && o->s[o->at] == end) { o->at++; if (so_var(o) != n) so_fail(o, "another number of members than it says"); return; }
        const uint32_t k = so_v8(o, j), x = so_v8(o, j);
        so_link(o, v, L_ENTRY, k, x); n++;
    }
}
static uint32_t so_v8(So *o, SoV8 *j) {
    if (!so_deeper(o)) return 0;
    int tag; uint64_t n; uint32_t v = 0;
    do tag = so_byte(o); while (!tag && !o->bad);                      /* zeros only move what follows to an even place */
#define ID() so_push(&j->ids, v)
    switch (o->bad ? 0 : tag) {
    case 0: break;
    case '_': case '-': v = so_say(o, S_NAME, tag == '_' ? "undefined" : "hole"); break;
    case '0': v = so_new(o, S_NULL, 0); break;
    case 'T': case 'F': v = so_flag(o, tag == 'T'); break;
    case 'I': n = so_var(o); v = so_int(o, (int64_t)(n >> 1) ^ -(int64_t)(n & 1)); break;
    case 'U': v = so_u64(o, so_var(o)); break;
    case 'N': v = so_float(o, so_real(so_le(o, 8))); break;
    case 'Z': case 'z': { n = so_var(o); const uint8_t *p = so_take(o, n >> 1); if (p) v = so_whole(o, p, n >> 1, (int)(n & 1)); if (tag == 'z') ID(); } break;
    case '"': { n = so_var(o); const uint8_t *p = so_take(o, n); if (p) v = so_latin(o, p, n); } break;
    case 'c': v = so_two(o, so_var(o)); break;
    case 'S': v = so_part(o, S_TEXT, so_var(o)); break;
    case '^': n = so_var(o); v = o->bad ? 0 : n < j->ids.n && j->ids.p[n] ? j->ids.p[n] : so_fail(o, "a reference to nothing"); break;
    case 'o': v = so_holds(o, K_DICT); ID(); so_v8_members(o, j, v, '{'); break;
    case ';': v = so_holds(o, K_MAP); ID(); n = 0;
        while (!o->bad) {
            while (o->at < o->n && !o->s[o->at]) o->at++;
            if (o->at < o->n && o->s[o->at] == ':') { o->at++; if (so_var(o) != 2 * n) so_fail(o, "another number of entries than it says"); break; }
            const uint32_t k = so_v8(o, j), x = so_v8(o, j); so_link(o, v, L_ENTRY, k, x); n++;
        }
        break;
    case '\'': v = so_holds(o, K_SET); ID(); n = 0;
        while (!o->bad) {
            while (o->at < o->n && !o->s[o->at]) o->at++;
            if (o->at < o->n && o->s[o->at] == ',') { o->at++; if (so_var(o) != n) so_fail(o, "another number of items than it says"); break; }
            so_link(o, v, L_ITEM, 0, so_v8(o, j)); n++;
        }
        break;
    case 'A': case 'a':
        n = so_var(o); v = so_holds(o, K_LIST); ID();
        if (tag == 'A') { n = so_count(o, n); for (uint64_t k = 0; k < n && !o->bad; k++) so_link(o, v, L_ITEM, 0, so_v8(o, j)); }
        else so_link(o, v, L_FIELD, so_say(o, S_TEXT, "length"), so_u64(o, n));      /* places without a value are not made: the length is only said */
        so_v8_members(o, j, v, tag == 'A' ? '$' : '@');
        if (so_var(o) != n) so_fail(o, "another length than it says");
        break;
    case 'D': {
        const double d = so_real(so_le(o, 8)); int32_t y; uint8_t mo, dd;
        if (o->bad) break;
        if (d >= -62135596800000.0 && d <= 253402300799999.0 && d == floor(d)) {
            const int64_t ms = (int64_t)d, day = ms >= 0 ? ms / 86400000 : -((86399999 - ms) / 86400000); const int r = (int)(ms - day * 86400000);
            w5tt_civil_from_days(day, &y, &mo, &dd);
            v = so_when(o, y, mo, dd, r / 3600000, r / 60000 % 60, r / 1000 % 60, r % 1000 * 1000, 3);
        } else { v = so_holds(o, K_OBJECT); if (v) { const uint32_t c = so_say(o, S_NAME, "Date"); o->v[v].name = c; so_link(o, v, L_ARG, 0, so_float(o, d)); } }
        ID();
    } break;
    case 'x': case 'y': v = so_flag(o, tag == 'y'); ID(); break;
    case 'n': v = so_float(o, so_real(so_le(o, 8))); ID(); break;
    case 's': n = j->ids.n; ID(); v = so_v8(o, j); if (!o->bad) j->ids.p[n] = v; break;
    case 'R':
        v = so_holds(o, K_OBJECT); ID();
        if (v) { const uint32_t c = so_say(o, S_NAME, "RegExp"); o->v[v].name = c; so_link(o, v, L_ARG, 0, so_v8(o, j)); so_link(o, v, L_ARG, 0, so_u64(o, so_var(o))); }
        break;
    case 'B': case '~': {
        n = so_var(o); if (tag == '~') so_var(o);
        v = so_part(o, S_BYTES, n); ID();
    } break;
    case '\\': {                                                       /* Node: Buffer and typed arrays */
        const uint64_t k = so_var(o); n = so_var(o); const uint64_t at = o->at;
        if (so_take(o, n)) v = so_view(o, k, at, n);
        ID();
    } break;
    case 'r': {
        static const struct { char t; const char *name; } proto[] = {{'E', "EvalError"}, {'R', "RangeError"}, {'F', "ReferenceError"}, {'S', "SyntaxError"}, {'T', "TypeError"}, {'U', "URIError"}};
        v = so_holds(o, K_ERROR); ID();
        for (int go = 1; go && !o->bad;) {
            const int k = (int)so_var(o); const char *name = "Error";
            if (k == '.') break;
            if (k == 'm' || k == 's' || k == 'c') { const uint32_t x = so_v8(o, j); so_link(o, v, L_FIELD, so_say(o, S_TEXT, k == 'm' ? "message" : k == 's' ? "stack" : "cause"), x); continue; }
            go = 0;
            for (size_t z = 0; z < 6; z++) if (proto[z].t == k) { name = proto[z].name; go = 1; }
            if (!go) so_fail(o, "a part of an error that is not known"); else { const uint32_t c = so_say(o, S_NAME, "%s", name); if (c) o->v[v].name = c; }
        }
    } break;
    case 'w': case 'W': case 'm': case 'u': case 't': case 'p': so_fail(o, "a program or memory that exists only in its process"); break;
    default: o->at--; so_fail(o, "a mark that V8 does not have");
    }
    if (!o->bad && (tag == 'B' || tag == '~' || tag == '^') && o->v[v].t == S_BYTES && !o->v[v].own) {      /* memory, new or named again, and then perhaps a view of it, which is the value */
        uint64_t z = o->at;
        while (z < o->n && !o->s[z]) z++;
        if (z < o->n && o->s[z] == 'V') {
            static const char tags[] = "bBCwWdDfF?__qQh";              /* the views in the order of Node's numbers */
            o->at = z + 1;
            const uint64_t k = so_var(o), off = so_var(o), m = so_var(o), size = o->v[v].b, at = o->v[v].a;
            if (j->version >= 14) so_var(o);
            const char *q = k > 0 && k < 128 && k != '_' ? strchr(tags, (int)k) : NULL;
            if (!o->bad && (!q || off > size || m > size - off)) so_fail(o, "a view beside its bytes");
            if (!o->bad) { const uint64_t no = (uint64_t)(q - tags); v = so_view(o, no >= 12 ? no - 1 : no, at + off, m); }
            ID();
        }
    }
#undef ID
    o->level--;
    return v;
}
static uint32_t so_v8_in(So *o) {
    SoV8 j = {{0}, 0};
    if (so_byte(o) != 0xFF) return so_fail(o, "it does not begin like v8.serialize");
    j.version = so_var(o);
    if (!o->bad && (j.version < 9 || j.version > 15)) return so_fail(o, "a version of V8's format that is not known: 9 to 15 are");
    const uint32_t v = so_v8(o, &j);
    free(j.ids.p);
    return v;
}

/* ================================================================ gob: Go */

enum { G_ARRAY = 1, G_SLICE, G_STRUCT, G_MAP, G_OWN };
typedef struct { uint8_t is; uint32_t name, field, nf; int64_t key, elem; uint64_t len; } SoType;
typedef struct { uint32_t name; int64_t id; } SoMember;
typedef struct { W5Map ids; SoType *t; uint64_t n, cap; SoMember *f; uint64_t nf, capf; } SoGob;
static uint64_t so_gu(So *o) { const int b = so_byte(o); if (b < 128) return (uint64_t)b; if (b < 248) { so_fail(o, "a number that is none"); return 0; } return so_be(o, 256 - b); }
static int64_t so_gi(So *o) { const uint64_t x = so_gu(o); return x & 1 ? (int64_t)~(x >> 1) : (int64_t)(x >> 1); }
static double so_gf(So *o) { uint64_t x = so_gu(o), y = 0; for (int k = 0; k < 8; k++) { y = y << 8 | (x & 255); x >>= 8; } return so_real(y); }
/* the next member of a struct: its number from 1, 0 at the end */
static uint64_t so_gn(So *o, uint64_t *at) { const uint64_t d = so_gu(o); if (!d || o->bad) return 0; if (d > 100000 || *at + d > 100000) { so_fail(o, "a member that there is not"); return 0; } return *at += d; }
static void so_gob_common(So *o, SoType *t) {
    for (uint64_t at = 0, k; (k = so_gn(o, &at));) { if (k == 1) t->name = so_part(o, S_NAME, so_gu(o)); else if (k == 2) so_gi(o); else so_fail(o, "a description of a type that is not known"); }
}
static void so_gob_type(So *o, SoGob *g, int64_t id) {
    SoType t = {0}; int added = 0;
    for (uint64_t at = 0, k; (k = so_gn(o, &at));) {
        if (k > 7 || t.is) { so_fail(o, "a description of a type that is not known"); break; }
        t.is = (uint8_t)(k > 5 ? G_OWN : k);
        for (uint64_t in = 0, m; (m = so_gn(o, &in));) {
            if (m == 1) so_gob_common(o, &t);
            else if (t.is == G_ARRAY && m == 3) { const int64_t l = so_gi(o); if (l < 0) so_fail(o, "a length below 0"); t.len = (uint64_t)l; }
            else if ((t.is == G_ARRAY || t.is == G_SLICE) && m == 2) t.elem = so_gi(o);
            else if (t.is == G_MAP && m == 2) t.key = so_gi(o);
            else if (t.is == G_MAP && m == 3) t.elem = so_gi(o);
            else if (t.is == G_STRUCT && m == 2) {
                const uint64_t n = so_count(o, so_gu(o)); t.field = (uint32_t)g->nf; t.nf = (uint32_t)n;
                for (uint64_t q = 0; q < n && !o->bad; q++) {
                    SoMember f = {0};
                    for (uint64_t fa = 0, w; (w = so_gn(o, &fa));) { if (w == 1) f.name = so_part(o, S_TEXT, so_gu(o)); else if (w == 2) f.id = so_gi(o); else so_fail(o, "a description of a type that is not known"); }
                    if (g->nf == g->capf) { g->capf = g->capf * 2 + 32; g->f = (SoMember *)nj_grow(g->f, g->capf * sizeof *g->f); }
                    g->f[g->nf++] = f;
                }
            } else so_fail(o, "a description of a type that is not known");
        }
    }
    if (!o->bad && !t.is) so_fail(o, "a type without a description");
    if (o->bad) return;
    w5map_put(&g->ids, &id, 8, &added);
    if (!added) { so_fail(o, "a type is described twice"); return; }
    if (g->n == g->cap) { g->cap = g->cap * 2 + 16; g->t = (SoType *)nj_grow(g->t, g->cap * sizeof *g->t); }
    g->t[g->n++] = t;
}
static uint32_t so_gob(So *o, SoGob *g, int64_t id) {
    if (!so_deeper(o)) return 0;
    uint32_t v = 0; uint64_t n;
    if (id == 1) v = so_flag(o, so_gu(o) != 0);
    else if (id == 2) v = so_int(o, so_gi(o));
    else if (id == 3) v = so_u64(o, so_gu(o));
    else if (id == 4) v = so_float(o, so_gf(o));
    else if (id == 5) v = so_part(o, S_BYTES, so_gu(o));
    else if (id == 6) v = so_part(o, S_TEXT, so_gu(o));
    else if (id == 7) { const double a = so_gf(o), b = so_gf(o); v = so_holds(o, K_OBJECT); if (v) { const uint32_t c = so_say(o, S_NAME, "complex128"); o->v[v].name = c; so_link(o, v, L_ARG, 0, so_float(o, a)); so_link(o, v, L_ARG, 0, so_float(o, b)); } }
    else if (id == 8) {                                                /* a value of any type, with the name of its type */
        n = so_gu(o);
        if (!n) { v = so_new(o, S_NULL, 0); o->level--; return v; }
        const uint32_t name = so_part(o, S_NAME, n); int64_t of = 0;
        while (!o->bad && (of = so_gi(o)) < 0) { if (of == INT64_MIN) so_fail(o, "a number of a type that is none"); else so_gob_type(o, g, -of); const int next = !o->bad && o->at == o->n; if (next) o->n = o->all; const uint64_t m = so_gu(o); if (next && !o->bad) { if (m > o->n - o->at) so_fail(o, "it states more bytes than there are"); else o->n = o->at + m; } }      /* the value goes on in the next message */
        n = so_gu(o);
        if (!o->bad && n > o->n - o->at) so_fail(o, "it states more bytes than there are");
        const uint64_t to = o->at + n; const int64_t k = w5map_get(&g->ids, &of, 8);
        if (!(k >= 0 && g->t[k].is == G_STRUCT) && so_byte(o)) so_fail(o, "a value that does not begin as one");
        const uint32_t x = so_gob(o, g, of);
        if (!o->bad && o->at != to) so_fail(o, "a value of another length than it says");
        v = so_holds(o, K_OBJECT); if (v) o->v[v].name = name;
        so_link(o, v, L_ARG, 0, x);
    } else {
        const int64_t k = w5map_get(&g->ids, &id, 8);
        if (k < 0) { so_fail(o, "a type that was never described"); return 0; }
        const SoType t = g->t[k];                                      /* a copy: others may be added */
        if (t.is == G_ARRAY || t.is == G_SLICE) {
            n = so_count(o, so_gu(o)); v = so_holds(o, K_LIST);
            if (t.is == G_ARRAY && n != t.len) so_fail(o, "an array of another length than its type");
            for (uint64_t q = 0; q < n && !o->bad; q++) so_link(o, v, L_ITEM, 0, so_gob(o, g, t.elem));
        } else if (t.is == G_MAP) {
            n = so_count(o, so_gu(o)); v = so_holds(o, K_DICT);
            for (uint64_t q = 0; q < n && !o->bad; q++) { const uint32_t a = so_gob(o, g, t.key), b = so_gob(o, g, t.elem); so_link(o, v, L_ENTRY, a, b); }
        } else if (t.is == G_STRUCT) {
            v = so_holds(o, K_OBJECT); if (v) o->v[v].name = t.name;
            for (uint64_t at = 0, q; (q = so_gn(o, &at));) { if (q > t.nf) { so_fail(o, "a member that there is not"); break; } const SoMember f = g->f[t.field + q - 1]; so_link(o, v, L_FIELD, f.name ? f.name : so_say(o, S_TEXT, "%llu", (unsigned long long)q), so_gob(o, g, f.id)); }
        } else {                                                       /* a type that writes its own bytes */
            const uint32_t d = so_part(o, S_BYTES, so_gu(o)); const uint8_t *p = d ? so_p(o, &o->v[d]) : NULL;
            if (p && t.name && so_is(o, t.name, S_NAME, "Time") && o->v[d].b == 15 && p[0] == 1 && p[13] == 0xFF && p[14] == 0xFF) {      /* time.Time in UTC: seconds since year 1 */
                uint64_t s = 0, ns = 0; int32_t y; uint8_t mo, dd;
                for (int q = 1; q < 9; q++) s = s << 8 | p[q];
                for (int q = 9; q < 13; q++) ns = ns << 8 | p[q];
                if (s < 315537897600ull && ns < 1000000000 && ns % 1000 == 0) { w5tt_civil_from_days((int64_t)(s / 86400) - 719162, &y, &mo, &dd); v = so_when(o, y, mo, dd, (int)(s % 86400 / 3600), (int)(s % 3600 / 60), (int)(s % 60), (int)(ns / 1000), 3); }
            }
            if (!v && !o->bad) { v = so_holds(o, K_OBJECT); if (v) o->v[v].name = t.name; so_link(o, v, L_ARG, 0, d); }
        }
    }
    o->level--;
    return v;
}
static uint32_t so_gob_in(So *o, SoGob *g) {                           /* messages up to and with the next value */
    while (!o->bad) {
        const uint64_t n = so_gu(o);
        if (!o->bad && n > o->n - o->at) so_fail(o, "it states more bytes than there are");
        if (o->bad) break;
        uint32_t v = 0;
        o->n = o->at + n;                                                     /* nothing reads beyond its message */
        const int64_t id = so_gi(o);
        if (id < 0) { if (id == INT64_MIN) so_fail(o, "a number of a type that is none"); else so_gob_type(o, g, -id); }
        else { const int64_t k = w5map_get(&g->ids, &id, 8); if (!(k >= 0 && g->t[k].is == G_STRUCT) && so_byte(o)) so_fail(o, "a value that does not begin as one"); v = so_gob(o, g, id); }
        if (!o->bad && o->at != o->n) so_fail(o, "a message of another length than it says");
        o->n = o->all;
        if (id >= 0) return v;
    }
    return 0;
}

/* ================================================================ from the objects to nodes and edges */

/* counts who refers to whom, from the root; order: every value that is reached, the ones it refers to first (but for circles) */
static void so_reach(So *o, uint32_t root, SoList *order) {
    typedef struct { uint32_t v, l; uint8_t step; } SoAt;
    SoAt *st = NULL; uint64_t n = 0, cap = 0;
    for (uint64_t k = 0; k < order->n; k++) o->v[order->p[k]].refs = 0;      /* those of the time before */
    order->n = 0;
#define GO(x) do { const uint32_t x_ = (x); if (o->v[x_].refs < UINT32_MAX && !o->v[x_].refs++) { if (n == cap) { cap = cap * 2 + 64; st = (SoAt *)nj_grow(st, cap * sizeof *st); } st[n++] = (SoAt){x_, o->v[x_].head, 0}; } } while (0)
    GO(root);
    while (n) {
        SoAt *a = &st[n - 1];
        if (a->step == 0) { a->step = 1; const SoV *v = &o->v[a->v]; if (v->t == S_HOLDS && v->name) GO(v->name); continue; }
        if (!a->l) { so_push(order, a->v); n--; continue; }
        const SoL l = o->l[a->l];
        if (a->step == 1) { a->step = 2; if (l.name) { GO(l.name); continue; } }
        a->step = 1; a->l = l.next;
        GO(l.val);
    }
#undef GO
    free(st);
}
static int so_words(const So *o, uint32_t v) { for (uint32_t l = o->v[v].head; l; l = o->l[l].next) if (o->l[l].role != L_ENTRY || o->v[o->l[l].name].t != S_TEXT) return 0; return 1; }
/* a state that is a dict of names, or the pair (dict, dict) of a class with slots: these are the fields */
static void so_states(So *o, const SoList *order) {
    for (uint64_t k = 0; k < order->n; k++) {
        SoV *v = &o->v[order->p[k]];
        if (!v->refs || v->t != S_HOLDS || !v->tail || o->l[v->tail].role != L_STATE) continue;
        const uint32_t s = o->l[v->tail].val; uint32_t part[2] = {s, 0}; int np = 1, ok = o->v[s].t == S_HOLDS && o->v[s].refs == 1;
        if (ok && o->v[s].kind == K_TUPLE && so_many(o, s, L_ITEM) == 2) { np = 2; part[0] = so_nth(o, s, L_ITEM, 0); part[1] = so_nth(o, s, L_ITEM, 1); }
        for (int q = 0; q < np && ok; q++) { const SoV *x = &o->v[part[q]]; ok = (np == 2 && x->t == S_NULL) || (x->t == S_HOLDS && x->kind == K_DICT && x->refs == 1 && so_words(o, part[q])); }
        if (!ok) continue;
        uint32_t *to = &v->head;                                       /* the links of the dicts take the place of the state */
        while (*to != v->tail) to = &o->l[*to].next;
        v->tail = 0; *to = 0;
        for (uint32_t l = v->head; l; l = o->l[l].next) v->tail = l;
        for (int q = 0; q < np; q++) {
            SoV *x = &o->v[part[q]];
            if (x->t != S_HOLDS || !x->head) continue;
            for (uint32_t l = x->head; l; l = o->l[l].next) o->l[l].role = L_FIELD;
            if (v->tail) o->l[v->tail].next = x->head; else v->head = x->head;
            v->tail = x->tail; x->head = x->tail = 0;
        }
    }
}
/* which values stand inside of the one that uses them. In a circle somebody is used twice, and that one never does */
static void so_insides(So *o, const SoList *order) {
    for (uint64_t k = 0; k < order->n; k++) {
        SoV *v = &o->v[order->p[k]];
        v->in = 0; v->high = 0; v->num = 0;
        if (v->t == S_TEXT || v->t == S_RAW || v->t == S_NAME) v->in = v->b <= SO_SHORT || v->refs == 1;
        else if (v->t == S_BYTES) v->in = v->b <= 64;
        else if (v->t < S_TEXT) v->in = 1;
        else if (v->t == S_HOLDS && v->refs == 1 && v->kind <= K_MAP && !v->name) {
            const int role = v->kind >= K_DICT ? L_ENTRY : L_ITEM; int in = 1, high = 0;
            for (uint32_t l = v->head; l && in; l = o->l[l].next) {
                const SoV *a = &o->v[o->l[l].val], *b = &o->v[o->l[l].name];
                in = o->l[l].role == role && a->in && (role == L_ITEM || b->in);
                if (a->t == S_HOLDS && a->high > high) high = a->high;
                if (role == L_ENTRY && b->t == S_HOLDS && b->high > high) high = b->high;
            }
            if (in && high < SO_INSIDE) { v->in = 1; v->high = (uint8_t)(high + 1); }
        }
    }
}
static void so_hexed(const uint8_t *p, uint64_t n, const char *word, WJBuf *b) { char t[3]; nf_s(b, "{\""); nf_s(b, word); nf_s(b, "\": \""); for (uint64_t k = 0; k < n; k++) { snprintf(t, 3, "%02x", p[k]); wjb_put(b, t, 2); } nf_s(b, "\"}"); }
static int so_plain(const So *o, const SoV *v) { return wj_utf8(so_p(o, v), v->b); }
/* the names of these links can be those of a JSON object: texts, all different */
static int so_object(const So *o, uint32_t v, int role) {
    W5Map m; w5map_init(&m); int ok = 1, added;
    for (uint32_t l = o->v[v].head; l && ok; l = o->l[l].next) {
        if (o->l[l].role != role) continue;
        const SoV *k = &o->v[o->l[l].name];
        ok = o->l[l].name && k->t == S_TEXT && k->in && so_plain(o, k);
        if (ok) { w5map_put(&m, so_p(o, k), k->b, &added); ok = added; }
    }
    w5map_free(&m);
    return ok;
}
static void so_json(const So *o, uint32_t i, WJBuf *b) {               /* a value that stands inside; at most SO_INSIDE deep */
    static const char *const marks[] = {"bytes", "text", "int", "float", "number", "complex", "tuple", "set", "frozenset", "dict", "map", "name", "date", "time", "datetime", "timedelta", "decimal", "fraction", "left out", NULL};
    const SoV *v = &o->v[i]; double d; char t[32];
    switch (v->t) {
    case S_NULL: nf_s(b, "null"); return;
    case S_NO: nf_s(b, "false"); return;
    case S_YES: nf_s(b, "true"); return;
    case S_INT: snprintf(t, sizeof t, "%lld", (long long)v->a); nf_s(b, t); return;
    case S_FLOAT: memcpy(&d, &v->a, 8); wj_float(d, b); return;
    case S_TEXT: if (so_plain(o, v)) wj_quote(so_p(o, v), v->b, 1, b); else so_hexed(so_p(o, v), v->b, "text", b); return;
    case S_NAME: nf_s(b, "{\"name\": "); if (so_plain(o, v)) wj_quote(so_p(o, v), v->b, 1, b); else so_hexed(so_p(o, v), v->b, "text", b); nf_s(b, "}"); return;
    case S_BYTES: so_hexed(so_p(o, v), v->b, "bytes", b); return;
    case S_RAW: wjb_put(b, so_p(o, v), v->b); return;
    default: break;
    }
    if (v->t != S_HOLDS) { nf_s(b, "null"); return; }
    const int map = v->kind >= K_DICT, plain = v->kind == K_LIST || (v->kind == K_DICT && so_object(o, i, L_ENTRY) && !(v->head && v->head == v->tail && so_any(o, o->l[v->head].name, S_TEXT, marks)));
    int any = 0;
    if (!plain) { nf_s(b, "{\""); nf_s(b, SO_KIND[v->kind]); nf_s(b, "\": "); }
    nf_s(b, map && plain ? "{" : "[");
    for (uint32_t l = v->head; l; l = o->l[l].next) {
        if (any++) nf_s(b, ", ");
        if (map) { if (!plain) nf_s(b, "["); so_json(o, o->l[l].name, b); nf_s(b, plain ? ": " : ", "); }
        so_json(o, o->l[l].val, b);
        if (map && !plain) nf_s(b, "]");
    }
    nf_s(b, map && plain ? "}" : "]");
    if (!plain) nf_s(b, "}");
}
static uint32_t so_node(So *o, SoList *nodes, uint32_t v) { if (!o->v[v].num) { so_push(nodes, v); o->v[v].num = (uint32_t)nodes->n; } return o->v[v].num - 1; }
static void so_edge(NjFile *f, So *o, SoList *nodes, uint32_t from, uint32_t to, int role, uint64_t at, uint32_t name) {
    NjPart *E = &f->g.p[1]; const uint64_t e = E->rows++;
    nj_set(E, nf_col(E, "\1source"), e, WJ_INT, from, NULL, 0); nj_set(E, nf_col(E, "\1target"), e, WJ_INT, so_node(o, nodes, to), NULL, 0);
    nf_text(E, "\1kind", SO_EDGE[role], strlen(SO_EDGE[role]));
    if (role != L_CLASS) nj_set(E, nf_col(E, "at"), e, WJ_INT, at, NULL, 0);
    if (name && o->v[name].t == S_TEXT && so_plain(o, &o->v[name])) nf_text(E, "name", so_p(o, &o->v[name]), o->v[name].b);
}
static int so_emit(NjFile *f, So *o, uint32_t root, const char *format, int protocol) {
    SoList order = {0}, nodes = {0}; NjPart *V = &f->g.p[0]; WJBuf b = {0}, tmp = {0}; uint64_t text = 0; int rc = -1;
    so_reach(o, root, &order); so_states(o, &order); so_reach(o, root, &order); so_insides(o, &order);
    so_node(o, &nodes, root);
    for (uint64_t k = 0; k < nodes.n; k++) {
        const uint32_t i = nodes.p[k]; const SoV v = o->v[i]; const uint64_t row = V->rows++; const uint32_t me = (uint32_t)k;
        const char *kind = v.t == S_HOLDS ? SO_KIND[v.kind] : v.t == S_ARRAY ? "array" : v.t == S_BYTES ? "bytes" : "value";
        nf_text(V, "\1kind", kind, strlen(kind));
        int data = 0;
        if (v.t == S_ARRAY || (v.t == S_BYTES && !v.in)) data = 1;
        if (v.t == S_ARRAY) {
            b.n = 0; nf_s(&b, "[");
            for (uint32_t l = v.head; l; l = o->l[l].next) { if (l != v.head) nf_s(&b, ", "); so_json(o, o->l[l].val, &b); }
            nf_s(&b, "]");
            nf_text(V, "array", so_p(o, &o->v[v.name]), o->v[v.name].b); nf_text(V, "order", v.kind ? "F" : "C", 1);
            nj_set(V, nf_col(V, "shape"), row, WJ_OBJ, 0, b.p, b.n);
        } else if (!data && v.t != S_HOLDS) {
            b.n = 0; so_json(o, i, &b);
            if (nf_put(V, nf_col(V, "value"), row, 'j', b.p, b.n, &tmp)) { edit_fail(f->err, f->errlen, "a value that JSON cannot hold"); goto out; }
        }
        if (data) {
            if ((text += v.b) > o->most) goto large;                   /* few bytes that many arrays share */
            wjb_put(&f->blob, so_p(o, &v), v.b);
        }
        if (f->nblob == f->capblob) { f->capblob = f->capblob * 2 + 64; f->blob_ends = (uint64_t *)nj_grow(f->blob_ends, f->capblob * 8); f->blob_is = (uint8_t *)nj_grow(f->blob_is, f->capblob); }
        f->blob_is[f->nblob] = (uint8_t)data; f->blob_ends[f->nblob++] = f->blob.n; f->blobs += (uint64_t)data;
        if (v.t != S_HOLDS) continue;
        if (v.name) { const SoV *c = &o->v[v.name]; if (c->t == S_NAME && so_plain(o, c)) nf_text(V, "class", so_p(o, c), c->b); else so_edge(f, o, &nodes, me, v.name, L_CLASS, 0, 0); }
        for (int role = 0; role < L_GROUPS; role++) {
            uint64_t at = 0; int named = role == L_ENTRY || role == L_FIELD, object = 0;
            uint32_t l = v.head;
            while (l && o->l[l].role != role) l = o->l[l].next;
            if (!l) continue;
            if (role == L_ARG) for (uint32_t q = l; q; q = o->l[q].next) named |= o->l[q].role == role && o->l[q].name;      /* pairs; null: without a name */
            if (role == L_ENTRY || role == L_FIELD) object = so_object(o, i, role);
            b.n = 0; if (role != L_STATE) nf_s(&b, object ? "{" : "[");
            for (; l; l = o->l[l].next) {
                const SoL x = o->l[l];
                if (x.role != role) continue;
                if (at && role != L_STATE) nf_s(&b, ", ");
                if (role == L_STATE) b.n = 0;                          /* a second state takes the place of the first */
                if (named) {
                    if (!object) nf_s(&b, "[");
                    if (!x.name) nf_s(&b, "null"); else if (o->v[x.name].in) so_json(o, x.name, &b); else { nf_s(&b, "null"); so_edge(f, o, &nodes, me, x.name, L_KEY, at, 0); }
                    nf_s(&b, object ? ": " : ", ");
                }
                if (o->v[x.val].in) so_json(o, x.val, &b); else { nf_s(&b, "null"); so_edge(f, o, &nodes, me, x.val, role, at, x.name); }
                if (named && !object) nf_s(&b, "]");
                at++;
                if (text + b.n > o->most) goto large;
            }
            if (role != L_STATE) nf_s(&b, object ? "}" : "]");
            text += b.n;
            if (nf_put(V, nf_col(V, SO_CELL[role]), row, 'j', b.p, b.n, &tmp)) { edit_fail(f->err, f->errlen, "a value that JSON cannot hold"); goto out; }
        }
        if (V->text.n + f->g.p[1].text.n > o->most) goto large;
    }
    /* about: which format, and every name in it: what the usual loader would have imported or called */
    {
        NjPart *R = &f->row; W5Map m; w5map_init(&m); int added, any = 0; const uint64_t row = R->rows++;
        nf_text(R, "format", format, strlen(format));
        if (protocol >= 0) nj_set(R, nf_col(R, "protocol"), row, WJ_INT, (uint64_t)protocol, NULL, 0);
        b.n = 0; nf_s(&b, "[");
        for (uint64_t k = 0; k < order.n; k++) {
            const SoV *v = &o->v[order.p[k]];
            if (v->t != S_NAME || !so_plain(o, v)) continue;
            w5map_put(&m, so_p(o, v), v->b, &added);
            if (added) { if (any++) nf_s(&b, ", "); wj_quote(so_p(o, v), v->b, 1, &b); }
        }
        nf_s(&b, "]"); w5map_free(&m);
        if (any) nj_set(R, nf_col(R, "names"), row, WJ_OBJ, 0, b.p, b.n);
        if (o->left) nj_set(R, nf_col(R, "instructions left out"), row, WJ_INT, o->left, NULL, 0);
    }
    nj_graph_row(&f->g, W5G_DIRECTED);
    rc = o->left ? nf_note(f, "%llu bytes of instructions of methods were left out: Vcol stores nothing that could run", (unsigned long long)o->left) : 0;
    goto out;
large:
    edit_fail(f->err, f->errlen, "the objects become larger than the limit of memory");
out:
    for (uint64_t k = 0; k < order.n; k++) o->v[order.p[k]].refs = 0;
    free(order.p); free(nodes.p); free(b.p); free(tmp.p);
    return rc;
}
/* one row for each object in the bytes */
static int so_in(NjFile *f, int format) {
    static const char *const word[] = {"pickle", "marshal", "java", "v8", "gob"};
    const uint8_t *s = f->s; const uint64_t n = f->n;
    if (!n) return edit_fail(f->err, f->errlen, "there are no bytes");
    if (format == W5FILE_OBJECTS) {                                    /* only marks that nothing else has; the others have to be named */
        format = n > 4 && s[0] == 0xAC && s[1] == 0xED && !s[2] && s[3] == 5 ? W5FILE_JAVA : n > 2 && s[0] == 0x80 && s[1] >= 2 && s[1] <= 5 ? W5FILE_PICKLE : n > 2 && s[0] == 0xFF && s[1] >= 9 && s[1] <= 15 ? W5FILE_V8 : n > 16 && s[2] == '\r' && s[3] == '\n' ? W5FILE_MARSHAL : 0;
        if (!format) return edit_fail(f->err, f->errlen, "these bytes do not say what they are: name the format, pickle, marshal, java, v8 or gob");
    }
    for (int z = 0; z < 3; z++) f->g.p[z].marked = 1;
    uint64_t at = 0; int rc = 0, rows = 0;
    SoJava j = {0}; SoGob g = {0}; w5map_init(&g.ids);
    So o = {0};
    o.s = s; o.n = o.all = n; o.most = default_limit() / 4; o.err = f->err; o.errlen = f->errlen;
    if (format == W5FILE_MARSHAL && n > 16 && s[2] == '\r' && s[3] == '\n') at = 16;      /* .pyc */
    if (format == W5FILE_JAVA) { if (n < 5 || memcmp(s, "\xAC\xED\0\5", 4)) { rc = edit_fail(f->err, f->errlen, "it does not begin like a stream of Java"); at = n; } else at = 4; }
    so_new(&o, S_NULL, 0);                                             /* 0: no value */
    while (!rc && at < n) {
        int protocol = -1, end = 0; uint32_t v = 0;
        if (format == W5FILE_PICKLE || format == W5FILE_MARSHAL || format == W5FILE_V8) { o.nv = 1; o.nl = 0; o.own.n = 0; }      /* each one stands for itself; in the others later ones refer to earlier ones */
        o.at = at; o.level = 0; o.left = 0;
        switch (format) {
        case W5FILE_PICKLE: v = so_pickle(&o, &protocol); break;
        case W5FILE_MARSHAL: v = so_marshal_in(&o); break;
        case W5FILE_JAVA: v = so_java(&o, &j, &end); if (end) so_fail(&o, "an end without a beginning"); break;
        case W5FILE_V8: v = so_v8_in(&o); break;
        default: v = so_gob_in(&o, &g); break;
        }
        if (!v || o.bad) { if (!o.bad) so_fail(&o, "there is no value"); rc = -1; break; }
        at = o.at;
        rc = so_emit(f, &o, v, word[format - W5FILE_PICKLE], protocol);
        rows++;
    }
    if (!rc && !rows) rc = edit_fail(f->err, f->errlen, "there is no object in it");
    free(o.v); free(o.l); free(o.own.p); free(j.ref); free(j.is); free(j.c); free(j.f); free(g.t); free(g.f); w5map_free(&g.ids);
    return rc;
}
