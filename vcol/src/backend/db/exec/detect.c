/* detect.c: finding things in pictures with a trained network that the user brings along as an ONNX file. Reads the file, works out its steps one after the other, and makes boxes of what comes out. exec.c includes it.
 * Written from the descriptions of the operators of ONNX; no network and no weights are part of Vcol. */
#ifndef VCOL_EXEC_H
typedef int vdb_detect_part_of_vcol_c;
#else

enum { XNN_DIMS = 8, XNN_LIST = 16 };
#define XNN_ROOM ((uint64_t)3 << 30)                                 /* bytes that all numbers of a network may take at one time */
typedef struct { int kind; uint32_t nd; int64_t s[XNN_DIMS]; uint64_t n; float *f; int64_t *i; } XnnT;       /* kind: 0 nothing there, 1 fractions, 2 whole numbers and yes/no */
typedef struct { const uint8_t *p; uint32_t n; } XnnName;
typedef struct { XnnName op; const uint8_t *p; uint64_t n; uint32_t in, nin, out, nout; } XnnNode;           /* p, n: its message; in, out: where its values begin in link */
typedef struct { uint32_t value; int type; uint32_t nd; int64_t s[XNN_DIMS]; } XnnPort;      /* an input or output of the network; -1: any size */
typedef struct {
    XCtx *c; XnnName *name; XnnT *t; uint32_t *last, *slot, *link; uint8_t *keep; uint32_t nname, cap, slots, nlink, nnode, nask, ngive, at; XnnNode *node; XnnPort *ask, *give; uint64_t live; int opset; const uint8_t *names; uint64_t nnames;
} Xnn;                                                               /* last: the last step that needs a value; keep: weights, inputs and outputs stay; names: what the maker calls the classes */

/* ---------------------------------------------------------------- the file: messages of Protocol Buffers */
typedef struct { const uint8_t *p, *e; int bad; } XnnRead;
typedef struct { uint32_t tag, wire; uint64_t v; const uint8_t *p; uint64_t n; } XnnField;
static uint64_t xnn_varint(XnnRead *r) { uint64_t v = 0; for (int k = 0; k < 70; k += 7) { if (r->p >= r->e) break; const uint8_t b = *r->p++; if (k < 64) v |= (uint64_t)(b & 127) << k; if (!(b & 128)) return v; } r->bad = 1; return 0; }
static int xnn_next(XnnRead *r, XnnField *f) {
    if (r->bad || r->p >= r->e) return 0;
    const uint64_t key = xnn_varint(r); f->tag = (uint32_t)(key >> 3); f->wire = (uint32_t)(key & 7); f->v = 0; f->p = r->p; f->n = 0; const uint64_t left = (uint64_t)(r->e - r->p);
    if (r->bad) return 0;
    if (f->wire == 0) f->v = xnn_varint(r);
    else if (f->wire == 2) { f->n = xnn_varint(r); if (r->bad || f->n > (uint64_t)(r->e - r->p)) { r->bad = 1; return 0; } f->p = r->p; r->p += f->n; }
    else if (f->wire == 5 && left >= 4) { f->v = xg_l32(r->p); f->n = 4; r->p += 4; }
    else if (f->wire == 1 && left >= 8) { f->v = (uint64_t)xg_l32(r->p + 4) << 32 | xg_l32(r->p); f->n = 8; r->p += 8; }
    else r->bad = 1;
    return !r->bad;
}
static XnnRead xnn_open(const uint8_t *p, uint64_t n) { const XnnRead r = {p, p + n, 0}; return r; }
static int xnn_is(XnnName a, const char *b) { return strlen(b) == a.n && !memcmp(a.p, b, a.n); }
static float xnn_f32(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static float xnn_half(uint32_t h) { const uint32_t e = h >> 10 & 31, m = h & 1023; const float v = !e ? ldexpf((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexpf((float)(m | 1024), (int)e - 25); return h >> 15 ? -v : v; }

typedef struct { int have; float f; int64_t i; XnnName s, t; int64_t v[XNN_LIST]; float w[XNN_LIST]; uint32_t nv, nw; } XnnAttr;
static void xnn_attr(const XnnNode *q, const char *name, XnnAttr *a) {
    memset(a, 0, sizeof *a); XnnRead r = xnn_open(q->p, q->n); XnnField f;
    while (xnn_next(&r, &f)) {
        if (f.tag != 5 || f.wire != 2) continue;
        XnnRead in = xnn_open(f.p, f.n); XnnField g; XnnName own = {NULL, 0}; while (xnn_next(&in, &g)) if (g.tag == 1 && g.wire == 2) { own.p = g.p; own.n = (uint32_t)g.n; }
        if (!own.p || !xnn_is(own, name)) continue;
        a->have = 1; in = xnn_open(f.p, f.n);
        while (xnn_next(&in, &g)) switch (g.tag) {
            case 2: a->f = xnn_f32((uint32_t)g.v); break;
            case 3: a->i = (int64_t)g.v; break;
            case 4: a->s.p = g.p; a->s.n = (uint32_t)g.n; break;
            case 5: a->t.p = g.p; a->t.n = (uint32_t)g.n; break;
            case 7: if (g.wire == 5) { if (a->nw < XNN_LIST) a->w[a->nw++] = xnn_f32((uint32_t)g.v); } else for (uint64_t k = 0; k + 4 <= g.n && a->nw < XNN_LIST; k += 4) a->w[a->nw++] = xnn_f32(xg_l32(g.p + k)); break;
            case 8: if (!g.wire) { if (a->nv < XNN_LIST) a->v[a->nv++] = (int64_t)g.v; } else { XnnRead l = xnn_open(g.p, g.n); while (l.p < l.e && !l.bad && a->nv < XNN_LIST) a->v[a->nv++] = (int64_t)xnn_varint(&l); } break;
            default: break;
        }
        return;
    }
}
static int64_t xnn_whole(const XnnNode *q, const char *name, int64_t other) { XnnAttr a; xnn_attr(q, name, &a); return a.have ? a.i : other; }
static float xnn_part(const XnnNode *q, const char *name, float other) { XnnAttr a; xnn_attr(q, name, &a); return a.have ? a.f : other; }

/* ---------------------------------------------------------------- numbers */
static int xnn_make(Xnn *N, XnnT *o, int kind, uint32_t nd, const int64_t *s) {       /* room; not zeroed */
    XnnT t; memset(&t, 0, sizeof t); t.kind = kind; t.nd = nd; t.n = 1; if (nd > XNN_DIMS) return x_no(N->c, VU_E_LIMIT, "the network uses more than %d dimensions", XNN_DIMS);
    for (uint32_t k = 0; k < nd; k++) { t.s[k] = s[k]; if (s[k] < 0 || (uint64_t)s[k] > XNN_ROOM || __builtin_mul_overflow(t.n, (uint64_t)s[k], &t.n) || t.n > XNN_ROOM) return x_no(N->c, VU_E_LIMIT, "the network needs too much memory"); }
    const uint64_t size = t.n * (kind == 1 ? 4 : 8); if (N->live + size > XNN_ROOM) return x_no(N->c, VU_E_LIMIT, "the network needs too much memory");
    void *m = malloc((size_t)size + 8); if (!m) return x_big(N->c);
    if (kind == 1) t.f = (float *)m; else t.i = (int64_t *)m;
    N->live += size; *o = t; return 0;
}
static void xnn_drop(Xnn *N, XnnT *t) { if (t->f || t->i) N->live -= t->n * (t->kind == 1 ? 4 : 8); free(t->f); free(t->i); memset(t, 0, sizeof *t); }
static int64_t xnn_int(const XnnT *t, uint64_t k) { return t->kind == 2 ? t->i[k] : isfinite(t->f[k]) && fabsf(t->f[k]) < 9e18f ? (int64_t)t->f[k] : 0; }
static double xnn_num(const XnnT *t, uint64_t k) { return t->kind == 2 ? (double)t->i[k] : (double)t->f[k]; }
static int xnn_same(Xnn *N, const XnnT *a, uint32_t nd, const int64_t *s, XnnT *o) { if (xnn_make(N, o, a->kind, nd, s)) return -1; if (o->n != a->n) return x_no(N->c, VU_E_DATA, "a step of the network changes the count of its numbers"); if (a->kind == 1) memcpy(o->f, a->f, (size_t)a->n * 4); else memcpy(o->i, a->i, (size_t)a->n * 8); return 0; }
static int xnn_tensor(Xnn *N, const uint8_t *p, uint64_t n, XnnT *o, XnnName *name) {        /* weights, as the file has them */
    XnnRead r = xnn_open(p, n); XnnField f; int64_t s[XNN_DIMS] = {0}; uint32_t nd = 0; int type = 0; const uint8_t *raw = NULL; uint64_t nraw = 0, k = 0;
    while (xnn_next(&r, &f)) {
        if (f.tag == 1) { XnnRead l = xnn_open(f.p, f.wire == 2 ? f.n : 0); do { const int64_t v = f.wire == 2 ? (int64_t)xnn_varint(&l) : (int64_t)f.v; if (f.wire == 2 && l.bad) break; if (nd == XNN_DIMS) return x_no(N->c, VU_E_LIMIT, "the network uses more than %d dimensions", XNN_DIMS); s[nd++] = v; } while (l.p < l.e); }
        else if (f.tag == 2) type = (int)f.v; else if (f.tag == 8 && name) { name->p = f.p; name->n = (uint32_t)f.n; } else if (f.tag == 9) { raw = f.p; nraw = f.n; }
        else if (f.tag == 14 && f.v == 1) return x_no(N->c, VU_E_UNSUPPORTED, "the weights of this network lie in another file; save it as one file");
    }
    static const uint8_t bytes[17] = {0, 4, 1, 1, 2, 2, 4, 8, 0, 1, 2, 8, 4, 8, 0, 0, 2}; const uint32_t size = type > 0 && type < 17 ? bytes[type] : 0; const int part = type == 1 || type == 10 || type == 11 || type == 16;
    if (r.bad) return x_no(N->c, VU_E_DATA, "the ONNX file is damaged");
    if (!size) return x_no(N->c, VU_E_UNSUPPORTED, "the network has weights of a type that is not read here (%d)", type);
    if (xnn_make(N, o, part ? 1 : 2, nd, s)) return -1;
    if (raw) {
        if (nraw / size < o->n) return x_no(N->c, VU_E_DATA, "the ONNX file is damaged");
        for (k = 0; k < o->n; k++) {
            const uint8_t *q = raw + k * size; const uint32_t u = size == 1 ? q[0] : size == 2 ? xg_l16(q) : xg_l32(q); const uint64_t w = size == 8 ? (uint64_t)xg_l32(q + 4) << 32 | u : u; double d;
            switch (type) { case 1: o->f[k] = xnn_f32(u); break; case 10: o->f[k] = xnn_half(u); break; case 16: o->f[k] = xnn_f32(u << 16); break; case 11: memcpy(&d, &w, 8); o->f[k] = (float)d; break; case 3: o->i[k] = (int8_t)u; break; case 5: o->i[k] = (int16_t)u; break; case 6: o->i[k] = (int32_t)u; break; default: o->i[k] = (int64_t)w; break; }
        }
        return 0;
    }
    for (r = xnn_open(p, n); xnn_next(&r, &f);) {                    /* or number by number */
        if (f.tag != 4 && f.tag != 5 && f.tag != 7 && f.tag != 10 && f.tag != 11) continue;
        const uint32_t w = f.tag == 4 ? 4 : f.tag == 10 ? 8 : 0; XnnRead l = xnn_open(f.p, f.wire == 2 ? f.n : 0);
        while (k < o->n) {
            uint64_t v = f.v; if (f.wire == 2) { if (l.p >= l.e) break; if (w) { if ((uint64_t)(l.e - l.p) < w) break; v = w == 8 ? (uint64_t)xg_l32(l.p + 4) << 32 | xg_l32(l.p) : xg_l32(l.p); l.p += w; } else v = xnn_varint(&l); }
            double d; if (type == 1) o->f[k] = xnn_f32((uint32_t)v); else if (type == 10) o->f[k] = xnn_half((uint32_t)v); else if (type == 16) o->f[k] = xnn_f32((uint32_t)v << 16); else if (type == 11) { memcpy(&d, &v, 8); o->f[k] = (float)d; } else o->i[k] = type == 6 || type == 3 || type == 5 ? (int32_t)v : (int64_t)v;
            k++; if (f.wire != 2) break;
        }
    }
    return k < o->n ? x_no(N->c, VU_E_DATA, "the ONNX file is damaged") : 0;
}

/* ---------------------------------------------------------------- the network */
static uint32_t xnn_value(Xnn *N, const uint8_t *p, uint64_t n) {    /* its number; the same name is the same value. 0: the empty name */
    if (!n) return 0;
    uint64_t h = 1469598103934665603ull; for (uint64_t k = 0; k < n; k++) h = (h ^ p[k]) * 1099511628211ull;
    uint32_t at = (uint32_t)((h ^ (h >> 32)) & (N->slots - 1)); for (; N->slot[at]; at = (at + 1) & (N->slots - 1)) { const XnnName *q = &N->name[N->slot[at]]; if (q->n == n && !memcmp(q->p, p, (size_t)n)) return N->slot[at]; }
    if (N->nname >= N->cap) return 0;                                /* a damaged file with more names than were counted */
    const uint32_t k = N->nname++; N->name[k].p = p; N->name[k].n = (uint32_t)n; N->slot[at] = k; return k;
}
static void xnn_port(Xnn *N, const uint8_t *p, uint64_t n, XnnPort *o) {
    XnnRead r = xnn_open(p, n), a, b, d; XnnField f, g, h, e; memset(o, 0, sizeof *o);
    while (xnn_next(&r, &f)) {
        if (f.tag == 1) o->value = xnn_value(N, f.p, f.n);
        if (f.tag != 2 || f.wire != 2) continue;
        for (a = xnn_open(f.p, f.n); xnn_next(&a, &g);) if (g.tag == 1 && g.wire == 2) for (b = xnn_open(g.p, g.n); xnn_next(&b, &h);) {
            if (h.tag == 1) o->type = (int)h.v;
            if (h.tag == 2 && h.wire == 2) for (d = xnn_open(h.p, h.n); xnn_next(&d, &e);) if (e.tag == 1 && e.wire == 2 && o->nd < XNN_DIMS) { int64_t v = -1; XnnRead z = xnn_open(e.p, e.n); XnnField y; while (xnn_next(&z, &y)) if (y.tag == 1 && !y.wire) v = (int64_t)y.v; o->s[o->nd++] = v > 0 ? v : -1; }
        }
    }
}
static void xnn_close(Xnn *N) { if (N->t) for (uint32_t k = 0; k < N->nname; k++) xnn_drop(N, &N->t[k]); }
static int xnn_load(XCtx *c, const uint8_t *p, uint64_t n, Xnn *N) { /* close it with xnn_close, whatever this returns */
    memset(N, 0, sizeof *N); N->c = c; N->opset = 1; const uint8_t *graph = NULL; uint64_t ng = 0; XnnRead r = xnn_open(p, n), q; XnnField f, g; XnnNode *d; uint64_t nodes = 0, links = 0, more = 0;
    while (xnn_next(&r, &f)) {
        if (f.tag == 7 && f.wire == 2) { graph = f.p; ng = f.n; }
        if (f.tag == 8 && f.wire == 2) { int own = 0, v = 0; for (q = xnn_open(f.p, f.n); xnn_next(&q, &g);) { if (g.tag == 1 && g.n && !(g.n == 7 && !memcmp(g.p, "ai.onnx", 7))) own = 1; if (g.tag == 2) v = (int)g.v; } if (!own && v) N->opset = v; }
        if (f.tag == 14 && f.wire == 2) { int hit = 0; for (q = xnn_open(f.p, f.n); xnn_next(&q, &g);) { if (g.tag == 1) hit = g.n == 5 && !memcmp(g.p, "names", 5); if (g.tag == 2 && hit) { N->names = g.p; N->nnames = g.n; } } }
    }
    if (r.bad || !graph) return x_no(c, VU_E_DATA, "a network as an ONNX file was expected");
    for (r = xnn_open(graph, ng); xnn_next(&r, &f);) { if (f.wire != 2) continue; if (f.tag == 1) { nodes++; for (q = xnn_open(f.p, f.n); xnn_next(&q, &g);) links += g.tag == 1 || g.tag == 2; } else if (f.tag == 11) { more++; N->nask++; } else if (f.tag == 12) { more++; N->ngive++; } else if (f.tag == 5) more++; }
    if (r.bad || !nodes || links + more > 1u << 24) return x_no(c, VU_E_DATA, "a network as an ONNX file was expected");
    N->cap = (uint32_t)(links + more) + 1; N->slots = 64; while (N->slots < 2 * N->cap) N->slots *= 2;
    N->name = (XnnName *)xm_get(c->mem, N->cap * sizeof *N->name); XnnT *t = (XnnT *)xm_get(c->mem, N->cap * sizeof *t); N->last = (uint32_t *)xm_get(c->mem, N->cap * 4ull); N->keep = (uint8_t *)xm_get(c->mem, N->cap); N->slot = (uint32_t *)xm_get(c->mem, N->slots * 4ull); N->link = (uint32_t *)xm_get(c->mem, links * 4 + 4); N->node = (XnnNode *)xm_get(c->mem, nodes * sizeof *N->node); N->ask = (XnnPort *)xm_get(c->mem, (N->nask + 1ull) * sizeof *N->ask); N->give = (XnnPort *)xm_get(c->mem, (N->ngive + 1ull) * sizeof *N->give);
    if (!N->name || !t || !N->last || !N->keep || !N->slot || !N->link || !N->node || !N->ask || !N->give) return x_big(c);
    memset(t, 0, N->cap * sizeof *t); memset(N->last, 0, N->cap * 4ull); memset(N->keep, 0, N->cap); memset(N->slot, 0, N->slots * 4ull); memset(N->name, 0, sizeof *N->name); N->t = t; N->nname = 1; uint32_t ask = 0, give = 0;
    for (r = xnn_open(graph, ng); xnn_next(&r, &f);) {
        if (f.wire != 2) continue;
        if (f.tag == 5) { XnnT w; XnnName own = {NULL, 0}; memset(&w, 0, sizeof w); if (xnn_tensor(N, f.p, f.n, &w, &own)) { xnn_drop(N, &w); return -1; } const uint32_t k = xnn_value(N, own.p, own.n); xnn_drop(N, &t[k]); t[k] = w; N->keep[k] = 1; }
        else if (f.tag == 11) { xnn_port(N, f.p, f.n, &N->ask[ask]); N->keep[N->ask[ask++].value] = 1; }
        else if (f.tag == 12) { xnn_port(N, f.p, f.n, &N->give[give]); N->keep[N->give[give++].value] = 1; }
        else if (f.tag == 15) return x_no(c, VU_E_UNSUPPORTED, "networks with sparse weights are not read here");
        else if (f.tag == 1) {
            d = &N->node[N->nnode]; memset(d, 0, sizeof *d); d->p = f.p; d->n = f.n; d->in = N->nlink;
            for (q = xnn_open(f.p, f.n); xnn_next(&q, &g);) { if (g.tag == 1 && g.wire == 2) { const uint32_t v = xnn_value(N, g.p, g.n); N->link[N->nlink++] = v; N->last[v] = N->nnode; d->nin++; } if (g.tag == 4 && g.wire == 2) { d->op.p = g.p; d->op.n = (uint32_t)g.n; } }
            d->out = N->nlink; for (q = xnn_open(f.p, f.n); xnn_next(&q, &g);) if (g.tag == 2 && g.wire == 2) { const uint32_t v = xnn_value(N, g.p, g.n); N->link[N->nlink++] = v; if (N->last[v] < N->nnode) N->last[v] = N->nnode; d->nout++; }
            N->nnode++;
        }
    }
    if (r.bad) return x_no(c, VU_E_DATA, "the ONNX file is damaged");
    xnn_drop(N, &t[0]);                                              /* 0 is the name that is left out */
    uint32_t left = 0; for (uint32_t k = 0; k < N->nask; k++) if (!t[N->ask[k].value].kind) N->ask[left++] = N->ask[k];       /* old files list the weights as inputs, too */
    N->nask = left; return 0;
}

/* ---------------------------------------------------------------- steps: tools */
static const XnnT *xnn_in(const Xnn *N, const XnnNode *q, uint32_t k) { if (k >= q->nin) return NULL; const XnnT *t = &N->t[N->link[q->in + k]]; return t->kind ? t : NULL; }
static int xnn_step(int64_t *at, const int64_t *s, uint32_t nd) {     /* counts through all places; 0: that was the last */
    for (uint32_t k = nd; k-- > 0;) { if (++at[k] < s[k]) return 1; at[k] = 0; } return 0;
}
static void xnn_strides(const XnnT *t, uint32_t nd, int64_t *st) {    /* of t seen with nd dimensions: 0 where it is repeated */
    int64_t m = 1; for (uint32_t k = nd; k-- > 0;) { const uint32_t off = nd - t->nd; if (k < off) { st[k] = 0; continue; } st[k] = t->s[k - off] == 1 ? 0 : m; m *= t->s[k - off]; }
}
static int xnn_wide(Xnn *N, const XnnT *a, uint32_t *nd, int64_t *s) {        /* s grows until a fits, too */
    int64_t w[XNN_DIMS]; const uint32_t m = a->nd > *nd ? a->nd : *nd;
    for (uint32_t k = 0; k < m; k++) { const int64_t x = k < m - a->nd ? 1 : a->s[k - (m - a->nd)], y = k < m - *nd ? 1 : s[k - (m - *nd)]; if (x != y && x != 1 && y != 1) return x_no(N->c, VU_E_DATA, "two parts of the network do not fit together (step %u)", N->at); w[k] = x == 1 ? y : x; }
    memcpy(s, w, m * sizeof *s); *nd = m; return 0;
}
static int xnn_axis(Xnn *N, int64_t v, uint32_t nd, uint32_t *o) { if (v < 0) v += nd; if (v < 0 || v >= (int64_t)(nd ? nd : 1)) return x_no(N->c, VU_E_DATA, "step %u of the network names a dimension that is not there", N->at); *o = (uint32_t)v; return 0; }
/* a list of whole numbers: an input, or an attribute in older files. -> how many, -1: there is none */
static int xnn_list(const Xnn *N, const XnnNode *q, uint32_t in, const char *name, int64_t *v) {
    const XnnT *t = xnn_in(N, q, in); if (t) { const uint32_t n = t->n < XNN_LIST ? (uint32_t)t->n : XNN_LIST; for (uint32_t k = 0; k < n; k++) v[k] = xnn_int(t, k); return (int)n; }
    XnnAttr a; xnn_attr(q, name, &a); if (!a.have) return -1;
    memcpy(v, a.v, a.nv * sizeof *v); return (int)a.nv;
}
static uint64_t xnn_prod(const int64_t *s, uint32_t from, uint32_t to) { uint64_t n = 1; for (uint32_t k = from; k < to; k++) n *= (uint64_t)s[k]; return n; }

/* ---------------------------------------------------------------- steps: number by number */
enum { XNN_ADD, XNN_SUB, XNN_MUL, XNN_DIV, XNN_POW, XNN_MAX, XNN_MIN, XNN_MOD, XNN_EQ, XNN_GT, XNN_LT, XNN_GE, XNN_LE, XNN_AND, XNN_OR, XNN_XOR, XNN_PRELU, XNN_TWO };
static const char *const xnn_pairs[XNN_TWO] = {"Add", "Sub", "Mul", "Div", "Pow", "Max", "Min", "Mod", "Equal", "Greater", "Less", "GreaterOrEqual", "LessOrEqual", "And", "Or", "Xor", "PRelu"};
#define XNN_LOOP(X) do { if (sx && sy) for (int64_t k = 0; k < n; k++) { const float x = p[k], y = q[k]; r[k] = (X); } else if (sx) { const float y = q[0]; for (int64_t k = 0; k < n; k++) { const float x = p[k]; r[k] = (X); } } else { const float x = p[0]; for (int64_t k = 0; k < n; k++) { const float y = q[sy ? k : 0]; r[k] = (X); } } } while (0)
static void xnn_line(int op, float *r, const float *p, int sx, const float *q, int sy, int64_t n) {
    switch (op) {
    case XNN_ADD: XNN_LOOP(x + y); break; case XNN_SUB: XNN_LOOP(x - y); break; case XNN_MUL: XNN_LOOP(x * y); break; case XNN_DIV: XNN_LOOP(x / y); break;
    case XNN_MAX: XNN_LOOP(x > y ? x : y); break; case XNN_MIN: XNN_LOOP(x < y ? x : y); break; case XNN_MOD: XNN_LOOP(fmodf(x, y)); break; case XNN_PRELU: XNN_LOOP(x < 0 ? x * y : x); break;
    default: if (!sy && q[0] == 2) { for (int64_t k = 0; k < n; k++) r[k] = p[sx ? k : 0] * p[sx ? k : 0]; } else XNN_LOOP(powf(x, y)); break;
    }
}
static int64_t xnn_ints(int op, int64_t x, int64_t y, int fmod_) {
    switch (op) {
    case XNN_ADD: return (int64_t)((uint64_t)x + (uint64_t)y); case XNN_SUB: return (int64_t)((uint64_t)x - (uint64_t)y); case XNN_MUL: return (int64_t)((uint64_t)x * (uint64_t)y); case XNN_MAX: return x > y ? x : y; case XNN_MIN: return x < y ? x : y;
    case XNN_DIV: return !y ? 0 : y == -1 ? (int64_t)(0 - (uint64_t)x) : x / y; case XNN_POW: { const double v = pow((double)x, (double)y); return fabs(v) < 9e18 ? (int64_t)v : 0; }
    case XNN_MOD: { if (!y || y == -1) return 0; const int64_t m = x % y; return !fmod_ && m && (m < 0) != (y < 0) ? m + y : m; }
    default: return x < 0 ? (int64_t)((uint64_t)x * (uint64_t)y) : x;
    }
}
static int xnn_tell(int op, double x, double y) { return op == XNN_EQ ? x == y : op == XNN_GT ? x > y : op == XNN_LT ? x < y : op == XNN_GE ? x >= y : op == XNN_LE ? x <= y : op == XNN_AND ? x != 0 && y != 0 : op == XNN_OR ? x != 0 || y != 0 : (x != 0) != (y != 0); }
static int xnn_pair(Xnn *N, int op, const XnnT *a, const XnnT *b, int way, XnnT *o) {
    uint32_t nd = 0; int64_t s[XNN_DIMS] = {0}, sa[XNN_DIMS], sb[XNN_DIMS], at[XNN_DIMS] = {0}; if (xnn_wide(N, a, &nd, s) || xnn_wide(N, b, &nd, s)) return -1;
    const int tell = op >= XNN_EQ && op <= XNN_XOR; if (!tell && a->kind != b->kind && op != XNN_POW) return x_no(N->c, VU_E_DATA, "step %u of the network mixes whole numbers and fractions", N->at);
    if (xnn_make(N, o, tell ? 2 : a->kind, nd, s)) return -1;
    if (!o->n) return 0;
    xnn_strides(a, nd, sa); xnn_strides(b, nd, sb); const int64_t n = nd ? s[nd - 1] : 1, la = nd ? sa[nd - 1] : 0, lb = nd ? sb[nd - 1] : 0; uint64_t done = 0;
    do {
        int64_t x = 0, y = 0; for (uint32_t k = 0; k + 1 < nd; k++) { x += at[k] * sa[k]; y += at[k] * sb[k]; }
        if (o->kind == 1 && b->kind == 1) xnn_line(op, o->f + done, a->f + x, la != 0, b->f + y, lb != 0, n);
        else for (int64_t k = 0; k < n; k++) {
            const uint64_t i = (uint64_t)(x + k * la), j = (uint64_t)(y + k * lb); if (tell) o->i[done + (uint64_t)k] = a->kind == 2 && b->kind == 2 && op == XNN_EQ ? a->i[i] == b->i[j] : xnn_tell(op, xnn_num(a, i), xnn_num(b, j));
            else if (o->kind == 1) o->f[done + (uint64_t)k] = powf(a->f[i], (float)b->i[j]); else o->i[done + (uint64_t)k] = b->kind == 2 ? xnn_ints(op, a->i[i], b->i[j], way) : (int64_t)pow((double)a->i[i], (double)b->f[j]);
        }
        done += (uint64_t)n;
    } while (nd > 1 && xnn_step(at, s, nd - 1));
    return 0;
}
enum { XNN_RELU, XNN_LEAKY, XNN_SIGMOID, XNN_HARDSIG, XNN_HARDSWISH, XNN_TANH, XNN_ELU, XNN_SELU, XNN_SOFTPLUS, XNN_MISH, XNN_GELU, XNN_SWISH, XNN_ABS, XNN_NEG, XNN_EXP, XNN_LOG, XNN_SQRT, XNN_FLOOR, XNN_CEIL, XNN_ROUND, XNN_RECIP, XNN_ERF, XNN_SIGN, XNN_SIN, XNN_COS, XNN_NOT, XNN_SOFTSIGN, XNN_ONE };
static const char *const xnn_singles[XNN_ONE] = {"Relu", "LeakyRelu", "Sigmoid", "HardSigmoid", "HardSwish", "Tanh", "Elu", "Selu", "Softplus", "Mish", "Gelu", "Swish", "Abs", "Neg", "Exp", "Log", "Sqrt", "Floor", "Ceil", "Round", "Reciprocal", "Erf", "Sign", "Sin", "Cos", "Not", "Softsign"};
typedef struct { int op, rough; float a, b; const float *p; float *o; uint64_t n; } XnnMany;
enum { XNN_CHUNK = 16384 };
static void xnn_many(void *arg, uint32_t part, int me) {
    const XnnMany *m = (const XnnMany *)arg; const uint64_t from = (uint64_t)part * XNN_CHUNK, n = m->n - from < XNN_CHUNK ? m->n - from : XNN_CHUNK; const float *p = m->p + from, a = m->a, b = m->b; float *o = m->o + from; (void)me;
#define XNN_EACH(X) for (uint64_t k = 0; k < n; k++) { const float x = p[k]; o[k] = (X); } break
    switch (m->op) {
    case XNN_RELU: XNN_EACH(x > 0 ? x : 0); case XNN_LEAKY: XNN_EACH(x < 0 ? a * x : x); case XNN_SIGMOID: XNN_EACH(1 / (1 + expf(-x))); case XNN_HARDSIG: XNN_EACH(fmaxf(0, fminf(1, a * x + b)));
    case XNN_HARDSWISH: XNN_EACH(x * fmaxf(0, fminf(1, x / 6 + 0.5f))); case XNN_TANH: XNN_EACH(tanhf(x)); case XNN_ELU: XNN_EACH(x < 0 ? a * (expf(x) - 1) : x); case XNN_SELU: XNN_EACH(b * (x > 0 ? x : a * (expf(x) - 1)));
    case XNN_SOFTPLUS: XNN_EACH(x > 0 ? x + log1pf(expf(-x)) : log1pf(expf(x))); case XNN_MISH: XNN_EACH(x * tanhf(x > 0 ? x + log1pf(expf(-x)) : log1pf(expf(x)))); case XNN_SWISH: XNN_EACH(x / (1 + expf(-a * x)));
    case XNN_GELU: if (m->rough) { XNN_EACH(0.5f * x * (1 + tanhf(0.7978845608f * (x + 0.044715f * x * x * x)))); } XNN_EACH(0.5f * x * (1 + erff(x * 0.7071067812f)));
    case XNN_ABS: XNN_EACH(fabsf(x)); case XNN_NEG: XNN_EACH(-x); case XNN_EXP: XNN_EACH(expf(x)); case XNN_LOG: XNN_EACH(logf(x)); case XNN_SQRT: XNN_EACH(sqrtf(x)); case XNN_FLOOR: XNN_EACH(floorf(x)); case XNN_CEIL: XNN_EACH(ceilf(x)); case XNN_ROUND: XNN_EACH(nearbyintf(x));
    case XNN_RECIP: XNN_EACH(1 / x); case XNN_ERF: XNN_EACH(erff(x)); case XNN_SIGN: XNN_EACH((float)((x > 0) - (x < 0))); case XNN_SIN: XNN_EACH(sinf(x)); case XNN_COS: XNN_EACH(cosf(x)); default: XNN_EACH(x / (1 + fabsf(x)));
    }
#undef XNN_EACH
}
static int xnn_single(Xnn *N, const XnnNode *q, int op, const XnnT *a, XnnT *o) {
    if (a->kind == 2) {
        if (op != XNN_NOT && op != XNN_ABS && op != XNN_NEG && op != XNN_SIGN && op != XNN_RELU) return x_no(N->c, VU_E_DATA, "step %u of the network needs fractions", N->at);
        if (xnn_make(N, o, 2, a->nd, a->s)) return -1;
        for (uint64_t k = 0; k < a->n; k++) { const int64_t x = a->i[k], m = (int64_t)(0 - (uint64_t)x); o->i[k] = op == XNN_NOT ? !x : op == XNN_ABS ? (x < 0 ? m : x) : op == XNN_NEG ? m : op == XNN_SIGN ? (x > 0) - (x < 0) : x > 0 ? x : 0; }
        return 0;
    }
    if (op == XNN_NOT) return x_no(N->c, VU_E_DATA, "step %u of the network needs yes or no", N->at);
    if (xnn_make(N, o, 1, a->nd, a->s)) return -1;
    XnnAttr s; xnn_attr(q, "approximate", &s); XnnMany m = {op, s.have && xnn_is(s.s, "tanh"), 0, 0, a->f, o->f, a->n};
    m.a = xnn_part(q, "alpha", op == XNN_LEAKY ? 0.01f : op == XNN_HARDSIG ? 0.2f : op == XNN_SELU ? 1.6732632f : 1); m.b = op == XNN_HARDSIG ? xnn_part(q, "beta", 0.5f) : xnn_part(q, "gamma", 1.0507010f);
    if (a->n) spread_work(threads_for(0), (uint32_t)((a->n + XNN_CHUNK - 1) / XNN_CHUNK), xnn_many, &m);
    return 0;
}

/* ---------------------------------------------------------------- steps: windows that move over a picture */
typedef struct { const float *x, *w, *b; float *o; int64_t C, H, W, M, g, kh, kw, sh, sw, dh, dw, pt, pl, OH, OW; int most, all; } XnnWin;
/* the places x of a line of `out` for which x * step + off lies in 0 .. in - 1 */
static void xnn_span(int64_t off, int64_t step, int64_t in, int64_t out, int64_t *lo, int64_t *hi) { *lo = off >= 0 ? 0 : (-off + step - 1) / step; *hi = off >= in ? 0 : (in - 1 - off) / step + 1; if (*hi > out) *hi = out; }
static void xnn_conv(void *arg, uint32_t part, int me) {             /* one channel that comes out */
    const XnnWin *v = (const XnnWin *)arg; const int64_t m = part % v->M, n = part / v->M, per = v->C / v->g, group = m / (v->M / v->g); (void)me;
    const float *x = v->x + (n * v->C + group * per) * v->H * v->W, *w = v->w + m * per * v->kh * v->kw; float *o = v->o + (n * v->M + m) * v->OH * v->OW; const float base = v->b ? v->b[m] : 0;
    for (int64_t y = 0; y < v->OH; y++, o += v->OW) {
        for (int64_t k = 0; k < v->OW; k++) o[k] = base;
        for (int64_t c = 0; c < per; c++) for (int64_t i = 0; i < v->kh; i++) {
            const int64_t iy = y * v->sh + i * v->dh - v->pt; if (iy < 0 || iy >= v->H) continue;
            const float *line = x + (c * v->H + iy) * v->W, *f = w + (c * v->kh + i) * v->kw;
            for (int64_t j = 0; j < v->kw; j++) {
                const float t = f[j]; const int64_t off = j * v->dw - v->pl; int64_t lo, hi; if (t == 0) continue;
                xnn_span(off, v->sw, v->W, v->OW, &lo, &hi); if (hi <= lo) continue;
                if (v->sw == 1) { const float *p = line + off + lo; float *r = o + lo; const int64_t len = hi - lo; for (int64_t k = 0; k < len; k++) r[k] += t * p[k]; }
                else for (int64_t k = lo; k < hi; k++) o[k] += t * line[k * v->sw + off];
            }
        }
    }
}
static void xnn_unconv(void *arg, uint32_t part, int me) {           /* the way back: every place spreads over a window */
    const XnnWin *v = (const XnnWin *)arg; const int64_t m = part % v->M, n = part / v->M, in = v->C / v->g, per = v->M / v->g, group = m / per; (void)me;
    float *o = v->o + (n * v->M + m) * v->OH * v->OW; const float base = v->b ? v->b[m] : 0; for (int64_t k = 0; k < v->OH * v->OW; k++) o[k] = base;
    for (int64_t c = group * in; c < (group + 1) * in; c++) {
        const float *x = v->x + (n * v->C + c) * v->H * v->W, *w = v->w + (c * per + m % per) * v->kh * v->kw;
        for (int64_t y = 0; y < v->H; y++, x += v->W) for (int64_t i = 0; i < v->kh; i++) {
            const int64_t oy = y * v->sh + i * v->dh - v->pt; if (oy < 0 || oy >= v->OH) continue;
            for (int64_t j = 0; j < v->kw; j++) { const float t = w[i * v->kw + j]; const int64_t off = j * v->dw - v->pl; int64_t lo, hi; xnn_span(off, v->sw, v->OW, v->W, &lo, &hi); float *r = o + oy * v->OW + off; for (int64_t k = lo; k < hi; k++) r[k * v->sw] += t * x[k]; }
        }
    }
}
static void xnn_pool(void *arg, uint32_t part, int me) {
    const XnnWin *v = (const XnnWin *)arg; const float *x = v->x + (uint64_t)part * (uint64_t)(v->H * v->W); float *o = v->o + (uint64_t)part * (uint64_t)(v->OH * v->OW); (void)me;
    for (int64_t y = 0; y < v->OH; y++) for (int64_t z = 0; z < v->OW; z++) {
        float best = -INFINITY, sum = 0; int64_t many = 0, over = 0;
        for (int64_t i = 0; i < v->kh; i++) { const int64_t iy = y * v->sh + i * v->dh - v->pt; for (int64_t j = 0; j < v->kw; j++) { const int64_t ix = z * v->sw + j * v->dw - v->pl; if (iy < 0 || ix < 0 || iy >= v->H || ix >= v->W) { over++; continue; } const float t = x[iy * v->W + ix]; if (t > best) best = t; sum += t; many++; } }
        *o++ = v->most ? best : sum / (float)(v->all ? many + over : many ? many : 1);
    }
}
static int xnn_window(Xnn *N, const XnnNode *q, XnnT *o) {           /* Conv, ConvTranspose, MaxPool, AveragePool; one or two directions */
    const XnnT *x = xnn_in(N, q, 0), *w = xnn_in(N, q, 1), *b = xnn_in(N, q, 2); const int conv = xnn_is(q->op, "Conv"), back = xnn_is(q->op, "ConvTranspose"), pool = !conv && !back;
    if (!x || x->kind != 1 || x->nd < 3 || x->nd > 4 || (!pool && (!w || w->kind != 1 || w->nd != x->nd || (b && b->kind != 1)))) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network (%.*s) has inputs that are not worked with here", N->at, (int)q->op.n, (const char *)q->op.p);
    const int two = x->nd == 4; XnnAttr a; XnnWin v; memset(&v, 0, sizeof v); v.x = x->f; v.C = x->s[1]; v.H = two ? x->s[2] : 1; v.W = x->s[x->nd - 1]; v.g = pool ? 1 : xnn_whole(q, "group", 1);
    int64_t k[2] = {1, 1}, st[2] = {1, 1}, di[2] = {1, 1}, pad[4] = {0}, more[2] = {0, 0}; const uint32_t f = two ? 0 : 1, m = two ? 2 : 1;
    if (pool) { xnn_attr(q, "kernel_shape", &a); if (a.nv != m) return x_no(N->c, VU_E_DATA, "step %u of the network has no window", N->at); memcpy(k + f, a.v, m * 8); } else memcpy(k + f, w->s + 2, m * 8);
    xnn_attr(q, "strides", &a); if (a.nv == m) memcpy(st + f, a.v, m * 8);
    xnn_attr(q, "dilations", &a); if (a.nv == m) memcpy(di + f, a.v, m * 8);
    xnn_attr(q, "output_padding", &a); if (a.nv == m) memcpy(more + f, a.v, m * 8);
    xnn_attr(q, "pads", &a); if (a.nv == 2 * m) for (uint32_t i = 0; i < m; i++) { pad[f + i] = a.v[i]; pad[2 + f + i] = a.v[m + i]; }
    for (int i = 0; i < 2; i++) if (k[i] < 1 || k[i] > 1 << 16 || st[i] < 1 || st[i] > 1 << 16 || di[i] < 1 || di[i] > 1 << 16 || pad[i] < 0 || pad[2 + i] < 0 || pad[i] > 1 << 20 || pad[2 + i] > 1 << 20 || more[i] < 0 || more[i] > 1 << 16) return x_no(N->c, VU_E_DATA, "step %u of the network has a window that makes no sense", N->at);
    if (!v.H || !v.W) return x_no(N->c, VU_E_DATA, "step %u of the network gets a picture without places", N->at);
    const int64_t in[2] = {v.H, v.W}; int64_t out[2]; xnn_attr(q, "auto_pad", &a); const int same = a.have && (xnn_is(a.s, "SAME_UPPER") || xnn_is(a.s, "SAME_LOWER")), low = same && xnn_is(a.s, "SAME_LOWER"), ceil_ = pool && xnn_whole(q, "ceil_mode", 0) != 0; XnnAttr z; xnn_attr(q, "output_shape", &z);
    if (a.have && xnn_is(a.s, "VALID")) memset(pad, 0, sizeof pad);
    for (int i = 0; i < 2; i++) {
        const int64_t reach = (k[i] - 1) * di[i] + 1;
        if (back) { int64_t all = (in[i] - 1) * st[i] + reach + more[i], want = same ? in[i] * st[i] : all - pad[i] - pad[2 + i]; if (z.have && i >= (int)f && z.nv >= m) want = z.v[z.nv - m + (uint32_t)i - f]; if (same || z.have) { const int64_t cut = all > want ? all - want : 0; pad[i] = low ? cut - cut / 2 : cut / 2; } if (want < 1) return x_no(N->c, VU_E_DATA, "step %u of the network has a window that makes no sense", N->at); out[i] = want; continue; }
        if (same) { out[i] = (in[i] + st[i] - 1) / st[i]; int64_t need = (out[i] - 1) * st[i] + reach - in[i]; if (need < 0) need = 0; pad[i] = low ? need - need / 2 : need / 2; pad[2 + i] = need - pad[i]; continue; }
        const int64_t room = in[i] + pad[i] + pad[2 + i] - reach; if (room < 0) return x_no(N->c, VU_E_DATA, "step %u of the network: the window is larger than the picture", N->at);
        out[i] = (room + (ceil_ ? st[i] - 1 : 0)) / st[i] + 1; if (ceil_ && (out[i] - 1) * st[i] >= in[i] + pad[i]) out[i]--;
    }
    v.kh = k[0]; v.kw = k[1]; v.sh = st[0]; v.sw = st[1]; v.dh = di[0]; v.dw = di[1]; v.pt = pad[0]; v.pl = pad[1]; v.OH = out[0]; v.OW = out[1];
    if (pool) { v.M = v.C; v.most = xnn_is(q->op, "MaxPool"); v.all = xnn_whole(q, "count_include_pad", 0) != 0; if (q->nout > 1 && N->link[q->out + 1]) return x_no(N->c, VU_E_UNSUPPORTED, "MaxPool with the places of the largest numbers is not worked with here"); }
    else {
        v.w = w->f; v.b = b ? b->f : NULL; v.M = back ? w->s[1] * v.g : w->s[0];
        if (v.g < 1 || v.C < 1 || v.M < 1 || v.C % v.g || v.M % v.g || (back ? w->s[0] != v.C : w->s[1] != v.C / v.g) || (b && (int64_t)b->n != v.M)) return x_no(N->c, VU_E_DATA, "step %u of the network: the weights do not fit the picture", N->at);
    }
    const int64_t s4[4] = {x->s[0], v.M, v.OH, v.OW}, s3[3] = {x->s[0], v.M, v.OW}; if (xnn_make(N, o, 1, x->nd, two ? s4 : s3)) return -1;
    const uint64_t parts = (uint64_t)(x->s[0] * v.M); if (o->n && parts < UINT32_MAX) spread_work(threads_for(0), (uint32_t)parts, conv ? xnn_conv : back ? xnn_unconv : xnn_pool, &v);
    return 0;
}

/* ---------------------------------------------------------------- steps: matrices */
typedef struct { const float *a, *b; float *o; int64_t rows, mid, cols; const int64_t *sa, *sb, *s; uint32_t nd; } XnnMul;
static void xnn_mul_row(void *arg, uint32_t part, int me) {
    const XnnMul *m = (const XnnMul *)arg; int64_t left = part / m->rows, x = 0, y = 0; const int64_t r = part % m->rows; (void)me;
    for (uint32_t k = m->nd; k-- > 0;) { const int64_t at = left % m->s[k]; left /= m->s[k]; x += at * m->sa[k]; y += at * m->sb[k]; }
    const float *a = m->a + x + r * m->mid, *b = m->b + y; float *o = m->o + (uint64_t)part * (uint64_t)m->cols; memset(o, 0, (size_t)m->cols * 4);
    for (int64_t i = 0; i < m->mid; i++, b += m->cols) { const float t = a[i]; for (int64_t k = 0; k < m->cols; k++) o[k] += t * b[k]; }
}
static int xnn_matmul(Xnn *N, const XnnT *a, const XnnT *b, XnnT *o) {
    if (!a->nd || !b->nd || a->kind != 1 || b->kind != 1) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network multiplies something that is no matrix of fractions", N->at);
    XnnT p = *a, q = *b; if (p.nd == 1) { p.nd = 2; p.s[1] = p.s[0]; p.s[0] = 1; } if (q.nd == 1) { q.nd = 2; q.s[1] = 1; }
    const int64_t rows = p.s[p.nd - 2], mid = p.s[p.nd - 1], cols = q.s[q.nd - 1]; if (q.s[q.nd - 2] != mid) return x_no(N->c, VU_E_DATA, "step %u of the network: the matrices do not fit", N->at);
    XnnT u = p, w = q; u.nd -= 2; w.nd -= 2; uint32_t nd = 0; int64_t s[XNN_DIMS + 2] = {0}, sa[XNN_DIMS], sb[XNN_DIMS]; if (xnn_wide(N, &u, &nd, s) || xnn_wide(N, &w, &nd, s)) return -1;
    xnn_strides(&u, nd, sa); xnn_strides(&w, nd, sb); for (uint32_t k = 0; k < nd; k++) { sa[k] *= rows * mid; sb[k] *= mid * cols; }
    uint32_t all = nd; if (a->nd > 1) s[all++] = rows; if (b->nd > 1) s[all++] = cols;
    if (xnn_make(N, o, 1, all, s)) return -1;
    const uint64_t parts = xnn_prod(s, 0, nd) * (uint64_t)rows; XnnMul m = {a->f, b->f, o->f, rows, mid, cols, sa, sb, s, nd}; if (o->n && parts < UINT32_MAX) spread_work(threads_for(0), (uint32_t)parts, xnn_mul_row, &m);
    return 0;
}
static int xnn_turn(Xnn *N, const XnnT *a, const uint32_t *perm, XnnT *o) {
    int64_t s[XNN_DIMS] = {0}, st[XNN_DIMS], from[XNN_DIMS], at[XNN_DIMS] = {0}, m = 1; for (uint32_t k = a->nd; k-- > 0;) { st[k] = m; m *= a->s[k]; }
    for (uint32_t k = 0; k < a->nd; k++) { s[k] = a->s[perm[k]]; from[k] = st[perm[k]]; }
    if (xnn_make(N, o, a->kind, a->nd, s)) return -1;
    if (!o->n) return 0;
    const int64_t n = a->nd ? s[a->nd - 1] : 1, by = a->nd ? from[a->nd - 1] : 0; uint64_t done = 0;
    do { int64_t x = 0; for (uint32_t k = 0; k + 1 < a->nd; k++) x += at[k] * from[k]; if (a->kind == 1) for (int64_t k = 0; k < n; k++) o->f[done++] = a->f[x + k * by]; else for (int64_t k = 0; k < n; k++) o->i[done++] = a->i[x + k * by]; } while (a->nd > 1 && xnn_step(at, s, a->nd - 1));
    return 0;
}
static int xnn_gemm(Xnn *N, const XnnNode *q, XnnT *o) {
    const XnnT *a = xnn_in(N, q, 0), *b = xnn_in(N, q, 1), *c = xnn_in(N, q, 2); static const uint32_t turn[2] = {1, 0}; XnnT x, y, z; memset(&x, 0, sizeof x); memset(&y, 0, sizeof y); memset(&z, 0, sizeof z);
    if (!a || !b || a->nd != 2 || b->nd != 2 || a->kind != 1 || b->kind != 1) return x_no(N->c, VU_E_DATA, "step %u of the network multiplies something that is no matrix", N->at);
    const float alpha = xnn_part(q, "alpha", 1), beta = xnn_part(q, "beta", 1); int rc = 0;
    if (xnn_whole(q, "transA", 0)) { rc = xnn_turn(N, a, turn, &x); a = &x; }
    if (!rc && xnn_whole(q, "transB", 0)) { rc = xnn_turn(N, b, turn, &y); b = &y; }
    if (!rc) rc = xnn_matmul(N, a, b, &z);
    if (!rc) for (uint64_t k = 0; alpha != 1 && k < z.n; k++) z.f[k] *= alpha;
    if (!rc && c && c->kind == 1) { XnnT w; memset(&w, 0, sizeof w); rc = xnn_same(N, c, c->nd, c->s, &w); if (!rc) { for (uint64_t k = 0; k < w.n; k++) w.f[k] *= beta; rc = xnn_pair(N, XNN_ADD, &z, &w, 0, o); } xnn_drop(N, &w); } else if (!rc) { *o = z; memset(&z, 0, sizeof z); }
    xnn_drop(N, &x); xnn_drop(N, &y); xnn_drop(N, &z); return rc;
}
static int xnn_norm(Xnn *N, const XnnNode *q, int kind, XnnT *o) {    /* 0 batch, 1 every channel for itself, 2 along the last dimensions */
    const XnnT *x = xnn_in(N, q, 0), *a = xnn_in(N, q, 1), *b = xnn_in(N, q, 2), *mean = xnn_in(N, q, 3), *var = xnn_in(N, q, 4); const float eps = xnn_part(q, "epsilon", 1e-5f);
    if (!x || !a || x->kind != 1 || a->kind != 1 || (b && b->kind != 1) || x->nd < (kind == 2 ? 1u : 2u) || (kind != 2 && !b)) return x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at);
    if (kind == 2) {
        uint32_t axis = 0; if (xnn_axis(N, xnn_whole(q, "axis", -1), x->nd, &axis)) return -1;
        const uint64_t in = xnn_prod(x->s, axis, x->nd), out = in ? x->n / in : 0; if (a->n != in || (b && b->n != in)) return x_no(N->c, VU_E_DATA, "step %u of the network: the weights do not fit", N->at);
        if (xnn_make(N, o, 1, x->nd, x->s)) return -1;
        for (uint64_t k = 0; k < out; k++) { const float *p = x->f + k * in; float *r = o->f + k * in; double s = 0, t = 0; for (uint64_t i = 0; i < in; i++) s += p[i]; s /= (double)in; for (uint64_t i = 0; i < in; i++) t += (p[i] - s) * (p[i] - s); const float m = (float)s, d = (float)(1 / sqrt(t / (double)in + eps)); for (uint64_t i = 0; i < in; i++) r[i] = (p[i] - m) * d * a->f[i] + (b ? b->f[i] : 0); }
        return 0;
    }
    const uint64_t C = (uint64_t)x->s[1], in = xnn_prod(x->s, 2, x->nd); if (a->n != C || b->n != C || (!kind && (!mean || !var || mean->kind != 1 || var->kind != 1 || mean->n != C || var->n != C))) return x_no(N->c, VU_E_DATA, "step %u of the network: the weights do not fit", N->at);
    if (xnn_make(N, o, 1, x->nd, x->s)) return -1;
    for (uint64_t k = 0; k < (uint64_t)x->s[0] * C && in; k++) {
        const uint64_t c = k % C; const float *p = x->f + k * in; float *r = o->f + k * in; double s = 0, t = 0; if (kind) { for (uint64_t i = 0; i < in; i++) s += p[i]; s /= (double)in; for (uint64_t i = 0; i < in; i++) t += (p[i] - s) * (p[i] - s); t /= (double)in; } else { s = mean->f[c]; t = var->f[c]; }
        const float d = (float)(a->f[c] / sqrt(t + eps)), e = (float)(b->f[c] - s * d); for (uint64_t i = 0; i < in; i++) r[i] = p[i] * d + e;
    }
    return 0;
}

/* ---------------------------------------------------------------- steps: along one dimension */
static int xnn_softmax(Xnn *N, const XnnNode *q, int logs, XnnT *o) {
    const XnnT *x = xnn_in(N, q, 0); uint32_t axis = 0; if (!x || x->kind != 1 || xnn_axis(N, xnn_whole(q, "axis", N->opset >= 13 ? -1 : 1), x->nd, &axis)) return N->c->code ? -1 : x_no(N->c, VU_E_DATA, "step %u of the network needs fractions", N->at);
    if (xnn_make(N, o, 1, x->nd, x->s)) return -1;
    const uint64_t n = N->opset >= 13 ? (uint64_t)(x->nd ? x->s[axis] : 1) : xnn_prod(x->s, axis, x->nd), in = N->opset >= 13 ? xnn_prod(x->s, axis + 1, x->nd) : 1, out = n && in ? x->n / (n * in) : 0;
    for (uint64_t i = 0; i < out; i++) for (uint64_t j = 0; j < in; j++) {
        const float *p = x->f + i * n * in + j; float *r = o->f + i * n * in + j, top = -INFINITY; double s = 0; for (uint64_t k = 0; k < n; k++) if (p[k * in] > top) top = p[k * in];
        for (uint64_t k = 0; k < n; k++) s += exp((double)(p[k * in] - top));
        for (uint64_t k = 0; k < n; k++) r[k * in] = logs ? (float)(p[k * in] - top - log(s)) : (float)(exp((double)(p[k * in] - top)) / s);
    }
    return 0;
}
static void xnn_copy(const XnnT *a, uint64_t from, XnnT *o, uint64_t to, uint64_t n) { if (a->kind == 1) memcpy(o->f + to, a->f + from, (size_t)n * 4); else memcpy(o->i + to, a->i + from, (size_t)n * 8); }
static int xnn_concat(Xnn *N, const XnnNode *q, XnnT *o) {
    const XnnT *f = NULL; int64_t s[XNN_DIMS] = {0}, all = 0; uint32_t axis = 0; for (uint32_t k = 0; k < q->nin && !f; k++) f = xnn_in(N, q, k);
    if (!f || xnn_axis(N, xnn_whole(q, "axis", 1), f->nd, &axis)) return N->c->code ? -1 : x_no(N->c, VU_E_DATA, "step %u of the network joins nothing", N->at);
    for (uint32_t k = 0; k < q->nin; k++) { const XnnT *t = xnn_in(N, q, k); int ok = t && t->nd == f->nd && t->kind == f->kind; for (uint32_t i = 0; ok && i < f->nd; i++) ok = i == axis || t->s[i] == f->s[i]; if (!ok) return x_no(N->c, VU_E_DATA, "step %u of the network joins what does not fit", N->at); all += t->s[axis]; }
    memcpy(s, f->s, sizeof s); s[axis] = all; if (xnn_make(N, o, f->kind, f->nd, s)) return -1;
    const uint64_t in = xnn_prod(s, axis + 1, f->nd), out = xnn_prod(s, 0, axis); uint64_t at = 0;
    for (uint32_t k = 0; k < q->nin; k++) { const XnnT *t = xnn_in(N, q, k); const uint64_t w = (uint64_t)t->s[axis] * in; for (uint64_t i = 0; i < out; i++) xnn_copy(t, i * w, o, i * (uint64_t)all * in + at, w); at += w; }
    return 0;
}
static int xnn_split(Xnn *N, const XnnNode *q) {
    const XnnT *x = xnn_in(N, q, 0); uint32_t axis = 0; int64_t v[XNN_LIST], at = 0; if (!x || xnn_axis(N, xnn_whole(q, "axis", 0), x->nd, &axis) || q->nout > XNN_LIST) return N->c->code ? -1 : x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network cuts into too many pieces", N->at);
    const int64_t all = x->nd ? x->s[axis] : 1, each = (all + q->nout - 1) / q->nout; if (xnn_list(N, q, 1, "split", v) != (int)q->nout) for (uint32_t k = 0; k < q->nout; k++) { v[k] = all - at < each ? all - at : each; at += v[k]; }
    const uint64_t in = xnn_prod(x->s, axis + 1, x->nd), out = xnn_prod(x->s, 0, axis); at = 0;
    for (uint32_t k = 0; k < q->nout; k++) {
        XnnT o; int64_t s[XNN_DIMS]; memcpy(s, x->s, sizeof s); s[axis] = v[k]; if (v[k] < 0 || v[k] > all - at) return x_no(N->c, VU_E_DATA, "step %u of the network cuts more than there is", N->at);
        if (xnn_make(N, &o, x->kind, x->nd, s)) return -1;
        for (uint64_t i = 0; i < out; i++) xnn_copy(x, (i * (uint64_t)all + (uint64_t)at) * in, &o, i * (uint64_t)v[k] * in, (uint64_t)v[k] * in);
        at += v[k]; XnnT *to = &N->t[N->link[q->out + k]]; xnn_drop(N, to); *to = o;
    }
    return 0;
}
enum { XNN_MEAN, XNN_SUM, XNN_RMAX, XNN_RMIN, XNN_PROD, XNN_L1, XNN_L2, XNN_FOLDS };
static const char *const xnn_folds[XNN_FOLDS] = {"ReduceMean", "ReduceSum", "ReduceMax", "ReduceMin", "ReduceProd", "ReduceL1", "ReduceL2"};
static int xnn_fold(Xnn *N, const XnnNode *q, int how, const XnnT *x, int all, XnnT *o) {      /* all: over height and width (GlobalAveragePool ..) */
    int64_t v[XNN_LIST], s[XNN_DIMS] = {0}, w[XNN_DIMS] = {0}, st[XNN_DIMS], at[XNN_DIMS] = {0}; uint8_t gone[XNN_DIMS] = {0}; int n = all ? 0 : xnn_list(N, q, 1, "axes", v); const int keep = all || xnn_whole(q, "keepdims", 1) != 0; uint32_t nd = 0;
    if (all) for (uint32_t k = 2; k < x->nd; k++) gone[k] = 1; else if (n <= 0 && !xnn_whole(q, "noop_with_empty_axes", 0)) memset(gone, 1, sizeof gone);
    for (int k = 0; k < n; k++) { uint32_t a = 0; if (xnn_axis(N, v[k], x->nd, &a)) return -1; gone[a] = 1; }
    for (uint32_t k = 0; k < x->nd; k++) { w[k] = gone[k] ? 1 : x->s[k]; if (!gone[k] || keep) s[nd++] = w[k]; }
    if (xnn_make(N, o, x->kind, nd, s)) return -1;
    if (!x->n) return x_no(N->c, VU_E_DATA, "step %u of the network has nothing to sum up", N->at);
    int64_t m = 1; for (uint32_t k = x->nd; k-- > 0;) { st[k] = gone[k] ? 0 : m; m *= w[k]; }
    double *r = (double *)malloc((size_t)o->n * 8 + 8); if (!r) return x_big(N->c);
    for (uint64_t k = 0; k < o->n; k++) r[k] = how == XNN_RMAX ? -INFINITY : how == XNN_RMIN ? INFINITY : how == XNN_PROD;
    uint64_t k = 0; do { int64_t y = 0; for (uint32_t i = 0; i < x->nd; i++) y += at[i] * st[i]; const double u = xnn_num(x, k++); double *z = &r[y]; if (how == XNN_MEAN || how == XNN_SUM) *z += u; else if (how == XNN_RMAX) { if (u > *z) *z = u; } else if (how == XNN_RMIN) { if (u < *z) *z = u; } else if (how == XNN_PROD) *z *= u; else *z += how == XNN_L1 ? fabs(u) : u * u; } while (xnn_step(at, x->s, x->nd));
    const double by = how == XNN_MEAN ? (double)o->n / (double)x->n : 1; for (k = 0; k < o->n; k++) { const double u = how == XNN_L2 ? sqrt(r[k]) : r[k] * by; if (o->kind == 1) o->f[k] = (float)u; else o->i[k] = fabs(u) < 9e18 ? (int64_t)u : 0; }
    free(r); return 0;
}
static int xnn_best(Xnn *N, const XnnNode *q, int least, XnnT *o) {    /* ArgMax, ArgMin */
    const XnnT *x = xnn_in(N, q, 0); uint32_t axis = 0, nd = 0; int64_t s[XNN_DIMS] = {0}; if (!x || xnn_axis(N, xnn_whole(q, "axis", 0), x->nd, &axis)) return N->c->code ? -1 : x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at);
    const int keep = xnn_whole(q, "keepdims", 1) != 0, late = xnn_whole(q, "select_last_index", 0) != 0; for (uint32_t k = 0; k < x->nd; k++) if (k != axis || keep) s[nd++] = k == axis ? 1 : x->s[k];
    if (xnn_make(N, o, 2, nd, s)) return -1;
    const uint64_t in = xnn_prod(x->s, axis + 1, x->nd), n = x->nd ? (uint64_t)x->s[axis] : 1, out = n && in ? x->n / (n * in) : 0;
    for (uint64_t i = 0; i < out; i++) for (uint64_t j = 0; j < in; j++) { uint64_t b = 0; double t = xnn_num(x, i * n * in + j); for (uint64_t k = 1; k < n; k++) { const double u = xnn_num(x, (i * n + k) * in + j); if (least ? u < t || (late && u == t) : u > t || (late && u == t)) { t = u; b = k; } } o->i[i * in + j] = (int64_t)b; }
    return 0;
}
static int xnn_top(Xnn *N, const XnnNode *q) {                       /* TopK: values and places */
    const XnnT *x = xnn_in(N, q, 0), *kt = xnn_in(N, q, 1); uint32_t axis = 0; if (!x || xnn_axis(N, xnn_whole(q, "axis", -1), x->nd, &axis) || q->nout < 2) return N->c->code ? -1 : x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at);
    const int64_t many = kt && kt->n ? xnn_int(kt, 0) : xnn_whole(q, "k", 1), n = x->nd ? x->s[axis] : 1; const int up = !xnn_whole(q, "largest", 1); if (many < 0 || many > n) return x_no(N->c, VU_E_DATA, "step %u of the network wants more numbers than there are", N->at);
    int64_t s[XNN_DIMS]; memcpy(s, x->s, sizeof s); s[axis] = many; XnnT v, p; if (xnn_make(N, &v, x->kind, x->nd, s)) return -1; if (xnn_make(N, &p, 2, x->nd, s)) { xnn_drop(N, &v); return -1; }
    const uint64_t in = xnn_prod(s, axis + 1, x->nd), out = xnn_prod(s, 0, axis); XeaKey *w = (XeaKey *)malloc(((size_t)n + 1) * sizeof *w); if (!w) { xnn_drop(N, &v); xnn_drop(N, &p); return x_big(N->c); }
    for (uint64_t i = 0; i < out; i++) for (uint64_t j = 0; j < in; j++) {
        for (int64_t k = 0; k < n; k++) { const double u = xnn_num(x, (i * (uint64_t)n + (uint64_t)k) * in + j); w[k] = (XeaKey){up ? -u : u, (uint32_t)k}; }
        qsort(w, (size_t)n, sizeof *w, xea_down);
        for (int64_t k = 0; k < many; k++) { const uint64_t to = (i * (uint64_t)many + (uint64_t)k) * in + j; xnn_copy(x, (i * (uint64_t)n + w[k].i) * in + j, &v, to, 1); p.i[to] = (int64_t)w[k].i; }
    }
    free(w); XnnT *a = &N->t[N->link[q->out]], *b = &N->t[N->link[q->out + 1]]; xnn_drop(N, a); *a = v; xnn_drop(N, b); *b = p; return 0;
}

/* ---------------------------------------------------------------- steps: which number stands where */
static int xnn_slice(Xnn *N, const XnnNode *q, XnnT *o) {
    const XnnT *x = xnn_in(N, q, 0); int64_t a[XNN_LIST], b[XNN_LIST], ax[XNN_LIST], st[XNN_LIST], from[XNN_DIMS] = {0}, by[XNN_DIMS], s[XNN_DIMS] = {0}, m[XNN_DIMS], at[XNN_DIMS] = {0}, z = 1;
    if (!x) return x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at);
    const int n = xnn_list(N, q, 1, "starts", a), n2 = xnn_list(N, q, 2, "ends", b), n3 = xnn_list(N, q, 3, "axes", ax), n4 = xnn_list(N, q, 4, "steps", st); if (n < 0 || n2 != n || (n3 >= 0 && n3 != n) || (n4 >= 0 && n4 != n)) return x_no(N->c, VU_E_DATA, "step %u of the network cuts something that makes no sense", N->at);
    for (uint32_t k = x->nd; k-- > 0;) { by[k] = 1; s[k] = x->s[k]; m[k] = z; z *= x->s[k]; }
    for (int k = 0; k < n; k++) {
        uint32_t d = 0; if (xnn_axis(N, n3 >= 0 ? ax[k] : k, x->nd, &d)) return -1;
        const int64_t w = x->s[d], t = n4 >= 0 ? st[k] : 1; if (!t || t < -(1 << 30) || t > 1 << 30) return x_no(N->c, VU_E_DATA, "step %u of the network cuts something that makes no sense", N->at);
        int64_t lo = a[k] < 0 ? (a[k] < -w ? 0 : a[k] + w) : a[k], hi = b[k] < 0 ? (b[k] < -w ? -1 : b[k] + w) : b[k];
        if (t > 0) { if (lo < 0) lo = 0; if (lo > w) lo = w; if (hi < 0) hi = 0; if (hi > w) hi = w; s[d] = hi > lo ? (hi - lo + t - 1) / t : 0; } else { if (lo < 0) lo = 0; if (lo > w - 1) lo = w - 1; if (hi > w - 1) hi = w - 1; s[d] = lo > hi ? (lo - hi - t - 1) / -t : 0; }
        from[d] = lo; by[d] = t;
    }
    if (xnn_make(N, o, x->kind, x->nd, s)) return -1;
    if (!o->n) return 0;
    const uint32_t l = x->nd ? x->nd - 1 : 0; const int64_t len = x->nd ? s[l] : 1; uint64_t done = 0;
    do { int64_t p = x->nd ? from[l] : 0; for (uint32_t k = 0; k < l; k++) p += (from[k] + at[k] * by[k]) * m[k]; if (!x->nd || by[l] == 1) xnn_copy(x, (uint64_t)p, o, done, (uint64_t)len); else for (int64_t k = 0; k < len; k++) xnn_copy(x, (uint64_t)(p + k * by[l]), o, done + (uint64_t)k, 1); done += (uint64_t)len; } while (l && xnn_step(at, s, l));
    return 0;
}
static int xnn_expand(Xnn *N, const XnnT *x, uint32_t nd, const int64_t *s, XnnT *o) {
    int64_t st[XNN_DIMS], at[XNN_DIMS] = {0}; if (xnn_make(N, o, x->kind, nd, s)) return -1;
    if (!o->n) return 0;
    xnn_strides(x, nd, st); uint64_t k = 0; do { int64_t p = 0; for (uint32_t i = 0; i < nd; i++) p += at[i] * st[i]; xnn_copy(x, (uint64_t)p, o, k++, 1); } while (xnn_step(at, s, nd));
    return 0;
}
static int xnn_gather(Xnn *N, const XnnNode *q, int each, XnnT *o) { /* Gather; each: GatherElements */
    const XnnT *x = xnn_in(N, q, 0), *w = xnn_in(N, q, 1); uint32_t axis = 0, nd = 0; int64_t s[2 * XNN_DIMS] = {0}; if (!x || !w || w->kind != 2 || !x->nd || xnn_axis(N, xnn_whole(q, "axis", 0), x->nd, &axis)) return N->c->code ? -1 : x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at);
    const int64_t size = x->s[axis]; for (uint64_t k = 0; k < w->n; k++) if (w->i[k] < -size || w->i[k] >= size) return x_no(N->c, VU_E_DATA, "step %u of the network looks for a place that is not there", N->at);
    if (each) {
        int64_t st[XNN_DIMS], at[XNN_DIMS] = {0}, m = 1; if (w->nd != x->nd) return x_no(N->c, VU_E_DATA, "step %u of the network: the places do not fit", N->at);
        for (uint32_t k = x->nd; k-- > 0;) { st[k] = m; m *= x->s[k]; if (k != axis && w->s[k] > x->s[k]) return x_no(N->c, VU_E_DATA, "step %u of the network: the places do not fit", N->at); }
        if (xnn_make(N, o, x->kind, w->nd, w->s)) return -1;
        uint64_t k = 0; if (o->n) do { int64_t p = 0; for (uint32_t i = 0; i < x->nd; i++) p += (i == axis ? w->i[k] + (w->i[k] < 0 ? size : 0) : at[i]) * st[i]; xnn_copy(x, (uint64_t)p, o, k++, 1); } while (xnn_step(at, w->s, w->nd));
        return 0;
    }
    if (x->nd + w->nd - 1 > XNN_DIMS) return x_no(N->c, VU_E_LIMIT, "the network uses more than %d dimensions", XNN_DIMS);
    for (uint32_t k = 0; k < axis; k++) s[nd++] = x->s[k];
    for (uint32_t k = 0; k < w->nd; k++) s[nd++] = w->s[k];
    for (uint32_t k = axis + 1; k < x->nd; k++) s[nd++] = x->s[k];
    if (xnn_make(N, o, x->kind, nd, s)) return -1;
    const uint64_t in = xnn_prod(x->s, axis + 1, x->nd), out = xnn_prod(x->s, 0, axis); uint64_t at = 0; for (uint64_t i = 0; i < out; i++) for (uint64_t k = 0; k < w->n; k++, at += in) xnn_copy(x, (i * (uint64_t)size + (uint64_t)(w->i[k] + (w->i[k] < 0 ? size : 0))) * in, o, at, in);
    return 0;
}
static int xnn_gather_nd(Xnn *N, const XnnNode *q, XnnT *o) {
    const XnnT *x = xnn_in(N, q, 0), *w = xnn_in(N, q, 1); if (!x || !w || w->kind != 2 || !w->nd || xnn_whole(q, "batch_dims", 0)) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network (GatherND) is of a kind that is not worked with here", N->at);
    const int64_t m = w->s[w->nd - 1]; if (m < 1 || m > (int64_t)x->nd || w->nd - 1 + x->nd - (uint32_t)m > XNN_DIMS) return x_no(N->c, VU_E_DATA, "step %u of the network: the places do not fit", N->at);
    int64_t s[2 * XNN_DIMS] = {0}; uint32_t nd = 0; for (uint32_t k = 0; k + 1 < w->nd; k++) s[nd++] = w->s[k];
    for (uint32_t k = (uint32_t)m; k < x->nd; k++) s[nd++] = x->s[k];
    if (xnn_make(N, o, x->kind, nd, s)) return -1;
    const uint64_t in = xnn_prod(x->s, (uint32_t)m, x->nd); for (uint64_t k = 0; k < w->n / (uint64_t)m; k++) { uint64_t p = 0; for (int64_t i = 0; i < m; i++) { int64_t v = w->i[k * (uint64_t)m + (uint64_t)i]; if (v < 0) v += x->s[i]; if (v < 0 || v >= x->s[i]) return x_no(N->c, VU_E_DATA, "step %u of the network looks for a place that is not there", N->at); p = p * (uint64_t)x->s[i] + (uint64_t)v; } xnn_copy(x, p * in, o, k * in, in); }
    return 0;
}
static int xnn_pad(Xnn *N, const XnnNode *q, XnnT *o) {
    const XnnT *x = xnn_in(N, q, 0), *v = xnn_in(N, q, 2); int64_t p[XNN_LIST], ax[XNN_LIST], lo[XNN_DIMS] = {0}, s[XNN_DIMS] = {0}, st[XNN_DIMS], at[XNN_DIMS] = {0}, m = 1; XnnAttr a; if (!x || !x->nd) return x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at);
    int n = xnn_list(N, q, 1, "pads", p); const int n3 = N->opset >= 18 ? xnn_list(N, q, 3, "axes", ax) : -1; if (n < 0 && N->opset < 2) n = xnn_list(N, q, 9, "paddings", p);
    const int many = n3 >= 0 ? n3 : (int)x->nd; if (n != 2 * many) return x_no(N->c, VU_E_DATA, "step %u of the network: the borders do not fit", N->at);
    xnn_attr(q, "mode", &a); const int way = !a.have || xnn_is(a.s, "constant") ? 0 : xnn_is(a.s, "edge") ? 1 : xnn_is(a.s, "reflect") ? 2 : 3; if (way == 3) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network has a border that is not known here", N->at);
    memcpy(s, x->s, sizeof s); for (int k = 0; k < many; k++) { uint32_t d = 0; if (xnn_axis(N, n3 >= 0 ? ax[k] : k, x->nd, &d)) return -1; if (llabs(p[k]) > 1 << 24 || llabs(p[k + many]) > 1 << 24) return x_no(N->c, VU_E_DATA, "step %u of the network: the borders do not fit", N->at); lo[d] = p[k]; s[d] += p[k] + p[k + many]; }
    for (uint32_t k = x->nd; k-- > 0;) { st[k] = m; m *= x->s[k]; if (way && !x->s[k]) return x_no(N->c, VU_E_DATA, "step %u of the network: the borders do not fit", N->at); }
    if (xnn_make(N, o, x->kind, x->nd, s)) return -1;
    const double nil = v && v->n ? xnn_num(v, 0) : (double)xnn_part(q, "value", 0); uint64_t k = 0;
    if (o->n) do {
        int64_t from = 0; int in = 1; for (uint32_t i = 0; i < x->nd; i++) { const int64_t w = x->s[i]; int64_t u = at[i] - lo[i]; if (u < 0 || u >= w) { if (!way) in = 0; else if (way == 1) u = u < 0 ? 0 : w - 1; else { const int64_t round = w > 1 ? 2 * (w - 1) : 1; u = ((u % round) + round) % round; if (u >= w) u = round - u; } } from += u * st[i]; }
        if (in) xnn_copy(x, (uint64_t)from, o, k, 1); else if (o->kind == 1) o->f[k] = (float)nil; else o->i[k] = (int64_t)nil;
        k++;
    } while (xnn_step(at, s, x->nd));
    return 0;
}
/* for every place of a side: the two places it lies between, and how far */
static void xnn_ways(int64_t in, int64_t out, double scale, int coord, int round, int linear, int64_t *a, int64_t *b, float *w) {
    for (int64_t k = 0; k < out; k++) {
        double x = coord == 1 ? (out > 1 ? (double)k * (double)(in - 1) / (double)(out - 1) : 0) : coord == 2 ? (double)k / scale : coord == 3 && out == 1 ? 0 : ((double)k + 0.5) / scale - 0.5;
        if (!linear) { x = round == 0 ? ceil(x - 0.5) : round == 1 ? floor(x + 0.5) : round == 2 ? floor(x) : ceil(x); a[k] = b[k] = x < 0 ? 0 : x > (double)(in - 1) ? in - 1 : (int64_t)x; w[k] = 0; continue; }
        if (x < 0) x = 0;
        if (x > (double)(in - 1)) x = (double)(in - 1);
        a[k] = (int64_t)x; b[k] = a[k] + 1 < in ? a[k] + 1 : a[k]; w[k] = (float)(x - (double)a[k]);
    }
}
static int xnn_resize(Xnn *N, const XnnNode *q, XnnT *o) {
    const int old = xnn_is(q->op, "Upsample") || N->opset < 11; const XnnT *x = xnn_in(N, q, 0), *sc = xnn_in(N, q, old ? 1 : 2), *si = old ? NULL : xnn_in(N, q, 3); XnnAttr a, sa; double f[XNN_DIMS]; int64_t s[XNN_DIMS] = {0};
    xnn_attr(q, "axes", &a); if (!x || x->kind != 1 || x->nd < 3 || x->nd > 4 || a.have) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network resizes something that is no picture", N->at);
    xnn_attr(q, "scales", &sa); const int by = sc && sc->n == x->nd, to = !by && si && si->n == x->nd; if (!by && !to && sa.nw != x->nd) return x_no(N->c, VU_E_DATA, "step %u of the network does not say how large the picture becomes", N->at);
    for (uint32_t k = 0; k < x->nd; k++) { f[k] = by ? xnn_num(sc, k) : to ? 1 : (double)sa.w[k]; if (to) { s[k] = xnn_int(si, k); f[k] = x->s[k] ? (double)s[k] / (double)x->s[k] : 1; } else { const double z = floor((double)x->s[k] * f[k]); if (!(z >= 0 && z < 1e9)) return x_no(N->c, VU_E_DATA, "step %u of the network does not say how large the picture becomes", N->at); s[k] = (int64_t)z; } if (s[k] < 1 || !(f[k] > 0) || (k < 2 && s[k] != x->s[k])) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network resizes something that is no picture", N->at); }
    xnn_attr(q, "mode", &a); const int linear = a.have && (xnn_is(a.s, "linear") || xnn_is(a.s, "bilinear")); if (a.have && !linear && !xnn_is(a.s, "nearest")) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network resizes in a way that is not worked with here (%.*s)", N->at, (int)a.s.n, (const char *)a.s.p);
    xnn_attr(q, "coordinate_transformation_mode", &a); const int coord = old || (a.have && xnn_is(a.s, "asymmetric")) ? 2 : a.have && xnn_is(a.s, "align_corners") ? 1 : a.have && xnn_is(a.s, "pytorch_half_pixel") ? 3 : 0; if (a.have && xnn_is(a.s, "tf_crop_and_resize")) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network resizes in a way that is not worked with here", N->at);
    xnn_attr(q, "nearest_mode", &a); const int round = old || (a.have && xnn_is(a.s, "floor")) ? 2 : a.have && xnn_is(a.s, "round_prefer_ceil") ? 1 : a.have && xnn_is(a.s, "ceil") ? 3 : 0;
    if (xnn_make(N, o, 1, x->nd, s)) return -1;
    const int two = x->nd == 4; const int64_t H = two ? x->s[2] : 1, W = x->s[x->nd - 1], OH = two ? s[2] : 1, OW = s[x->nd - 1]; if (!o->n) return 0;
    int64_t *p = (int64_t *)malloc((size_t)(OH + OW) * 20); if (!p) return x_big(N->c);
    int64_t *ya = p, *yb = ya + OH, *xa = yb + OH, *xb = xa + OW; float *yw = (float *)(void *)(xb + OW), *xw = yw + OH; xnn_ways(H, OH, two ? f[2] : 1, two ? coord : 2, round, linear, ya, yb, yw); xnn_ways(W, OW, f[x->nd - 1], coord, round, linear, xa, xb, xw); float *r = o->f;
    for (int64_t c = 0; c < x->s[0] * x->s[1]; c++) { const float *g = x->f + c * H * W; for (int64_t y = 0; y < OH; y++) { const float *u = g + ya[y] * W, *d = g + yb[y] * W, t = yw[y]; for (int64_t k = 0; k < OW; k++) { const float m = u[xa[k]] + (u[xb[k]] - u[xa[k]]) * xw[k], l = d[xa[k]] + (d[xb[k]] - d[xa[k]]) * xw[k]; *r++ = linear ? m + (l - m) * t : u[xa[k]]; } } }
    free(p); return 0;
}
static int xnn_blocks(Xnn *N, const XnnNode *q, int deep, XnnT *o) { /* DepthToSpace, SpaceToDepth */
    const XnnT *x = xnn_in(N, q, 0); const int64_t b = xnn_whole(q, "blocksize", 0); XnnAttr a; xnn_attr(q, "mode", &a); const int crd = a.have && xnn_is(a.s, "CRD");
    if (!x || x->kind != 1 || x->nd != 4 || b < 1 || b > 1024 || (deep ? x->s[2] % b || x->s[3] % b : x->s[1] % (b * b))) return x_no(N->c, VU_E_DATA, "step %u of the network: the picture does not fit", N->at);
    const int64_t C = x->s[1], H = x->s[2], W = x->s[3], s[4] = {x->s[0], deep ? C * b * b : C / (b * b), deep ? H / b : H * b, deep ? W / b : W * b}; if (xnn_make(N, o, 1, 4, s)) return -1;
    const int64_t D = deep ? C : s[1]; for (int64_t n = 0; n < s[0]; n++) for (int64_t c = 0; c < s[1]; c++) for (int64_t y = 0; y < s[2]; y++) for (int64_t z = 0; z < s[3]; z++) {
        int64_t from; if (deep) from = ((c % D) * H + y * b + c / D / b) * W + z * b + c / D % b; else { const int64_t i = y % b, j = z % b, g = crd ? c * b * b + i * b + j : (i * b + j) * D + c; from = (g * H + y / b) * W + z / b; }
        o->f[((n * s[1] + c) * s[2] + y) * s[3] + z] = x->f[n * C * H * W + from];
    }
    return 0;
}
static double xnn_cover(const double *p, const double *q) {          /* boxes as left, top, right, bottom */
    const double w = fmin(p[2], q[2]) - fmax(p[0], q[0]), h = fmin(p[3], q[3]) - fmax(p[1], q[1]), s = w > 0 && h > 0 ? w * h : 0, all = (p[2] - p[0]) * (p[3] - p[1]) + (q[2] - q[0]) * (q[3] - q[1]) - s; return all > 0 ? s / all : 0;
}
static int xnn_nms(Xnn *N, const XnnNode *q, XnnT *o) {              /* NonMaxSuppression: [picture, class, box] */
    const XnnT *b = xnn_in(N, q, 0), *v = xnn_in(N, q, 1), *t; const int middle = xnn_whole(q, "center_point_box", 0) != 0; if (!b || !v || b->kind != 1 || v->kind != 1 || b->nd != 3 || v->nd != 3 || b->s[2] != 4 || v->s[2] != b->s[1] || v->s[0] != b->s[0]) return x_no(N->c, VU_E_DATA, "step %u of the network: boxes and scores do not fit", N->at);
    const int64_t most = (t = xnn_in(N, q, 2)) && t->n ? xnn_int(t, 0) : 0, n = b->s[1]; const double over = (t = xnn_in(N, q, 3)) && t->n ? xnn_num(t, 0) : 0, least = (t = xnn_in(N, q, 4)) && t->n ? xnn_num(t, 0) : -INFINITY;
    XeaKey *w = (XeaKey *)malloc(((size_t)n + 1) * sizeof *w); double *box = (double *)malloc((size_t)n * 32 + 32); int64_t *got = (int64_t *)malloc((size_t)n * 8 + 8); WJBuf out = {0}; if (!w || !box || !got) { free(w); free(box); free(got); return x_big(N->c); }
    for (int64_t i = 0; i < b->s[0]; i++) {
        for (int64_t k = 0; k < n; k++) { const float *p = b->f + (i * n + k) * 4; double *r = box + 4 * k; if (middle) { r[0] = p[0] - p[2] / 2; r[1] = p[1] - p[3] / 2; r[2] = p[0] + p[2] / 2; r[3] = p[1] + p[3] / 2; } else { r[0] = fminf(p[0], p[2]); r[1] = fminf(p[1], p[3]); r[2] = fmaxf(p[0], p[2]); r[3] = fmaxf(p[1], p[3]); } }
        for (int64_t c = 0; c < v->s[1]; c++) {
            const float *p = v->f + (i * v->s[1] + c) * n; size_t m = 0; int64_t have = 0; for (int64_t k = 0; k < n; k++) if (p[k] > least) w[m++] = (XeaKey){p[k], (uint32_t)k};
            qsort(w, m, sizeof *w, xea_down);
            for (size_t k = 0; k < m && have < most; k++) { int ok = 1; for (int64_t j = 0; j < have && ok; j++) ok = xnn_cover(box + 4 * w[k].i, box + 4 * got[j]) <= over; if (!ok) continue; got[have++] = (int64_t)w[k].i; const int64_t r[3] = {i, c, (int64_t)w[k].i}; wjb_put(&out, r, sizeof r); }
        }
    }
    free(w); free(box); free(got); const int64_t s[2] = {(int64_t)(out.n / 24), 3}; const int rc = xnn_make(N, o, 2, 2, s); if (!rc && out.n) memcpy(o->i, out.p, (size_t)out.n);
    free(out.p); return rc;
}
static int xnn_grid(Xnn *N, const XnnNode *q, XnnT *o) {             /* GridSample: a picture looked at in given places */
    const XnnT *x = xnn_in(N, q, 0), *g = xnn_in(N, q, 1); XnnAttr m, p; xnn_attr(q, "mode", &m); xnn_attr(q, "padding_mode", &p); const int corners = xnn_whole(q, "align_corners", 0) != 0, border = p.have && xnn_is(p.s, "border"), nearest = m.have && xnn_is(m.s, "nearest");
    if (!x || !g || x->kind != 1 || g->kind != 1 || x->nd != 4 || g->nd != 4 || g->s[3] != 2 || g->s[0] != x->s[0] || (m.have && !nearest && !xnn_is(m.s, "bilinear") && !xnn_is(m.s, "linear")) || (p.have && !border && !xnn_is(p.s, "zeros"))) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network (GridSample) is of a kind that is not worked with here", N->at);
    const int64_t C = x->s[1], H = x->s[2], W = x->s[3], s[4] = {x->s[0], C, g->s[1], g->s[2]}, each = s[2] * s[3]; if (xnn_make(N, o, 1, 4, s)) return -1;
    if (!x->n) return x_no(N->c, VU_E_DATA, "step %u of the network gets a picture without places", N->at);
    for (int64_t n = 0; n < s[0]; n++) for (int64_t k = 0; k < each; k++) {
        const float *at = g->f + (n * each + k) * 2; double u = corners ? (at[0] + 1.0) / 2 * (double)(W - 1) : ((at[0] + 1.0) * (double)W - 1) / 2, v = corners ? (at[1] + 1.0) / 2 * (double)(H - 1) : ((at[1] + 1.0) * (double)H - 1) / 2; if (!isfinite(u) || !isfinite(v)) u = v = -10;
        if (border) { u = fmax(0, fmin((double)(W - 1), u)); v = fmax(0, fmin((double)(H - 1), v)); } u = fmax(-10, fmin((double)W + 10, u)); v = fmax(-10, fmin((double)H + 10, v)); if (nearest) { u = nearbyint(u); v = nearbyint(v); }
        const int64_t x0 = (int64_t)floor(u), y0 = (int64_t)floor(v); const double fx = u - (double)x0, fy = v - (double)y0;
        for (int64_t c = 0; c < C; c++) { const float *t = x->f + (n * C + c) * H * W; double r = 0; for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) { const int64_t a = y0 + i, b = x0 + j; if (a < 0 || b < 0 || a >= H || b >= W) continue; r += t[a * W + b] * (i ? fy : 1 - fy) * (j ? fx : 1 - fx); } o->f[(n * C + c) * each + k] = (float)r; }
    }
    return 0;
}
static int xnn_put_nd(Xnn *N, const XnnNode *q, XnnT *o) {           /* ScatterND: some places get other numbers */
    const XnnT *x = xnn_in(N, q, 0), *w = xnn_in(N, q, 1), *u = xnn_in(N, q, 2); XnnAttr a; xnn_attr(q, "reduction", &a); if (!x || !w || !u || w->kind != 2 || !w->nd || u->kind != x->kind || (a.have && !xnn_is(a.s, "none"))) return x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network (ScatterND) is of a kind that is not worked with here", N->at);
    const int64_t m = w->s[w->nd - 1]; if (m < 1 || m > (int64_t)x->nd) return x_no(N->c, VU_E_DATA, "step %u of the network: the places do not fit", N->at);
    const uint64_t in = xnn_prod(x->s, (uint32_t)m, x->nd), many = w->n / (uint64_t)m; if (u->n != many * in) return x_no(N->c, VU_E_DATA, "step %u of the network: the places do not fit", N->at);
    if (xnn_same(N, x, x->nd, x->s, o)) return -1;
    for (uint64_t k = 0; k < many; k++) { uint64_t p = 0; for (int64_t i = 0; i < m; i++) { int64_t v = w->i[k * (uint64_t)m + (uint64_t)i]; if (v < 0) v += x->s[i]; if (v < 0 || v >= x->s[i]) return x_no(N->c, VU_E_DATA, "step %u of the network looks for a place that is not there", N->at); p = p * (uint64_t)x->s[i] + (uint64_t)v; } xnn_copy(u, k * in, o, p * in, in); }
    return 0;
}

/* ---------------------------------------------------------------- one step, and all of them */
static const char *const xnn_others[] = {"Conv", "ConvTranspose", "MaxPool", "AveragePool", "GlobalAveragePool", "GlobalMaxPool", "MatMul", "Gemm", "BatchNormalization", "InstanceNormalization", "LayerNormalization", "Softmax", "LogSoftmax", "Concat", "Split", "ArgMax", "ArgMin", "TopK", "Slice", "Expand", "Tile", "Gather", "GatherElements", "GatherND", "Pad", "Resize", "Upsample", "DepthToSpace", "SpaceToDepth", "NonMaxSuppression", "GridSample", "ScatterND",
    "Constant", "ConstantOfShape", "Identity", "Dropout", "Cast", "Clip", "Where", "Shape", "Size", "Reshape", "Flatten", "Transpose", "Squeeze", "Unsqueeze", "Range", "Sum", "Mean", "NonZero"};
static int xnn_known(XnnName op) {
    for (int k = 0; k < XNN_TWO; k++) if (xnn_is(op, xnn_pairs[k])) return 1;
    for (int k = 0; k < XNN_ONE; k++) if (xnn_is(op, xnn_singles[k])) return 1;
    for (int k = 0; k < XNN_FOLDS; k++) if (xnn_is(op, xnn_folds[k])) return 1;
    for (size_t k = 0; k < sizeof xnn_others / sizeof *xnn_others; k++) if (xnn_is(op, xnn_others[k])) return 1;
    return 0;
}
static int xnn_shapes(Xnn *N, const XnnNode *q, const XnnT *x, XnnT *o) {     /* the same numbers with other dimensions */
    int64_t v[XNN_LIST], s[XNN_LIST] = {0}; uint32_t nd = 0, axis = 0;
    if (xnn_is(q->op, "Reshape")) {
        const int n = xnn_list(N, q, 1, "shape", v), nil = xnn_whole(q, "allowzero", 0) != 0; int left = -1; uint64_t have = 1; if (n < 0 || n > XNN_DIMS) return x_no(N->c, VU_E_DATA, "step %u of the network has no shape", N->at);
        for (int k = 0; k < n; k++) { if (v[k] == -1 && left < 0) { left = k; s[k] = 1; continue; } s[k] = v[k] || nil ? v[k] : k < (int)x->nd ? x->s[k] : -1; if (s[k] < 0) return x_no(N->c, VU_E_DATA, "step %u of the network has no shape", N->at); have *= (uint64_t)s[k]; }
        if (left >= 0) { if (!have || x->n % have) return x_no(N->c, VU_E_DATA, "step %u of the network: the shape does not fit", N->at); s[left] = (int64_t)(x->n / have); }
        return xnn_same(N, x, (uint32_t)n, s, o);
    }
    if (xnn_is(q->op, "Flatten")) { int64_t a = xnn_whole(q, "axis", 1); if (a < 0) a += x->nd; if (a < 0 || a > (int64_t)x->nd) return x_no(N->c, VU_E_DATA, "step %u of the network names a dimension that is not there", N->at); s[0] = (int64_t)xnn_prod(x->s, 0, (uint32_t)a); s[1] = (int64_t)xnn_prod(x->s, (uint32_t)a, x->nd); return xnn_same(N, x, 2, s, o); }
    const int n = xnn_list(N, q, 1, "axes", v), out = xnn_is(q->op, "Squeeze"); uint8_t hit[XNN_LIST] = {0}; const uint32_t all = out ? x->nd : x->nd + (uint32_t)(n > 0 ? n : 0); if (all > XNN_DIMS) return x_no(N->c, VU_E_LIMIT, "the network uses more than %d dimensions", XNN_DIMS);
    for (int k = 0; k < n; k++) { if (xnn_axis(N, v[k], all, &axis)) return -1; hit[axis] = 1; }
    if (out) { for (uint32_t k = 0; k < x->nd; k++) if (!(n < 0 ? x->s[k] == 1 : hit[k])) s[nd++] = x->s[k]; } else for (uint32_t k = 0, i = 0; k < all; k++) { if (hit[k]) s[nd++] = 1; else if (i < x->nd) s[nd++] = x->s[i++]; }
    return xnn_same(N, x, nd, s, o);
}
static int xnn_do(Xnn *N, const XnnNode *q) {
    const XnnName op = q->op; const XnnT *x = xnn_in(N, q, 0), *y = xnn_in(N, q, 1), *z = xnn_in(N, q, 2); XnnT o; XnnAttr a; int rc = -1, k; int64_t s[XNN_LIST] = {0}, v[XNN_LIST]; memset(&o, 0, sizeof o);
    if (!q->nout) return 0;
    if (xnn_is(op, "Split")) return xnn_split(N, q);
    if (xnn_is(op, "TopK")) return xnn_top(N, q);
    if (!x && !xnn_is(op, "Constant")) return x_no(N->c, xnn_known(op) ? VU_E_DATA : VU_E_UNSUPPORTED, "step %u of the network (%.*s) has nothing to work with, or is not known here", N->at, (int)op.n, (const char *)op.p);
    for (k = 0; k < XNN_ONE; k++) if (xnn_is(op, xnn_singles[k])) { rc = xnn_single(N, q, k, x, &o); goto done; }
    for (k = 0; k < XNN_FOLDS; k++) if (xnn_is(op, xnn_folds[k])) { rc = xnn_fold(N, q, k, x, 0, &o); goto done; }
    for (k = 0; k < XNN_TWO; k++) if (xnn_is(op, xnn_pairs[k]) || (k == XNN_ADD && (xnn_is(op, "Sum") || xnn_is(op, "Mean")))) {      /* some take any number of inputs */
        XnnAttr old; xnn_attr(q, "axis", &old); XnnT b; const int64_t way = k == XNN_MOD ? xnn_whole(q, "fmod", 0) : 0; if (q->nin < 2) { rc = xnn_same(N, x, x->nd, x->s, &o); goto done; }
        if (!y) { rc = x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at); goto done; }
        if (k < XNN_POW && N->opset < 7 && old.have && old.i >= 0 && y->nd < x->nd) { b = *y; if (old.i + y->nd > x->nd) { rc = x_no(N->c, VU_E_DATA, "step %u of the network does not fit", N->at); goto done; } while (b.nd < x->nd - (uint32_t)old.i) b.s[b.nd++] = 1; rc = xnn_pair(N, k, x, &b, 0, &o); goto done; }
        rc = xnn_pair(N, k, x, y, (int)way, &o);
        for (uint32_t i = 2; i < q->nin && !rc; i++) { const XnnT *w = xnn_in(N, q, i); XnnT m; memset(&m, 0, sizeof m); rc = w ? xnn_pair(N, k, &o, w, 0, &m) : x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at); xnn_drop(N, &o); o = m; }
        if (!rc && xnn_is(op, "Mean") && o.kind == 1) for (uint64_t i = 0; i < o.n; i++) o.f[i] /= (float)q->nin;
        goto done;
    }
    if (xnn_is(op, "Conv") || xnn_is(op, "ConvTranspose") || xnn_is(op, "MaxPool") || xnn_is(op, "AveragePool")) rc = xnn_window(N, q, &o);
    else if (xnn_is(op, "GlobalAveragePool") || xnn_is(op, "GlobalMaxPool")) rc = xnn_fold(N, q, xnn_is(op, "GlobalMaxPool") ? XNN_RMAX : XNN_MEAN, x, 1, &o);
    else if (xnn_is(op, "MatMul")) rc = y ? xnn_matmul(N, x, y, &o) : x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at);
    else if (xnn_is(op, "Gemm")) rc = xnn_gemm(N, q, &o);
    else if (xnn_is(op, "BatchNormalization") || xnn_is(op, "InstanceNormalization") || xnn_is(op, "LayerNormalization")) rc = xnn_norm(N, q, op.p[0] == 'B' ? 0 : op.p[0] == 'I' ? 1 : 2, &o);
    else if (xnn_is(op, "Softmax") || xnn_is(op, "LogSoftmax")) rc = xnn_softmax(N, q, op.p[0] == 'L', &o);
    else if (xnn_is(op, "Concat")) rc = xnn_concat(N, q, &o);
    else if (xnn_is(op, "ArgMax") || xnn_is(op, "ArgMin")) rc = xnn_best(N, q, op.p[4] == 'i', &o);
    else if (xnn_is(op, "Slice")) rc = xnn_slice(N, q, &o);
    else if (xnn_is(op, "Gather") || xnn_is(op, "GatherElements")) rc = xnn_gather(N, q, op.n > 6, &o);
    else if (xnn_is(op, "GatherND")) rc = xnn_gather_nd(N, q, &o);
    else if (xnn_is(op, "ScatterND")) rc = xnn_put_nd(N, q, &o);
    else if (xnn_is(op, "Pad")) rc = xnn_pad(N, q, &o);
    else if (xnn_is(op, "Resize") || xnn_is(op, "Upsample")) rc = xnn_resize(N, q, &o);
    else if (xnn_is(op, "DepthToSpace") || xnn_is(op, "SpaceToDepth")) rc = xnn_blocks(N, q, op.p[0] == 'S', &o);
    else if (xnn_is(op, "NonMaxSuppression")) rc = xnn_nms(N, q, &o);
    else if (xnn_is(op, "GridSample")) rc = xnn_grid(N, q, &o);
    else if (xnn_is(op, "Reshape") || xnn_is(op, "Flatten") || xnn_is(op, "Squeeze") || xnn_is(op, "Unsqueeze")) rc = xnn_shapes(N, q, x, &o);
    else if (xnn_is(op, "Identity") || xnn_is(op, "Dropout")) rc = xnn_same(N, x, x->nd, x->s, &o);
    else if (xnn_is(op, "Constant")) {
        xnn_attr(q, "value", &a); if (a.have && a.t.p) rc = xnn_tensor(N, a.t.p, a.t.n, &o, NULL);
        else {
            xnn_attr(q, "value_float", &a); int kind = a.have ? 1 : 0; if (!kind) { xnn_attr(q, "value_int", &a); if (a.have) kind = 2; } if (!kind) { xnn_attr(q, "value_floats", &a); if (a.have) kind = 3; } if (!kind) { xnn_attr(q, "value_ints", &a); if (a.have) kind = 4; }
            s[0] = kind == 3 ? a.nw : a.nv; rc = kind ? xnn_make(N, &o, kind & 1 ? 1 : 2, kind > 2, s) : x_no(N->c, VU_E_UNSUPPORTED, "step %u of the network is a constant of an unknown kind", N->at);
            if (!rc) { if (kind == 1) o.f[0] = a.f; if (kind == 2) o.i[0] = a.i; if (kind == 3) memcpy(o.f, a.w, a.nw * 4); if (kind == 4) memcpy(o.i, a.v, a.nv * 8); }
        }
    } else if (xnn_is(op, "ConstantOfShape")) {
        XnnT w; memset(&w, 0, sizeof w); xnn_attr(q, "value", &a); rc = a.t.p ? xnn_tensor(N, a.t.p, a.t.n, &w, NULL) : 0; if (!rc && x->n > XNN_DIMS) rc = x_no(N->c, VU_E_LIMIT, "the network uses more than %d dimensions", XNN_DIMS);
        if (!rc) { for (uint64_t i = 0; i < x->n; i++) s[i] = xnn_int(x, i); rc = xnn_make(N, &o, w.kind == 2 ? 2 : 1, (uint32_t)x->n, s); }
        if (!rc) for (uint64_t i = 0; i < o.n; i++) { if (o.kind == 1) o.f[i] = w.n ? w.f[0] : 0; else o.i[i] = w.n ? w.i[0] : 0; }
        xnn_drop(N, &w);
    } else if (xnn_is(op, "Cast")) {
        const int64_t to = xnn_whole(q, "to", 1); const int part = to == 1 || to == 10 || to == 11 || to == 16; rc = xnn_make(N, &o, part ? 1 : 2, x->nd, x->s);
        if (!rc) for (uint64_t i = 0; i < x->n; i++) { if (part) o.f[i] = (float)xnn_num(x, i); else o.i[i] = to == 9 ? xnn_num(x, i) != 0 : to == 6 ? (int32_t)xnn_int(x, i) : to == 2 ? (uint8_t)xnn_int(x, i) : xnn_int(x, i); }
    } else if (xnn_is(op, "Clip")) {
        XnnAttr lo, hi; xnn_attr(q, "min", &lo); xnn_attr(q, "max", &hi); const double l = y && y->n ? xnn_num(y, 0) : lo.have ? (double)lo.f : -INFINITY, h = z && z->n ? xnn_num(z, 0) : hi.have ? (double)hi.f : INFINITY; rc = xnn_same(N, x, x->nd, x->s, &o);
        if (!rc) { if (o.kind == 1) { const float a1 = (float)l, b1 = (float)h; for (uint64_t i = 0; i < o.n; i++) { const float w = o.f[i] < a1 ? a1 : o.f[i]; o.f[i] = w > b1 ? b1 : w; } } else for (uint64_t i = 0; i < o.n; i++) { if ((double)o.i[i] < l) o.i[i] = (int64_t)l; if ((double)o.i[i] > h) o.i[i] = (int64_t)h; } }
    } else if (xnn_is(op, "Where")) {
        uint32_t nd = 0; int64_t sx[XNN_DIMS], sy[XNN_DIMS], sz[XNN_DIMS], at[XNN_DIMS] = {0}; if (!y || !z || x->kind != 2 || y->kind != z->kind) { rc = x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at); goto done; }
        rc = xnn_wide(N, x, &nd, s) || xnn_wide(N, y, &nd, s) || xnn_wide(N, z, &nd, s) || xnn_make(N, &o, y->kind, nd, s) ? -1 : 0; if (rc || !o.n) goto done;
        xnn_strides(x, nd, sx); xnn_strides(y, nd, sy); xnn_strides(z, nd, sz); uint64_t i = 0; do { int64_t p = 0, r = 0, t = 0; for (uint32_t d = 0; d < nd; d++) { p += at[d] * sx[d]; r += at[d] * sy[d]; t += at[d] * sz[d]; } if (x->i[p]) xnn_copy(y, (uint64_t)r, &o, i, 1); else xnn_copy(z, (uint64_t)t, &o, i, 1); i++; } while (xnn_step(at, s, nd));
    } else if (xnn_is(op, "Shape")) {
        int64_t lo = xnn_whole(q, "start", 0), hi = xnn_whole(q, "end", x->nd); if (lo < 0) lo += x->nd; if (hi < 0) hi += x->nd; if (lo < 0) lo = 0; if (hi > (int64_t)x->nd) hi = x->nd; s[0] = hi > lo ? hi - lo : 0; rc = xnn_make(N, &o, 2, 1, s); if (!rc) for (int64_t i = 0; i < s[0]; i++) o.i[i] = x->s[lo + i];
    } else if (xnn_is(op, "Size")) { rc = xnn_make(N, &o, 2, 0, s); if (!rc) o.i[0] = (int64_t)x->n; }
    else if (xnn_is(op, "Transpose")) {
        uint32_t perm[XNN_DIMS], seen = 0; xnn_attr(q, "perm", &a); for (uint32_t i = 0; i < x->nd; i++) { perm[i] = a.nv == x->nd ? (uint32_t)a.v[i] : x->nd - 1 - i; if (perm[i] < x->nd) seen |= 1u << perm[i]; }
        rc = seen == (1u << x->nd) - 1 ? xnn_turn(N, x, perm, &o) : x_no(N->c, VU_E_DATA, "step %u of the network names a dimension that is not there", N->at);
    } else if (xnn_is(op, "Expand") || xnn_is(op, "Tile")) {
        const int n = xnn_list(N, q, 1, "", v); if (n < 0 || n > XNN_DIMS) { rc = x_no(N->c, VU_E_DATA, "step %u of the network has no shape", N->at); goto done; }
        if (op.p[0] == 'E') { XnnT w; memset(&w, 0, sizeof w); w.nd = (uint32_t)n; memcpy(w.s, v, (size_t)n * 8); uint32_t nd = 0; rc = xnn_wide(N, x, &nd, s) || xnn_wide(N, &w, &nd, s) ? -1 : xnn_expand(N, x, nd, s, &o); }
        else {
            int64_t st[XNN_DIMS], at[XNN_DIMS] = {0}, m = 1; int ok = n == (int)x->nd; for (uint32_t i = x->nd; ok && i-- > 0;) { ok = v[i] >= 0 && v[i] < 1 << 30; st[i] = m; m *= x->s[i]; s[i] = x->s[i] * v[i]; }
            rc = ok ? xnn_make(N, &o, x->kind, x->nd, s) : x_no(N->c, VU_E_DATA, "step %u of the network has no shape", N->at); uint64_t i = 0; if (!rc && o.n) do { int64_t p = 0; for (uint32_t d = 0; d < x->nd; d++) p += at[d] % x->s[d] * st[d]; xnn_copy(x, (uint64_t)p, &o, i++, 1); } while (xnn_step(at, s, x->nd));
        }
    } else if (xnn_is(op, "Range")) {
        if (!y || !z || !x->n || !y->n || !z->n || y->kind != x->kind || z->kind != x->kind) { rc = x_no(N->c, VU_E_DATA, "step %u of the network has nothing to work with", N->at); goto done; }
        const double f0 = xnn_num(x, 0), by = xnn_num(z, 0), many = ceil((xnn_num(y, 0) - f0) / by); if (!(many < 1e9)) { rc = x_no(N->c, VU_E_LIMIT, "step %u of the network counts too far", N->at); goto done; }
        s[0] = many > 0 ? (int64_t)many : 0; rc = xnn_make(N, &o, x->kind, 1, s); if (!rc) for (int64_t i = 0; i < s[0]; i++) { if (o.kind == 1) o.f[i] = (float)(f0 + (double)i * by); else o.i[i] = (int64_t)f0 + i * (int64_t)by; }
    } else if (xnn_is(op, "NonZero")) {
        uint64_t many = 0, j = 0, i = 0; for (; i < x->n; i++) many += xnn_num(x, i) != 0;
        s[0] = x->nd; s[1] = (int64_t)many; rc = xnn_make(N, &o, 2, 2, s); int64_t at[XNN_DIMS] = {0}; i = 0; if (!rc && x->n) do { if (xnn_num(x, i++) != 0) { for (uint32_t d = 0; d < x->nd; d++) o.i[d * many + j] = at[d]; j++; } } while (xnn_step(at, x->s, x->nd));
    } else rc = x_no(N->c, VU_E_UNSUPPORTED, "the network uses %.*s, which is not known here", (int)op.n, (const char *)op.p);
done:
    if (rc) { xnn_drop(N, &o); return -1; }
    XnnT *to = &N->t[N->link[q->out]]; xnn_drop(N, to); *to = o; return 0;
}
static int xnn_run(Xnn *N) {                                         /* the inputs are there; afterwards the outputs are */
    for (uint32_t k = 0; k < N->nnode; k++) if (!xnn_known(N->node[k].op)) return x_no(N->c, VU_E_UNSUPPORTED, "the network uses %.*s, which is not known here", (int)N->node[k].op.n, (const char *)N->node[k].op.p);
    for (uint32_t k = 0; k < N->nnode; k++) {
        const XnnNode *q = &N->node[k]; N->at = k + 1; if (N->c->stop && N->c->stop(N->c)) return -1;
        if (xnn_do(N, q)) return -1;
        xnn_drop(N, &N->t[0]);                                       /* what nobody asked for */
        for (uint32_t i = 0; i < q->nin + q->nout; i++) { const uint32_t v = N->link[(i < q->nin ? q->in + i : q->out + i - q->nin)]; if (N->last[v] <= k && !N->keep[v]) xnn_drop(N, &N->t[v]); }
    }
    for (uint32_t k = 0; k < N->ngive; k++) if (!N->t[N->give[k].value].kind) return x_no(N->c, VU_E_DATA, "the network does not make what it promises");
    return 0;
}

/* ---------------------------------------------------------------- pictures in, boxes out */
typedef struct { double score, over, scale, mean[3], sd[3]; int64_t size, most; int bgr, stretch, boxes; WJDoc d; int64_t names; } XnnWish;      /* boxes: 0 to be found out, 1 middle and size, 2 corners, 3 corners with y first */
static int xnn_wish(XCtx *c, const XVal *a, XnnWish *w) {
    memset(w, 0, sizeof *w); wj_init(&w->d); w->score = 0.25; w->over = 0.45; w->names = -1; w->most = 300; for (int k = 0; k < 3; k++) w->sd[k] = 1;
    if (!a || a->t == XV_NULL) return 0;
    if (!xv_long(a)) return xl_float(c, a, &w->score);
    int64_t x; if (xj_open(c, a, &w->d, &x)) { wj_init(&w->d); return -1; }
    const WJDoc *d = &w->d; if (d->node[x].t != WJ_OBJ) return x_no(c, VU_E_DATA, "wishes are an object: {\"score\": 0.5, \"overlap\": 0.45}");
    uint64_t *keys = NULL, *vals = NULL; const uint32_t many = wj_items(d, (uint64_t)x, &keys, &vals); int rc = 0;
    for (uint32_t k = 0; k < many && !rc; k++) {
        const WJNode *n = &d->node[keys[k]], *v = &d->node[vals[k]]; const XnnName name = {d->text + n->v.s.a, (uint32_t)n->v.s.b}, text = {d->text + (v->t == WJ_STR ? v->v.s.a : 0), v->t == WJ_STR ? (uint32_t)v->v.s.b : 0}; const double f = v->t == WJ_INT ? (double)v->v.i : v->t == WJ_FLOAT ? v->v.f : NAN; int ok = 1;
        if (xnn_is(name, "score")) { w->score = f; ok = f >= 0 && f <= 1; } else if (xnn_is(name, "overlap")) { w->over = f; ok = f >= 0 && f <= 1; } else if (xnn_is(name, "scale")) { w->scale = f; ok = f > 0 && isfinite(f); }
        else if (xnn_is(name, "size")) { ok = f >= 16 && f <= 8192 && f == floor(f); w->size = ok ? (int64_t)f : 0; } else if (xnn_is(name, "most")) { ok = f >= 1 && f <= 100000 && f == floor(f); w->most = ok ? (int64_t)f : 0; }
        else if (xnn_is(name, "order")) { w->bgr = xnn_is(text, "bgr"); ok = w->bgr || xnn_is(text, "rgb"); } else if (xnn_is(name, "fit")) { w->stretch = xnn_is(text, "stretch"); ok = w->stretch || xnn_is(text, "border"); }
        else if (xnn_is(name, "boxes")) { w->boxes = xnn_is(text, "middle") ? 1 : xnn_is(text, "corners") ? 2 : xnn_is(text, "corners_yx") ? 3 : 0; ok = w->boxes > 0; } else if (xnn_is(name, "names")) { ok = v->t == WJ_ARR; w->names = (int64_t)vals[k]; }
        else if (xnn_is(name, "mean") || xnn_is(name, "std")) { ok = v->t == WJ_ARR && v->n == 3; uint64_t at = vals[k] + 1; for (int i = 0; i < 3 && ok; i++, at = wj_next(d, at)) { const WJNode *e = &d->node[at]; const double g = e->t == WJ_INT ? (double)e->v.i : e->t == WJ_FLOAT ? e->v.f : NAN; ok = isfinite(g); if (name.p[0] == 'm') w->mean[i] = g; else { w->sd[i] = g; ok = ok && g > 0; } } }
        else { rc = x_no(c, VU_E_DATA, "a wish is score, overlap, size, scale, mean, std, order, fit, boxes, names or most"); break; }
        if (!ok) rc = x_no(c, VU_E_DATA, "the wish %.*s makes no sense", (int)name.n, (const char *)name.p);
    }
    free(keys); free(vals); return rc;
}
/* the picture as the network wants to see it. f: how much larger or smaller it became; off: how far it lies inside */
static int xnn_picture(Xnn *N, const XGim *g, const XnnWish *w, double f[2], double off[2], int64_t side[2]) {
    const XnnPort *p = &N->ask[0]; const int last = p->nd == 4 && (p->s[3] == 3 || p->s[3] == 1) && p->s[1] != 3 && p->s[1] != 1; if (p->nd != 4 || p->s[0] > 1) return x_no(N->c, VU_E_UNSUPPORTED, "the network does not take a picture: its input should have the shape 1, 3, height, width");
    const int64_t ch = p->s[last ? 3 : 1] == 1 ? 1 : 3; int64_t H = p->s[last ? 1 : 2], W = p->s[last ? 2 : 3]; if (H < 1) H = w->size ? w->size : 640; if (W < 1) W = w->size ? w->size : 640; if (H > 8192 || W > 8192) return x_no(N->c, VU_E_LIMIT, "the network wants a picture of more than 8192 places");
    const int64_t s[4] = {1, last ? H : ch, last ? W : H, last ? ch : W}; const int whole = p->type == 2 || p->type == 3 || p->type == 6 || p->type == 7; XnnT *t = &N->t[p->value]; if (!whole && p->type != 1 && p->type != 10 && p->type != 11 && p->type != 16) return x_no(N->c, VU_E_UNSUPPORTED, "the network takes numbers of a type that is not known here (%d)", p->type);
    if (xnn_make(N, t, whole ? 2 : 1, 4, s)) return -1;
    f[0] = (double)W / g->w; f[1] = (double)H / g->h; off[0] = off[1] = 0; if (!w->stretch) { f[0] = f[1] = fmin(f[0], f[1]); off[0] = floor(((double)W - nearbyint(g->w * f[0])) / 2); off[1] = floor(((double)H - nearbyint(g->h * f[1])) / 2); }
    side[0] = W; side[1] = H; const double to = (w->scale > 0 ? w->scale : whole ? 1 : 1.0 / 255) * 255 / g->top, wide = fmax(1, 1 / f[0]), high = fmax(1, 1 / f[1]); const int64_t cols = w->stretch ? W : (int64_t)nearbyint(g->w * f[0]), rows = w->stretch ? H : (int64_t)nearbyint(g->h * f[1]); const uint32_t colours = xi_colours(g);
    for (int64_t y = 0; y < H; y++) for (int64_t x = 0; x < W; x++) {
        double v[3] = {114 * g->top / 255, 114 * g->top / 255, 114 * g->top / 255}; const int64_t cy = y - (int64_t)off[1], cx = x - (int64_t)off[0];
        if (cy >= 0 && cx >= 0 && cy < rows && cx < cols) {          /* the places around, each by its distance: soft when it gets smaller, too */
            const double my = ((double)cy + 0.5) / f[1] - 0.5, mx = ((double)cx + 0.5) / f[0] - 0.5; double sum[3] = {0}, all = 0; const int64_t y0 = (int64_t)ceil(my - high), y1 = (int64_t)floor(my + high), x0 = (int64_t)ceil(mx - wide), x1 = (int64_t)floor(mx + wide);
            for (int64_t i = y0; i <= y1; i++) { const double a = 1 - fabs((double)i - my) / high; if (a <= 0) continue; const int64_t iy = i < 0 ? 0 : i >= g->h ? (int64_t)g->h - 1 : i; for (int64_t j = x0; j <= x1; j++) { const double b = a * (1 - fabs((double)j - mx) / wide); if (b <= 0) continue; const double *q = xi_at(g, 0, iy, j < 0 ? 0 : j >= g->w ? (int64_t)g->w - 1 : j); for (int k = 0; k < 3; k++) sum[k] += b * q[colours == 3 ? k : 0]; all += b; } }
            for (int k = 0; k < 3 && all > 0; k++) v[k] = sum[k] / all;
        }
        if (ch == 1) v[0] = 0.299 * v[0] + 0.587 * v[1] + 0.114 * v[2];
        for (int64_t k = 0; k < ch; k++) { const double u = (v[ch == 3 && w->bgr ? 2 - k : k] * to - w->mean[k]) / w->sd[k]; const uint64_t at = (uint64_t)(last ? (y * W + x) * ch + k : (k * H + y) * W + x); if (whole) t->i[at] = (int64_t)nearbyint(u); else t->f[at] = (float)u; }
    }
    return 0;
}
typedef struct { double b[4], score; int64_t kind; } XnnBox;         /* left, top, right, bottom, in places of the picture that the network saw */
static int xnn_better(const void *a, const void *b) { const XnnBox *x = (const XnnBox *)a, *y = (const XnnBox *)b; return x->score > y->score ? -1 : x->score < y->score; }
static void xnn_say_name(const Xnn *N, const XnnWish *w, int64_t kind, WJBuf *b) {
    if (w->names >= 0) { const WJNode *l = &w->d.node[w->names]; if (kind < 0 || kind >= (int64_t)l->n) return; uint64_t at = (uint64_t)w->names + 1; for (int64_t k = 0; k < kind; k++) at = wj_next(&w->d, at); if (w->d.node[at].t == WJ_STR) { xta_key(b, "name"); xta_quote(b, w->d.text + w->d.node[at].v.s.a, w->d.node[at].v.s.b); } return; }
    const uint8_t *p = N->names; const uint64_t n = N->nnames;       /* {0: 'person', 1: 'bicycle', ..}, as Python writes it */
    for (uint64_t k = 0; k < n;) {
        while (k < n && (p[k] < '0' || p[k] > '9')) k++;
        int64_t v = 0; const uint64_t was = k; while (k < n && p[k] >= '0' && p[k] <= '9' && v < 1 << 30) v = v * 10 + p[k++] - '0';
        while (k < n && (p[k] == ' ' || p[k] == ':' || (p[k] == '"' && k + 1 < n && p[k + 1] == ':'))) k++;
        if (k == was || k >= n || (p[k] != '\'' && p[k] != '"')) continue;
        const uint8_t end = p[k++]; const uint64_t from = k; while (k < n && p[k] != end) k++;
        if (v == kind) { xta_key(b, "name"); xta_quote(b, p + from, k - from); return; }
        k++;
    }
}
static int xnn_has(XnnName a, const char *b) { const uint32_t n = (uint32_t)strlen(b); for (uint32_t k = 0; k + n <= a.n; k++) if (!memcmp(a.p + k, b, n)) return 1; return 0; }
static double xnn_squash(double v, int do_) { return do_ ? 1 / (1 + exp(-v)) : v; }
/* what came out as a list of boxes. *raw: 1 when boxes that cover each other are still in it */
static int xnn_boxes(Xnn *N, const XnnWish *w, const int64_t *side, WJBuf *out, int *raw) {
    const XnnT *box = NULL, *score = NULL, *label = NULL, *one = NULL; int yx = 0;
    for (uint32_t k = 0; k < N->ngive; k++) {
        const XnnT *t = &N->t[N->give[k].value]; const XnnName name = N->name[N->give[k].value]; const int64_t last = t->nd ? t->s[t->nd - 1] : 0;
        if (N->ngive == 1) one = t;
        if (last == 4 && t->kind == 1 && t->nd >= 2 && !box) { box = t; yx = xnn_has(name, "detection_boxes"); } else if (!label && (xnn_has(name, "label") || xnn_has(name, "class") || (t->kind == 2 && t->nd < 3))) label = t; else if (t->kind == 1 && !score && t->n > 1) score = t; else if (t->kind == 1 && !score && N->ngive > 1 && box && t->n == box->n / 4) score = t;
    }
    *raw = 1;
    if (N->ngive > 1 && box) {                                       /* boxes, scores and perhaps classes, each for themselves */
        const uint64_t n = box->n / 4; if (!score && label && label->kind == 1 && n && label->n >= n) { score = label; label = NULL; }
        if (!n) return 0;
        if (!score || score->n % n || (label && label->n != n)) return x_no(N->c, VU_E_UNSUPPORTED, "what this network gives cannot be read as boxes; MODEL.RUN gives its numbers");
        const uint64_t C = score->n / n; const int across = score->nd > 1 && score->s[score->nd - 1] == (int64_t)n && C != n && C > 1; double top = 0; int sq = 0; for (uint64_t k = 0; k < box->n; k++) top = fmax(top, fabsf(box->f[k])); for (uint64_t k = 0; k < score->n; k++) sq |= score->f[k] < 0 || score->f[k] > 1.001f;
        const int rel = top <= 1.5, way = w->boxes ? w->boxes : yx ? 3 : 2; const double mx = rel ? (double)side[0] : 1, my = rel ? (double)side[1] : 1; *raw = !label;
        for (uint64_t k = 0; k < n; k++) {
            XnnBox b; const float *p = box->f + 4 * k; double best = -INFINITY; uint64_t at = 0; for (uint64_t i = 0; i < C; i++) { const double v = score->f[across ? i * n + k : k * C + i]; if (v > best) { best = v; at = i; } }
            b.score = xnn_squash(best, sq); b.kind = label ? xnn_int(label, k) : (int64_t)at; if (!(b.score >= w->score)) continue;
            const double q[4] = {way == 3 ? p[1] : p[0], way == 3 ? p[0] : p[1], way == 3 ? p[3] : p[2], way == 3 ? p[2] : p[3]}; b.b[0] = (way == 1 ? q[0] - q[2] / 2 : q[0]) * mx; b.b[1] = (way == 1 ? q[1] - q[3] / 2 : q[1]) * my; b.b[2] = (way == 1 ? q[0] + q[2] / 2 : q[2]) * mx; b.b[3] = (way == 1 ? q[1] + q[3] / 2 : q[3]) * my; wjb_put(out, &b, sizeof b);
        }
        return 0;
    }
    if (!one) for (uint32_t k = 0; k < N->ngive && !one; k++) { const XnnT *t = &N->t[N->give[k].value]; if (t->kind == 1 && t->nd == 3 && t->s[0] == 1) one = t; }       /* the first one; others are masks and the like */
    if (!one || one->kind != 1 || one->nd < 2 || one->nd > 3 || (one->nd == 3 && one->s[0] != 1)) return x_no(N->c, VU_E_UNSUPPORTED, "what this network gives cannot be read as boxes; MODEL.RUN gives its numbers");
    const int64_t a = one->s[one->nd - 2], b2 = one->s[one->nd - 1]; const int turned = one->nd == 3 && a >= 5 && a < b2; const int64_t n = turned ? b2 : a, m = turned ? a : b2; if (one->n && m < 5) return x_no(N->c, VU_E_UNSUPPORTED, "what this network gives cannot be read as boxes; MODEL.RUN gives its numbers");
    const int seven = !turned && one->nd == 2 && m == 7, ready = seven || (!turned && m == 6 && n <= 1000); *raw = !ready; double top = 0; int sq = 0;      /* ready: corners, score, class; seven: picture, corners, class, score */
    for (int64_t k = 0; k < n; k++) for (int64_t i = 0; i < m; i++) { const double v = one->f[turned ? i * n + k : k * m + i]; if (i < 4) top = fmax(top, fabs(v)); else if (!ready) sq |= v < 0 || v > 1.001; }
    const int rel = top <= 1.5 && !seven, way = w->boxes ? w->boxes : ready ? 2 : 1; const double mx = rel ? (double)side[0] : 1, my = rel ? (double)side[1] : 1; const int64_t from = turned ? 4 : m == 5 ? 4 : 5;
    for (int64_t k = 0; k < n; k++) {
        XnnBox b; double v[7]; for (int64_t i = 0; i < 7 && i < m; i++) v[i] = one->f[turned ? i * n + k : k * m + i];
        const double *p = v; if (seven) { p = v + 1; b.score = v[6]; b.kind = (int64_t)v[5]; } else if (ready) { b.score = v[4]; b.kind = (int64_t)v[5]; }
        else { const double sure = from == 5 ? xnn_squash(v[4], sq) : 1; if (sure < w->score) continue; double best = -INFINITY; b.kind = 0; for (int64_t i = from; i < m; i++) { const double u = one->f[turned ? i * n + k : k * m + i]; if (u > best) { best = u; b.kind = i - from; } } b.score = sure * xnn_squash(best, sq); }
        if (!(b.score >= w->score)) continue;
        const double q[4] = {way == 3 ? p[1] : p[0], way == 3 ? p[0] : p[1], way == 3 ? p[3] : p[2], way == 3 ? p[2] : p[3]}; b.b[0] = (way == 1 ? q[0] - q[2] / 2 : q[0]) * mx; b.b[1] = (way == 1 ? q[1] - q[3] / 2 : q[1]) * my; b.b[2] = (way == 1 ? q[0] + q[2] / 2 : q[2]) * mx; b.b[3] = (way == 1 ? q[1] + q[3] / 2 : q[3]) * my; wjb_put(out, &b, sizeof b);
    }
    return 0;
}
static int xnn_detect(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {        /* picture, network, wishes */
    XGim g = {0}; Xnn N; XnnWish w; WJBuf found = {0}, b = {0}; double f[2] = {1, 1}, off[2] = {0}; int64_t side[2] = {0}; int raw = 1; (void)how; XEA_NULL(o)
    if (a[1].t != XV_BYTES) return x_no(c, VU_E_DATA, "a network as an ONNX file was expected");
    if (xg_picture(c, a, &g)) return -1;
    const char *other = xad_model(a[1].v.p, a[1].n);                 /* a network that is no ONNX file: for an add-on, if there is one */
    char no[200] = "";
    if (other && !vcol_addons_ready(no, sizeof no) && vcol_addon_here(VCOL_ADDON_DETECT, other)) {
        if (n > 2 && a[2].t != XV_NULL) return x_no(c, VU_E_UNSUPPORTED, "wishes are for ONNX files: an add-on finds things in this network, and it takes none");
        const int rc = xad_detect(c, &g, a[1].v.p, a[1].n, other, o); if (rc != -3) return rc ? -1 : 0;
    }
    memset(&N, 0, sizeof N); int rc = xnn_wish(c, n > 2 ? &a[2] : NULL, &w); if (!rc) rc = xnn_load(c, a[1].v.p, a[1].n, &N);
    if (!rc && !N.nask) rc = x_no(c, VU_E_DATA, "the network takes no input");
    if (!rc) rc = xnn_picture(&N, &g, &w, f, off, side);
    for (uint32_t k = 1; k < N.nask && !rc; k++) {                   /* some also want to know how large the picture is */
        const XnnPort *p = &N.ask[k]; const int64_t s[2] = {1, 2}; if (p->nd != 2 || p->s[1] != 2 || !xnn_has(N.name[p->value], "size")) { rc = x_no(c, VU_E_UNSUPPORTED, "the network wants more than a picture: %.*s", (int)N.name[p->value].n, (const char *)N.name[p->value].p); break; }
        XnnT *t = &N.t[p->value]; rc = xnn_make(&N, t, p->type == 1 ? 1 : 2, 2, s); if (!rc) for (int i = 0; i < 2; i++) { if (t->kind == 1) t->f[i] = (float)side[i]; else t->i[i] = side[i]; }
    }
    if (!rc) rc = xnn_run(&N);
    if (!rc) rc = xnn_boxes(&N, &w, side, &found, &raw);
    if (!rc) {
        XnnBox *p = (XnnBox *)(void *)found.p; const size_t all = (size_t)(found.n / sizeof *p); size_t left = 0; if (all) qsort(p, all, sizeof *p, xnn_better);
        for (size_t k = 0; k < all && left < (size_t)w.most; k++) { int ok = 1; for (size_t j = 0; raw && ok && j < left; j++) ok = p[j].kind != p[k].kind || xnn_cover(p[j].b, p[k].b) <= w.over; if (ok) p[left++] = p[k]; }
        vu_s(&b, "[");
        for (size_t k = 0; k < left; k++) {
            const double x0 = fmax(0, fmin(g.w, (p[k].b[0] - off[0]) / f[0])), y0 = fmax(0, fmin(g.h, (p[k].b[1] - off[1]) / f[1])), x1 = fmax(0, fmin(g.w, (p[k].b[2] - off[0]) / f[0])), y1 = fmax(0, fmin(g.h, (p[k].b[3] - off[1]) / f[1]));
            vu_s(&b, k ? ",{" : "{"); xnn_say_name(&N, &w, p[k].kind, &b); xta_num(&b, "class", (double)p[k].kind); xta_num(&b, "score", nearbyint(p[k].score * 1e6) / 1e6); xta_num(&b, "x", nearbyint(x0 * 100) / 100); xta_num(&b, "y", nearbyint(y0 * 100) / 100); xta_num(&b, "width", nearbyint((x1 - x0) * 100) / 100); xta_num(&b, "height", nearbyint((y1 - y0) * 100) / 100); vu_s(&b, "}");
        }
        vu_s(&b, "]"); rc = xv_buf(c, XV_JSON, &b, o);
    }
    free(found.p); xnn_close(&N); wj_free(&w.d); return rc;
}
static int xnn_give(Xnn *N, const XnnT *t, XTen *o) { uint32_t s[XNN_DIMS]; for (uint32_t k = 0; k < t->nd; k++) { if (t->s[k] > UINT32_MAX) return x_big(N->c); s[k] = (uint32_t)t->s[k]; } if (xq_new(N->c, t->nd, s, 0, o)) return -1; for (uint64_t k = 0; k < t->n; k++) o->v[k] = xnn_num(t, k); return 0; }
static int xnn_model_run(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* network, its inputs in order -> its output; several: {"name": numbers, ..} */
    Xnn N; (void)how; XEA_NULL(o)
    if (a->t != XV_BYTES) return x_no(c, VU_E_DATA, "a network as an ONNX file was expected");
    int rc = xnn_load(c, a->v.p, a->n, &N); if (!rc && N.nask != n - 1) rc = x_no(c, VU_E_DATA, "the network takes %u inputs", N.nask);
    for (uint32_t k = 0; k < N.nask && !rc; k++) {
        XTen t; const XnnPort *p = &N.ask[k]; int64_t s[XNN_DIMS]; if (xq_real(c, &a[k + 1], &t)) { rc = -1; break; }
        uint32_t nd = t.nd; for (uint32_t i = 0; i < nd; i++) s[i] = t.shape[i];
        if (p->nd == nd + 1 && p->s[0] <= 1 && nd < XNN_DIMS) { memmove(s + 1, s, nd * sizeof *s); s[0] = 1; nd++; }       /* one example is a row of one */
        if (p->nd && p->nd != nd) { rc = x_no(c, VU_E_DATA, "input %u of the network has %u dimensions, not %u", k + 1, p->nd, t.nd); break; }
        XnnT *to = &N.t[p->value]; const int part = p->type == 1 || p->type == 10 || p->type == 11 || p->type == 16; rc = xnn_make(&N, to, part ? 1 : 2, nd, s); if (rc) break;
        for (uint64_t i = 0; i < to->n && !rc; i++) { if (isnan(t.v[i])) rc = x_no(c, VU_E_DATA, "input %u of the network has gaps", k + 1); else if (part) to->f[i] = (float)t.v[i]; else if (fabs(t.v[i]) < 9e18) to->i[i] = (int64_t)t.v[i]; else rc = x_no(c, VU_E_DATA, "input %u of the network has whole numbers", k + 1); }
    }
    if (!rc) rc = xnn_run(&N);
    if (!rc && N.ngive == 1) { XTen t; rc = xnn_give(&N, &N.t[N.give[0].value], &t); if (!rc) rc = xq_out(c, &t, o); }
    else if (!rc) {
        XTen *t = (XTen *)xm_get(c->mem, (N.ngive + 1ull) * sizeof *t); const char **name = (const char **)xm_get(c->mem, (N.ngive + 1ull) * sizeof *name); if (!t || !name) rc = x_big(c);
        for (uint32_t k = 0; k < N.ngive && !rc; k++) {              /* names become simple ones: only letters, digits and a few signs */
            const XnnName q = N.name[N.give[k].value]; char *m = (char *)xm_get(c->mem, q.n + 1ull); if (!m) { rc = x_big(c); break; }
            for (uint32_t i = 0; i < q.n; i++) m[i] = (char)(q.p[i] < 32 || q.p[i] > 126 || q.p[i] == '"' || q.p[i] == '\\' ? '_' : q.p[i]);
            m[q.n] = 0; name[k] = m; rc = xnn_give(&N, &N.t[N.give[k].value], &t[k]);
        }
        if (!rc) rc = xq_parts(c, name, t, N.ngive, o);
    }
    xnn_close(&N); return rc;
}
static int xnn_model_info(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    Xnn N; WJBuf b = {0}; (void)how; (void)n; XEA_NULL(o)
    if (a->t != XV_BYTES) return x_no(c, VU_E_DATA, "a network as an ONNX file was expected");
    if (xnn_load(c, a->v.p, a->n, &N)) { xnn_close(&N); return -1; }
    static const char *const types[17] = {"unknown", "float32", "uint8", "int8", "uint16", "int16", "int32", "int64", "text", "bool", "float16", "float64", "uint32", "uint64", "complex64", "complex128", "bfloat16"}; uint64_t weights = 0; for (uint32_t k = 0; k < N.nname; k++) weights += N.t[k].kind ? N.t[k].n : 0;
    vu_s(&b, "{");
    for (int way = 0; way < 2; way++) {
        const XnnPort *p = way ? N.give : N.ask; const uint32_t many = way ? N.ngive : N.nask; xta_key(&b, way ? "outputs" : "inputs"); vu_s(&b, "[");
        for (uint32_t k = 0; k < many; k++) { vu_s(&b, k ? ",{" : "{"); xta_key(&b, "name"); xta_quote(&b, N.name[p[k].value].p, N.name[p[k].value].n); xta_str(&b, "type", types[p[k].type > 0 && p[k].type < 17 ? p[k].type : 0]); xta_key(&b, "shape"); vu_s(&b, "["); for (uint32_t i = 0; i < p[k].nd; i++) { if (i) vu_s(&b, ","); if (p[k].s[i] < 0) vu_s(&b, "null"); else xta_float(&b, (double)p[k].s[i]); } vu_s(&b, "]}"); }
        vu_s(&b, "]");
    }
    xta_num(&b, "steps", N.nnode); xta_num(&b, "weights", (double)weights); xta_num(&b, "opset", N.opset); xta_key(&b, "not_known"); vu_s(&b, "["); uint32_t said = 0;       /* steps that would stop it here */
    for (uint32_t k = 0; k < N.nnode; k++) { const XnnName q = N.node[k].op; int again = xnn_known(q); for (uint32_t i = 0; i < k && !again; i++) again = N.node[i].op.n == q.n && !memcmp(N.node[i].op.p, q.p, q.n); if (again) continue; if (said++) vu_s(&b, ","); xta_quote(&b, q.p, q.n); }
    vu_s(&b, "]}"); xnn_close(&N); return xv_buf(c, XV_JSON, &b, o);
}

#define X_DETECT_FNS {"image_detect", 2, 3, 1, 0, xnn_detect}, {"model_run", 1, -1, 1, 0, xnn_model_run}, {"model_info", 1, 1, 1, 0, xnn_model_info},
#endif
