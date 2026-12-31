/* page.c: draws a page as SVG and collects its letters. Part of vcol.c, through ../pdf.c. Colours, shapes, clipping, patterns, masks and pictures as ISO 32000 describes them; what is asked for too often or lies too deep is left out */

enum { PDX_JPX = 1, PDX_JBIG = 2, PDX_FAX = 4, PDX_SHADE = 8, PDX_PACK = 16 };      /* what could not be shown */
static void pdx_mul(const double a[6], const double b[6], double o[6]) { const double r[6] = {a[0] * b[0] + a[1] * b[2], a[0] * b[1] + a[1] * b[3], a[2] * b[0] + a[3] * b[2], a[2] * b[1] + a[3] * b[3], a[4] * b[0] + a[5] * b[2] + b[4], a[4] * b[1] + a[5] * b[3] + b[5]}; memcpy(o, r, sizeof r); }      /* first a, then b */
static int pdx_inverse(const double a[6], double o[6]) { const double d = a[0] * a[3] - a[1] * a[2]; if (!isfinite(d) || fabs(d) < 1e-14) return -1; const double r[6] = {a[3] / d, -a[1] / d, -a[2] / d, a[0] / d, (a[2] * a[5] - a[3] * a[4]) / d, (a[1] * a[4] - a[0] * a[5]) / d}; memcpy(o, r, sizeof r); return 0; }
static void pdx_at(const double m[6], double x, double y, double *ox, double *oy) { *ox = x * m[0] + y * m[2] + m[4]; *oy = x * m[1] + y * m[3] + m[5]; }
static void pdx_matrix(WJBuf *o, const char *key, const double m[6]) { vu_s(o, " "); vu_s(o, key); vu_s(o, "=\"matrix("); for (int k = 0; k < 6; k++) pdq_num(o, m[k], 6); vu_s(o, ")\""); }
static double pdx_in(double x, double a, double b) { return x < a ? a : x > b ? b : isfinite(x) ? x : a; }

/* ================================================================ functions and colours */

static double *pdc_list(VcolPdf *v, PdArena *m, const PdV *a, uint32_t n) { double *o = (double *)pdm(m, (n + 1) * sizeof *o); if (a->kind != PD_ARR || a->n < n) return NULL; for (uint32_t k = 0; k < n; k++) o[k] = pd_num(pd_at(v, a, k), 0); return o; }
static const PdFn *pdc_fn(VcolPdf *v, PdArena *m, const PdV *x, int deep) {      /* NULL: none that is understood */
    PdFn *f = (PdFn *)pdm(m, sizeof *f); const PdV *dom = pd_get(v, x, "Domain"), *ran = pd_get(v, x, "Range"); if (!pd_dict(x) || deep > 8) return NULL;
    f->kind = (int)pd_int(pd_get(v, x, "FunctionType"), -1); f->m = pd_nums(v, dom, f->dom, 8) / 2; if (!f->m) return NULL;
    f->n = ran->kind == PD_ARR ? ran->n / 2 : 0; if (f->n > 32) return NULL;
    if (f->n) f->range = pdc_list(v, m, ran, 2 * f->n);
    if (f->kind == 2) {
        const PdV *a = pd_get(v, x, "C0"), *b = pd_get(v, x, "C1"); f->n = a->kind == PD_ARR ? a->n : b->kind == PD_ARR ? b->n : 1; if (f->n > 32) return NULL;
        f->c0 = pdc_list(v, m, a, f->n); f->c1 = pdc_list(v, m, b, f->n); if (!f->c0) f->c0 = (double *)pdm(m, f->n * sizeof(double)); if (!f->c1) { f->c1 = (double *)pdm(m, f->n * sizeof(double)); for (uint32_t k = 0; k < f->n; k++) f->c1[k] = 1; }
        f->e = pd_num(pd_get(v, x, "N"), 1); return f;
    }
    if (f->kind == 3) {
        const PdV *in = pd_get(v, x, "Functions"); f->k = in->kind == PD_ARR ? in->n : 0; if (!f->k || f->k > 4096) return NULL;
        f->in = (PdFn **)pdm(m, f->k * sizeof *f->in); f->bound = pdc_list(v, m, pd_get(v, x, "Bounds"), f->k - 1); f->enc = pdc_list(v, m, pd_get(v, x, "Encode"), 2 * f->k); if (!f->bound || !f->enc) return NULL;
        for (uint32_t k = 0; k < f->k; k++) { f->in[k] = (PdFn *)(uintptr_t)pdc_fn(v, m, pd_at(v, in, k), deep + 1); if (!f->in[k] || f->in[k]->m != 1) return NULL; }
        f->n = f->in[0]->n; return f;
    }
    if (!f->range || x->kind != PD_STREAM) return NULL;
    WJBuf t = {NULL, 0, 0}; if (pd_data(v, x, &t, NULL)) return NULL;
    f->data = pdm_copy(m, t.p, t.n); f->ndata = t.n; free(t.p);
    if (f->kind == 0) {
        double s[4]; uint64_t all = f->n; if (f->m > 4 || pd_nums(v, pd_get(v, x, "Size"), s, 4) < f->m) return NULL;
        f->bits = (uint32_t)pd_int(pd_get(v, x, "BitsPerSample"), 8); if (!f->bits || f->bits > 32) return NULL;
        for (uint32_t k = 0; k < f->m; k++) { if (s[k] < 1 || s[k] > 1 << 20) return NULL; f->size[k] = (uint32_t)s[k]; all *= f->size[k]; if (all > 1u << 30) return NULL; }
        if (all * f->bits > f->ndata * 8) return NULL;
        f->enc = pdc_list(v, m, pd_get(v, x, "Encode"), 2 * f->m); f->dec = pdc_list(v, m, pd_get(v, x, "Decode"), 2 * f->n); if (!f->dec) f->dec = f->range;
        return f;
    }
    if (f->kind != 4) return NULL;
    PdV *all = NULL; uint32_t n = 0, cap = 0; PdLex l = {f->data, f->ndata, 0, m, 0, 0}; PdV w, *o;      /* its small program, as a list of words */
    while (n < 100000 && pdl_value(&l, &w)) { if (n == cap) { cap = cap ? 2 * cap : 64; all = (PdV *)edit_xrealloc(all, cap * sizeof *all); } all[n++] = w; }
    o = (PdV *)pdm(m, sizeof *o); o->kind = PD_ARR; o->n = n; o->a = (PdV *)pdm(m, (n + 1) * sizeof *o); if (n) memcpy(o->a, all, n * sizeof *o);
    free(all); f->code = o; return f;
}
static uint32_t pdc_close(const PdV *c, uint32_t at) { int deep = 0; for (; at < c->n; at++) { if (pd_is(&c->a[at], "{")) deep++; else if (pd_is(&c->a[at], "}") && !--deep) return at; } return c->n; }
static int pdc_calc(const PdV *c, uint32_t at, uint32_t end, double *s, int n, uint32_t *work) {      /* the calculator of PostScript -> how many are on the stack, -1 */
    for (; at < end; at++) {
        const PdV *w = &c->a[at]; if (++*work > 100000) return -1;
        if (w->kind == PD_INT || w->kind == PD_REAL || w->kind == PD_BOOL) { if (n >= 100) return -1; s[n++] = w->kind == PD_BOOL ? (double)w->i : w->f; continue; }
        if (pd_is(w, "{")) {
            const uint32_t z = pdc_close(c, at); if (z >= end || !n) return -1;
            if (z + 1 < end && pd_is(&c->a[z + 1], "if")) { const int yes = s[--n] != 0; if (yes && (n = pdc_calc(c, at + 1, z, s, n, work)) < 0) return -1; at = z + 1; continue; }
            const uint32_t b = z + 1, y = b < end ? pdc_close(c, b) : end; if (y + 1 >= end || !pd_is(&c->a[y + 1], "ifelse")) return -1;
            const int yes = s[--n] != 0; if ((n = yes ? pdc_calc(c, at + 1, z, s, n, work) : pdc_calc(c, b + 1, y, s, n, work)) < 0) return -1;
            at = y + 1; continue;
        }
        if (w->kind != PD_WORD || w->n > 9) return -1;
        char o[12]; memcpy(o, w->s, w->n); o[w->n] = 0; double *a = n > 0 ? &s[n - 1] : NULL, *b = n > 1 ? &s[n - 2] : NULL;
        if (!a) return -1;
        if (!strcmp(o, "dup")) { if (n >= 100) return -1; s[n] = *a; n++; continue; }
        if (!strcmp(o, "pop")) { n--; continue; }
        if (!strcmp(o, "copy")) { const int m = (int)*a; n--; if (m < 0 || m > n || n + m > 100) return -1; memcpy(s + n, s + n - m, (size_t)m * sizeof *s); n += m; continue; }
        if (!strcmp(o, "index")) { const int m = (int)*a; if (m < 0 || m > n - 2) return -1; *a = s[n - 2 - m]; continue; }
        if (!strcmp(o, "roll")) { if (n < 2) return -1; int j = (int)*a; const int m = (int)*b; double t[100]; n -= 2; if (m < 0 || m > n) return -1; if (!m) continue; j = ((j % m) + m) % m; memcpy(t, s + n - m, (size_t)m * sizeof *s); for (int k = 0; k < m; k++) s[n - m + (k + j) % m] = t[k]; continue; }
        if (!strcmp(o, "abs")) *a = fabs(*a); else if (!strcmp(o, "neg")) *a = -*a; else if (!strcmp(o, "ceiling")) *a = ceil(*a); else if (!strcmp(o, "floor")) *a = floor(*a); else if (!strcmp(o, "round")) *a = floor(*a + 0.5); else if (!strcmp(o, "truncate") || !strcmp(o, "cvi")) *a = trunc(*a); else if (!strcmp(o, "cvr")) {}
        else if (!strcmp(o, "sqrt")) *a = sqrt(fmax(0, *a)); else if (!strcmp(o, "sin")) *a = sin(*a * M_PI / 180); else if (!strcmp(o, "cos")) *a = cos(*a * M_PI / 180); else if (!strcmp(o, "ln")) *a = log(*a); else if (!strcmp(o, "log")) *a = log10(*a); else if (!strcmp(o, "not")) *a = *a == 0 ? 1 : *a == 1 ? 0 : (double)~(int64_t)pdx_in(*a, -2e9, 2e9);
        else {
            if (!b) return -1;
            const double x = *b, y = *a; const int64_t i = (int64_t)pdx_in(x, -2e9, 2e9), k = (int64_t)pdx_in(y, -2e9, 2e9); double r;
            if (!strcmp(o, "exch")) { *b = y; *a = x; continue; }
            if (!strcmp(o, "add")) r = x + y; else if (!strcmp(o, "sub")) r = x - y; else if (!strcmp(o, "mul")) r = x * y; else if (!strcmp(o, "div")) r = y != 0 ? x / y : 0; else if (!strcmp(o, "idiv")) r = k ? (double)(i / k) : 0; else if (!strcmp(o, "mod")) r = k ? (double)(i % k) : 0;
            else if (!strcmp(o, "exp")) r = pow(x, y); else if (!strcmp(o, "atan")) { r = atan2(x, y) * 180 / M_PI; if (r < 0) r += 360; }
            else if (!strcmp(o, "eq")) r = x == y; else if (!strcmp(o, "ne")) r = x != y; else if (!strcmp(o, "gt")) r = x > y; else if (!strcmp(o, "ge")) r = x >= y; else if (!strcmp(o, "lt")) r = x < y; else if (!strcmp(o, "le")) r = x <= y;
            else if (!strcmp(o, "and")) r = (double)(i & k); else if (!strcmp(o, "or")) r = (double)(i | k); else if (!strcmp(o, "xor")) r = (double)(i ^ k); else if (!strcmp(o, "bitshift")) r = k >= 0 ? (double)(int32_t)((uint32_t)i << (k & 31)) : (double)((uint32_t)i >> (-k & 31)); else return -1;
            n--; s[n - 1] = r;
        }
    }
    return n;
}
static double pdc_sample(const PdFn *f, uint64_t k) { uint64_t bit = k * f->bits, v = 0; for (uint32_t i = 0; i < f->bits; i++, bit++) v = v << 1 | (f->data[bit >> 3] >> (7 - (bit & 7)) & 1); return (double)v / (double)((1ull << f->bits) - 1); }
static void pdc_eval(const PdFn *f, const double *in, double *o) {    /* o: f->n numbers, at most 32 */
    double x[4] = {0}; for (uint32_t k = 0; k < f->m && k < 4; k++) x[k] = pdx_in(in[k], f->dom[2 * k], f->dom[2 * k + 1]);
    memset(o, 0, f->n * sizeof *o);
    if (f->kind == 2) { const double p = f->e == 1 ? x[0] : pow(x[0], f->e); for (uint32_t k = 0; k < f->n; k++) o[k] = f->c0[k] + p * (f->c1[k] - f->c0[k]); }
    else if (f->kind == 3) {
        uint32_t k = 0; while (k + 1 < f->k && x[0] >= f->bound[k]) k++;
        const double a = k ? f->bound[k - 1] : f->dom[0], b = k + 1 < f->k ? f->bound[k] : f->dom[1], t = b > a ? f->enc[2 * k] + (x[0] - a) * (f->enc[2 * k + 1] - f->enc[2 * k]) / (b - a) : f->enc[2 * k];
        if (f->in[k]->n == f->n) pdc_eval(f->in[k], &t, o);
    } else if (f->kind == 0) {
        uint32_t lo[4]; double part[4];
        for (uint32_t k = 0; k < f->m; k++) { const double top = f->size[k] - 1, a = f->enc ? f->enc[2 * k] : 0, b = f->enc ? f->enc[2 * k + 1] : top, w = f->dom[2 * k + 1] - f->dom[2 * k], e = pdx_in(w != 0 ? a + (x[k] - f->dom[2 * k]) * (b - a) / w : a, 0, top); lo[k] = (uint32_t)e; if (lo[k] && lo[k] == f->size[k] - 1) lo[k]--; part[k] = e - lo[k]; }
        for (uint32_t c = 0; c < 1u << f->m; c++) { double w = 1; uint64_t at = 0, step = 1; for (uint32_t k = 0; k < f->m; k++) { const uint32_t up = c >> k & 1; w *= up ? part[k] : 1 - part[k]; at += step * (lo[k] + (up && lo[k] + 1 < f->size[k])); step *= f->size[k]; } if (w > 0) for (uint32_t k = 0; k < f->n; k++) o[k] += w * pdc_sample(f, at * f->n + k); }
        for (uint32_t k = 0; k < f->n; k++) o[k] = f->dec[2 * k] + o[k] * (f->dec[2 * k + 1] - f->dec[2 * k]);
    } else { double s[128] = {0}; uint32_t work = 0; for (uint32_t k = 0; k < f->m && k < 4; k++) s[k] = x[k]; const uint32_t z = f->code->n ? pdc_close(f->code, 0) : 0; const int n = z ? pdc_calc(f->code, 1, z, s, (int)f->m, &work) : -1; if (n >= (int)f->n) memcpy(o, s + n - f->n, f->n * sizeof *o); }
    if (f->range) for (uint32_t k = 0; k < f->n; k++) o[k] = pdx_in(o[k], f->range[2 * k], f->range[2 * k + 1]);
}

static const PdSpace pdc_gray = {.kind = 'g', .n = 1}, pdc_rgbs = {.kind = 'r', .n = 3}, pdc_cmyk = {.kind = 'k', .n = 4}, pdc_tiles = {.kind = 'p'};
static const PdSpace *pdc_space(VcolPdf *v, PdArena *m, const PdV *x, const PdV *res, int deep) {
    x = pd_see(v, x); if (deep > 8) return &pdc_gray;
    if (x->kind == PD_NAME) {
        if (pd_is(x, "DeviceGray") || pd_is(x, "G") || pd_is(x, "CalGray")) return &pdc_gray;
        if (pd_is(x, "DeviceRGB") || pd_is(x, "RGB") || pd_is(x, "CalRGB")) return &pdc_rgbs;
        if (pd_is(x, "DeviceCMYK") || pd_is(x, "CMYK")) return &pdc_cmyk;
        if (pd_is(x, "Pattern")) return &pdc_tiles;
        const PdV *all = pd_get(v, res, "ColorSpace"); for (uint32_t k = 0; all->kind == PD_DICT && k < all->n; k++) if (all->a[2 * k].n == x->n && !memcmp(all->a[2 * k].s, x->s, x->n)) { const PdV *y = pd_see(v, &all->a[2 * k + 1]); return y->kind == PD_NAME && y->n == x->n && !memcmp(y->s, x->s, x->n) ? &pdc_gray : pdc_space(v, m, y, res, deep + 1); }
        return &pdc_gray;
    }
    if (x->kind != PD_ARR || !x->n) return &pdc_gray;
    const PdV *k = pd_at(v, x, 0), *d = pd_at(v, x, 1); PdSpace *s = (PdSpace *)pdm(m, sizeof *s);
    if (x->n == 1 || pd_is(k, "CalGray") || pd_is(k, "CalRGB")) return pdc_space(v, m, k, res, deep + 1);
    if (pd_is(k, "ICCBased")) { const int64_t n = pd_int(pd_get(v, d, "N"), 0); const PdV *alt = pd_raw(d, "Alternate"); return n == 1 ? &pdc_gray : n == 3 ? &pdc_rgbs : n == 4 ? &pdc_cmyk : pdc_space(v, m, alt, res, deep + 1); }
    if (pd_is(k, "Lab")) { s->kind = 'l'; s->n = 3; if (pd_nums(v, pd_get(v, d, "WhitePoint"), s->white, 3) < 3) { s->white[0] = 0.9505; s->white[1] = 1; s->white[2] = 1.089; } if (pd_nums(v, pd_get(v, d, "Range"), s->range, 4) < 4) { s->range[0] = s->range[2] = -100; s->range[1] = s->range[3] = 100; } return s; }
    if (pd_is(k, "Pattern")) { s->kind = 'p'; s->base = pdc_space(v, m, d, res, deep + 1); s->n = s->base->n; return s; }
    if (pd_is(k, "Indexed") || pd_is(k, "I")) {
        const PdV *t = pd_at(v, x, 3); s->kind = 'i'; s->n = 1; s->base = pdc_space(v, m, d, res, deep + 1); s->top = (uint32_t)pdx_in(pd_num(pd_at(v, x, 2), 0), 0, 255);
        if (t->kind == PD_STR) { s->table = t->s; s->ntable = t->n; } else { WJBuf b = {NULL, 0, 0}; if (!pd_data(v, t, &b, NULL)) { s->table = pdm_copy(m, b.p, b.n); s->ntable = b.n; free(b.p); } }
        return s->base->kind == 'i' || s->base->kind == 'p' ? &pdc_gray : s;
    }
    if (pd_is(k, "Separation") || pd_is(k, "DeviceN")) { s->kind = 's'; s->n = d->kind == PD_ARR ? d->n : 1; s->base = pdc_space(v, m, pd_at(v, x, 2), res, deep + 1); s->fn = pdc_fn(v, m, pd_at(v, x, 3), 0); return s->n > 8 || !s->n || (s->fn && (s->fn->m != s->n || s->fn->n < s->base->n)) || s->base->kind == 'p' ? &pdc_gray : s; }
    return pdc_space(v, m, k, res, deep + 1);
}
static void pdc_rgb(const PdSpace *s, const double *c, double o[3]) {
    double t[32] = {0}; o[0] = o[1] = o[2] = 0;
    switch (s->kind) {
    case 'g': o[0] = o[1] = o[2] = c[0]; break;
    case 'r': memcpy(o, c, 3 * sizeof *o); break;
    case 'k': for (int k = 0; k < 3; k++) o[k] = (1 - pdx_in(c[k], 0, 1)) * (1 - pdx_in(c[3], 0, 1)); break;      /* without a profile of a printer */
    case 'l': {
        const double l = (c[0] + 16) / 116, q[3] = {l + c[1] / 500, l, l - c[2] / 200}; double x[3]; for (int k = 0; k < 3; k++) x[k] = s->white[k] * (q[k] >= 6.0 / 29 ? q[k] * q[k] * q[k] : 108.0 / 841 * (q[k] - 4.0 / 29));
        const double r[3] = {3.1339 * x[0] - 1.6169 * x[1] - 0.4906 * x[2], -0.9785 * x[0] + 1.9160 * x[1] + 0.0333 * x[2], 0.0720 * x[0] - 0.2290 * x[1] + 1.4057 * x[2]}; for (int k = 0; k < 3; k++) { const double y = pdx_in(r[k], 0, 1); o[k] = y <= 0.0031308 ? 12.92 * y : 1.055 * pow(y, 1 / 2.4) - 0.055; }
        break;
    }
    case 'i': { const uint32_t i = (uint32_t)pdx_in(c[0], 0, s->top), n = s->base->n; if ((uint64_t)(i + 1) * n <= s->ntable) { for (uint32_t k = 0; k < n; k++) t[k] = s->table[i * n + k] / 255.0; if (s->base->kind == 'l') { t[0] *= 100; for (int k = 0; k < 2; k++) t[k + 1] = s->base->range[2 * k] + t[k + 1] * (s->base->range[2 * k + 1] - s->base->range[2 * k]); } pdc_rgb(s->base, t, o); } break; }
    case 's': if (s->fn) { pdc_eval(s->fn, c, t); pdc_rgb(s->base, t, o); } else o[0] = o[1] = o[2] = 1 - pdx_in(c[0], 0, 1); break;
    default: break;
    }
    for (int k = 0; k < 3; k++) o[k] = pdx_in(o[k], 0, 1);
}
static void pdc_first(PdColour *c, const PdSpace *s) { memset(c, 0, sizeof *c); c->s = s; if (s->kind == 'k') c->c[3] = 1; if (s->kind == 's') for (uint32_t k = 0; k < s->n; k++) c->c[k] = 1; }      /* the colour it begins with */
static void pdc_hex(const PdSpace *s, const double *c, char o[8]) { double r[3]; pdc_rgb(s, c, r); snprintf(o, 8, "#%02x%02x%02x", (unsigned)(r[0] * 255 + 0.5) & 255, (unsigned)(r[1] * 255 + 0.5) & 255, (unsigned)(r[2] * 255 + 0.5) & 255); }

/* ================================================================ what is written */

static void pdw_group(PdDraw *d) {                                    /* what comes next is clipped, masked and mixed as the state says */
    const PdState *s = d->s; WJBuf *o = &d->body;
    if (d->open && d->oclip == s->clip && d->omask == s->mask && d->oblend == s->blend) return;
    if (d->open) vu_s(o, "</g>\n");
    d->open = 1; d->oclip = s->clip; d->omask = s->mask; d->oblend = s->blend; vu_s(o, "<g"); if (s->clip) vu_f(o, " clip-path=\"url(#c%u)\"", s->clip);
    if (s->mask) { vu_f(o, " mask=\"url(#m%u)\"", s->mask); } if (s->blend) { vu_f(o, " style=\"mix-blend-mode:%s\"", s->blend); }
    vu_s(o, ">\n");
}
typedef struct { WJBuf body; int open; uint32_t clip, mask; const char *blend; } PdAside;
static PdAside pdw_aside(PdDraw *d) { const PdAside a = {d->body, d->open, d->oclip, d->omask, d->oblend}; memset(&d->body, 0, sizeof d->body); d->open = 0; return a; }      /* drawing goes somewhere else */
static WJBuf pdw_return(PdDraw *d, const PdAside *a) { if (d->open) vu_s(&d->body, "</g>\n"); const WJBuf t = d->body; d->body = a->body; d->open = a->open; d->oclip = a->clip; d->omask = a->mask; d->oblend = a->blend; return t; }
static void pdw_add(WJBuf *o, WJBuf *t) { if (t->n) wjb_put(o, t->p, t->n); free(t->p); memset(t, 0, sizeof *t); }
static void pdr_run(PdDraw *d, const uint8_t *p, uint64_t n);
static void pdr_form(PdDraw *d, const PdV *x);
static PdState *pdr_push(PdDraw *d) { PdState *s = (PdState *)edit_xmalloc(sizeof *s); *s = *d->s; s->up = d->s; d->s = s; d->states++; return s; }
static void pdr_pop(PdDraw *d) { PdState *s = d->s; if (!s->up) return; d->s = s->up; free(s); d->states--; }

static uint32_t pdw_shade(PdDraw *d, const PdV *sh, const double m[6]) {      /* m: from its space to the one it is used in. -> its number, 0: it cannot be drawn */
    VcolPdf *v = d->v; const int64_t kind = pd_int(pd_get(v, sh, "ShadingType"), 0); double c[6], dom[2] = {0, 1}; const PdV *fs = pd_get(v, sh, "Function"), *ext = pd_get(v, sh, "Extend"); const PdFn *f[32]; uint32_t nf = 0;
    const PdSpace *s = pdc_space(v, &d->mem, pd_raw(sh, "ColorSpace"), d->res, 0);
    if ((kind != 2 && kind != 3) || pd_nums(v, pd_get(v, sh, "Coords"), c, 6) < (kind == 2 ? 4u : 6u)) { d->missing |= PDX_SHADE; return 0; }
    if (fs->kind == PD_ARR) for (; nf < fs->n && nf < 32; nf++) f[nf] = pdc_fn(v, &d->mem, pd_at(v, fs, nf), 0); else { f[0] = pdc_fn(v, &d->mem, fs, 0); nf = 1; }
    uint32_t have = 0; for (uint32_t k = 0; k < nf; k++) { if (!f[k] || f[k]->m != 1 || have + f[k]->n > 32) { d->missing |= PDX_SHADE; return 0; } have += f[k]->n; }
    if (have < s->n) { d->missing |= PDX_SHADE; return 0; }
    pd_nums(v, pd_get(v, sh, "Domain"), dom, 2); const int a = pd_true(pd_at(v, ext, 0)), z = pd_true(pd_at(v, ext, 1)), turn = kind == 3 && c[2] > c[5]; const uint32_t id = ++d->id; WJBuf *o = &d->defs;
    vu_f(o, kind == 2 ? "<linearGradient id=\"p%u\" gradientUnits=\"userSpaceOnUse\"" : "<radialGradient id=\"p%u\" gradientUnits=\"userSpaceOnUse\"", id); pdx_matrix(o, "gradientTransform", m);
    static const char *const line[] = {"x1", "y1", "x2", "y2"}, *const round[] = {"fx", "fy", "fr", "cx", "cy", "r"}; for (int k = 0; k < (kind == 2 ? 4 : 6); k++) { vu_f(o, " %s=\"%.6g\"", kind == 2 ? line[k] : round[k], c[turn ? (k + 3) % 6 : k]); }
    vu_s(o, ">");
    for (int k = 0; k <= 32; k++) {
        double t = k / 32.0, r[64] = {0}; uint32_t n = 0; char hex[8]; const double at = dom[0] + (turn ? 1 - t : t) * (dom[1] - dom[0]); for (uint32_t i = 0; i < nf; i++) { pdc_eval(f[i], &at, r + n); n += f[i]->n; }
        pdc_hex(s, r, hex); const int first = !k && !(turn ? z : a), last = k == 32 && !(turn ? a : z);
        if (first) { vu_f(o, "<stop offset=\"0\" stop-color=\"%s\" stop-opacity=\"0\"/>", hex); }      /* nothing before it begins */
        vu_f(o, "<stop offset=\"%.5g\" stop-color=\"%s\"/>", t, hex); if (last) vu_f(o, "<stop offset=\"1\" stop-color=\"%s\" stop-opacity=\"0\"/>", hex);
    }
    vu_s(o, kind == 2 ? "</linearGradient>\n" : "</radialGradient>\n"); return id;
}
static uint32_t pdw_tiles(PdDraw *d, const PdColour *c, const double m[6]) {
    VcolPdf *v = d->v; const PdV *x = c->pattern; double b[4]; const double xs = fabs(pd_num(pd_get(v, x, "XStep"), 0)), ys = fabs(pd_num(pd_get(v, x, "YStep"), 0)); WJBuf t = {NULL, 0, 0}; if (x->kind != PD_STREAM || d->deep > 6 || pd_nums(v, pd_get(v, x, "BBox"), b, 4) < 4 || !(xs > 0) || !(ys > 0) || pd_data(v, x, &t, NULL)) return 0;
    const uint32_t id = ++d->id; const PdAside was = pdw_aside(d); const PdV *res = d->res, *own = pd_get(v, x, "Resources"); double base[6], tm[12]; memcpy(base, d->base, sizeof base); memcpy(tm, d->tm, sizeof d->tm); memcpy(tm + 6, d->tlm, sizeof d->tlm); PdState *up = d->s, s = *up; const double one[6] = {1, 0, 0, 1, 0, 0}; const uint32_t states = d->states; const int plain = d->plain; WJBuf path = d->path, clipped = d->clipped; memset(&d->path, 0, sizeof d->path); memset(&d->clipped, 0, sizeof d->clipped);
    s.up = NULL; memcpy(s.ctm, one, sizeof one); s.clip = s.mask = 0; s.blend = NULL; s.fa = s.la = 1; s.font = NULL; if (pd_int(pd_get(v, x, "PaintType"), 1) == 2 && c->s->base) { s.fill = *c; s.fill.s = c->s->base; s.fill.pattern = NULL; s.line = s.fill; d->plain = 1; } else { pdc_first(&s.fill, &pdc_gray); pdc_first(&s.line, &pdc_gray); d->plain = 0; }
    PdState *low = (PdState *)edit_xmalloc(sizeof *low); *low = s; d->s = low; memcpy(d->base, one, sizeof one); if (own->kind == PD_DICT) d->res = own;
    d->deep++; pdr_run(d, t.p, t.n); d->deep--; while (d->s->up) pdr_pop(d);
    free(d->s); d->s = up; d->states = states; d->res = res; d->plain = plain; memcpy(d->base, base, sizeof base); memcpy(d->tm, tm, sizeof d->tm); memcpy(d->tlm, tm + 6, sizeof d->tlm); free(d->path.p); free(d->clipped.p); d->path = path; d->clipped = clipped; free(t.p);
    WJBuf in = pdw_return(d, &was), *o = &d->defs; vu_f(o, "<pattern id=\"p%u\" patternUnits=\"userSpaceOnUse\" x=\"%.6g\" y=\"%.6g\" width=\"%.6g\" height=\"%.6g\"", id, fmin(b[0], b[2]), fmin(b[1], b[3]), xs, ys); pdx_matrix(o, "patternTransform", m); vu_s(o, ">"); pdw_add(o, &in); vu_s(o, "</pattern>\n"); return id;
}
static void pdw_colour(PdDraw *d, const PdColour *c, const char *key, const double m[6], WJBuf *o) {      /* fill="..", for something that is drawn with the matrix m */
    char hex[8] = "#808080"; VcolPdf *v = d->v;
    if (c->pattern) {
        double own[6] = {1, 0, 0, 1, 0, 0}, back[6]; const PdV *x = c->pattern; const int shade = pd_int(pd_get(v, x, "PatternType"), 1) == 2; pd_nums(v, pd_get(v, x, "Matrix"), own, 6); pdx_mul(own, d->base, own);
        const uint32_t id = pdx_inverse(m, back) ? 0 : (pdx_mul(own, back, own), shade ? pdw_shade(d, pd_get(v, x, "Shading"), own) : pdw_tiles(d, c, own));
        if (id) { vu_f(o, " %s=\"url(#p%u)\"", key, id); return; }
    } else pdc_hex(c->s, c->c, hex);
    vu_f(o, " %s=\"%s\"", key, hex);
}
static void pdw_lines(const PdState *s, double scale, WJBuf *o) {     /* how a line looks; scale: from its units to those it is drawn in */
    static const char *const cap[] = {"butt", "round", "square"}, *const join[] = {"miter", "round", "bevel"};
    if (s->lw > 0) vu_f(o, " stroke-width=\"%.5g\"", s->lw * scale); else vu_s(o, " stroke-width=\"1\" vector-effect=\"non-scaling-stroke\"");      /* 0: as thin as it can be seen */
    if (s->cap) { vu_f(o, " stroke-linecap=\"%s\"", cap[s->cap]); } if (s->join) { vu_f(o, " stroke-linejoin=\"%s\"", join[s->join]); } else vu_f(o, " stroke-miterlimit=\"%.5g\"", s->ml < 1 ? 1 : s->ml);
    if (s->ndash) { vu_s(o, " stroke-dasharray=\""); for (int k = 0; k < s->ndash; k++) pdq_num(o, s->dash[k] * scale, 4); vu_f(o, "\" stroke-dashoffset=\"%.5g\"", s->phase * scale); }
}
static void pdw_paint(PdDraw *d, int fill, int line, int even) {      /* the path; then what W asked for */
    PdState *s = d->s;
    if (d->path.n && !d->words && (fill || line)) {
        WJBuf a = {NULL, 0, 0}; if (fill) { pdw_colour(d, &s->fill, "fill", s->ctm, &a); if (s->fa < 1) vu_f(&a, " fill-opacity=\"%.4g\"", s->fa); if (even) vu_s(&a, " fill-rule=\"evenodd\""); } else vu_s(&a, " fill=\"none\"");
        if (line) { pdw_colour(d, &s->line, "stroke", s->ctm, &a); if (s->la < 1) vu_f(&a, " stroke-opacity=\"%.4g\"", s->la); pdw_lines(s, 1, &a); }
        pdw_group(d); vu_s(&d->body, "<path"); pdx_matrix(&d->body, "transform", s->ctm); wjb_put(&d->body, a.p, a.n); vu_s(&d->body, " d=\""); wjb_put(&d->body, d->path.p, d->path.n); vu_s(&d->body, "\"/>\n"); free(a.p);
    }
    if (d->clipnext && !d->words) { const uint32_t id = ++d->id; WJBuf *o = &d->defs; vu_f(o, "<clipPath id=\"c%u\"", id); if (s->clip) vu_f(o, " clip-path=\"url(#c%u)\"", s->clip); vu_s(o, "><path"); pdx_matrix(o, "transform", s->ctm); if (d->clipnext == 2) vu_s(o, " clip-rule=\"evenodd\""); vu_s(o, " d=\""); if (d->path.n) wjb_put(o, d->path.p, d->path.n); else vu_s(o, "M0 0"); vu_s(o, "\"/></clipPath>\n"); s->clip = id; }
    d->clipnext = 0; d->path.n = 0;
}
static void pdp_op(PdDraw *d, char c, const double *v, int n) { if (d->path.n > 64u << 20) return; wjb_put(&d->path, &c, 1); for (int k = 0; k < n; k++) pdq_num(&d->path, v[k], 4); if (n) { d->x = v[n - 2]; d->y = v[n - 1]; } }
static void pdp_box(PdDraw *d, const double b[4]) { const double a[2] = {b[0], b[1]}, q[2] = {b[2], b[1]}, e[2] = {b[2], b[3]}, f[2] = {b[0], b[3]}; pdp_op(d, 'M', a, 2); pdp_op(d, 'L', q, 2); pdp_op(d, 'L', e, 2); pdp_op(d, 'L', f, 2); pdp_op(d, 'Z', a, 0); }

/* ================================================================ pictures */

static void pdi_chunk(WJBuf *o, const char *tag, const uint8_t *p, uint64_t n) { uint8_t b[4]; for (int k = 0; k < 4; k++) b[k] = (uint8_t)(n >> (24 - 8 * k)); wjb_put(o, b, 4); wjb_put(o, tag, 4); if (n) wjb_put(o, p, n); uint32_t c = (uint32_t)crc32(crc32(0, NULL, 0), (const Bytef *)tag, 4); if (n) c = (uint32_t)crc32(c, p, (uInt)n); for (int k = 0; k < 4; k++) b[k] = (uint8_t)(c >> (24 - 8 * k)); wjb_put(o, b, 4); }
/* rows without filters -> PNG. kind 0: gray, 2: RGB, 3: palette of two, of which one is clear, 6: RGBA */
static int pdi_png(const uint8_t *p, uint64_t line, uint32_t w, uint32_t h, int bits, int kind, const uint8_t *pal, const uint8_t *clear, WJBuf *o) {
    uint8_t head[13] = {0}; const uint64_t all = (line + 1) * h; if (all > 1u << 30) return -1;
    uint8_t *t = (uint8_t *)malloc((size_t)all + 1); uLongf n = compressBound((uLong)all); uint8_t *z = t ? (uint8_t *)malloc(n) : NULL; if (!z) { free(t); return -1; }
    for (uint32_t y = 0; y < h; y++) { t[y * (line + 1)] = 0; memcpy(t + y * (line + 1) + 1, p + y * line, (size_t)line); }
    const int ok = compress2(z, &n, t, (uLong)all, 3) == Z_OK; free(t); if (!ok) { free(z); return -1; }
    for (int k = 0; k < 4; k++) { head[k] = (uint8_t)(w >> (24 - 8 * k)); head[4 + k] = (uint8_t)(h >> (24 - 8 * k)); } head[8] = (uint8_t)bits; head[9] = (uint8_t)kind;
    wjb_put(o, "\x89PNG\r\n\x1a\n", 8); pdi_chunk(o, "IHDR", head, 13); if (kind == 3) { pdi_chunk(o, "PLTE", pal, 6); pdi_chunk(o, "tRNS", clear, 2); } pdi_chunk(o, "IDAT", z, n); pdi_chunk(o, "IEND", NULL, 0); free(z); return 0;
}
static uint32_t pdi_bits(const uint8_t *row, uint64_t k, int bits) { return bits == 8 ? row[k] : bits == 16 ? (uint32_t)row[2 * k] << 8 | row[2 * k + 1] : (uint32_t)row[k * (uint64_t)bits / 8] >> (8 - bits - (int)(k * (uint64_t)bits % 8)) & ((1u << bits) - 1); }
/* a picture as a file for a browser. gray 1: it is a mask, only light counts. fill: colour of a stencil. -> its type, or NULL */
static const char *pdi_file(PdDraw *d, const PdV *x, int gray, const PdV *res, WJBuf *o, uint32_t *ow, uint32_t *oh) {
    VcolPdf *v = d->v; const PdV *left = NULL, *a; WJBuf t = {NULL, 0, 0}; const char *type = NULL;
#define PDI_GET(a_, b_) ((a = pd_get(v, x, a_))->kind != PD_NULL ? a : pd_get(v, x, b_))
    const int64_t w = pd_int(PDI_GET("Width", "W"), 0), h = pd_int(PDI_GET("Height", "H"), 0); int bits = (int)pd_int(PDI_GET("BitsPerComponent", "BPC"), 8); const int stencil = pd_true(PDI_GET("ImageMask", "IM")); const PdV *dec = PDI_GET("Decode", "D"), *cs = PDI_GET("ColorSpace", "CS"), *key = pd_get(v, x, "Mask");
    if (w < 1 || h < 1 || w > 100000 || h > 100000 || w * h > 200000000 || pd_data(v, x, &t, &left)) { d->missing |= PDX_PACK; return NULL; }
    *ow = (uint32_t)w; *oh = (uint32_t)h;
    if (left) {
        if (pd_is(left, "DCTDecode") || pd_is(left, "DCT")) { free(o->p); *o = t; return "image/jpeg"; }      /* a browser unpacks it */
        d->missing |= pd_is(left, "JPXDecode") ? PDX_JPX : pd_is(left, "JBIG2Decode") ? PDX_JBIG : pd_is(left, "CCITTFaxDecode") || pd_is(left, "CCF") ? PDX_FAX : PDX_PACK; free(t.p); return NULL;
    }
    if (stencil) bits = 1;
    if (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16) { free(t.p); return NULL; }
    const PdSpace *s = stencil ? &pdc_gray : pdc_space(v, &d->mem, cs, res, 0); const uint32_t n = s->n; if (!n || s->kind == 'p') { free(t.p); return NULL; }
    const uint64_t line = ((uint64_t)w * n * (uint32_t)bits + 7) / 8; double de[64]; const uint32_t nd = pd_nums(v, dec, de, 64);
    if (t.n < line * (uint64_t)h) { uint8_t *more = (uint8_t *)edit_xcalloc((size_t)(line * (uint64_t)h) + 1); if (t.n) memcpy(more, t.p, (size_t)t.n); free(t.p); t.p = more; t.n = line * (uint64_t)h; }      /* it is cut: the rest stays black */
    if (stencil) {
        double r[3] = {0, 0, 0}; if (gray) r[0] = r[1] = r[2] = 1; else if (!d->s->fill.pattern) pdc_rgb(d->s->fill.s, d->s->fill.c, r); else r[0] = r[1] = r[2] = 0.5;
        const int one = nd > 1 && de[0] > de[1]; uint8_t pal[6]; const uint8_t clear[2] = {one ? 0 : 255, one ? 255 : 0}; for (int k = 0; k < 6; k++) pal[k] = (uint8_t)(r[k % 3] * 255 + 0.5);
        if (!pdi_png(t.p, line, (uint32_t)w, (uint32_t)h, 1, 3, pal, clear, o)) type = "image/png";
        free(t.p); return type;
    }
    const uint32_t top = (1u << bits) - 1; double lo[32], step[32]; int alpha = 0; double range[64]; const uint32_t nk = pd_nums(v, key, range, 64); if (key->kind == PD_ARR && nk >= 2 * n && !gray) alpha = 1;
    for (uint32_t k = 0; k < n && k < 32; k++) { double a0 = 0, a1 = s->kind == 'i' ? top : 1; if (s->kind == 'l') { a0 = k ? s->range[2 * k - 2] : 0; a1 = k ? s->range[2 * k - 1] : 100; } if (nd >= 2 * n) { a0 = de[2 * k]; a1 = de[2 * k + 1]; } lo[k] = a0; step[k] = (a1 - a0) / top; }
    const uint32_t ch = gray ? 1 : alpha ? 4 : 3; uint8_t *out = (uint8_t *)malloc((size_t)((uint64_t)w * (uint64_t)h * ch) + 1), (*known)[3] = NULL; if (!out || n > 32) { free(out); free(t.p); return NULL; }
    if (n == 1 && bits <= 8) { known = (uint8_t (*)[3])edit_xmalloc(256 * sizeof *known); for (uint32_t k = 0; k <= top; k++) { double c[32] = {lo[0] + k * step[0]}, r[3]; pdc_rgb(s, c, r); for (int i = 0; i < 3; i++) known[k][i] = (uint8_t)(r[i] * 255 + 0.5); } }
    const int straight = s->kind == 'r' && bits == 8 && nd < 6;
    for (int64_t y = 0; y < h; y++) {
        const uint8_t *row = t.p + (uint64_t)y * line; uint8_t *q = out + (uint64_t)y * (uint64_t)w * ch; uint32_t raw[32], last[32]; uint8_t rgb[3] = {0, 0, 0}; int have = 0;
        for (int64_t i = 0; i < w; i++, q += ch) {
            for (uint32_t k = 0; k < n; k++) raw[k] = pdi_bits(row, (uint64_t)i * n + k, bits);
            if (known) memcpy(rgb, known[raw[0]], 3); else if (straight) { for (int k = 0; k < 3; k++) rgb[k] = (uint8_t)raw[k]; }
            else if (!have || memcmp(raw, last, n * sizeof *raw)) { double c[32], r[3]; for (uint32_t k = 0; k < n; k++) c[k] = lo[k] + raw[k] * step[k]; pdc_rgb(s, c, r); for (int k = 0; k < 3; k++) rgb[k] = (uint8_t)(r[k] * 255 + 0.5); memcpy(last, raw, n * sizeof *raw); have = 1; }      /* neighbours are often the same */
            if (gray) { *q = (uint8_t)((rgb[0] * 77 + rgb[1] * 150 + rgb[2] * 29) >> 8); continue; }
            memcpy(q, rgb, 3); if (alpha) { int in = 1; for (uint32_t k = 0; k < n; k++) in &= raw[k] >= range[2 * k] && raw[k] <= range[2 * k + 1]; q[3] = in ? 0 : 255; }
        }
    }
    if (!pdi_png(out, (uint64_t)w * ch, (uint32_t)w, (uint32_t)h, 8, gray ? 0 : alpha ? 6 : 2, NULL, NULL, o)) type = "image/png";
    free(known); free(out); free(t.p); return type;
}
static void pdi_tag(const char *type, const WJBuf *b, WJBuf *o) { vu_f(o, "<image width=\"1\" height=\"1\" preserveAspectRatio=\"none\" href=\"data:%s;base64,", type); cl_b64(b->p, b->n, o); vu_s(o, "\""); }
static void pdi_show(PdDraw *d, const PdV *x) {
    VcolPdf *v = d->v; PdState *s = d->s; WJBuf b = {NULL, 0, 0}, m = {NULL, 0, 0}; uint32_t w = 0, h = 0, id = 0; const double flip[6] = {1, 0, 0, -1, 0, 1}; double t[6]; if (d->words) return;
    const char *type = pdi_file(d, x, 0, d->res, &b, &w, &h); const PdV *soft = pd_get(v, x, "SMask"), *hard = pd_get(v, x, "Mask"); pdx_mul(flip, s->ctm, t); pdw_group(d);
    if (!type) { vu_s(&d->body, "<rect width=\"1\" height=\"1\" fill=\"#eee\" stroke=\"#999\" stroke-width=\"1\" vector-effect=\"non-scaling-stroke\""); pdx_matrix(&d->body, "transform", t); vu_s(&d->body, "/>\n"); free(b.p); return; }
    const PdV *mask = soft->kind == PD_STREAM ? soft : hard->kind == PD_STREAM ? hard : NULL;
    if (mask) { uint32_t mw, mh; const char *mt = pdi_file(d, mask, 1, d->res, &m, &mw, &mh); if (mt) { id = ++d->id; vu_f(&d->defs, "<mask id=\"m%u\" maskUnits=\"userSpaceOnUse\" x=\"0\" y=\"0\" width=\"1\" height=\"1\" style=\"color-interpolation:sRGB\">", id); pdi_tag(mt, &m, &d->defs); vu_s(&d->defs, "/></mask>\n"); } }
    pdi_tag(type, &b, &d->body); pdx_matrix(&d->body, "transform", t); if (id) vu_f(&d->body, " mask=\"url(#m%u)\"", id);
    if (s->fa < 1) { vu_f(&d->body, " opacity=\"%.4g\"", s->fa); }
    vu_s(&d->body, "/>\n"); free(b.p); free(m.p);
}

/* ================================================================ letters */

static int pdt_new(PdDraw *d, const PdFont *f, uint32_t g) {          /* 1: this outline was not used on this page yet */
    const uint64_t k = ((uint64_t)f->id + 1) << 32 | g; if (2 * (d->nseen + 1) > d->cseen) { const uint32_t c = d->cseen ? 2 * d->cseen : 1024; uint64_t *n = (uint64_t *)edit_xcalloc(c * sizeof *n); for (uint32_t i = 0; i < d->cseen; i++) if (d->seen[i]) { uint32_t h = (uint32_t)(d->seen[i] * 0x9E3779B97F4A7C15u >> 40) & (c - 1); while (n[h]) h = (h + 1) & (c - 1); n[h] = d->seen[i]; } free(d->seen); d->seen = n; d->cseen = c; }
    uint32_t h = (uint32_t)(k * 0x9E3779B97F4A7C15u >> 40) & (d->cseen - 1); while (d->seen[h]) { if (d->seen[h] == k) return 0; h = (h + 1) & (d->cseen - 1); } d->seen[h] = k; d->nseen++; return 1;
}
static void pdt_style(PdDraw *d, const double m[6], double scale, WJBuf *o) {
    const PdState *s = d->s; const int how = s->mode & 3; if (how == 0 || how == 2) { pdw_colour(d, &s->fill, "fill", m, o); if (s->fa < 1) vu_f(o, " fill-opacity=\"%.4g\"", s->fa); } else vu_s(o, " fill=\"none\"");
    if (how == 1 || how == 2) { pdw_colour(d, &s->line, "stroke", m, o); if (s->la < 1) vu_f(o, " stroke-opacity=\"%.4g\"", s->la); pdw_lines(s, scale, o); }
}
static void pdt_glyph(PdDraw *d, const PdFont *f, uint32_t code, uint32_t w, uint32_t cid, double wide, const double at[6]) {
    const PdState *s = d->s; WJBuf a = {NULL, 0, 0}, *o = &d->body; double m[6]; const int clip = s->mode >= 4, shown = (s->mode & 3) != 3;
    if (f->kind == '3') {
        const PdV *g = f->name[code & 255] ? pd_get(d->v, f->procs, f->name[code & 255]) : &pd_none; WJBuf t = {NULL, 0, 0}; if (!shown || d->deep > 6 || pd_data(d->v, g, &t, NULL)) return;
        const PdV *res = d->res; double tm[6], tlm[6]; WJBuf path = d->path; memset(&d->path, 0, sizeof d->path); memcpy(tm, d->tm, sizeof tm); memcpy(tlm, d->tlm, sizeof tlm); const int plain = d->plain, nch = (int)d->nch; const uint64_t said = d->text.n; if (f->res->kind == PD_DICT) d->res = f->res;
        PdState *in = pdr_push(d); pdx_mul(f->unit, at, in->ctm); in->line = in->fill; in->font = NULL; in->mode = 0; const uint32_t deep = d->states; d->deep++; pdr_run(d, t.p, t.n); d->deep--; while (d->states >= deep) pdr_pop(d);
        d->nch = (uint32_t)nch; d->text.n = said; d->res = res; d->plain = plain; memcpy(d->tm, tm, sizeof tm); memcpy(d->tlm, tlm, sizeof tlm); free(d->path.p); d->path = path; free(t.p); return;
    }
    if (!f->prog) {                                                   /* the font is not in the file: one of the computer, as wide as it should be */
        pdf_said(f, code, w, &a); if (!a.n || (a.n == 1 && *a.p == ' ') || !shown) { free(a.p); return; }
        const double hundred[6] = {0.01, 0, 0, -0.01, 0, 0}; pdx_mul(hundred, at, m); pdw_group(d); vu_f(o, "<text font-size=\"100\" font-family=\"%s\"", f->mono ? "Courier New,Liberation Mono,monospace" : f->serif ? "Times New Roman,Liberation Serif,serif" : "Arial,Liberation Sans,sans-serif");
        if (f->bold) { vu_s(o, " font-weight=\"bold\""); } if (f->italic) { vu_s(o, " font-style=\"italic\""); } if (wide > 0) { vu_f(o, " textLength=\"%.5g\" lengthAdjust=\"spacingAndGlyphs\"", wide / 10); }
        pdx_matrix(o, "transform", m); WJBuf st = {NULL, 0, 0}; pdt_style(d, m, s->size != 0 ? 100 / fabs(s->size) : 1, &st); if (st.n) wjb_put(o, st.p, st.n);
        vu_s(o, ">"); mdv_html(o, a.p, a.n); vu_s(o, "</text>\n"); free(st.p); free(a.p); return;
    }
    const uint32_t g = pdf_glyph(f, code, cid);
    if (pdt_new(d, f, g)) { vu_f(&d->defs, "<path id=\"g%u_%u\" d=\"", f->id, g); pdg_outline(f, g, &d->defs); vu_s(&d->defs, "\"/>\n"); }
    pdx_mul(f->unit, at, m);
    if (shown) { pdt_style(d, m, s->size != 0 && f->unit[0] != 0 ? 1 / fabs(s->size * f->unit[0]) : 1, &a); pdw_group(d); vu_f(o, "<use href=\"#g%u_%u\"", f->id, g); pdx_matrix(o, "transform", m); if (a.n) wjb_put(o, a.p, a.n); vu_s(o, "/>\n"); }
    if (clip) { vu_f(&d->clipped, "<use href=\"#g%u_%u\"", f->id, g); pdx_matrix(&d->clipped, "transform", m); vu_s(&d->clipped, "/>"); }
    free(a.p);
}
static void pdt_keep(PdDraw *d, const PdFont *f, uint32_t code, uint32_t w, const double at[6], double wide, int down) {      /* for looking and copying */
    const uint64_t from = d->text.n; pdf_said(f, code, w, &d->text); if (d->text.n == from) return;
    if (d->nch == d->cch) { d->cch = d->cch ? 2 * d->cch : 1024; d->ch = (PdChar *)edit_xrealloc(d->ch, d->cch * sizeof *d->ch); }
    PdChar *c = &d->ch[d->nch]; const PdChar *b = d->nch ? c - 1 : NULL; memset(c, 0, sizeof *c); c->at = (uint32_t)from; c->n = (uint32_t)(d->text.n - from); c->x = at[4]; c->y = at[5]; c->up = hypot(at[2], at[3]); const double l = down ? -1 : wide / 1000; c->dx = l * at[down ? 2 : 0]; c->dy = l * at[down ? 3 : 1];
    if (b) {                                                          /* how it lies to the one before, along the line and across it */
        const double ux = hypot(at[0], at[1]) > 0 ? at[0] / hypot(at[0], at[1]) : 1, uy = hypot(at[0], at[1]) > 0 ? at[1] / hypot(at[0], at[1]) : 0, ex = c->x - b->x - b->dx, ey = c->y - b->y - b->dy, along = ex * ux + ey * uy, across = fabs(ey * ux - ex * uy), h = fmax(b->up, c->up);
        if (across > 0.5 * h || along < -0.6 * h - hypot(b->dx, b->dy)) c->gap = 2; else if (along > 0.18 * h && d->text.p[from] != ' ' && !(b->n == 1 && d->text.p[b->at] == ' ')) c->gap = 1;
    }
    d->nch++;
}
static void pdt_show(PdDraw *d, const uint8_t *p, uint64_t n) {
    const PdState *s = d->s; const PdFont *f = s->font; if (!f) return;
    for (uint64_t k = 0; k < n && !d->too;) {
        uint32_t code = 0, cid = 0; const uint32_t w = pdf_next(f, p + k, n - k, &code, &cid); const double wide = pdf_width(f, cid), g[6] = {s->size * s->tz, 0, 0, s->size, 0, s->rise}; double m[6], c[6]; k += w; pdx_mul(g, d->tm, m); pdx_mul(m, s->ctm, m);
        memcpy(c, m, sizeof c); if (f->down) { const double off[6] = {1, 0, 0, 1, -wide / 2000, -0.88}; pdx_mul(off, m, c); }
        if (++d->ops > 20000000 || d->body.n + d->defs.n > 256u << 20) { d->too = 1; return; }
        const double real = f->kind == '3' ? wide * f->unit[0] * 1000 : wide; pdt_keep(d, f, code, w, c, real, f->down); s = d->s; if (!d->words) pdt_glyph(d, f, code, w, cid, wide, c);
        s = d->s; const double more = s->tc + (w == 1 && code == 32 ? s->tw : 0), t[6] = {1, 0, 0, 1, f->down ? 0 : (real / 1000 * s->size + more) * s->tz, f->down ? -s->size - more : 0}; pdx_mul(t, d->tm, d->tm);
    }
}
static void pdt_line(PdDraw *d, double x, double y) { const double t[6] = {1, 0, 0, 1, x, y}; pdx_mul(t, d->tlm, d->tlm); memcpy(d->tm, d->tlm, sizeof d->tm); }

/* ================================================================ the operators */

static uint32_t pdr_soft(PdDraw *d, const PdV *x) {                   /* a mask drawn with a form */
    VcolPdf *v = d->v; const PdV *g = pd_get(v, x, "G"); const int light = pd_is(pd_get(v, x, "S"), "Luminosity"); if (g->kind != PD_STREAM || d->deep > 6) return 0;
    const uint32_t id = ++d->id; const PdAside was = pdw_aside(d); PdState *s = pdr_push(d); const uint32_t deep = d->states; s->clip = s->mask = 0; s->blend = NULL; s->fa = s->la = 1; pdc_first(&s->fill, &pdc_gray); pdc_first(&s->line, &pdc_gray);
    double back[3] = {0, 0, 0}, bc[32] = {0}; const PdV *b = pd_get(v, x, "BC"); if (light && pd_nums(v, b, bc, 32)) { const PdSpace *cs = pdc_space(v, &d->mem, pd_raw(pd_get(v, g, "Group"), "CS"), d->res, 0); pdc_rgb(cs, bc, back); }
    d->deep++; pdr_form(d, g); d->deep--; while (d->states >= deep) pdr_pop(d);
    WJBuf in = pdw_return(d, &was), *o = &d->defs; vu_f(o, "<mask id=\"m%u\" maskUnits=\"userSpaceOnUse\" x=\"0\" y=\"0\" width=\"%.6g\" height=\"%.6g\" style=\"mask-type:%s\">", id, d->w, d->h, light ? "luminance" : "alpha"); if (back[0] + back[1] + back[2] > 0) vu_f(o, "<rect width=\"%.6g\" height=\"%.6g\" fill=\"rgb(%d,%d,%d)\"/>", d->w, d->h, (int)(back[0] * 255), (int)(back[1] * 255), (int)(back[2] * 255));
    pdw_add(o, &in); vu_s(o, "</mask>\n"); return id;
}
static const char *pdr_blend(VcolPdf *v, const PdV *x) {
    static const char *const w[][2] = {{"Multiply", "multiply"}, {"Screen", "screen"}, {"Overlay", "overlay"}, {"Darken", "darken"}, {"Lighten", "lighten"}, {"ColorDodge", "color-dodge"}, {"ColorBurn", "color-burn"}, {"HardLight", "hard-light"}, {"SoftLight", "soft-light"}, {"Difference", "difference"}, {"Exclusion", "exclusion"}, {"Hue", "hue"}, {"Saturation", "saturation"}, {"Color", "color"}, {"Luminosity", "luminosity"}};
    if (x->kind == PD_ARR) x = pd_at(v, x, 0);
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (pd_is(x, w[k][0])) return w[k][1];
    return NULL;
}
static void pdr_dash(VcolPdf *v, PdState *s, const PdV *a, double phase) { double sum = 0; s->ndash = (int)pd_nums(v, a, s->dash, 16); for (int k = 0; k < s->ndash; k++) { s->dash[k] = fabs(s->dash[k]); sum += s->dash[k]; } if (!(sum > 0)) s->ndash = 0; s->phase = phase; }
static void pdr_state(PdDraw *d, const PdV *g) {                      /* gs */
    VcolPdf *v = d->v; PdState *s = d->s; const PdV *x; if (g->kind != PD_DICT) return;
    s->lw = pd_num(pd_get(v, g, "LW"), s->lw); s->ml = pd_num(pd_get(v, g, "ML"), s->ml); s->fa = pdx_in(pd_num(pd_get(v, g, "ca"), s->fa), 0, 1); s->la = pdx_in(pd_num(pd_get(v, g, "CA"), s->la), 0, 1); const int64_t c = pd_int(pd_get(v, g, "LC"), s->cap), j = pd_int(pd_get(v, g, "LJ"), s->join); if (c >= 0 && c < 3) s->cap = (int)c;
    if (j >= 0 && j < 3) { s->join = (int)j; }
    if ((x = pd_get(v, g, "D"))->kind == PD_ARR) pdr_dash(v, s, pd_at(v, x, 0), pd_num(pd_at(v, x, 1), 0));
    if ((x = pd_get(v, g, "Font"))->kind == PD_ARR) { s->font = pdf_font(v, pd_at(v, x, 0)); s->size = pd_num(pd_at(v, x, 1), s->size); }
    if ((x = pd_get(v, g, "BM"))->kind != PD_NULL) s->blend = pdr_blend(v, x);
    if ((x = pd_get(v, g, "SMask"))->kind == PD_NAME) s->mask = 0; else if (x->kind == PD_DICT && !d->words) { const uint32_t id = pdr_soft(d, x); d->s->mask = id; }
}
static void pdr_form(PdDraw *d, const PdV *x) {                       /* a drawing within the drawing */
    VcolPdf *v = d->v; WJBuf t = {NULL, 0, 0}; if (d->deep > 12 || pd_data(v, x, &t, NULL)) return;
    const PdV *res = d->res, *own = pd_get(v, x, "Resources"); double m[6] = {1, 0, 0, 1, 0, 0}, b[4], base[6], tm[6], tlm[6]; pd_nums(v, pd_get(v, x, "Matrix"), m, 6); memcpy(base, d->base, sizeof base); memcpy(tm, d->tm, sizeof tm); memcpy(tlm, d->tlm, sizeof tlm); PdState *s = pdr_push(d); const uint32_t deep = d->states;
    const int apart = pd_dict(pd_get(v, x, "Group")) && (s->fa < 1 || s->mask || s->blend) && !d->words; PdAside was; const PdState outer = *s;
    if (apart) { was = pdw_aside(d); s->fa = s->la = 1; s->mask = 0; s->blend = NULL; }      /* it is mixed with the page as one */
    pdx_mul(m, s->ctm, s->ctm); memcpy(d->base, s->ctm, sizeof d->base); WJBuf path = d->path; memset(&d->path, 0, sizeof d->path); if (pd_nums(v, pd_get(v, x, "BBox"), b, 4) == 4) { pdp_box(d, b); d->clipnext = 1; pdw_paint(d, 0, 0, 0); }
    if (own->kind == PD_DICT) d->res = own;
    d->deep++; pdr_run(d, t.p, t.n); d->deep--; while (d->states >= deep) pdr_pop(d);
    if (apart) { WJBuf in = pdw_return(d, &was); PdState *up = d->s, tmp = outer; tmp.up = up->up; const PdState keep = *up; *up = tmp; pdw_group(d); *up = keep; vu_f(&d->body, "<g opacity=\"%.4g\">\n", outer.fa); pdw_add(&d->body, &in); vu_s(&d->body, "</g>\n"); }
    d->res = res; memcpy(d->base, base, sizeof base); memcpy(d->tm, tm, sizeof tm); memcpy(d->tlm, tlm, sizeof tlm); free(d->path.p); d->path = path; free(t.p);
}
static const PdV *pdr_named(PdDraw *d, const char *kind, const PdV *name) { const PdV *all = pd_get(d->v, d->res, kind); if (name->kind == PD_NAME && all->kind == PD_DICT) for (uint32_t k = 0; k < all->n; k++) if (all->a[2 * k].n == name->n && !memcmp(all->a[2 * k].s, name->s, name->n)) return pd_see(d->v, &all->a[2 * k + 1]); return &pd_none; }
static void pdr_inline(PdDraw *d, PdLex *l) {                         /* BI .. ID .. EI */
    PdV a[64], x, *o = (PdV *)pdm(&d->mem, sizeof *o); uint32_t n = 0; while (n < 62 && pdl_value(l, &x)) { if (pd_is(&x, "ID") && x.kind == PD_WORD) break; a[n++] = x; }
    if (l->at < l->n && pdl_white(l->p[l->at])) l->at++;
    const uint64_t from = l->at; uint64_t z = from;
    for (;; z++) {                                                    /* it ends where EI stands alone, and something that is no picture follows */
        z = pd_seek(l->p, l->n, z, "EI"); if (z == UINT64_MAX) { l->at = l->n; return; }
        if (z > from && !pdl_white(l->p[z - 1])) continue;
        if (z + 2 < l->n && !pdl_white(l->p[z + 2])) continue;
        int odd = 0; for (uint64_t k = z + 2; k < l->n && k < z + 12; k++) odd += l->p[k] > 126 || (l->p[k] < 32 && !pdl_white(l->p[k]));
        if (!odd) break;
    }
    o->kind = PD_STREAM; o->own = 1; o->n = n / 2; o->a = (PdV *)pdm(&d->mem, (n + 1) * sizeof *o); memcpy(o->a, a, n * sizeof *a); o->s = l->p + from; o->len = z - from; l->at = z + 2; pdi_show(d, o);
}
static void pdr_colour(PdDraw *d, PdColour *c, const PdV *a, uint32_t n) {      /* sc, scn */
    if (n && a[n - 1].kind == PD_NAME) { const PdV *p = pdr_named(d, "Pattern", &a[n - 1]); c->pattern = pd_dict(p) ? p : NULL; n--; } else c->pattern = NULL;
    for (uint32_t k = 0; k < n && k < 32; k++) c->c[k] = pd_num(&a[k], 0);
}
static void pdr_run(PdDraw *d, const uint8_t *p, uint64_t n) {
    VcolPdf *v = d->v; PdLex l = {p, n, 0, &d->mem, 0, 0}; PdV a[64]; uint32_t m = 0; const uint32_t floor = d->states; const PdV *x; d->path.n = 0; d->clipnext = 0;
#define PDR_IS(w) (o.n == sizeof(w) - 1 && !memcmp(o.s, w, sizeof(w) - 1))
    for (;;) {
        PdV o; if (d->too || !pdl_value(&l, &o)) break;
        if (o.kind != PD_WORD) { if (m == 64) { memmove(a, a + 1, 63 * sizeof *a); m = 63; } a[m++] = o; continue; }
        if (++d->ops > 20000000 || d->body.n + d->defs.n > 256u << 20) { d->too = 1; break; }
        double f[6] = {0}; for (uint32_t k = 0; k < m && k < 6; k++) f[k] = pd_num(&a[k], 0);
        PdState *s = d->s; const PdV *last = m ? &a[m - 1] : &pd_none; const char c = (char)o.s[0];
        if (o.n == 1) switch (c) {
        case 'q': if (d->states < 1000) (void)pdr_push(d); break;
        case 'Q': if (d->states > floor) pdr_pop(d); break;
        case 'm': if (m >= 2) pdp_op(d, 'M', f, 2); break;
        case 'l': if (m >= 2) pdp_op(d, d->path.n ? 'L' : 'M', f, 2); break;
        case 'c': if (m >= 6 && d->path.n) pdp_op(d, 'C', f, 6); break;
        case 'v': if (m >= 4 && d->path.n) { const double q[6] = {d->x, d->y, f[0], f[1], f[2], f[3]}; pdp_op(d, 'C', q, 6); } break;
        case 'y': if (m >= 4 && d->path.n) { const double q[6] = {f[0], f[1], f[2], f[3], f[2], f[3]}; pdp_op(d, 'C', q, 6); } break;
        case 'h': if (d->path.n) pdp_op(d, 'Z', f, 0); break;
        case 'S': pdw_paint(d, 0, 1, 0); break;
        case 's': if (d->path.n) pdp_op(d, 'Z', f, 0); pdw_paint(d, 0, 1, 0); break;
        case 'f': case 'F': pdw_paint(d, 1, 0, 0); break;
        case 'B': pdw_paint(d, 1, 1, 0); break;
        case 'b': if (d->path.n) pdp_op(d, 'Z', f, 0); pdw_paint(d, 1, 1, 0); break;
        case 'n': pdw_paint(d, 0, 0, 0); break;
        case 'W': d->clipnext = 1; break;
        case 'w': if (m) s->lw = fabs(f[0]); break;
        case 'J': if (f[0] >= 0 && f[0] < 3) s->cap = (int)f[0]; break;
        case 'j': if (f[0] >= 0 && f[0] < 3) s->join = (int)f[0]; break;
        case 'M': s->ml = f[0]; break;
        case 'd': if (m >= 2) pdr_dash(v, s, &a[0], f[1]); break;
        case 'g': case 'G': if (!d->plain) { PdColour *k = c == 'g' ? &s->fill : &s->line; pdc_first(k, &pdc_gray); k->c[0] = f[0]; } break;
        case 'k': case 'K': if (!d->plain) { PdColour *k = c == 'k' ? &s->fill : &s->line; pdc_first(k, &pdc_cmyk); memcpy(k->c, f, 4 * sizeof *f); } break;
        case '\'': pdt_line(d, 0, -s->tl); if (last->kind == PD_STR) pdt_show(d, last->s, last->n); break;
        case '"': if (m >= 3) { s->tw = f[0]; s->tc = f[1]; pdt_line(d, 0, -s->tl); if (last->kind == PD_STR) pdt_show(d, last->s, last->n); } break;
        default: break;
        }
        else if (PDR_IS("cm")) { if (m >= 6) pdx_mul(f, s->ctm, s->ctm); }
        else if (PDR_IS("re")) { if (m >= 4) { const double b[4] = {f[0], f[1], f[0] + f[2], f[1] + f[3]}; pdp_box(d, b); } }
        else if (PDR_IS("f*")) pdw_paint(d, 1, 0, 1); else if (PDR_IS("B*")) pdw_paint(d, 1, 1, 1); else if (PDR_IS("b*")) { if (d->path.n) pdp_op(d, 'Z', f, 0); pdw_paint(d, 1, 1, 1); }
        else if (PDR_IS("W*")) d->clipnext = 2;
        else if (PDR_IS("gs")) pdr_state(d, pdr_named(d, "ExtGState", last));
        else if (PDR_IS("rg") || PDR_IS("RG")) { if (!d->plain) { PdColour *k = c == 'r' ? &s->fill : &s->line; pdc_first(k, &pdc_rgbs); memcpy(k->c, f, 3 * sizeof *f); } }
        else if (PDR_IS("cs") || PDR_IS("CS")) { if (!d->plain) pdc_first(c == 'c' ? &s->fill : &s->line, pdc_space(v, &d->mem, last, d->res, 0)); }
        else if (PDR_IS("sc") || PDR_IS("scn")) { if (!d->plain) pdr_colour(d, &s->fill, a, m); } else if (PDR_IS("SC") || PDR_IS("SCN")) { if (!d->plain) pdr_colour(d, &s->line, a, m); }
        else if (PDR_IS("sh")) { x = pdr_named(d, "Shading", last); if (pd_dict(x) && !d->words) { const uint32_t id = pdw_shade(d, x, s->ctm); if (id) { pdw_group(d); vu_f(&d->body, "<rect width=\"%.6g\" height=\"%.6g\" fill=\"url(#p%u)\" fill-opacity=\"%.4g\"/>\n", d->w, d->h, id, s->fa); } } }
        else if (PDR_IS("Do")) { x = pdr_named(d, "XObject", last); if (pd_is(pd_get(v, x, "Subtype"), "Image")) pdi_show(d, x); else if (pd_is(pd_get(v, x, "Subtype"), "Form")) pdr_form(d, x); }
        else if (PDR_IS("BI")) pdr_inline(d, &l);
        else if (PDR_IS("BT")) { const double one[6] = {1, 0, 0, 1, 0, 0}; memcpy(d->tm, one, sizeof one); memcpy(d->tlm, one, sizeof one); }
        else if (PDR_IS("ET")) { if (d->clipped.n) { const uint32_t id = ++d->id; vu_f(&d->defs, "<clipPath id=\"c%u\"", id); if (s->clip) vu_f(&d->defs, " clip-path=\"url(#c%u)\"", s->clip); vu_s(&d->defs, ">"); pdw_add(&d->defs, &d->clipped); vu_s(&d->defs, "</clipPath>\n"); s->clip = id; } }
        else if (PDR_IS("Tf")) { if (m >= 2) { x = pdr_named(d, "Font", &a[m - 2]); s->font = pdf_font(v, x); s->size = pd_num(last, 0); } }
        else if (PDR_IS("Td")) pdt_line(d, f[0], f[1]); else if (PDR_IS("TD")) { s->tl = -f[1]; pdt_line(d, f[0], f[1]); } else if (PDR_IS("T*")) pdt_line(d, 0, -s->tl);
        else if (PDR_IS("Tm")) { if (m >= 6) { memcpy(d->tm, f, sizeof d->tm); memcpy(d->tlm, f, sizeof d->tlm); } }
        else if (PDR_IS("Tc")) s->tc = f[0]; else if (PDR_IS("Tw")) s->tw = f[0]; else if (PDR_IS("Tz")) s->tz = f[0] / 100; else if (PDR_IS("TL")) s->tl = f[0]; else if (PDR_IS("Ts")) s->rise = f[0]; else if (PDR_IS("Tr")) s->mode = f[0] >= 0 && f[0] < 8 ? (int)f[0] : 0;
        else if (PDR_IS("Tj")) { if (last->kind == PD_STR) pdt_show(d, last->s, last->n); }
        else if (PDR_IS("TJ")) { for (uint32_t k = 0; last->kind == PD_ARR && k < last->n; k++) { const PdV *e = &last->a[k]; if (e->kind == PD_STR) pdt_show(d, e->s, e->n); else { const double by = -pd_num(e, 0) / 1000 * d->s->size; const int down = d->s->font && d->s->font->down; const double t[6] = {1, 0, 0, 1, down ? 0 : by * d->s->tz, down ? by : 0}; pdx_mul(t, d->tm, d->tm); } } }
        else if (PDR_IS("d1")) d->plain = 1;                          /* this glyph takes the colour of the text */
        m = 0;
    }
    while (d->states > floor) pdr_pop(d);
}

/* ================================================================ a whole page */

static void pd_view(const PdPage *p, double m[6], double *w, double *h) {      /* from the page to what is shown: upper left is 0, 0 */
    const double *b = p->box, u = p->unit; const double t[4][6] = {{1, 0, 0, -1, -b[0], b[3]}, {0, 1, 1, 0, -b[1], -b[0]}, {-1, 0, 0, 1, b[2], -b[1]}, {0, -1, -1, 0, b[3], b[2]}}; for (int k = 0; k < 6; k++) m[k] = t[p->turn & 3][k] * u;
    *w = (p->turn & 1 ? b[3] - b[1] : b[2] - b[0]) * u; *h = (p->turn & 1 ? b[2] - b[0] : b[3] - b[1]) * u;
}
static void pd_note_looks(PdDraw *d, const PdV *an) {                 /* a note or field, as it says itself that it looks */
    VcolPdf *v = d->v; const int64_t flags = pd_int(pd_get(v, an, "F"), 0); const PdV *ap = pd_get(v, pd_get(v, an, "AP"), "N"), *as = pd_get(v, an, "AS"); double r[4], b[4], m[6] = {1, 0, 0, 1, 0, 0}; if ((flags & 0x22) || pd_is(pd_get(v, an, "Subtype"), "Popup")) return;
    if (ap->kind == PD_DICT) { const PdV *n = &pd_none; for (uint32_t k = 0; as->kind == PD_NAME && k < ap->n; k++) if (ap->a[2 * k].n == as->n && !memcmp(ap->a[2 * k].s, as->s, as->n)) n = pd_see(v, &ap->a[2 * k + 1]); ap = n; }
    if (ap->kind != PD_STREAM || pd_nums(v, pd_get(v, an, "Rect"), r, 4) < 4 || pd_nums(v, pd_get(v, ap, "BBox"), b, 4) < 4) return;
    pd_nums(v, pd_get(v, ap, "Matrix"), m, 6); double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30; for (int k = 0; k < 4; k++) { double x, y; pdx_at(m, b[k & 1 ? 2 : 0], b[k & 2 ? 3 : 1], &x, &y); x0 = fmin(x0, x); x1 = fmax(x1, x); y0 = fmin(y0, y); y1 = fmax(y1, y); }
    const double rx = fmin(r[0], r[2]), ry = fmin(r[1], r[3]), sx = x1 > x0 ? fabs(r[2] - r[0]) / (x1 - x0) : 1, sy = y1 > y0 ? fabs(r[3] - r[1]) / (y1 - y0) : 1, fit[6] = {sx, 0, 0, sy, rx - x0 * sx, ry - y0 * sy}; PdState *s = pdr_push(d); pdx_mul(fit, s->ctm, s->ctm); pdr_form(d, ap); pdr_pop(d);
}
static void pd_draw(VcolPdf *v, const PdPage *p, int words, PdDraw *d) {
    memset(d, 0, sizeof *d); d->v = v; d->words = words; d->res = p->res; PdState *s = (PdState *)edit_xcalloc(sizeof *s); d->s = s; pd_view(p, s->ctm, &d->w, &d->h); memcpy(d->base, s->ctm, sizeof d->base); s->lw = s->fa = s->la = s->tz = 1; s->ml = 10; pdc_first(&s->fill, &pdc_gray); pdc_first(&s->line, &pdc_gray);
    const PdV *c = pd_get(v, p->d, "Contents"), *an = pd_get(v, p->d, "Annots"); WJBuf all = {NULL, 0, 0};      /* several streams are one */
    for (uint32_t k = 0; k < (c->kind == PD_ARR ? c->n : 1); k++) { WJBuf t = {NULL, 0, 0}; if (!pd_data(v, c->kind == PD_ARR ? pd_at(v, c, k) : c, &t, NULL) && all.n + t.n < PD_UNPACKED) { wjb_put(&all, t.p, t.n); vu_s(&all, "\n"); } free(t.p); }
    (void)pdr_push(d); if (all.n) pdr_run(d, all.p, all.n);
    pdr_pop(d); for (uint32_t k = 0; an->kind == PD_ARR && k < an->n && !words; k++) pd_note_looks(d, pd_at(v, an, k));
    if (d->open) vu_s(&d->body, "</g>\n");
    d->open = 0; free(all.p);
}
static void pd_drawn(PdDraw *d) { while (d->s && d->s->up) pdr_pop(d); free(d->s); free(d->defs.p); free(d->body.p); free(d->path.p); free(d->clipped.p); free(d->ch); free(d->text.p); free(d->seen); pdm_free(&d->mem); }
