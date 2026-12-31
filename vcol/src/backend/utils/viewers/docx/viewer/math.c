/* math.c: the formulas of Word (OMML) in the notation of LaTeX, and back. Part of vcol.c, through ../docx.c. Reading and drawing LaTeX is the work of ../../md/viewer/math.c */

static const struct { const char *sign, *tex; } dxm_large[] = {{"∑", "\\sum"}, {"∏", "\\prod"}, {"∐", "\\coprod"}, {"∫", "\\int"}, {"∬", "\\iint"}, {"∭", "\\iiint"}, {"∮", "\\oint"}, {"∯", "\\oiint"}, {"⋃", "\\bigcup"}, {"⋂", "\\bigcap"}, {"⋁", "\\bigvee"}, {"⋀", "\\bigwedge"}, {"⨁", "\\bigoplus"}, {"⨂", "\\bigotimes"}};
static const struct { const char *sign, *tex; } dxm_accent[] = {{"\xCC\x82", "\\hat"}, {"\xCC\x83", "\\tilde"}, {"\xCC\x84", "\\bar"}, {"\xCC\x85", "\\overline"}, {"\xCC\x87", "\\dot"}, {"\xCC\x88", "\\ddot"}, {"\xE2\x83\x97", "\\vec"}, {"\xCC\x8C", "\\check"}, {"\xCC\x86", "\\breve"}, {"\xCC\x81", "\\acute"}, {"\xCC\x80", "\\grave"}};
static const char *const dxm_known[] = {"sin", "cos", "tan", "cot", "sec", "csc", "sinh", "cosh", "tanh", "arcsin", "arccos", "arctan", "log", "ln", "lg", "exp", "lim", "min", "max", "sup", "inf", "det", "dim", "gcd", "ker", "arg"};
static void dxm_tex(const DxxTree *t, uint32_t x, int deep, WJBuf *o);
static void dxm_in(const DxxTree *t, uint32_t x, const char *child, int deep, WJBuf *o) { const uint32_t k = dxx_child(t, x, child); vu_s(o, "{"); if (k) dxm_tex(t, k, deep + 1, o); vu_s(o, "}"); }
static char *dxm_prop(const DxxTree *t, uint32_t x, const char *props, const char *name, const char *none) {      /* the sign a part is drawn with. free() it */
    const uint32_t p = dxx_path(t, x, props, name); char *v = p ? dxx_attr(t, p, "val") : NULL; return p && v ? v : p && !v ? vu_dup("", 0) : vu_dup(none, strlen(none));
}
static void dxm_signs(const uint8_t *p, uint64_t n, WJBuf *o) {
    for (uint64_t k = 0; k < n;) {
        uint32_t c = 0; const uint64_t l = mdv_cp(p + k, n - k, &c);
        if (c == '\\') vu_s(o, "\\backslash "); else if (c < 128 && strchr("#$%&_{}", (int)c) && c) { vu_s(o, "\\"); wjb_put(o, p + k, 1); } else if (c == '^') vu_s(o, "\\hat{}"); else if (c == '~') vu_s(o, "\\sim "); else if (c >= 0x2061 && c <= 0x2064) {} else wjb_put(o, p + k, l);
        k += l;
    }
}
static void dxm_bracket(const char *s, int right, WJBuf *o) { vu_s(o, right ? "\\right" : "\\left"); if (!*s) vu_s(o, "."); else if (!strcmp(s, "{") || !strcmp(s, "}")) { vu_s(o, "\\"); vu_s(o, s); } else if (!strcmp(s, "‖")) vu_s(o, "\\|"); else vu_s(o, s); vu_s(o, " "); }
static void dxm_one(const DxxTree *t, uint32_t k, int deep, WJBuf *o) {
    if (deep > 60) return;
    if (dxx_is(t, k, "r")) {
        const uint32_t pr = dxx_child(t, k, "rPr"), nor = pr ? dxx_child(t, pr, "nor") : 0; const char *sty = pr && dxx_child(t, pr, "sty") ? (dxx_says(t, dxx_child(t, pr, "sty"), "val", "b") ? "\\mathbf{" : dxx_says(t, dxx_child(t, pr, "sty"), "val", "bi") ? "\\boldsymbol{" : NULL) : NULL; WJBuf w = {NULL, 0, 0};
        for (uint32_t c = t->x[k].first; c; c = t->x[c].next) if (dxx_is(t, c, "t")) dxx_words(t, c, &w);
        if (w.n) { if (nor && dxx_on(t, nor)) { vu_s(o, "\\text{"); wjb_put(o, w.p, w.n); vu_s(o, "}"); } else { if (sty) vu_s(o, sty); dxm_signs(w.p, w.n, o); if (sty) vu_s(o, "}"); } }
        free(w.p); return;
    }
    if (dxx_is(t, k, "f")) {
        char *how = dxm_prop(t, k, "fPr", "type", "bar");
        if (!strcmp(how, "lin")) { dxm_in(t, k, "num", deep, o); vu_s(o, "/"); dxm_in(t, k, "den", deep, o); }
        else if (!strcmp(how, "noBar")) { vu_s(o, "{"); dxm_in(t, k, "num", deep, o); vu_s(o, "\\atop "); dxm_in(t, k, "den", deep, o); vu_s(o, "}"); }
        else { vu_s(o, !strcmp(how, "skw") ? "\\sfrac" : "\\frac"); dxm_in(t, k, "num", deep, o); dxm_in(t, k, "den", deep, o); }
        free(how); return;
    }
    if (dxx_is(t, k, "sSup") || dxx_is(t, k, "sSub") || dxx_is(t, k, "sSubSup")) { dxm_in(t, k, "e", deep, o); if (dxx_child(t, k, "sub")) { vu_s(o, "_"); dxm_in(t, k, "sub", deep, o); } if (dxx_child(t, k, "sup")) { vu_s(o, "^"); dxm_in(t, k, "sup", deep, o); } return; }
    if (dxx_is(t, k, "sPre")) { vu_s(o, "{}_"); dxm_in(t, k, "sub", deep, o); vu_s(o, "^"); dxm_in(t, k, "sup", deep, o); dxm_in(t, k, "e", deep, o); return; }
    if (dxx_is(t, k, "rad")) { const uint32_t d = dxx_child(t, k, "deg"), hide = dxx_path(t, k, "radPr", "degHide"); vu_s(o, "\\sqrt"); if (d && t->x[d].first && !(hide && dxx_on(t, hide))) { vu_s(o, "["); dxm_tex(t, d, deep + 1, o); vu_s(o, "]"); } dxm_in(t, k, "e", deep, o); return; }
    if (dxx_is(t, k, "nary")) {
        char *c = dxm_prop(t, k, "naryPr", "chr", "∫"); const uint32_t h1 = dxx_path(t, k, "naryPr", "subHide"), h2 = dxx_path(t, k, "naryPr", "supHide"); size_t i = 0;
        while (i < sizeof dxm_large / sizeof *dxm_large && strcmp(c, dxm_large[i].sign)) i++;
        if (i < sizeof dxm_large / sizeof *dxm_large) vu_s(o, dxm_large[i].tex); else dxm_signs((const uint8_t *)c, strlen(c), o);
        if (!(h1 && dxx_on(t, h1))) { vu_s(o, "_"); dxm_in(t, k, "sub", deep, o); }
        if (!(h2 && dxx_on(t, h2))) { vu_s(o, "^"); dxm_in(t, k, "sup", deep, o); }
        dxm_in(t, k, "e", deep, o); free(c); return;
    }
    if (dxx_is(t, k, "d")) {
        char *a = dxm_prop(t, k, "dPr", "begChr", "("), *z = dxm_prop(t, k, "dPr", "endChr", ")"), *m = dxm_prop(t, k, "dPr", "sepChr", "|"); int any = 0;
        dxm_bracket(a, 0, o); for (uint32_t c = t->x[k].first; c; c = t->x[c].next) if (dxx_is(t, c, "e")) { if (any++) dxm_signs((const uint8_t *)m, strlen(m), o); dxm_tex(t, c, deep + 1, o); }
        dxm_bracket(z, 1, o); free(a); free(z); free(m); return;
    }
    if (dxx_is(t, k, "func")) {
        WJBuf w = {NULL, 0, 0}; const uint32_t f = dxx_child(t, k, "fName"); size_t i = 0, n;
        if (f) dxm_tex(t, f, deep + 1, &w);
        for (n = 0; n < w.n && mdm_alpha(w.p[n]); n++) {}
        while (i < sizeof dxm_known / sizeof *dxm_known && !(strlen(dxm_known[i]) == n && !memcmp(dxm_known[i], w.p, n))) i++;
        if (n && i < sizeof dxm_known / sizeof *dxm_known) { vu_s(o, "\\"); wjb_put(o, w.p, w.n); vu_s(o, " "); } else if (n && n == w.n) { vu_s(o, "\\operatorname{"); wjb_put(o, w.p, w.n); vu_s(o, "}"); } else if (w.n) wjb_put(o, w.p, w.n);
        dxm_in(t, k, "e", deep, o); free(w.p); return;
    }
    if (dxx_is(t, k, "limLow") || dxx_is(t, k, "limUpp")) {
        const int low = dxx_is(t, k, "limLow"); WJBuf w = {NULL, 0, 0}; const uint32_t e = dxx_child(t, k, "e"); size_t i = 0;
        if (e) dxm_tex(t, e, deep + 1, &w);
        while (i < sizeof dxm_known / sizeof *dxm_known && !(strlen(dxm_known[i]) == w.n && !memcmp(dxm_known[i], w.p, (size_t)w.n))) i++;
        if (w.n && i < sizeof dxm_known / sizeof *dxm_known) { vu_s(o, "\\"); wjb_put(o, w.p, w.n); vu_s(o, low ? "_" : "^"); dxm_in(t, k, "lim", deep, o); }
        else { vu_s(o, low ? "\\underset" : "\\overset"); dxm_in(t, k, "lim", deep, o); vu_s(o, "{"); if (w.n) wjb_put(o, w.p, w.n); vu_s(o, "}"); }
        free(w.p); return;
    }
    if (dxx_is(t, k, "acc")) {
        char *c = dxm_prop(t, k, "accPr", "chr", "\xCC\x82"); size_t i = 0;
        while (i < sizeof dxm_accent / sizeof *dxm_accent && strcmp(c, dxm_accent[i].sign)) i++;
        vu_s(o, i < sizeof dxm_accent / sizeof *dxm_accent ? dxm_accent[i].tex : "\\hat"); dxm_in(t, k, "e", deep, o); free(c); return;
    }
    if (dxx_is(t, k, "bar")) { char *p = dxm_prop(t, k, "barPr", "pos", "bot"); vu_s(o, !strcmp(p, "top") ? "\\overline" : "\\underline"); dxm_in(t, k, "e", deep, o); free(p); return; }
    if (dxx_is(t, k, "groupChr")) { char *p = dxm_prop(t, k, "groupChrPr", "pos", "bot"); vu_s(o, !strcmp(p, "top") ? "\\overbrace" : "\\underbrace"); dxm_in(t, k, "e", deep, o); free(p); return; }
    if (dxx_is(t, k, "borderBox")) { vu_s(o, "\\boxed"); dxm_in(t, k, "e", deep, o); return; }
    if (dxx_is(t, k, "m") || dxx_is(t, k, "eqArr")) {
        const int grid = dxx_is(t, k, "m"); int row = 0;
        vu_s(o, grid ? "\\begin{matrix}" : "\\begin{aligned}");
        for (uint32_t r = t->x[k].first; r; r = t->x[r].next) {
            if (!dxx_is(t, r, grid ? "mr" : "e")) continue;
            if (row++) vu_s(o, " \\\\ ");
            if (!grid) { dxm_tex(t, r, deep + 1, o); continue; }
            int col = 0; for (uint32_t c = t->x[r].first; c; c = t->x[c].next) if (dxx_is(t, c, "e")) { if (col++) vu_s(o, " & "); dxm_tex(t, c, deep + 1, o); }
        }
        vu_s(o, grid ? "\\end{matrix}" : "\\end{aligned}"); return;
    }
    if (dxx_is(t, k, "box") || dxx_is(t, k, "phant")) { dxm_in(t, k, "e", deep, o); return; }
    if (dxx_is(t, k, "oMath") || dxx_is(t, k, "ins")) dxm_tex(t, k, deep + 1, o);
}
static void dxm_tex(const DxxTree *t, uint32_t x, int deep, WJBuf *o) { for (uint32_t k = t->x[x].first; k; k = t->x[k].next) if (t->x[k].nm) dxm_one(t, k, deep, o); }

/* ---------------------------------------------------------------- the tree of a formula in LaTeX -> OMML */

static void dxm_out(const MdmTree *t, uint32_t x, WJBuf *o);
static void dxm_e(const MdmTree *t, uint32_t x, const char *name, WJBuf *o) { vu_f(o, "<m:%s>", name); if (x && t->node[x].kind != MDM_NONE) dxm_out(t, x, o); vu_f(o, "</m:%s>", name); }
static void dxm_run(const MdmTree *t, const MdmNode *a, const char *props, WJBuf *o) { if (!a->n) return; vu_s(o, "<m:r>"); vu_s(o, props); vu_s(o, "<m:t xml:space=\"preserve\">"); dxx_text(o, t->text.p + a->at, a->n); vu_s(o, "</m:t></m:r>"); }
static void dxm_chr(const MdmTree *t, uint32_t x, const char *name, WJBuf *o) { const MdmNode *a = &t->node[x]; vu_f(o, "<m:%s m:val=\"", name); if (a->kind != MDM_NONE && a->n) dxx_text(o, t->text.p + a->at, a->n); vu_s(o, "\"/>"); }
static int dxm_is_large(const MdmTree *t, uint32_t x) { return t->node[x].kind == MDM_OP && t->node[x].a & MDM_O_LARGE; }
static uint32_t dxm_out_one(const MdmTree *t, uint32_t x, WJBuf *o) {      /* -> the node behind what was written: a sum takes what follows it */
    const MdmNode *a = &t->node[x]; const uint32_t one = a->first, two = one ? t->node[one].next : 0, three = two ? t->node[two].next : 0, next = a->next;
    if (dxm_is_large(t, x) || (a->kind == MDM_SCRIPT && one && dxm_is_large(t, one))) {
        const int bare = a->kind != MDM_SCRIPT, sub = !bare && two && t->node[two].kind != MDM_NONE, sup = !bare && three && t->node[three].kind != MDM_NONE;
        vu_s(o, "<m:nary><m:naryPr>"); dxm_chr(t, bare ? x : one, "chr", o); vu_s(o, a->a && !bare ? "<m:limLoc m:val=\"undOvr\"/>" : "<m:limLoc m:val=\"subSup\"/>"); if (!sub) vu_s(o, "<m:subHide m:val=\"1\"/>"); if (!sup) vu_s(o, "<m:supHide m:val=\"1\"/>"); vu_s(o, "</m:naryPr>");
        dxm_e(t, sub ? two : 0, "sub", o); dxm_e(t, sup ? three : 0, "sup", o); vu_s(o, "<m:e>"); const uint32_t behind = next ? dxm_out_one(t, next, o) : 0; vu_s(o, "</m:e></m:nary>"); return behind;
    }
    switch (a->kind) {
    case MDM_SYM: dxm_run(t, a, a->a ? "<m:rPr><m:sty m:val=\"p\"/></m:rPr>" : "", o); break;
    case MDM_NUM: case MDM_OP: dxm_run(t, a, "", o); break;
    case MDM_TEXT: dxm_run(t, a, "<m:rPr><m:nor/></m:rPr>", o); break;
    case MDM_BAD: dxm_run(t, a, "<m:rPr><m:nor/></m:rPr>", o); break;
    case MDM_FN: dxm_run(t, a, "<m:rPr><m:sty m:val=\"p\"/></m:rPr>", o); break;
    case MDM_SPACE: vu_s(o, "<m:r><m:t xml:space=\"preserve\"> </m:t></m:r>"); break;
    case MDM_FRAC: vu_s(o, "<m:f>"); if (a->a) vu_s(o, a->a == 1 ? "<m:fPr><m:type m:val=\"noBar\"/></m:fPr>" : "<m:fPr><m:type m:val=\"skw\"/></m:fPr>"); dxm_e(t, one, "num", o); dxm_e(t, two, "den", o); vu_s(o, "</m:f>"); break;
    case MDM_ROOT: { const int deg = two && t->node[two].kind != MDM_NONE; vu_s(o, deg ? "<m:rad>" : "<m:rad><m:radPr><m:degHide m:val=\"1\"/></m:radPr>"); dxm_e(t, deg ? two : 0, "deg", o); dxm_e(t, one, "e", o); vu_s(o, "</m:rad>"); break; }
    case MDM_SCRIPT: {
        const int sub = two && t->node[two].kind != MDM_NONE, sup = three && t->node[three].kind != MDM_NONE;
        if (a->a) { if (sup) vu_s(o, "<m:limUpp><m:e>"); if (sub) vu_s(o, "<m:limLow>"); if (sub) dxm_e(t, one, "e", o); else dxm_out(t, one, o); if (sub) { dxm_e(t, two, "lim", o); vu_s(o, "</m:limLow>"); } if (sup) { vu_s(o, "</m:e>"); dxm_e(t, three, "lim", o); vu_s(o, "</m:limUpp>"); } break; }
        const char *k = sub && sup ? "sSubSup" : sub ? "sSub" : "sSup"; vu_f(o, "<m:%s>", k); dxm_e(t, one, "e", o); if (sub) dxm_e(t, two, "sub", o); if (sup || !sub) dxm_e(t, three, "sup", o); vu_f(o, "</m:%s>", k); break;
    }
    case MDM_MULTI: {                                                 /* pairs of indices, one after the other; behind PRE those before the base */
        uint32_t k = two, pre = 0, n = 0; for (uint32_t i = two; i; i = t->node[i].next) if (t->node[i].kind == MDM_PRE) pre = i;
        if (pre && t->node[pre].next) { vu_s(o, "<m:sPre>"); dxm_e(t, t->node[pre].next, "sub", o); dxm_e(t, t->node[t->node[pre].next].next, "sup", o); vu_s(o, "<m:e>"); }
        for (uint32_t i = two; i && i != pre; i = t->node[t->node[i].next].next) n++;
        for (uint32_t i = 0; i < n; i++) vu_s(o, "<m:sSubSup><m:e>");
        dxm_out(t, one, o);
        for (uint32_t i = 0; i < n; i++, k = t->node[t->node[k].next].next) { vu_s(o, "</m:e>"); dxm_e(t, k, "sub", o); dxm_e(t, t->node[k].next, "sup", o); vu_s(o, "</m:sSubSup>"); }
        if (pre && t->node[pre].next) vu_s(o, "</m:e></m:sPre>");
        break;
    }
    case MDM_FENCE: vu_s(o, "<m:d><m:dPr>"); dxm_chr(t, one, "begChr", o); dxm_chr(t, three, "endChr", o); vu_s(o, "</m:dPr>"); dxm_e(t, two, "e", o); vu_s(o, "</m:d>"); break;
    case MDM_ACCENT:
        if (a->a & 4) { vu_s(o, "<m:borderBox>"); dxm_e(t, one, "e", o); vu_s(o, "</m:borderBox>"); }
        else if (a->a & 2) { vu_s(o, "<m:groupChr><m:groupChrPr>"); dxm_chr(t, two, "chr", o); vu_s(o, a->a & 1 ? "<m:pos m:val=\"bot\"/>" : "<m:pos m:val=\"top\"/>"); vu_s(o, "</m:groupChrPr>"); dxm_e(t, one, "e", o); vu_s(o, "</m:groupChr>"); }
        else {
            static const char *const pair[] = {"^", "\xCC\x82", "ˆ", "\xCC\x82", "~", "\xCC\x83", "˜", "\xCC\x83", "¯", "\xCC\x84", "‾", "\xCC\x85", "˙", "\xCC\x87", "¨", "\xCC\x88", "→", "\xE2\x83\x97", "ˇ", "\xCC\x8C", "˘", "\xCC\x86", "´", "\xCC\x81", "`", "\xCC\x80"};
            const MdmNode *s = &t->node[two]; const char *c = NULL; for (size_t i = 0; i < sizeof pair / sizeof *pair; i += 2) if (s->n == strlen(pair[i]) && !memcmp(t->text.p + s->at, pair[i], s->n)) c = pair[i + 1];
            vu_s(o, "<m:acc><m:accPr>"); if (c) vu_f(o, "<m:chr m:val=\"%s\"/>", c); else dxm_chr(t, two, "chr", o); vu_s(o, "</m:accPr>"); dxm_e(t, one, "e", o); vu_s(o, "</m:acc>");
        }
        break;
    case MDM_GRID: vu_s(o, "<m:m>"); for (uint32_t r = one; r; r = t->node[r].next) { vu_s(o, "<m:mr>"); for (uint32_t c = t->node[r].first; c; c = t->node[c].next) dxm_e(t, c, "e", o); vu_s(o, "</m:mr>"); } vu_s(o, "</m:m>"); break;
    case MDM_NONE: case MDM_PRE: break;
    default: for (uint32_t k = one; k;) k = dxm_out_one(t, k, o); break;      /* ROW, LINE, STYLE */
    }
    return next;
}
static void dxm_out(const MdmTree *t, uint32_t x, WJBuf *o) { const int k = t->node[x].kind; if (k == MDM_ROW || k == MDM_LINE || k == MDM_STYLE) { for (uint32_t c = t->node[x].first; c;) c = dxm_out_one(t, c, o); } else dxm_out_one(t, x, o); }
static const char *dxm_omml(const uint8_t *s, uint64_t n, WJBuf *o) {      /* -> what is wrong, a word that stays valid */
    MdmTree m; MdmMacros own; memset(&own, 0, sizeof own); mdm_macros_add(&own, s, n); mdm_macros_done(&own); mdm_read(s, n, &own, &m);
    const char *why = m.why; if (!why) { vu_s(o, "<m:oMath>"); dxm_out(&m, m.root, o); vu_s(o, "</m:oMath>"); }
    mdm_free(&m); mdm_macros_free(&own); return why;
}
