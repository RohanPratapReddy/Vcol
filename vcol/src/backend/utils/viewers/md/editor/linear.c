/* linear.c: the notation in which Word writes formulas in one line -> that of LaTeX: a/(b+c), x_(i+1)^2, √(n&x), ■(a&b@c&d). Part of vcol.c, through ../md.c
 *
 * Written after the public description of that notation (Unicode Technical Note 28). A whole formula at once, when somebody asks for it: nothing changes while a person types. */

typedef struct { const uint8_t *s; uint64_t n, at; int deep, grid, limits; const char *why; } MdlP;      /* limits: what was read last has its limits above and below */
#define MDL_DEEP 100

static const struct { const char *name; uint32_t c; } mdl_name[] = {{"sqrt", 0x221A}, {"cbrt", 0x221B}, {"qdrt", 0x221C}, {"matrix", 0x25A0}, {"eqarray", 0x2588}, {"cases", 0x24B8}, {"pmatrix", 0x24A8}, {"vmatrix", 0x24B1}, {"Vmatrix", 0x24A9}, {"of", 0x2592}, {"naryand", 0x2592}, {"below", 0x252C},
    {"above", 0x2534}, {"begin", 0x3016}, {"end", 0x3017}, {"atop", 0xA6}, {"choose", 0xA6}, {"over", '/'}, {"sdiv", 0x2044}, {"ldiv", 0x2215}, {"funcapply", 0x2061}, {"rect", 0x25AD}, {"overbar", 0xAF}, {"underbar", 0x2581}, {"overbrace", 0x23DE}, {"underbrace", 0x23DF}};
static const struct { uint32_t c; const char *name; } mdl_over[] = {{0xAF, "overline"}, {0x2581, "underline"}, {0x23DE, "overbrace"}, {0x23DF, "underbrace"}, {0x23B4, "overbracket"}, {0x23B5, "underbracket"}, {0x23DC, "overparen"}, {0x23DD, "underparen"}, {0x25AD, "boxed"}};
static const struct { uint32_t c; const char *name; } mdl_table[] = {{0x25A0, "matrix"}, {0x2588, "aligned"}, {0x24B8, "cases"}, {0x24A8, "pmatrix"}, {0x24B1, "vmatrix"}, {0x24A9, "Vmatrix"}};
static const struct { uint32_t c; const char *tex; } mdl_blank[] = {{0x2003, "\\quad "}, {0x2002, "\\enspace "}, {0x2005, "\\;"}, {0x2004, "\\;"}, {0x205F, "\\:"}, {0x2009, "\\,"}, {0x200A, "\\,"}, {0xA0, "\\ "}};
#define MDL_LOOK(t, x) size_t k = 0; while (k < sizeof t / sizeof *t && t[k].c != (x)) k++; if (k == sizeof t / sizeof *t) k = SIZE_MAX

/* the character here; the slanted letters that Word writes are the usual ones. -> 0 at the end */
static uint32_t mdl_peek(const MdlP *p, uint32_t *l) {
    static const uint16_t late[] = {0x2202, 0x3F5, 0x3D1, 0x3F0, 0x3D5, 0x3F1, 0x3D6}; uint32_t c = 0;
    *l = 0;
    if (p->at >= p->n) return 0;
    *l = (uint32_t)mdv_cp(p->s + p->at, p->n - p->at, &c);
    if (c >= 0x1D434 && c <= 0x1D44D) return c - 0x1D434 + 'A';
    if (c >= 0x1D44E && c <= 0x1D467) return c - 0x1D44E + 'a';
    if (c == 0x210E) return 'h';
    if (c >= 0x1D6E2 && c <= 0x1D71B) { const uint32_t k = c - 0x1D6E2; return k == 17 ? 0x398 : k < 25 ? 0x391 + k : k == 25 ? 0x2207 : k < 51 ? 0x3B1 + k - 26 : late[k - 51]; }
    return c == 0x2212 ? '-' : c == 0xB7 ? 0x22C5 : c;
}
static const MdmSign *mdl_sign_of(uint32_t c) { WJBuf b = {NULL, 0, 0}; mdv_put(&b, c); const MdmSign *g = c < 128 ? NULL : mdm_find(b.p, b.n, 1); free(b.p); return g; }
static void mdl_put(WJBuf *o, uint32_t c) {                           /* one character as LaTeX has it */
    const MdmSign *g = mdl_sign_of(c);
    if (g) { vu_s(o, "\\"); vu_s(o, g->name); vu_s(o, " "); return; }
    if (c == '\\') { vu_s(o, "\\backslash "); return; }
    if (c == '~') { vu_s(o, "\\sim "); return; }
    if (c == '^') { vu_s(o, "\\text{^}"); return; }
    if (c < 128 && c && strchr("#$%&_{}", (int)c)) vu_s(o, "\\");
    mdv_put(o, c);
}
static int mdl_opens(uint32_t c) { return c == '(' || c == '[' || c == '{' || c == 0x27E8 || c == 0x230A || c == 0x2308 || c == 0x27E6; }
static int mdl_closes(uint32_t c) { return c == ')' || c == ']' || c == '}' || c == 0x27E9 || c == 0x230B || c == 0x2309 || c == 0x27E7 || c == 0x3017; }
static int mdl_stop(const MdlP *p) { uint32_t l; const uint32_t c = mdl_peek(p, &l); return !l || mdl_closes(c) || c == 0xA6 || (p->grid && (c == '&' || c == '@')); }
static void mdl_skip(MdlP *p) { while (p->at < p->n && mdm_blank(p->s[p->at])) p->at++; }
static void mdl_group(WJBuf *o, const WJBuf *b) { vu_s(o, "{"); if (b->n) wjb_put(o, b->p, b->n); vu_s(o, "}"); }
static int mdl_accent(uint32_t c) {                                   /* a sign that is put over the letter before it; -1: it is none */
    if (c < 0x300 || (c > 0x36F && c < 0x20D0) || c > 0x20FF) return -1;
    WJBuf b = {NULL, 0, 0}; int r = -1; mdv_put(&b, c);
    for (size_t k = 0; r < 0 && k < sizeof mdm_accent / sizeof *mdm_accent; k++) if (!mdm_order(b.p, b.n, mdm_accent[k].over)) r = (int)k;
    free(b.p); return r;
}
static uint32_t mdl_raised(uint32_t c, const char *map) {             /* ² -> 2. 0: it is no such sign */
    const uint8_t *s = (const uint8_t *)map; const uint64_t n = strlen(map);
    for (uint64_t k = 0; k < n && c > 127;) { uint32_t a = 0, b = 0; k += mdv_cp(s + k, n - k, &a); k += mdv_cp(s + k, n - k, &b); if (b == c && (a < 0x2030 || a == 0x2212)) return a; }
    return 0;
}
static void mdl_row(MdlP *p, WJBuf *o);
static int mdl_prim(MdlP *p, WJBuf *o, WJBuf *bare);

static void mdl_cells(MdlP *p, const char *name, WJBuf *o) {          /* behind the bracket: a&b@c&d) */
    const int grid = p->grid; uint32_t l;
    p->grid = 1; vu_s(o, "\\begin{"); vu_s(o, name); vu_s(o, "}");
    for (;;) {
        mdl_row(p, o);
        const uint32_t c = mdl_peek(p, &l);
        p->at += l;
        if (c == '&') vu_s(o, "&"); else if (c == '@') vu_s(o, "\\\\"); else if (c == 0xA6) mdl_put(o, c); else { if (!l) p->why = "a ) is missing"; break; }
    }
    p->grid = grid; vu_s(o, "\\end{"); vu_s(o, name); vu_s(o, "}");
}
static void mdl_bare(MdlP *p, WJBuf *o) {                             /* the next piece; the brackets around it were only there to hold it together */
    WJBuf a = {NULL, 0, 0}, b = {NULL, 0, 0};
    mdl_skip(p);
    if (!mdl_stop(p)) { const int in = mdl_prim(p, &a, &b); const WJBuf *w = in ? &b : &a; if (w->n) wjb_put(o, w->p, w->n); }
    free(a.p); free(b.p);
}
static void mdl_script(MdlP *p, uint32_t sign, WJBuf *o) {            /* what stands behind _ or ^ : -1, and a_b_c is a_(b_c) */
    uint32_t l, c; WJBuf b = {NULL, 0, 0};
    mdl_skip(p); c = mdl_peek(p, &l);
    if (c == '-' || c == '+') { mdl_put(o, c); p->at += l; }
    mdl_bare(p, o);
    c = mdl_peek(p, &l);
    if (l && c == sign && (c == '_' || c == '^') && p->deep < MDL_DEEP) { p->at += l; p->deep++; mdl_script(p, sign, &b); p->deep--; mdv_put(o, c); mdl_group(o, &b); free(b.p); }
}
static void mdl_brackets(MdlP *p, uint32_t open, WJBuf *o, WJBuf *bare, int *plain) {      /* behind the opening one */
    const int grid = p->grid; WJBuf in = {NULL, 0, 0}, low = {NULL, 0, 0}; uint32_t l;
    p->grid = 0; mdl_row(p, &in);
    uint32_t c = mdl_peek(p, &l); int two = 0;
    while (l && c == 0xA6) { p->at += l; if (two) mdl_put(&low, c); two = 1; mdl_row(p, &low); c = mdl_peek(p, &l); }
    p->grid = grid; p->at += l;
    if (two && open == '(' && c == ')') { vu_s(o, "\\binom"); mdl_group(o, &in); mdl_group(o, &low); }
    else {
        if (two) { WJBuf s = {NULL, 0, 0}; vu_s(&s, "\\substack{"); if (in.n) wjb_put(&s, in.p, in.n); vu_s(&s, "\\\\"); if (low.n) wjb_put(&s, low.p, low.n); vu_s(&s, "}"); free(in.p); in = s; }
        if (open == 0x3016) mdl_group(o, &in);
        else {
            if (!l) p->why = "a bracket is not closed";
            vu_s(o, l ? "\\left" : ""); mdl_put(o, open); if (in.n) wjb_put(o, in.p, in.n);
            if (l) { vu_s(o, "\\right"); if (c == 0x3017) vu_s(o, "."); else mdl_put(o, c); }
        }
        if ((open == '(' && c == ')') || open == 0x3016) { if (in.n) wjb_put(bare, in.p, in.n); *plain = 1; }
    }
    free(in.p); free(low.p);
}
static void mdl_run(MdlP *p, WJBuf *o) {                              /* letters and digits that belong together: 2ab; or the name of a function */
    uint32_t l; uint64_t z = p->at; int any = 0;
    while (z < p->n && mdm_alpha(p->s[z])) z++;
    if (z > p->at) { const MdmSign *g = mdm_find(p->s + p->at, z - p->at, 0); if (g && (g->kind == 'f' || g->kind == 'l') && !strcmp(g->name, g->c)) { p->limits = g->kind == 'l'; vu_s(o, "\\"); vu_s(o, g->name); vu_s(o, " "); p->at = z; return; } }
    for (;; any = 1) {
        const uint32_t c = mdl_peek(p, &l); uint32_t m; MdlP q = *p; const MdmSign *g = c > 127 ? mdl_sign_of(c) : NULL;
        const int dot = any && (c == '.' || c == ',') && mdm_digit(p->s[p->at - 1]) && p->at + 1 < p->n && mdm_digit(p->s[p->at + 1]);
        if (!l || !(dot || (c < 128 && mdv_alnum((uint8_t)c)) || (g && g->kind == 'a' && c != 0x2032) || (c >= 0xC0 && c < 0x2000 && !g && c != 0xD7 && c != 0xF7 && mdl_accent(c) < 0))) return;
        q.at += l;
        const int marked = mdl_accent(mdl_peek(&q, &m)) >= 0;         /* the sign above belongs to one letter only */
        if (marked && any) return;
        mdl_put(o, c); p->at += l;
        if (marked) return;
    }
}
/* one piece into o. -> 1: it was held together by ( ), and `bare` is what stands in them */
static int mdl_prim(MdlP *p, WJBuf *o, WJBuf *bare) {
    uint32_t l, c = mdl_peek(p, &l); WJBuf a = {NULL, 0, 0}; int plain = 0; const uint64_t from = p->at;
    p->limits = 0;
    if (p->deep >= MDL_DEEP) { p->why = "too many pieces in each other"; p->at = p->n; return 0; }
    p->deep++;
    if (c == '\\') {
        uint64_t z = p->at + 1; uint32_t d = 0;
        while (z < p->n && mdm_alpha(p->s[z])) z++;
        const uint8_t *w = p->s + p->at + 1; const uint64_t m = z - p->at - 1;
        if (!m) { p->at++; c = mdl_peek(p, &l); mdl_put(o, l ? c : '\\'); p->at += l; p->deep--; return 0; }      /* \( is just that sign */
        for (size_t k = 0; !d && k < sizeof mdl_name / sizeof *mdl_name; k++) if (mdm_is(w, m, mdl_name[k].name)) d = mdl_name[k].c;
        p->at = z;
        if (!d) { const MdmSign *g = mdm_find(w, m, 0); p->limits = g && (g->kind == 'l' || g->kind == 'b'); vu_s(o, "\\"); wjb_put(o, w, m); vu_s(o, " "); p->deep--; return 0; }
        c = d; l = 0;                                                 /* it is used up already */
        if (c == '/' || c == 0x2044 || c == 0x2215 || c == 0x252C || c == 0x2534 || c == 0xA6 || c == 0x3017) { p->why = "nothing stands before a sign that needs it"; p->deep--; return 0; }
    }
    if (mdl_opens(c) || c == 0x3016) { p->at += l; mdl_brackets(p, c, o, bare, &plain); p->deep--; return plain; }
    if (c >= 0x221A && c <= 0x221C) {
        uint32_t m; p->at += l; mdl_skip(p);
        vu_s(o, "\\sqrt"); if (c != 0x221A) vu_s(o, c == 0x221B ? "[3]" : "[4]");
        if (mdl_peek(p, &m) == '(' && c == 0x221A) {                  /* √(n&x) */
            const int grid = p->grid; WJBuf b = {NULL, 0, 0};
            p->at += m; p->grid = 1; mdl_row(p, &a);
            while (mdl_peek(p, &m) == '&') { p->at += m; if (b.n) mdl_put(&b, '&'); mdl_row(p, &b); }
            while (m && !mdl_closes(mdl_peek(p, &m))) { mdl_put(b.n ? &b : &a, mdl_peek(p, &m)); p->at += m; mdl_row(p, b.n ? &b : &a); }      /* @ and ¦ have no meaning here */
            p->grid = grid; if (!m) p->why = "a ) is missing";
            p->at += m; if (b.n) { vu_s(o, "[{"); wjb_put(o, a.p, a.n); vu_s(o, "}]"); }
            mdl_group(o, b.n ? &b : &a); free(b.p);
        } else { mdl_bare(p, &a); mdl_group(o, &a); }
        free(a.p); p->deep--; return 0;
    }
    { MDL_LOOK(mdl_table, c); if (k != SIZE_MAX) { uint32_t m; p->at += l; mdl_skip(p); if (mdl_peek(p, &m) == '(') { p->at += m; mdl_cells(p, mdl_table[k].name, o); } else mdl_put(o, c); p->deep--; return 0; } }
    { MDL_LOOK(mdl_over, c); if (k != SIZE_MAX) { p->at += l; mdl_bare(p, &a); vu_s(o, "\\"); vu_s(o, mdl_over[k].name); mdl_group(o, &a); free(a.p); p->limits = c == 0x23DE || c == 0x23DF; p->deep--; return 0; } }
    { MDL_LOOK(mdl_blank, c); if (k != SIZE_MAX) { vu_s(o, mdl_blank[k].tex); p->at += l; p->deep--; return 0; } }
    if (c == '"') {
        const uint8_t *e = (const uint8_t *)memchr(p->s + p->at + 1, '"', (size_t)(p->n - p->at - 1)); const uint64_t z = e ? (uint64_t)(e - p->s) : p->n;
        vu_s(o, "\\text{");
        for (uint64_t k = p->at + 1; k < z; k++) if (p->s[k] == '\\') vu_s(o, "/"); else { if (strchr("{}$%#&_", p->s[k])) vu_s(o, "\\"); wjb_put(o, p->s + k, 1); }
        vu_s(o, "}"); p->at = e ? z + 1 : z; if (!e) p->why = "a \" is missing";
        p->deep--; return 0;
    }
    if (c == 0x2592 || c == 0x2061 || c == 0x2062 || c == 0x2063 || c == 0x2064 || c == 0x200B || c == 0x251C || c == 0x2524) { p->at += l; p->deep--; return 0; }      /* they only say what belongs to what */
    if (l) mdl_run(p, o);
    if (p->at == from) { const MdmSign *g = mdl_sign_of(c); p->limits = g && g->kind == 'b'; mdl_put(o, c); p->at += l; }
    p->deep--; return plain;
}
/* a piece with all that hangs on it. -> as mdl_prim */
static int mdl_item(MdlP *p, WJBuf *o, WJBuf *bare) {
    static const char *const map[] = {mdm_down, mdm_up}; WJBuf base = {NULL, 0, 0}, s[2] = {{NULL, 0, 0}, {NULL, 0, 0}}; uint32_t l, c;
    if (mdl_stop(p)) return 0;
    int plain = mdl_prim(p, &base, bare); const int limits = p->limits;
    for (int k; (k = mdl_accent(mdl_peek(p, &l))) >= 0; plain = 0) { WJBuf b = {NULL, 0, 0}; p->at += l; vu_s(&b, "\\"); vu_s(&b, mdm_accent[k].name); mdl_group(&b, &base); free(base.p); base = b; }
    for (;;) {
        c = mdl_peek(p, &l);
        if (c == '\'' || (c >= 0x2032 && c <= 0x2034)) { for (uint32_t k = c == '\'' ? 1 : c - 0x2031; k; k--) vu_s(&base, "'"); p->at += l; plain = 0; }
        else if ((c == '_' || c == '^') && !s[c == '^'].n) { p->at += l; plain = 0; mdl_script(p, c, &s[c == '^']); if (!s[c == '^'].n) vu_s(&s[c == '^'], " "); }
        else if (c == 0x252C || c == 0x2534) {
            const int up = c == 0x2534; WJBuf in = {NULL, 0, 0};
            p->at += l; plain = 0; mdl_script(p, c, &in);
            if (limits && !s[up].n) s[up] = in;
            else { WJBuf b = {NULL, 0, 0}; vu_s(&b, up ? "\\overset" : "\\underset"); mdl_group(&b, &in); mdl_group(&b, &base); free(base.p); free(in.p); base = b; }
        } else {                                                      /* x² */
            int k = 0;
            while (k < 2 && (s[k].n || !l || !mdl_raised(c, map[k]))) k++;
            if (k == 2) break;
            for (uint32_t r; l && (r = mdl_raised(c, map[k])); c = mdl_peek(p, &l)) { mdl_put(&s[k], r == 0x2212 ? '-' : r); p->at += l; }
            plain = 0;
        }
    }
    if (base.n) wjb_put(o, base.p, base.n);
    for (int k = 0; k < 2; k++) if (s[k].n) { vu_s(o, k ? "^" : "_"); mdl_group(o, &s[k]); }
    free(base.p); free(s[0].p); free(s[1].p); return plain;
}
static void mdl_row(MdlP *p, WJBuf *o) {
    for (;;) {
        WJBuf a = {NULL, 0, 0}, b = {NULL, 0, 0}; uint32_t l, c;
        mdl_skip(p);
        if (mdl_stop(p)) return;
        int plain = mdl_item(p, &a, &b);
        while ((c = mdl_peek(p, &l)) == '/' || c == 0x2215 || c == 0x2044 || (c == '\\' && p->n - p->at > 5 && !memcmp(p->s + p->at, "\\over", 5) && !mdm_alpha(p->s[p->at + 5]))) {
            WJBuf d = {NULL, 0, 0}, e = {NULL, 0, 0}, r = {NULL, 0, 0};
            p->at += c == '\\' ? 5 : l; mdl_skip(p);
            const int in = mdl_item(p, &d, &e);
            vu_s(&r, c == 0x2044 ? "\\sfrac" : "\\frac"); mdl_group(&r, plain ? &b : &a); mdl_group(&r, in ? &e : &d);
            free(a.p); free(d.p); free(e.p); a = r; plain = 0;
        }
        if (a.n) wjb_put(o, a.p, a.n);
        free(a.p); free(b.p);
    }
}
/* -> what is wrong with it, NULL: nothing. s: valid UTF-8 */
static const char *mdl_tex(const uint8_t *s, uint64_t n, WJBuf *o) {
    MdlP p; memset(&p, 0, sizeof p); p.s = s; p.n = n;
    if (n > MDM_ROOM) return "it is too long";
    while (p.at < n) { uint32_t l; mdl_row(&p, o); const uint32_t c = mdl_peek(&p, &l); if (l) { if (c != 0x3017) mdl_put(o, c); p.at += l; if (!p.why) p.why = "a bracket is closed that was not opened"; } }
    while (o->n && o->p[o->n - 1] == ' ' && !(o->n > 1 && o->p[o->n - 2] == '\\')) o->n--;
    return p.why;
}
