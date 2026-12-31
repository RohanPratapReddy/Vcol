/* math.c: see math.h. Part of vcol.c, through ../md.c */
#include "math.h"

/* ================================================================ the signs: one list for reading, for buttons and for the search */

/* kind: a letter, o operator, r relation, b sum and the like, i integral, f function, l function with limits, d bracket, p dots
 * group: g Greek, o operators, r relations, n negated, w arrows, l like letters, b large, i integrals, d brackets, y geometry, f functions, x dots and others */
static const MdmSign mdm_sign[] = {
    {"alpha", "α", 'a', 'g'}, {"beta", "β", 'a', 'g'}, {"gamma", "γ", 'a', 'g'}, {"delta", "δ", 'a', 'g'}, {"epsilon", "ϵ", 'a', 'g'}, {"varepsilon", "ε", 'a', 'g'}, {"zeta", "ζ", 'a', 'g'}, {"eta", "η", 'a', 'g'},
    {"theta", "θ", 'a', 'g'}, {"vartheta", "ϑ", 'a', 'g'}, {"iota", "ι", 'a', 'g'}, {"kappa", "κ", 'a', 'g'}, {"varkappa", "ϰ", 'a', 'g'}, {"lambda", "λ", 'a', 'g'}, {"mu", "μ", 'a', 'g'}, {"nu", "ν", 'a', 'g'},
    {"xi", "ξ", 'a', 'g'}, {"omicron", "ο", 'a', 'g'}, {"pi", "π", 'a', 'g'}, {"varpi", "ϖ", 'a', 'g'}, {"rho", "ρ", 'a', 'g'}, {"varrho", "ϱ", 'a', 'g'}, {"sigma", "σ", 'a', 'g'}, {"varsigma", "ς", 'a', 'g'},
    {"tau", "τ", 'a', 'g'}, {"upsilon", "υ", 'a', 'g'}, {"phi", "ϕ", 'a', 'g'}, {"varphi", "φ", 'a', 'g'}, {"chi", "χ", 'a', 'g'}, {"psi", "ψ", 'a', 'g'}, {"omega", "ω", 'a', 'g'}, {"digamma", "ϝ", 'a', 'g'},
    {"Gamma", "Γ", 'a', 'g'}, {"Delta", "Δ", 'a', 'g'}, {"Theta", "Θ", 'a', 'g'}, {"Lambda", "Λ", 'a', 'g'}, {"Xi", "Ξ", 'a', 'g'}, {"Pi", "Π", 'a', 'g'}, {"Sigma", "Σ", 'a', 'g'}, {"Upsilon", "Υ", 'a', 'g'},
    {"Phi", "Φ", 'a', 'g'}, {"Psi", "Ψ", 'a', 'g'}, {"Omega", "Ω", 'a', 'g'},
    {"pm", "±", 'o', 'o'}, {"mp", "∓", 'o', 'o'}, {"times", "×", 'o', 'o'}, {"div", "÷", 'o', 'o'}, {"cdot", "⋅", 'o', 'o'}, {"ast", "∗", 'o', 'o'}, {"star", "⋆", 'o', 'o'}, {"circ", "∘", 'o', 'o'}, {"bullet", "∙", 'o', 'o'},
    {"cap", "∩", 'o', 'o'}, {"cup", "∪", 'o', 'o'}, {"uplus", "⊎", 'o', 'o'}, {"sqcap", "⊓", 'o', 'o'}, {"sqcup", "⊔", 'o', 'o'}, {"wedge", "∧", 'o', 'o'}, {"land", "∧", 'o', 'o'}, {"vee", "∨", 'o', 'o'}, {"lor", "∨", 'o', 'o'},
    {"setminus", "∖", 'o', 'o'}, {"wr", "≀", 'o', 'o'}, {"oplus", "⊕", 'o', 'o'}, {"ominus", "⊖", 'o', 'o'}, {"otimes", "⊗", 'o', 'o'}, {"oslash", "⊘", 'o', 'o'}, {"odot", "⊙", 'o', 'o'}, {"dagger", "†", 'o', 'o'},
    {"ddagger", "‡", 'o', 'o'}, {"amalg", "⨿", 'o', 'o'}, {"diamond", "⋄", 'o', 'o'}, {"dotplus", "∔", 'o', 'o'}, {"ltimes", "⋉", 'o', 'o'}, {"rtimes", "⋊", 'o', 'o'}, {"bowtie", "⋈", 'r', 'o'}, {"boxplus", "⊞", 'o', 'o'},
    {"boxtimes", "⊠", 'o', 'o'}, {"boxminus", "⊟", 'o', 'o'}, {"boxdot", "⊡", 'o', 'o'}, {"barwedge", "⊼", 'o', 'o'}, {"veebar", "⊻", 'o', 'o'}, {"curlywedge", "⋏", 'o', 'o'}, {"curlyvee", "⋎", 'o', 'o'}, {"Cap", "⋒", 'o', 'o'}, {"Cup", "⋓", 'o', 'o'},
    {"eq", "=", 'r', 'r'}, {"lt", "<", 'r', 'r'}, {"gt", ">", 'r', 'r'}, {"le", "≤", 'r', 'r'}, {"leq", "≤", 'r', 'r'}, {"ge", "≥", 'r', 'r'}, {"geq", "≥", 'r', 'r'}, {"leqslant", "⩽", 'r', 'r'}, {"geqslant", "⩾", 'r', 'r'},
    {"ll", "≪", 'r', 'r'}, {"gg", "≫", 'r', 'r'}, {"lll", "⋘", 'r', 'r'}, {"ggg", "⋙", 'r', 'r'}, {"equiv", "≡", 'r', 'r'}, {"sim", "∼", 'r', 'r'}, {"simeq", "≃", 'r', 'r'}, {"approx", "≈", 'r', 'r'}, {"approxeq", "≊", 'r', 'r'}, {"cong", "≅", 'r', 'r'},
    {"propto", "∝", 'r', 'r'}, {"asymp", "≍", 'r', 'r'}, {"doteq", "≐", 'r', 'r'}, {"coloneqq", "≔", 'r', 'r'}, {"coloneq", "≔", 'r', 'r'}, {"eqqcolon", "≕", 'r', 'r'}, {"Coloneqq", "⩴", 'r', 'r'}, {"triangleq", "≜", 'r', 'r'},
    {"eqdef", "≝", 'r', 'r'}, {"measeq", "≞", 'r', 'r'}, {"circeq", "≗", 'r', 'r'}, {"prec", "≺", 'r', 'r'}, {"succ", "≻", 'r', 'r'}, {"preceq", "⪯", 'r', 'r'}, {"succeq", "⪰", 'r', 'r'}, {"subset", "⊂", 'r', 'r'}, {"supset", "⊃", 'r', 'r'},
    {"subseteq", "⊆", 'r', 'r'}, {"supseteq", "⊇", 'r', 'r'}, {"sqsubset", "⊏", 'r', 'r'}, {"sqsupset", "⊐", 'r', 'r'}, {"sqsubseteq", "⊑", 'r', 'r'}, {"sqsupseteq", "⊒", 'r', 'r'}, {"in", "∈", 'r', 'r'}, {"ni", "∋", 'r', 'r'}, {"owns", "∋", 'r', 'r'},
    {"mid", "∣", 'r', 'r'}, {"parallel", "∥", 'r', 'r'}, {"perp", "⟂", 'r', 'r'}, {"vdash", "⊢", 'r', 'r'}, {"dashv", "⊣", 'r', 'r'}, {"models", "⊨", 'r', 'r'}, {"vDash", "⊨", 'r', 'r'}, {"Vdash", "⊩", 'r', 'r'}, {"lesssim", "≲", 'r', 'r'},
    {"gtrsim", "≳", 'r', 'r'}, {"therefore", "∴", 'r', 'r'}, {"because", "∵", 'r', 'r'}, {"between", "≬", 'r', 'r'}, {"pitchfork", "⋔", 'r', 'r'}, {"smile", "⌣", 'r', 'r'}, {"frown", "⌢", 'r', 'r'}, {"backsim", "∽", 'r', 'r'},
    {"ne", "≠", 'r', 'n'}, {"neq", "≠", 'r', 'n'}, {"nless", "≮", 'r', 'n'}, {"ngtr", "≯", 'r', 'n'}, {"nleq", "≰", 'r', 'n'}, {"ngeq", "≱", 'r', 'n'}, {"nequiv", "≢", 'r', 'n'}, {"nsim", "≁", 'r', 'n'}, {"napprox", "≉", 'r', 'n'}, {"ncong", "≇", 'r', 'n'},
    {"notin", "∉", 'r', 'n'}, {"notni", "∌", 'r', 'n'}, {"nsubset", "⊄", 'r', 'n'}, {"nsupset", "⊅", 'r', 'n'}, {"nsubseteq", "⊈", 'r', 'n'}, {"nsupseteq", "⊉", 'r', 'n'}, {"subsetneq", "⊊", 'r', 'n'}, {"supsetneq", "⊋", 'r', 'n'},
    {"nmid", "∤", 'r', 'n'}, {"nparallel", "∦", 'r', 'n'}, {"nprec", "⊀", 'r', 'n'}, {"nsucc", "⊁", 'r', 'n'}, {"nexists", "∄", 'a', 'n'}, {"nvdash", "⊬", 'r', 'n'}, {"nvDash", "⊭", 'r', 'n'}, {"lneq", "⪇", 'r', 'n'}, {"gneq", "⪈", 'r', 'n'},
    {"to", "→", 'r', 'w'}, {"rightarrow", "→", 'r', 'w'}, {"leftarrow", "←", 'r', 'w'}, {"gets", "←", 'r', 'w'}, {"leftrightarrow", "↔", 'r', 'w'}, {"uparrow", "↑", 'd', 'w'}, {"downarrow", "↓", 'd', 'w'}, {"updownarrow", "↕", 'd', 'w'},
    {"Rightarrow", "⇒", 'r', 'w'}, {"Leftarrow", "⇐", 'r', 'w'}, {"Leftrightarrow", "⇔", 'r', 'w'}, {"Uparrow", "⇑", 'd', 'w'}, {"Downarrow", "⇓", 'd', 'w'}, {"Updownarrow", "⇕", 'd', 'w'}, {"implies", "⟹", 'r', 'w'}, {"impliedby", "⟸", 'r', 'w'},
    {"iff", "⟺", 'r', 'w'}, {"longrightarrow", "⟶", 'r', 'w'}, {"longleftarrow", "⟵", 'r', 'w'}, {"longleftrightarrow", "⟷", 'r', 'w'}, {"Longrightarrow", "⟹", 'r', 'w'}, {"Longleftarrow", "⟸", 'r', 'w'}, {"Longleftrightarrow", "⟺", 'r', 'w'},
    {"mapsto", "↦", 'r', 'w'}, {"longmapsto", "⟼", 'r', 'w'}, {"nearrow", "↗", 'r', 'w'}, {"searrow", "↘", 'r', 'w'}, {"swarrow", "↙", 'r', 'w'}, {"nwarrow", "↖", 'r', 'w'}, {"hookrightarrow", "↪", 'r', 'w'}, {"hookleftarrow", "↩", 'r', 'w'},
    {"rightharpoonup", "⇀", 'r', 'w'}, {"rightharpoondown", "⇁", 'r', 'w'}, {"leftharpoonup", "↼", 'r', 'w'}, {"leftharpoondown", "↽", 'r', 'w'}, {"rightleftharpoons", "⇌", 'r', 'w'}, {"leftrightharpoons", "⇋", 'r', 'w'}, {"rightleftarrows", "⇄", 'r', 'w'},
    {"rightrightarrows", "⇉", 'r', 'w'}, {"leftleftarrows", "⇇", 'r', 'w'}, {"upuparrows", "⇈", 'r', 'w'}, {"downdownarrows", "⇊", 'r', 'w'}, {"twoheadrightarrow", "↠", 'r', 'w'}, {"rightsquigarrow", "⇝", 'r', 'w'}, {"leadsto", "⇝", 'r', 'w'},
    {"nrightarrow", "↛", 'r', 'w'}, {"nleftarrow", "↚", 'r', 'w'}, {"nRightarrow", "⇏", 'r', 'w'}, {"nLeftarrow", "⇍", 'r', 'w'}, {"circlearrowleft", "↺", 'r', 'w'}, {"circlearrowright", "↻", 'r', 'w'}, {"multimap", "⊸", 'r', 'w'},
    {"infty", "∞", 'a', 'l'}, {"partial", "∂", 'a', 'l'}, {"nabla", "∇", 'a', 'l'}, {"forall", "∀", 'a', 'l'}, {"exists", "∃", 'a', 'l'}, {"neg", "¬", 'a', 'l'}, {"lnot", "¬", 'a', 'l'}, {"emptyset", "∅", 'a', 'l'}, {"varnothing", "∅", 'a', 'l'},
    {"hbar", "ℏ", 'a', 'l'}, {"hslash", "ℏ", 'a', 'l'}, {"ell", "ℓ", 'a', 'l'}, {"wp", "℘", 'a', 'l'}, {"Re", "ℜ", 'a', 'l'}, {"Im", "ℑ", 'a', 'l'}, {"aleph", "ℵ", 'a', 'l'}, {"beth", "ℶ", 'a', 'l'}, {"gimel", "ℷ", 'a', 'l'}, {"daleth", "ℸ", 'a', 'l'},
    {"complement", "∁", 'a', 'l'}, {"imath", "ı", 'a', 'l'}, {"jmath", "ȷ", 'a', 'l'}, {"eth", "ð", 'a', 'l'}, {"mho", "℧", 'a', 'l'}, {"degree", "°", 'a', 'l'}, {"AA", "Å", 'a', 'l'}, {"top", "⊤", 'a', 'l'}, {"bot", "⊥", 'a', 'l'}, {"prime", "′", 'a', 'l'},
    {"backprime", "‵", 'a', 'l'}, {"sharp", "♯", 'a', 'l'}, {"flat", "♭", 'a', 'l'}, {"natural", "♮", 'a', 'l'}, {"clubsuit", "♣", 'a', 'l'}, {"diamondsuit", "♢", 'a', 'l'}, {"heartsuit", "♡", 'a', 'l'}, {"spadesuit", "♠", 'a', 'l'},
    {"checkmark", "✓", 'a', 'l'}, {"copyright", "©", 'a', 'l'}, {"pounds", "£", 'a', 'l'}, {"euro", "€", 'a', 'l'}, {"S", "§", 'a', 'l'}, {"P", "¶", 'a', 'l'}, {"surd", "√", 'a', 'l'}, {"QED", "∎", 'a', 'l'},
    {"sum", "∑", 'b', 'b'}, {"prod", "∏", 'b', 'b'}, {"coprod", "∐", 'b', 'b'}, {"bigcup", "⋃", 'b', 'b'}, {"bigcap", "⋂", 'b', 'b'}, {"bigvee", "⋁", 'b', 'b'}, {"bigwedge", "⋀", 'b', 'b'}, {"bigoplus", "⨁", 'b', 'b'}, {"bigotimes", "⨂", 'b', 'b'},
    {"bigodot", "⨀", 'b', 'b'}, {"biguplus", "⨄", 'b', 'b'}, {"bigsqcup", "⨆", 'b', 'b'},
    {"int", "∫", 'i', 'i'}, {"iint", "∬", 'i', 'i'}, {"iiint", "∭", 'i', 'i'}, {"iiiint", "⨌", 'i', 'i'}, {"oint", "∮", 'i', 'i'}, {"oiint", "∯", 'i', 'i'}, {"oiiint", "∰", 'i', 'i'}, {"ointctrclockwise", "∳", 'i', 'i'}, {"varointclockwise", "∲", 'i', 'i'},
    {"langle", "⟨", 'd', 'd'}, {"rangle", "⟩", 'd', 'd'}, {"lfloor", "⌊", 'd', 'd'}, {"rfloor", "⌋", 'd', 'd'}, {"lceil", "⌈", 'd', 'd'}, {"rceil", "⌉", 'd', 'd'}, {"lbrace", "{", 'd', 'd'}, {"rbrace", "}", 'd', 'd'}, {"lbrack", "[", 'd', 'd'}, {"rbrack", "]", 'd', 'd'},
    {"lvert", "|", 'd', 'd'}, {"rvert", "|", 'd', 'd'}, {"vert", "|", 'd', 'd'}, {"lVert", "‖", 'd', 'd'}, {"rVert", "‖", 'd', 'd'}, {"Vert", "‖", 'd', 'd'}, {"llbracket", "⟦", 'd', 'd'}, {"rrbracket", "⟧", 'd', 'd'}, {"lgroup", "⟮", 'd', 'd'}, {"rgroup", "⟯", 'd', 'd'},
    {"backslash", "\\", 'd', 'd'}, {"ulcorner", "⌜", 'd', 'd'}, {"urcorner", "⌝", 'd', 'd'}, {"llcorner", "⌞", 'd', 'd'}, {"lrcorner", "⌟", 'd', 'd'},
    {"angle", "∠", 'a', 'y'}, {"measuredangle", "∡", 'a', 'y'}, {"sphericalangle", "∢", 'a', 'y'}, {"rightangle", "∟", 'a', 'y'}, {"triangle", "△", 'a', 'y'}, {"triangledown", "▽", 'a', 'y'}, {"square", "□", 'a', 'y'}, {"Box", "□", 'a', 'y'},
    {"blacksquare", "■", 'a', 'y'}, {"bigcirc", "◯", 'o', 'y'}, {"lozenge", "◊", 'a', 'y'}, {"bigstar", "★", 'a', 'y'}, {"blacktriangle", "▲", 'a', 'y'}, {"triangleleft", "◁", 'r', 'y'}, {"triangleright", "▷", 'r', 'y'}, {"trianglelefteq", "⊴", 'r', 'y'},
    {"trianglerighteq", "⊵", 'r', 'y'},
    {"sin", "sin", 'f', 'f'}, {"cos", "cos", 'f', 'f'}, {"tan", "tan", 'f', 'f'}, {"csc", "csc", 'f', 'f'}, {"sec", "sec", 'f', 'f'}, {"cot", "cot", 'f', 'f'}, {"arcsin", "arcsin", 'f', 'f'}, {"arccos", "arccos", 'f', 'f'}, {"arctan", "arctan", 'f', 'f'},
    {"sinh", "sinh", 'f', 'f'}, {"cosh", "cosh", 'f', 'f'}, {"tanh", "tanh", 'f', 'f'}, {"coth", "coth", 'f', 'f'}, {"exp", "exp", 'f', 'f'}, {"log", "log", 'f', 'f'}, {"ln", "ln", 'f', 'f'}, {"lg", "lg", 'f', 'f'}, {"arg", "arg", 'f', 'f'},
    {"deg", "deg", 'f', 'f'}, {"dim", "dim", 'f', 'f'}, {"hom", "hom", 'f', 'f'}, {"ker", "ker", 'f', 'f'}, {"lim", "lim", 'l', 'f'}, {"limsup", "lim sup", 'l', 'f'}, {"liminf", "lim inf", 'l', 'f'}, {"min", "min", 'l', 'f'}, {"max", "max", 'l', 'f'},
    {"sup", "sup", 'l', 'f'}, {"inf", "inf", 'l', 'f'}, {"det", "det", 'l', 'f'}, {"gcd", "gcd", 'l', 'f'}, {"Pr", "Pr", 'l', 'f'}, {"bmod", "mod", 'f', 'f'},
    {"ldots", "…", 'p', 'x'}, {"dots", "…", 'p', 'x'}, {"dotsc", "…", 'p', 'x'}, {"cdots", "⋯", 'p', 'x'}, {"dotsb", "⋯", 'p', 'x'}, {"vdots", "⋮", 'p', 'x'}, {"ddots", "⋱", 'p', 'x'}, {"iddots", "⋰", 'p', 'x'}, {"colon", ":", 'p', 'x'},
    {"cdotp", "·", 'p', 'x'},
};
#define MDM_SIGNS (sizeof mdm_sign / sizeof *mdm_sign)
static const MdmSign *mdm_name[MDM_SIGNS], *mdm_char[MDM_SIGNS];      /* by name, by character */
static int mdm_cmp_name(const void *a, const void *b) { return strcmp((*(const MdmSign *const *)a)->name, (*(const MdmSign *const *)b)->name); }
static int mdm_cmp_char(const void *a, const void *b) {                /* the first in the list is the usual name */
    const MdmSign *x = *(const MdmSign *const *)a, *y = *(const MdmSign *const *)b; const int c = strcmp(x->c, y->c);
    return c ? c : (x > y) - (x < y);
}
static void mdm_index(void) {
    for (size_t k = 0; k < MDM_SIGNS; k++) mdm_name[k] = mdm_char[k] = &mdm_sign[k];
    qsort(mdm_name, MDM_SIGNS, sizeof *mdm_name, mdm_cmp_name); qsort(mdm_char, MDM_SIGNS, sizeof *mdm_char, mdm_cmp_char);
}
static pthread_once_t mdm_once = PTHREAD_ONCE_INIT;
static int mdm_order(const uint8_t *p, uint64_t n, const char *t) {    /* as strcmp(p, t) */
    const uint64_t m = strlen(t), l = n < m ? n : m; const int c = l ? memcmp(p, t, (size_t)l) : 0;
    return c ? c : n < m ? -1 : n > m;
}
static const MdmSign *mdm_find(const uint8_t *p, uint64_t n, int by_char) {
    pthread_once(&mdm_once, mdm_index);
    const MdmSign *const *l = by_char ? mdm_char : mdm_name; size_t a = 0, b = MDM_SIGNS;
    while (a < b) { const size_t m = (a + b) / 2; if (mdm_order(p, n, by_char ? l[m]->c : l[m]->name) > 0) a = m + 1; else b = m; }
    return a < MDM_SIGNS && !mdm_order(p, n, by_char ? l[a]->c : l[a]->name) ? l[a] : NULL;
}

/* accents. c: as a sign of its own, over: put behind a letter in a terminal ("": there is none), flags as MDM_ACCENT.a */
typedef struct { const char *name, *c, *over; uint8_t how; } MdmAccent;
static const MdmAccent mdm_accent[] = {
    {"hat", "^", "\xCC\x82", 0}, {"check", "ˇ", "\xCC\x8C", 0}, {"tilde", "~", "\xCC\x83", 0}, {"acute", "´", "\xCC\x81", 0}, {"grave", "`", "\xCC\x80", 0}, {"dot", "˙", "\xCC\x87", 0}, {"ddot", "¨", "\xCC\x88", 0}, {"dddot", "⃛", "\xE2\x83\x9B", 0},
    {"ddddot", "⃜", "\xE2\x83\x9C", 0}, {"breve", "˘", "\xCC\x86", 0}, {"bar", "¯", "\xCC\x84", 0}, {"vec", "→", "\xE2\x83\x97", 0}, {"mathring", "˚", "\xCC\x8A", 0}, {"widehat", "^", "\xCC\x82", 2}, {"widetilde", "~", "\xCC\x83", 2}, {"overline", "‾", "\xCC\x85", 2},
    {"overrightarrow", "→", "\xE2\x83\x97", 2}, {"overleftarrow", "←", "\xE2\x83\x96", 2}, {"overleftrightarrow", "↔", "\xE2\x83\xA1", 2}, {"overbrace", "⏞", "", 2}, {"overbracket", "⎴", "", 2}, {"overparen", "⏜", "", 2},
    {"underline", "_", "\xCC\xB2", 3}, {"underrightarrow", "→", "", 3}, {"underleftarrow", "←", "", 3}, {"underleftrightarrow", "↔", "", 3}, {"underbrace", "⏟", "", 3}, {"underbracket", "⎵", "", 3}, {"underparen", "⏝", "", 3},
};
/* environments of \begin. left, right: the brackets */
typedef struct { const char *name, *left, *right; uint8_t grid, args; } MdmEnv;
static const MdmEnv mdm_env[] = {
    {"matrix", "", "", MDM_G_MIDDLE, 0}, {"pmatrix", "(", ")", MDM_G_MIDDLE, 0}, {"bmatrix", "[", "]", MDM_G_MIDDLE, 0}, {"Bmatrix", "{", "}", MDM_G_MIDDLE, 0}, {"vmatrix", "|", "|", MDM_G_MIDDLE, 0}, {"Vmatrix", "‖", "‖", MDM_G_MIDDLE, 0},
    {"smallmatrix", "", "", MDM_G_SMALL, 0}, {"cases", "{", "", MDM_G_LEFT, 0}, {"dcases", "{", "", MDM_G_LEFT, 0}, {"rcases", "", "}", MDM_G_LEFT, 0}, {"array", "", "", MDM_G_GIVEN, 1}, {"aligned", "", "", MDM_G_ALIGNED, 0}, {"align", "", "", MDM_G_ALIGNED, 0},
    {"align*", "", "", MDM_G_ALIGNED, 0}, {"split", "", "", MDM_G_ALIGNED, 0}, {"alignedat", "", "", MDM_G_ALIGNED, 1}, {"alignat", "", "", MDM_G_ALIGNED, 1}, {"alignat*", "", "", MDM_G_ALIGNED, 1}, {"gathered", "", "", MDM_G_MIDDLE, 0}, {"gather", "", "", MDM_G_MIDDLE, 0},
    {"gather*", "", "", MDM_G_MIDDLE, 0}, {"equation", "", "", MDM_G_MIDDLE, 0}, {"equation*", "", "", MDM_G_MIDDLE, 0},
};
/* what \not makes of a sign, where there is one of its own */
static const char *const mdm_not[][2] = {{"=", "≠"}, {"<", "≮"}, {">", "≯"}, {"≤", "≰"}, {"≥", "≱"}, {"≡", "≢"}, {"∼", "≁"}, {"≈", "≉"}, {"≅", "≇"}, {"∈", "∉"}, {"∋", "∌"}, {"⊂", "⊄"}, {"⊃", "⊅"}, {"⊆", "⊈"}, {"⊇", "⊉"}, {"∃", "∄"}, {"∣", "∤"}, {"∥", "∦"}, {"→", "↛"}, {"⇒", "⇏"}};
static const struct { const char *name, *em; } mdm_space[] = {{",", "0.1667em"}, {":", "0.2222em"}, {">", "0.2222em"}, {";", "0.2778em"}, {"!", "-0.1667em"}, {" ", "0.3333em"}, {"thinspace", "0.1667em"}, {"medspace", "0.2222em"}, {"thickspace", "0.2778em"}, {"negthinspace", "-0.1667em"}, {"enspace", "0.5em"}, {"quad", "1em"}, {"qquad", "2em"}};
enum { MDM_F_PLAIN, MDM_F_RM, MDM_F_IT, MDM_F_BF, MDM_F_BI, MDM_F_BB, MDM_F_CAL, MDM_F_FRAK, MDM_F_SF, MDM_F_TT };
static const struct { const char *name; int font; } mdm_font[] = {{"mathrm", MDM_F_RM}, {"mathup", MDM_F_RM}, {"mathit", MDM_F_IT}, {"mathnormal", MDM_F_PLAIN}, {"mathbf", MDM_F_BF}, {"boldsymbol", MDM_F_BI}, {"bm", MDM_F_BI}, {"mathbb", MDM_F_BB}, {"mathcal", MDM_F_CAL}, {"mathscr", MDM_F_CAL}, {"mathfrak", MDM_F_FRAK}, {"mathsf", MDM_F_SF}, {"mathtt", MDM_F_TT}};
static const struct { const char *name; uint8_t how; } mdm_word[] = {{"text", 0}, {"textrm", 0}, {"textnormal", 0}, {"mbox", 0}, {"hbox", 0}, {"textbf", 1}, {"textit", 2}, {"emph", 2}, {"texttt", 3}, {"textsf", 0}};
static const struct { const char *name, *c; } mdm_xarrow[] = {{"xrightarrow", "→"}, {"xleftarrow", "←"}, {"xleftrightarrow", "↔"}, {"xRightarrow", "⇒"}, {"xLeftarrow", "⇐"}, {"xLeftrightarrow", "⇔"}, {"xmapsto", "↦"}, {"xrightleftharpoons", "⇌"}, {"xlongequal", "="}};
#define MDM_LOOK(t, p, n, k) size_t k = 0; while (k < sizeof t / sizeof *t && mdm_order(p, n, t[k].name)) k++; if (k == sizeof t / sizeof *t) k = SIZE_MAX

/* ================================================================ names of one's own */

static int mdm_alpha(uint8_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int mdm_digit(uint8_t c) { return c >= '0' && c <= '9'; }
static int mdm_blank(uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static uint64_t mdm_skip(const uint8_t *s, uint64_t n, uint64_t at) { while (at < n && mdm_blank(s[at])) at++; return at; }
static uint64_t mdm_end(const uint8_t *s, uint64_t n, uint64_t at) {  /* s[at] is a backslash -> behind the command */
    uint64_t z = at + 1;
    if (z >= n) return n;
    if (!mdm_alpha(s[z])) return z + 1;
    while (z < n && mdm_alpha(s[z])) z++;
    return z;
}
/* the next argument: {..}, a command, or one character. *a, *b: what is inside. -> behind it, 0: there is none */
static uint64_t mdm_group(const uint8_t *s, uint64_t n, uint64_t at, uint64_t *a, uint64_t *b) {
    at = mdm_skip(s, n, at);
    if (at >= n || s[at] == '}') return 0;
    if (s[at] == '\\') { *a = at; return *b = mdm_end(s, n, at); }
    if (s[at] != '{') { uint32_t c; *a = at; return *b = at + mdv_cp(s + at, n - at, &c); }
    uint32_t deep = 1; uint64_t z = at + 1;
    for (; z < n; z++) {
        if (s[z] == '\\') { z++; continue; }
        if (s[z] == '{') deep++; else if (s[z] == '}' && !--deep) { *a = at + 1; *b = z; return z + 1; }
    }
    return 0;
}
static int mdm_is(const uint8_t *p, uint64_t n, const char *t) { return n == strlen(t) && !memcmp(p, t, (size_t)n); }
/* a definition: p, l the command without its backslash, at behind it. -> behind the definition, 0: it is none, or a broken one. Names as [name, nname) without backslash */
typedef struct { uint64_t name, nname, body, nbody; uint32_t args; int op; } MdmDef;
static uint64_t mdm_def(const uint8_t *s, uint64_t n, const uint8_t *p, uint64_t l, uint64_t at, MdmDef *d) {
    const int tex = mdm_is(p, l, "def"), op = mdm_is(p, l, "DeclareMathOperator");
    if (!tex && !op && !mdm_is(p, l, "newcommand") && !mdm_is(p, l, "renewcommand") && !mdm_is(p, l, "providecommand")) return 0;
    uint64_t a, b;
    memset(d, 0, sizeof *d); d->op = op;
    if (at < n && s[at] == '*') at++;
    if (!(at = mdm_group(s, n, at, &a, &b))) return 0;
    a = mdm_skip(s, b, a);
    if (a >= b || s[a] != '\\' || mdm_end(s, b, a) - a < 2) return 0;
    d->name = a + 1; d->nname = mdm_end(s, b, a) - a - 1;
    if (tex) while (at + 1 < n && s[at] == '#' && s[at + 1] == (uint8_t)('1' + d->args) && d->args < 9) { at += 2; d->args++; }
    else { const uint64_t q = mdm_skip(s, n, at); if (q + 2 < n && s[q] == '[' && s[q + 1] >= '0' && s[q + 1] <= '9' && s[q + 2] == ']') { d->args = (uint32_t)(s[q + 1] - '0'); at = q + 3; } }
    if (!(at = mdm_group(s, n, at, &a, &b))) return 0;
    d->body = a; d->nbody = b - a;
    return at;
}
static int mdm_cmp_own(const uint8_t *t, const MdmMacro *x, const MdmMacro *y) {
    const uint32_t l = x->nname < y->nname ? x->nname : y->nname; const int c = memcmp(t + x->name, t + y->name, l);
    return c ? c : x->nname != y->nname ? (x->nname > y->nname ? 1 : -1) : (x->no > y->no) - (x->no < y->no);
}
static void mdm_macros_free(MdmMacros *m) { free(m->m); free(m->text.p); memset(m, 0, sizeof *m); }
/* the definitions in one formula go into the list */
static void mdm_macros_add(MdmMacros *m, const uint8_t *s, uint64_t n) {
    if (n > MDM_ROOM) return;
    for (uint64_t at = 0; at < n && m->n < 10000;) {
        if (s[at] != '\\') { at++; continue; }
        const uint64_t z = mdm_end(s, n, at); MdmDef d; const uint64_t to = mdm_def(s, n, s + at + 1, z - at - 1, z, &d);
        if (!to) { at = z; continue; }
        if (m->n == m->cap) { m->cap = m->cap ? 2 * m->cap : 16; m->m = (MdmMacro *)edit_xrealloc(m->m, m->cap * sizeof *m->m); }
        MdmMacro *x = &m->m[m->n]; x->no = m->n++; x->args = d.args;
        x->name = (uint32_t)m->text.n; x->nname = (uint32_t)d.nname; wjb_put(&m->text, s + d.name, d.nname);
        x->body = (uint32_t)m->text.n; if (d.op) vu_s(&m->text, "\\operatorname{"); wjb_put(&m->text, s + d.body, d.nbody); if (d.op) vu_s(&m->text, "}"); x->nbody = (uint32_t)m->text.n - x->body;
        at = to;
    }
}
/* sorted by name, of several with one name the last counts. By hand: qsort has no room for the text */
static void mdm_macros_done(MdmMacros *m) {
    MdmMacro *a = m->m, *b; const uint32_t n = m->n;
    if (n < 2) return;
    b = (MdmMacro *)edit_xmalloc(n * sizeof *b);
    for (uint32_t w = 1; w < n; w *= 2) {
        for (uint32_t k = 0; k < n; k += 2 * w) {
            uint32_t i = k, j = k + w < n ? k + w : n, o = k; const uint32_t p = j, q = k + 2 * w < n ? k + 2 * w : n;
            while (o < q) b[o++] = j >= q || (i < p && mdm_cmp_own(m->text.p, &a[i], &a[j]) <= 0) ? a[i++] : a[j++];
        }
        MdmMacro *t = a; a = b; b = t;
    }
    free(b); m->m = a; m->cap = n;
}
static const MdmMacro *mdm_own(const MdmMacros *m, const uint8_t *p, uint64_t n) {
    uint32_t a = 0, b = m ? m->n : 0;                                 /* the first one that is larger; the one before it may be it */
    while (a < b) {
        const uint32_t k = (a + b) / 2; const MdmMacro *x = &m->m[k]; const uint64_t l = n < x->nname ? n : x->nname; const int c = memcmp(p, m->text.p + x->name, (size_t)l);
        if (c > 0 || (!c && n >= x->nname)) a = k + 1; else b = k;
    }
    return a && m->m[a - 1].nname == n && !memcmp(m->text.p + m->m[a - 1].name, p, (size_t)n) ? &m->m[a - 1] : NULL;
}
typedef struct { const MdmMacros *own; WJBuf *o; uint64_t work; const char *why; } MdmEx;
/* \alpha before a letter would become another command */
static void mdm_glue(WJBuf *o, const uint8_t *next, uint64_t n) {
    uint64_t k = o->n;
    if (!n || !mdm_alpha(*next)) return;
    while (k && mdm_alpha(o->p[k - 1])) k--;
    if (k < o->n && k && o->p[k - 1] == '\\') wjb_put(o, " ", 1);
}
static void mdm_put(MdmEx *x, const uint8_t *p, uint64_t n) {
    if (x->o->n + n > MDM_ROOM) { x->why = "the formula is too long"; return; }
    mdm_glue(x->o, p, n); wjb_put(x->o, p, n);
}
static void mdm_expand(MdmEx *x, const uint8_t *s, uint64_t n, int deep) {
    if (deep > MDM_NEST) { x->why = "a command of its own calls itself, or too many are in each other"; return; }
    for (uint64_t at = 0; at < n && !x->why;) {
        uint64_t z = at;
        while (z < n && s[z] != '\\' && s[z] != '%') z++;
        if (z > at) { x->work += z - at; mdm_put(x, s + at, z - at); at = z; continue; }
        if ((x->work += 1) > MDM_WORK) { x->why = "commands of its own make the formula too long"; return; }
        if (s[at] == '%') { while (at < n && s[at] != '\n') at++; continue; }      /* a comment */
        z = mdm_end(s, n, at);
        const uint8_t *p = s + at + 1; const uint64_t l = z - at - 1; MdmDef d; uint64_t to = mdm_def(s, n, p, l, z, &d);
        if (to) { x->work += to - at; at = to; continue; }
        const MdmMacro *m = l ? mdm_own(x->own, p, l) : NULL;
        if (!m) { mdm_put(x, s + at, z - at); at = z; continue; }
        uint64_t a[9], b[9]; uint32_t k = 0;
        for (; k < m->args; k++) { const uint64_t g = mdm_group(s, n, z, &a[k], &b[k]); if (!g) break; z = g; }
        x->work += z - at + m->nbody;
        if (k < m->args) { x->work += n - at; x->why = "an argument is missing"; return; }
        WJBuf t = {NULL, 0, 0}; const uint8_t *q = x->own->text.p + m->body;
        for (uint32_t i = 0; i < m->nbody && t.n <= MDM_ROOM;) {
            if (q[i] == '#' && i + 1 < m->nbody && q[i + 1] >= '1' && q[i + 1] <= '9' && (uint32_t)(q[i + 1] - '1') < m->args) { const uint32_t w = (uint32_t)(q[i + 1] - '1'); mdm_glue(&t, s + a[w], b[w] - a[w]); wjb_put(&t, s + a[w], b[w] - a[w]); i += 2; continue; }
            mdm_glue(&t, q + i, 1);
            if (q[i] == '\\') { const uint64_t e = mdm_end(q, m->nbody, i); wjb_put(&t, q + i, e - i); i = (uint32_t)e; } else wjb_put(&t, q + i++, 1);
        }
        if (t.n > MDM_ROOM) x->why = "the formula is too long"; else if (t.n) mdm_expand(x, t.p, t.n, deep + 1);
        free(t.p); at = z;
    }
}

/* ================================================================ reading */

typedef struct { MdmTree *t; const uint8_t *s; uint64_t n, at; int deep, font; } MdmP;
static uint32_t mdm_new(MdmTree *t, int kind) {
    if (t->n == t->cap) { t->cap = t->cap ? 2 * t->cap : 64; t->node = (MdmNode *)edit_xrealloc(t->node, t->cap * sizeof *t->node); }
    memset(&t->node[t->n], 0, sizeof *t->node); t->node[t->n].kind = (uint8_t)kind;
    return t->n++;
}
static void mdm_add(MdmTree *t, uint32_t to, uint32_t x) {
    t->node[x].next = 0;
    if (t->node[to].last) t->node[t->node[to].last].next = x; else t->node[to].first = x;
    t->node[to].last = x;
}
static uint32_t mdm_said(MdmTree *t, int kind, const void *p, uint64_t n, int a) {
    const uint32_t x = mdm_new(t, kind);
    t->node[x].at = (uint32_t)t->text.n; t->node[x].n = (uint32_t)n; t->node[x].a = (uint8_t)a; wjb_put(&t->text, p, n);
    return x;
}
static uint32_t mdm_say(MdmTree *t, int kind, const char *s, int a) { return mdm_said(t, kind, s, strlen(s), a); }
static void mdm_more(MdmTree *t, uint32_t x, const char *s) {         /* behind its text, which becomes the last one */
    const uint32_t at = t->node[x].at, n = t->node[x].n; char *c = vu_dup(t->text.p + at, n);
    t->node[x].at = (uint32_t)t->text.n; wjb_put(&t->text, c, n); vu_s(&t->text, s); t->node[x].n = (uint32_t)t->text.n - t->node[x].at; free(c);
}
static void mdm_wrong(MdmP *p, const char *why) { if (!p->t->why) p->t->why = why; }
static uint32_t mdm_bad(MdmP *p, uint64_t from, uint64_t to, const char *why) { mdm_wrong(p, why); return mdm_said(p->t, MDM_BAD, p->s + from, to - from, 0); }
static void mdm_ws(MdmP *p) { p->at = mdm_skip(p->s, p->n, p->at); }
static int mdm_next(const MdmP *p, const char *name) { return p->at < p->n && p->s[p->at] == '\\' && mdm_is(p->s + p->at + 1, mdm_end(p->s, p->n, p->at) - p->at - 1, name); }
static int mdm_line_end(const MdmP *p) { return p->at + 1 < p->n && p->s[p->at] == '\\' && p->s[p->at + 1] == '\\'; }

/* a letter in another alphabet. Browsers know only the characters that Unicode has for it */
static uint32_t mdm_letter(int font, uint32_t c) {
    static const struct { uint32_t big, small, digit, greek_big, greek_small; } to[] = {[MDM_F_BF] = {0x1D400, 0x1D41A, 0x1D7CE, 0x1D6A8, 0x1D6C2}, [MDM_F_BI] = {0x1D468, 0x1D482, 0x1D7CE, 0x1D71C, 0x1D736}, [MDM_F_BB] = {0x1D538, 0x1D552, 0x1D7D8, 0, 0},
        [MDM_F_CAL] = {0x1D49C, 0x1D4B6, 0, 0, 0}, [MDM_F_FRAK] = {0x1D504, 0x1D51E, 0, 0, 0}, [MDM_F_SF] = {0x1D5A0, 0x1D5BA, 0x1D7E2, 0, 0}, [MDM_F_TT] = {0x1D670, 0x1D68A, 0x1D7F6, 0, 0}};
    static const struct { uint8_t font, c; uint16_t to; } own[] = {{MDM_F_BB, 'C', 0x2102}, {MDM_F_BB, 'H', 0x210D}, {MDM_F_BB, 'N', 0x2115}, {MDM_F_BB, 'P', 0x2119}, {MDM_F_BB, 'Q', 0x211A}, {MDM_F_BB, 'R', 0x211D}, {MDM_F_BB, 'Z', 0x2124},
        {MDM_F_CAL, 'B', 0x212C}, {MDM_F_CAL, 'E', 0x2130}, {MDM_F_CAL, 'F', 0x2131}, {MDM_F_CAL, 'H', 0x210B}, {MDM_F_CAL, 'I', 0x2110}, {MDM_F_CAL, 'L', 0x2112}, {MDM_F_CAL, 'M', 0x2133}, {MDM_F_CAL, 'R', 0x211B}, {MDM_F_CAL, 'e', 0x212F}, {MDM_F_CAL, 'g', 0x210A},
        {MDM_F_CAL, 'o', 0x2134}, {MDM_F_FRAK, 'C', 0x212D}, {MDM_F_FRAK, 'H', 0x210C}, {MDM_F_FRAK, 'I', 0x2111}, {MDM_F_FRAK, 'R', 0x211C}, {MDM_F_FRAK, 'Z', 0x2128}};
    if (font < MDM_F_BF) return c;
    for (size_t k = 0; k < sizeof own / sizeof *own; k++) if (own[k].font == font && own[k].c == c) return own[k].to;
    if (c >= 'A' && c <= 'Z') return to[font].big + c - 'A';
    if (c >= 'a' && c <= 'z') return to[font].small + c - 'a';
    if (c >= '0' && c <= '9' && to[font].digit) return to[font].digit + c - '0';
    if (c >= 0x391 && c <= 0x3A9 && to[font].greek_big) return to[font].greek_big + c - 0x391;
    if (c >= 0x3B1 && c <= 0x3C9 && to[font].greek_small) return to[font].greek_small + c - 0x3B1;
    return c;
}
static uint32_t mdm_sign_node(MdmP *p, const MdmSign *g) {
    MdmTree *t = p->t; uint32_t c; WJBuf b = {NULL, 0, 0};
    switch (g->kind) {
    case 'a': mdv_cp((const uint8_t *)g->c, strlen(g->c), &c); mdv_put(&b, mdm_letter(p->font, c)); c = mdm_said(t, MDM_SYM, b.p, b.n, g->group == 'g' && g->name[0] >= 'A' && g->name[0] <= 'Z' && p->font == MDM_F_PLAIN); free(b.p); return c;      /* large Greek letters stand upright */
    case 'b': return mdm_say(t, MDM_OP, g->c, MDM_O_LARGE | MDM_O_LIMITS);
    case 'i': return mdm_say(t, MDM_OP, g->c, MDM_O_LARGE);
    case 'f': return mdm_say(t, MDM_FN, g->c, 0);
    case 'l': return mdm_say(t, MDM_FN, g->c, MDM_O_LIMITS);
    case 'd': return mdm_say(t, MDM_OP, g->c, MDM_O_FENCE);
    case 'p': return mdm_say(t, MDM_OP, g->c, 0);
    default: return mdm_say(t, MDM_OP, g->c, MDM_O_APART);
    }
}
static uint32_t mdm_row(MdmP *p, int stop);
static uint32_t mdm_atom(MdmP *p);
static uint32_t mdm_none(MdmP *p) { return mdm_new(p->t, MDM_NONE); }
/* one character that is no command, no brace and no digit */
static uint32_t mdm_one(MdmP *p) {
    MdmTree *t = p->t; uint32_t c; const uint64_t at = p->at, l = mdv_cp(p->s + at, p->n - at, &c); const uint8_t *s = p->s + at;
    p->at += l;
    if (l == 1) switch (*s) {
        case '-': return mdm_say(t, MDM_OP, "−", MDM_O_APART);
        case '*': return mdm_say(t, MDM_OP, "∗", MDM_O_APART);
        case '+': case '=': case '<': case '>': return mdm_said(t, MDM_OP, s, 1, MDM_O_APART);
        case '(': case ')': case '[': case ']': case '|': return mdm_said(t, MDM_OP, s, 1, MDM_O_FENCE);
        case '~': return mdm_say(t, MDM_SPACE, "0.3333em", 0);
        default: if (!mdm_alpha(*s)) return mdm_said(t, MDM_OP, s, 1, 0);
    }
    else { const MdmSign *g = mdm_find(s, l, 1); if (g) return mdm_sign_node(p, g); }
    const int joined = p->font == MDM_F_RM || p->font == MDM_F_BF || p->font == MDM_F_IT || p->font == MDM_F_SF || p->font == MDM_F_TT; WJBuf b = {NULL, 0, 0};
    mdv_put(&b, mdm_letter(p->font, c));
    if (joined && l == 1) while (p->at < p->n && mdm_alpha(p->s[p->at])) mdv_put(&b, mdm_letter(p->font, p->s[p->at++]));      /* a word is one name */
    const uint32_t x = mdm_said(t, MDM_SYM, b.p, b.n, p->font == MDM_F_RM); free(b.p);
    return x;
}
static uint32_t mdm_number(MdmP *p, int one) {
    uint64_t z = p->at + 1; WJBuf b = {NULL, 0, 0};
    if (!one) while (z < p->n && (mdm_digit(p->s[z]) || (p->s[z] == '.' && z + 1 < p->n && mdm_digit(p->s[z + 1])))) z++;
    for (; p->at < z; p->at++) mdv_put(&b, mdm_letter(p->font, p->s[p->at]));
    const uint32_t x = mdm_said(p->t, MDM_NUM, b.p, b.n, 0); free(b.p);
    return x;
}
static uint32_t mdm_braces(MdmP *p) {                                 /* s[at] is { */
    const int font = p->font; p->at++;
    const uint32_t x = mdm_row(p, '}');
    p->font = font;
    if (p->at < p->n && p->s[p->at] == '}') p->at++; else if (p->at >= p->n) mdm_wrong(p, "a } is missing");
    return x;
}
static uint32_t mdm_arg(MdmP *p) {
    mdm_ws(p);
    if (p->at >= p->n || p->s[p->at] == '}' || p->s[p->at] == '&' || mdm_line_end(p)) { mdm_wrong(p, "an argument is missing"); return mdm_none(p); }
    if (p->s[p->at] == '{') return mdm_braces(p);
    if (p->s[p->at] == '\\') { const uint32_t x = mdm_atom(p); return x ? x : mdm_none(p); }
    if (mdm_digit(p->s[p->at])) return mdm_number(p, 1);
    return mdm_one(p);
}
static int mdm_raw(MdmP *p, uint64_t *a, uint64_t *b) {              /* the text of an argument, as it stands */
    const uint64_t z = mdm_group(p->s, p->n, p->at, a, b);
    if (!z) { mdm_wrong(p, "an argument is missing"); return -1; }
    p->at = z; return 0;
}
static uint32_t mdm_optional(MdmP *p) {                               /* [..], or NONE */
    mdm_ws(p);
    if (p->at >= p->n || p->s[p->at] != '[') return mdm_none(p);
    p->at++;
    const uint32_t x = mdm_row(p, ']');
    if (p->at < p->n && p->s[p->at] == ']') p->at++; else mdm_wrong(p, "a ] is missing");
    return x;
}
static uint32_t mdm_two(MdmP *p, int kind, uint32_t a, uint32_t b) { const uint32_t x = mdm_new(p->t, kind); mdm_add(p->t, x, a); mdm_add(p->t, x, b); return x; }
static uint32_t mdm_three(MdmP *p, int kind, uint32_t a, uint32_t b, uint32_t c) { const uint32_t x = mdm_two(p, kind, a, b); mdm_add(p->t, x, c); return x; }
/* the bracket behind \left, \right, \middle, \big */
static uint32_t mdm_bracket(MdmP *p) {
    mdm_ws(p);
    if (p->at >= p->n) { mdm_wrong(p, "a bracket is missing"); return mdm_none(p); }
    const uint8_t *s = p->s + p->at;
    if (*s == '\\') {
        const uint64_t z = mdm_end(p->s, p->n, p->at), l = z - p->at - 1; const uint8_t *q = s + 1;
        const char *c = mdm_is(q, l, "{") ? "{" : mdm_is(q, l, "}") ? "}" : mdm_is(q, l, "|") ? "‖" : NULL; const MdmSign *g = c || !l ? NULL : mdm_find(q, l, 0);
        if (!c && g && g->kind == 'd') c = g->c;
        if (!c) { mdm_wrong(p, "this is no bracket"); return mdm_none(p); }
        p->at = z; return mdm_say(p->t, MDM_OP, c, MDM_O_FENCE | MDM_O_GROW);
    }
    uint32_t c; const uint64_t l = mdv_cp(s, p->n - p->at, &c);
    if (*s == '.') { p->at++; return mdm_none(p); }
    if (*s == '<' || *s == '>') { p->at++; return mdm_say(p->t, MDM_OP, *s == '<' ? "⟨" : "⟩", MDM_O_FENCE | MDM_O_GROW); }
    if ((l == 1 && !strchr("()[]|/", *s)) || (l > 1 && !mdm_find(s, l, 1))) { mdm_wrong(p, "this is no bracket"); return mdm_none(p); }
    p->at += l; return mdm_said(p->t, MDM_OP, s, l, MDM_O_FENCE | MDM_O_GROW);
}
static uint32_t mdm_fence(MdmP *p, const char *l, uint32_t in, const char *r) {
    const uint32_t a = *l ? mdm_say(p->t, MDM_OP, l, MDM_O_FENCE | MDM_O_GROW) : mdm_none(p), b = *r ? mdm_say(p->t, MDM_OP, r, MDM_O_FENCE | MDM_O_GROW) : mdm_none(p);
    return mdm_three(p, MDM_FENCE, a, in, b);
}
/* lines and cells. stop: C inside \begin, S inside braces, T the formula itself */
static uint32_t mdm_grid(MdmP *p, int stop, int how) {
    MdmTree *t = p->t; const uint32_t g = mdm_new(t, MDM_GRID); uint32_t before = 0;
    t->node[g].a = (uint8_t)how;
    for (;;) {
        const uint32_t l = mdm_new(t, MDM_LINE), had = t->node[g].last;
        for (;;) { const uint32_t c = mdm_row(p, stop); mdm_add(t, l, c); if (p->at < p->n && p->s[p->at] == '&') { p->at++; continue; } break; }
        const uint32_t c = t->node[l].first; const int empty = c == t->node[l].last && !t->node[c].first;
        mdm_add(t, g, l);
        if (mdm_line_end(p)) {
            p->at += 2;
            if (p->at < p->n && p->s[p->at] == '*') p->at++;
            if (p->at < p->n && p->s[p->at] == '[') { uint64_t z = p->at; while (z < p->n && z < p->at + 16 && p->s[z] != ']') z++; if (z < p->n && p->s[z] == ']') p->at = z + 1; }      /* more room below it */
            before = l; continue;
        }
        if (empty && before && had == before) { t->node[before].next = 0; t->node[g].last = before; }      /* \\ at the very end begins no line */
        return g;
    }
}
static uint32_t mdm_begin(MdmP *p, uint64_t from) {
    uint64_t a, b, c, d; const int font = p->font;
    if (mdm_raw(p, &a, &b)) return mdm_bad(p, from, p->at, "\\begin without a name");
    MDM_LOOK(mdm_env, p->s + a, b - a, k);
    if (k == SIZE_MAX) return mdm_bad(p, from, p->at, "this environment is not known");
    const MdmEnv *e = &mdm_env[k];
    c = d = 0;
    if (e->args && mdm_raw(p, &c, &d)) return mdm_bad(p, from, p->at, "an argument is missing");
    uint32_t g = mdm_grid(p, 'C', e->grid);
    if (e->grid == MDM_G_GIVEN) {
        MdmNode *x = &p->t->node[g]; x->at = (uint32_t)p->t->text.n;
        for (; c < d; c++) if (p->s[c] == 'l' || p->s[c] == 'c' || p->s[c] == 'r') wjb_put(&p->t->text, p->s + c, 1);
        x->n = (uint32_t)p->t->text.n - x->at;
    }
    p->font = font;
    if (mdm_next(p, "end")) { p->at += 4; if (!mdm_raw(p, &c, &d) && (d - c != b - a || memcmp(p->s + a, p->s + c, (size_t)(b - a)))) mdm_wrong(p, "\\begin and \\end have different names"); }
    else mdm_wrong(p, "\\end is missing");
    return *e->left || *e->right ? mdm_fence(p, e->left, g, e->right) : g;
}
static uint32_t mdm_text(MdmP *p, int kind, int a) {                  /* words as they stand */
    uint64_t i, z; WJBuf b = {NULL, 0, 0};
    if (mdm_raw(p, &i, &z)) return mdm_none(p);
    for (; i < z; i++) {
        const uint8_t c = p->s[i];
        if (c == '\\' && i + 1 < z && strchr("\\{}$%&#_ ", p->s[i + 1]) && p->s[i + 1]) { i++; wjb_put(&b, p->s + i, 1); }
        else if (c == '~') vu_s(&b, "\xC2\xA0"); else if (c != '{' && c != '}') wjb_put(&b, p->s + i, 1);
    }
    const uint32_t x = mdm_said(p->t, kind, b.p ? b.p : (const uint8_t *)"", b.n, a); free(b.p);
    return x;
}
static uint32_t mdm_command(MdmP *p) {
    MdmTree *t = p->t; const uint64_t from = p->at, z = mdm_end(p->s, p->n, from), l = z - from - 1; const uint8_t *q = p->s + from + 1;
    if (!l) { p->at = p->n; return mdm_bad(p, from, p->n, "a single \\ at the end"); }
    if (*q >= 0x80) { p->at = from + 1; return mdm_one(p); }
    p->at = z;
#define IS(name) mdm_is(q, l, name)
    if (l == 1) {
        if (*q == '{' || *q == '}') return mdm_said(t, MDM_OP, q, 1, MDM_O_FENCE);
        if (*q == '|') return mdm_say(t, MDM_OP, "‖", MDM_O_FENCE);
        if (strchr("$%#&_", *q)) return mdm_said(t, MDM_SYM, q, 1, 1);
    }
    { MDM_LOOK(mdm_space, q, l, k); if (k != SIZE_MAX) return mdm_say(t, MDM_SPACE, mdm_space[k].em, 0); }
    if (IS("frac") || IS("dfrac") || IS("tfrac") || IS("cfrac") || IS("sfrac") || IS("nicefrac")) {
        const uint32_t a = mdm_arg(p), b = mdm_arg(p), x = mdm_two(p, MDM_FRAC, a, b);
        t->node[x].a = IS("sfrac") || IS("nicefrac") ? 2 : 0; t->node[x].b = IS("dfrac") || IS("cfrac") ? 1 : IS("tfrac") ? 2 : 0; return x;
    }
    if (IS("binom") || IS("dbinom") || IS("tbinom")) {
        const uint32_t a = mdm_arg(p), b = mdm_arg(p), x = mdm_two(p, MDM_FRAC, a, b);
        t->node[x].a = 1; t->node[x].b = IS("dbinom") ? 1 : IS("tbinom") ? 2 : 0; return mdm_fence(p, "(", x, ")");
    }
    if (IS("sqrt")) { const uint32_t d = mdm_optional(p), in = mdm_arg(p); return mdm_two(p, MDM_ROOT, in, d); }
    if (IS("left")) {
        const uint32_t a = mdm_bracket(p), in = mdm_row(p, 'R'); uint32_t b;
        if (mdm_next(p, "right")) { p->at += 6; b = mdm_bracket(p); } else { mdm_wrong(p, "\\right is missing"); b = mdm_none(p); }
        return mdm_three(p, MDM_FENCE, a, in, b);
    }
    if (IS("middle")) return mdm_bracket(p);
    if (l >= 3 && l <= 5 && (*q == 'b' || *q == 'B') && q[1] == 'i' && q[2] == 'g') {      /* \big \Big \bigg \Bigg, with l, r or m */
        const int two = l > 3 && q[3] == 'g'; const uint64_t have = 3 + (uint64_t)two;
        if (l == have || (l == have + 1 && strchr("lrm", q[have]))) { const uint32_t x = mdm_bracket(p); t->node[x].a &= (uint8_t)~MDM_O_GROW; t->node[x].b = (uint8_t)((*q == 'B' ? 2 : 1) + (two ? 2 : 0)); return x; }
    }
    if (IS("begin")) return mdm_begin(p, from);
    if (IS("substack")) {
        mdm_ws(p);
        if (p->at >= p->n || p->s[p->at] != '{') return mdm_bad(p, from, p->at, "an argument is missing");
        p->at++;
        const uint32_t x = mdm_grid(p, 'S', MDM_G_SMALL);
        if (p->at < p->n && p->s[p->at] == '}') p->at++; else mdm_wrong(p, "a } is missing");
        return x;
    }
    { MDM_LOOK(mdm_accent, q, l, k); if (k != SIZE_MAX) { const uint32_t in = mdm_arg(p), s = mdm_say(t, MDM_OP, mdm_accent[k].c, mdm_accent[k].how & 2 ? MDM_O_GROW : 0), x = mdm_two(p, MDM_ACCENT, in, s); t->node[x].a = mdm_accent[k].how; t->node[x].b = (uint8_t)k; return x; } }
    if (IS("boxed") || IS("fbox")) { const uint32_t in = mdm_arg(p), x = mdm_two(p, MDM_ACCENT, in, mdm_none(p)); t->node[x].a = 4; return x; }
    { MDM_LOOK(mdm_font, q, l, k); if (k != SIZE_MAX) { const int f = p->font; p->font = mdm_font[k].font; const uint32_t x = mdm_arg(p); p->font = f; return x; } }
    { MDM_LOOK(mdm_word, q, l, k); if (k != SIZE_MAX) return mdm_text(p, MDM_TEXT, mdm_word[k].how); }
    if (IS("operatorname")) { const int star = p->at < p->n && p->s[p->at] == '*'; p->at += (uint64_t)star; return mdm_text(p, MDM_FN, star ? MDM_O_LIMITS : 0); }
    if (IS("overset") || IS("stackrel") || IS("underset")) {
        const uint32_t a = mdm_arg(p), b = mdm_arg(p), no = mdm_none(p), x = IS("underset") ? mdm_three(p, MDM_SCRIPT, b, a, no) : mdm_three(p, MDM_SCRIPT, b, no, a);
        t->node[x].a = 1; return x;
    }
    { MDM_LOOK(mdm_xarrow, q, l, k); if (k != SIZE_MAX) { const uint32_t below = mdm_optional(p), above = mdm_arg(p), s = mdm_say(t, MDM_OP, mdm_xarrow[k].c, MDM_O_GROW | MDM_O_APART), x = mdm_three(p, MDM_SCRIPT, s, below, above); t->node[x].a = 1; return x; } }
    if (IS("not")) {
        const uint32_t x = mdm_arg(p); const MdmNode *a = &t->node[x];
        if (a->kind != MDM_OP && a->kind != MDM_SYM) return x;
        for (size_t k = 0; k < sizeof mdm_not / sizeof *mdm_not; k++) if (mdm_is(t->text.p + a->at, a->n, mdm_not[k][0])) return mdm_say(t, a->kind, mdm_not[k][1], a->a);
        mdm_more(t, x, "\xCC\xB8"); return x;
    }
    if (IS("pmod")) { const uint32_t in = mdm_new(t, MDM_ROW); mdm_add(t, in, mdm_say(t, MDM_FN, "mod", 0)); mdm_add(t, in, mdm_arg(p)); return mdm_fence(p, "(", in, ")"); }
    if (IS("tag")) { const uint32_t x = mdm_new(t, MDM_ROW), w = mdm_text(p, MDM_TEXT, 0); mdm_add(t, x, mdm_say(t, MDM_SPACE, "2em", 0)); mdm_add(t, x, mdm_say(t, MDM_TEXT, "(", 0)); mdm_add(t, x, w); mdm_add(t, x, mdm_say(t, MDM_TEXT, ")", 0)); return x; }
    if (IS("label")) { uint64_t a, b; mdm_raw(p, &a, &b); return 0; }
    if (IS("nonumber") || IS("notag") || IS("hline") || IS("limits") || IS("nolimits") || IS("mathstrut") || IS("strut") || IS("relax")) return 0;
    const MdmSign *g = mdm_find(q, l, 0);
    return g ? mdm_sign_node(p, g) : mdm_bad(p, from, z, "this command is not known");
#undef IS
}
static uint32_t mdm_atom(MdmP *p) {
    const uint8_t c = p->s[p->at]; uint32_t x;
    if (++p->deep > MDM_DEEP) { x = mdm_bad(p, p->at, p->n, "too many commands are in each other"); p->at = p->n; }      /* \hat\hat\hat.. */
    else x = c == '{' ? mdm_braces(p) : c == '\\' ? mdm_command(p) : mdm_digit(c) ? mdm_number(p, 0) : mdm_one(p);
    p->deep--;
    return x;
}
static uint32_t mdm_scripts(MdmP *p, uint32_t base) {
    static const char *const primes[] = {"", "′", "″", "‴", "⁗"}; MdmTree *t = p->t;
    for (int rounds = 0;; rounds++) {                                 /* x^a^b: the second one counts for x^a. Not without end: each round is one more level of the tree */
        uint32_t sub = 0, sup = 0, tick = 0; const int can = (t->node[base].kind == MDM_OP || t->node[base].kind == MDM_FN) && t->node[base].a & MDM_O_LIMITS;
        int limits = can || (t->node[base].kind == MDM_ACCENT && t->node[base].a & 2), beside = can, more = 0;      /* what stands at a wide brace belongs above or below it */
        for (;;) {
            mdm_ws(p);
            if (p->at >= p->n) break;
            const uint8_t c = p->s[p->at];
            if (mdm_next(p, "limits")) { p->at += 7; limits = 1; beside = 0; }
            else if (mdm_next(p, "nolimits")) { p->at += 9; limits = beside = 0; }
            else if (c == '\'') { uint32_t k = 0; while (p->at < p->n && p->s[p->at] == '\'') { p->at++; k++; } if (sup || tick) { more = 1; p->at -= k; break; } while (k) { const uint32_t w = k > 4 ? 4 : k; if (!tick) tick = mdm_new(t, MDM_ROW); mdm_add(t, tick, mdm_say(t, MDM_OP, primes[w], 0)); k -= w; } }
            else if (c == '^') { if (sup) { more = 1; break; } p->at++; sup = mdm_arg(p); }
            else if (c == '_') { if (sub) { more = 1; break; } p->at++; sub = mdm_arg(p); }
            else break;
        }
        if (tick && sup) { mdm_add(t, tick, sup); sup = tick; } else if (tick) sup = tick;
        if (sub || sup) { base = mdm_three(p, MDM_SCRIPT, base, sub ? sub : mdm_none(p), sup ? sup : mdm_none(p)); t->node[base].a = (uint8_t)limits; t->node[base].b = (uint8_t)(limits && beside); }
        if (!more || rounds == 16) return base;
    }
}
/* {}_a^b: scripts without a base of their own */
static int mdm_loose(const MdmTree *t, uint32_t x) { const MdmNode *a = &t->node[x]; return a->kind == MDM_SCRIPT && !a->a && t->node[a->first].kind == MDM_ROW && !t->node[a->first].first; }
static void mdm_pair(MdmTree *t, uint32_t to, uint32_t from) { const uint32_t sub = t->node[t->node[from].first].next, sup = t->node[sub].next; mdm_add(t, to, sub); mdm_add(t, to, sup); }
static uint32_t mdm_many(MdmP *p, uint32_t x) {                       /* x with its scripts as MULTI */
    MdmTree *t = p->t; const uint32_t m = mdm_new(t, MDM_MULTI);
    if (t->node[x].kind == MDM_SCRIPT && !t->node[x].a) { const uint32_t base = t->node[x].first, sub = t->node[base].next, sup = t->node[sub].next; mdm_add(t, m, base); mdm_add(t, m, sub); mdm_add(t, m, sup); } else mdm_add(t, m, x);
    return m;
}
static uint32_t mdm_row(MdmP *p, int stop) {
    MdmTree *t = p->t; const uint32_t row = mdm_new(t, MDM_ROW); uint32_t pre = 0, before = 0; const int cells = stop == 'C' || stop == 'S' || stop == 'T';      /* before: the one ahead of the last */
    if (++p->deep > MDM_DEEP) { mdm_wrong(p, "too many groups are in each other"); mdm_add(t, row, mdm_said(t, MDM_BAD, p->s + p->at, p->n - p->at, 0)); p->at = p->n; }
    for (;;) {
        mdm_ws(p);
        if (p->at >= p->n) break;
        const uint8_t c = p->s[p->at]; const uint64_t at = p->at; uint32_t x;
        if (c == '}') { if (stop == '}' || stop == 'S') break; p->at++; x = mdm_bad(p, at, at + 1, "there is a } too many"); }
        else if (c == ']' && stop == ']') break;
        else if (c == '&' || mdm_line_end(p)) { if (cells) break; p->at += c == '&' ? 1 : 2; if (c == '&') x = mdm_bad(p, at, at + 1, "a & outside of a table"); else continue; }
        else if (mdm_next(p, "right")) { if (stop == 'R') break; p->at += 6; mdm_bracket(p); x = mdm_bad(p, at, p->at, "\\right without \\left"); }
        else if (mdm_next(p, "end")) { uint64_t a, b; if (stop == 'C') break; p->at += 4; mdm_raw(p, &a, &b); x = mdm_bad(p, at, p->at, "\\end without \\begin"); }
        else if (mdm_next(p, "displaystyle") || mdm_next(p, "textstyle") || mdm_next(p, "scriptstyle")) {      /* for all that follows in this group */
            const int large = mdm_next(p, "displaystyle");
            p->at = mdm_end(p->s, p->n, p->at); x = mdm_new(t, MDM_STYLE); t->node[x].a = (uint8_t)large; const uint32_t in = mdm_row(p, stop); mdm_add(t, x, in);
        } else {
            x = c == '^' || c == '_' || c == '\'' ? mdm_new(t, MDM_ROW) : mdm_atom(p);
            if (!x) continue;
            x = mdm_scripts(p, x);
        }
        if (mdm_loose(t, x)) {
            const uint32_t l = pre ? 0 : t->node[row].last; const int k = l ? t->node[l].kind : MDM_NONE;
            if (k == MDM_SYM || k == MDM_NUM || k == MDM_ROW || k == MDM_FENCE || k == MDM_MULTI || k == MDM_ACCENT || k == MDM_FN || k == MDM_TEXT || (k == MDM_SCRIPT && !t->node[l].a)) {      /* T^a{}_b: indices keep their order */
                uint32_t m = l;
                if (k != MDM_MULTI) { m = mdm_many(p, l); if (before) t->node[before].next = m; else t->node[row].first = m; t->node[row].last = m; t->node[m].next = 0; }
                mdm_pair(t, m, x); continue;
            }
            if (!pre) { pre = mdm_new(t, MDM_PRE); mdm_add(t, pre, x); } else mdm_add(t, pre, x);      /* they stand before what follows */
            continue;
        }
        if (pre && t->node[x].kind != MDM_SPACE) {
            const uint32_t m = mdm_many(p, x), mark = mdm_new(t, MDM_PRE); uint32_t l = t->node[pre].first;
            mdm_add(t, m, mark);
            while (l) { const uint32_t nx = t->node[l].next; mdm_pair(t, m, l); l = nx; }
            pre = 0; x = m;
        }
        before = t->node[row].last; mdm_add(t, row, x);
    }
    for (uint32_t l = pre ? t->node[pre].first : 0; l;) { const uint32_t nx = t->node[l].next; mdm_add(t, row, l); l = nx; }
    p->deep--;
    return row;
}
static void mdm_free(MdmTree *t) { free(t->node); free(t->text.p); memset(t, 0, sizeof *t); }
static void mdm_read(const uint8_t *s, uint64_t n, const MdmMacros *own, MdmTree *t) {
    WJBuf b = {NULL, 0, 0}; MdmEx x = {own, &b, 0, NULL};
    memset(t, 0, sizeof *t); mdm_new(t, MDM_NONE);                    /* number 0 is nobody */
    if (n > MDM_ROOM) x.why = "the formula is too long"; else mdm_expand(&x, s, n, 0);
    if (x.why) { const uint64_t l = n > MDM_ROOM ? 0 : n; t->root = mdm_said(t, MDM_BAD, s, l, 0); t->why = x.why; free(b.p); return; }
    MdmP p = {t, b.p, b.n, 0, 0, MDM_F_PLAIN};
    const uint32_t g = mdm_grid(&p, 'T', MDM_G_ALIGNED), l = t->node[g].first, c = t->node[l].first;
    t->root = l == t->node[g].last && c == t->node[l].last ? c : g;   /* one line without & is no table */
    free(b.p);
}

/* ================================================================ as MathML: HTML text, or the same elements as JSON for pages that make them one by one */

typedef struct { const MdmTree *t; WJBuf *o; int json, comma; } MdmW;
static void mdm_open(MdmW *w, const char *tag, ...) {                 /* then names and values of attributes, NULL */
    va_list a; const char *k; int any = 0;
    if (w->json) { vu_s(w->o, w->comma ? ",{\"t\":\"" : "{\"t\":\""); vu_s(w->o, tag); vu_s(w->o, "\""); } else { vu_s(w->o, "<"); vu_s(w->o, tag); }
    va_start(a, tag);
    while ((k = va_arg(a, const char *))) {
        const char *v = va_arg(a, const char *);
        if (!v) continue;
        if (w->json) { vu_s(w->o, any++ ? ",\"" : ",\"a\":{\""); vu_s(w->o, k); vu_s(w->o, "\":\""); vu_s(w->o, v); vu_s(w->o, "\""); } else { vu_s(w->o, " "); vu_s(w->o, k); vu_s(w->o, "=\""); vu_s(w->o, v); vu_s(w->o, "\""); }
    }
    va_end(a);
    vu_s(w->o, w->json ? any ? "},\"c\":[" : ",\"c\":[" : ">"); w->comma = 0;
}
static void mdm_close(MdmW *w, const char *tag) { if (w->json) vu_s(w->o, "]}"); else { vu_s(w->o, "</"); vu_s(w->o, tag); vu_s(w->o, ">"); } w->comma = 1; }
static void mdm_words(MdmW *w, const uint8_t *p, uint64_t n) { if (w->json) { if (w->comma) vu_s(w->o, ","); wj_quote(p, n, 0, w->o); } else mdv_html(w->o, p, n); w->comma = 1; }
static void mdm_leaf(MdmW *w, const char *tag, const MdmNode *x, const char *k, const char *v) { mdm_open(w, tag, k, v, NULL); mdm_words(w, w->t->text.p + x->at, x->n); mdm_close(w, tag); }
static int mdm_named(const MdmTree *t, uint32_t x) { const MdmNode *a = &t->node[x]; return a->kind == MDM_FN || ((a->kind == MDM_SCRIPT || a->kind == MDM_MULTI) && t->node[a->first].kind == MDM_FN); }
static void mdm_ml(MdmW *w, uint32_t x, int movable) {                /* always exactly one element */
    static const char *const size[] = {"", "1.2em", "1.8em", "2.4em", "3em"}; const MdmTree *t = w->t; const MdmNode *a = &t->node[x]; const uint32_t one = a->first, two = one ? t->node[one].next : 0, three = two ? t->node[two].next : 0;
    switch (a->kind) {
    case MDM_ROW: case MDM_LINE:
        if (one && !two) { mdm_ml(w, one, 0); return; }
        mdm_open(w, "mrow", NULL);
        for (uint32_t k = one; k; k = t->node[k].next) {
            const uint32_t nx = t->node[k].next;
            mdm_ml(w, k, 0);
            if (nx && mdm_named(t, k) && !(t->node[nx].kind == MDM_OP && t->node[nx].a & MDM_O_FENCE) && t->node[nx].kind != MDM_FENCE && t->node[nx].kind != MDM_SPACE) { mdm_open(w, "mspace", "width", "0.1667em", NULL); mdm_close(w, "mspace"); }      /* sin x, but sin(x) */
        }
        mdm_close(w, "mrow"); return;
    case MDM_SYM: mdm_leaf(w, "mi", a, "mathvariant", a->a ? "normal" : NULL); return;
    case MDM_NUM: mdm_leaf(w, "mn", a, NULL, NULL); return;
    case MDM_FN: if (movable) mdm_leaf(w, "mo", a, "movablelimits", "true"); else if (a->a & MDM_O_LIMITS) mdm_leaf(w, "mo", a, "movablelimits", "false"); else mdm_leaf(w, "mi", a, NULL, NULL); return;
    case MDM_TEXT: mdm_leaf(w, "mtext", a, "class", a->a == 1 ? "md-bold" : a->a == 2 ? "md-italic" : a->a == 3 ? "md-type" : NULL); return;
    case MDM_OP:
        mdm_open(w, "mo", "stretchy", a->b || a->a & MDM_O_GROW ? "true" : a->a & MDM_O_FENCE ? "false" : NULL, "minsize", a->b ? size[a->b] : NULL, "maxsize", a->b ? size[a->b] : NULL, "movablelimits", a->a & MDM_O_LIMITS ? movable ? "true" : "false" : NULL, NULL);
        mdm_words(w, t->text.p + a->at, a->n); mdm_close(w, "mo"); return;
    case MDM_FRAC:
        if (a->a == 2) {                                              /* slanted: MathML in browsers has no element for it */
            mdm_open(w, "mrow", NULL); mdm_open(w, "msup", NULL); mdm_open(w, "mrow", NULL); mdm_close(w, "mrow"); mdm_ml(w, one, 0); mdm_close(w, "msup"); mdm_open(w, "mo", "stretchy", "false", NULL); mdm_words(w, (const uint8_t *)"/", 1); mdm_close(w, "mo");
            mdm_open(w, "msub", NULL); mdm_open(w, "mrow", NULL); mdm_close(w, "mrow"); mdm_ml(w, two, 0); mdm_close(w, "msub"); mdm_close(w, "mrow"); return;
        }
        if (a->b) mdm_open(w, "mstyle", "displaystyle", a->b == 1 ? "true" : "false", NULL);
        mdm_open(w, "mfrac", "linethickness", a->a ? "0" : NULL, NULL); mdm_ml(w, one, 0); mdm_ml(w, two, 0); mdm_close(w, "mfrac");
        if (a->b) mdm_close(w, "mstyle");
        return;
    case MDM_ROOT: { const char *tag = t->node[two].kind == MDM_NONE ? "msqrt" : "mroot"; mdm_open(w, tag, NULL); mdm_ml(w, one, 0); if (t->node[two].kind != MDM_NONE) mdm_ml(w, two, 0); mdm_close(w, tag); return; }
    case MDM_SCRIPT: {
        static const char *const tag[2][4] = {{"mrow", "msub", "msup", "msubsup"}, {"mrow", "munder", "mover", "munderover"}}; const int is = (t->node[two].kind != MDM_NONE) | (t->node[three].kind != MDM_NONE) << 1; const char *g = tag[a->a ? 1 : 0][is];
        mdm_open(w, g, NULL); mdm_ml(w, one, a->b); if (is & 1) mdm_ml(w, two, 0); if (is & 2) mdm_ml(w, three, 0); mdm_close(w, g); return;
    }
    case MDM_MULTI:
        mdm_open(w, "mmultiscripts", NULL);
        for (uint32_t k = one; k; k = t->node[k].next) if (t->node[k].kind == MDM_PRE) { mdm_open(w, "mprescripts", NULL); mdm_close(w, "mprescripts"); } else mdm_ml(w, k, 0);
        mdm_close(w, "mmultiscripts"); return;
    case MDM_FENCE: mdm_open(w, "mrow", NULL); for (uint32_t k = one; k; k = t->node[k].next) if (t->node[k].kind != MDM_NONE) mdm_ml(w, k, 0); mdm_close(w, "mrow"); return;
    case MDM_ACCENT:
        if (a->a & 4) { mdm_open(w, "mrow", "class", "md-box", NULL); mdm_ml(w, one, 0); mdm_close(w, "mrow"); return; }
        mdm_open(w, a->a & 1 ? "munder" : "mover", a->a & 1 ? "accentunder" : "accent", "true", NULL); mdm_ml(w, one, 0);
        mdm_open(w, "mo", "stretchy", a->a & 2 ? "true" : "false", NULL); mdm_words(w, t->text.p + t->node[two].at, t->node[two].n); mdm_close(w, "mo"); mdm_close(w, a->a & 1 ? "munder" : "mover"); return;
    case MDM_GRID:
        mdm_open(w, "mtable", "class", a->a == MDM_G_SMALL ? "md-grid md-small" : a->a == MDM_G_ALIGNED ? "md-grid md-aligned" : "md-grid", "displaystyle", a->a == MDM_G_ALIGNED ? "true" : NULL, NULL);
        for (uint32_t l = one; l; l = t->node[l].next) {
            uint32_t c = 0;
            mdm_open(w, "mtr", NULL);
            for (uint32_t k = t->node[l].first; k; k = t->node[k].next, c++) {
                const char how = a->a == MDM_G_LEFT ? 'l' : a->a == MDM_G_ALIGNED ? (c & 1 ? 'l' : 'r') : a->a == MDM_G_GIVEN && c < a->n ? (char)t->text.p[a->at + c] : 'c';
                mdm_open(w, "mtd", "class", how == 'l' ? "md-left" : how == 'r' ? "md-right" : NULL, NULL); mdm_ml(w, k, 0); mdm_close(w, "mtd");
            }
            mdm_close(w, "mtr");
        }
        mdm_close(w, "mtable"); return;
    case MDM_SPACE: { char em[16]; snprintf(em, sizeof em, "%.*s", (int)(a->n < 12 ? a->n : 12), (const char *)t->text.p + a->at); mdm_open(w, "mspace", "width", em, NULL); mdm_close(w, "mspace"); return; }
    case MDM_STYLE: mdm_open(w, "mstyle", "displaystyle", a->a ? "true" : "false", NULL); mdm_ml(w, one, 0); mdm_close(w, "mstyle"); return;
    case MDM_BAD: mdm_open(w, "mtext", "class", "md-bad", NULL); mdm_words(w, t->text.p + a->at, a->n); mdm_close(w, "mtext"); return;
    default: mdm_open(w, "mrow", NULL); mdm_close(w, "mrow");
    }
}
static void mdm_mathml(const MdmTree *t, int block, int json, WJBuf *o) {
    MdmW w = {t, o, json, 0};
    mdm_open(&w, "math", "xmlns", json ? NULL : "http://www.w3.org/1998/Math/MathML", "display", block ? "block" : NULL, NULL); mdm_ml(&w, t->root, 0); mdm_close(&w, "math");
}

/* ================================================================ as text: in one line */

static const char mdm_up[] = "0⁰1¹2²3³4⁴5⁵6⁶7⁷8⁸9⁹+⁺−⁻=⁼(⁽)⁾aᵃbᵇcᶜdᵈeᵉfᶠgᵍhʰiⁱjʲkᵏlˡmᵐnⁿoᵒpᵖrʳsˢtᵗuᵘvᵛwʷxˣyʸzᶻTᵀβᵝγᵞδᵟ′′″″‴‴";
static const char mdm_down[] = "0₀1₁2₂3₃4₄5₅6₆7₇8₈9₉+₊−₋=₌(₍)₎aₐeₑhₕiᵢjⱼkₖlₗmₘnₙoₒpₚrᵣsₛtₜuᵤvᵥxₓβᵦγᵧρᵨφᵩχᵪ";
static int mdm_raise(const WJBuf *in, const char *map, WJBuf *o) {    /* 0: every character has a raised or lowered form */
    const uint64_t had = o->n, m = strlen(map);
    for (uint64_t k = 0; k < in->n;) {
        uint32_t c, f = 0, g = 0; uint64_t q = 0; k += mdv_cp(in->p + k, in->n - k, &c);
        if (c == ' ') continue;
        for (; q < m;) { q += mdv_cp((const uint8_t *)map + q, m - q, &f); q += mdv_cp((const uint8_t *)map + q, m - q, &g); if (f == c) break; f = 0; }
        if (q >= m && f != c) { o->n = had; return -1; }
        mdv_put(o, g);
    }
    return 0;
}
static void mdm_flat(const MdmTree *t, uint32_t x, WJBuf *o);
static void mdm_flat_in(const MdmTree *t, uint32_t x, WJBuf *o) {     /* with brackets, when it is more than one thing */
    while (t->node[x].kind == MDM_ROW && t->node[x].first && !t->node[t->node[x].first].next) x = t->node[x].first;
    const int k = t->node[x].kind, more = k == MDM_ROW || k == MDM_FRAC || k == MDM_STYLE;
    if (more) vu_s(o, "(");
    mdm_flat(t, x, o);
    if (more) vu_s(o, ")");
}
static void mdm_flat_script(const MdmTree *t, uint32_t x, int up, WJBuf *o) {
    WJBuf b = {NULL, 0, 0};
    if (t->node[x].kind == MDM_NONE) return;
    mdm_flat(t, x, &b);
    if (mdm_raise(&b, up ? mdm_up : mdm_down, o)) { vu_s(o, up ? "^" : "_"); mdm_flat_in(t, x, o); }
    free(b.p);
}
static void mdm_flat(const MdmTree *t, uint32_t x, WJBuf *o) {
    const MdmNode *a = &t->node[x]; const uint32_t one = a->first, two = one ? t->node[one].next : 0, three = two ? t->node[two].next : 0;
    switch (a->kind) {
    case MDM_ROW: case MDM_LINE: case MDM_STYLE: {
        int free_before = 0;                                          /* something stands before that an operator can join */
        for (uint32_t k = one; k; k = t->node[k].next) {
            const MdmNode *b = &t->node[k]; const int op = b->kind == MDM_OP, apart = op && b->a & MDM_O_APART && free_before && b->next;
            if (apart) vu_s(o, " ");
            mdm_flat(t, k, o);
            if (apart || (mdm_named(t, k) && b->next && !(t->node[b->next].kind == MDM_OP && t->node[b->next].a & MDM_O_FENCE) && t->node[b->next].kind != MDM_FENCE)) vu_s(o, " ");
            if (b->kind != MDM_SPACE) free_before = !op || (b->a & MDM_O_FENCE && b->n && strchr(")]|}", t->text.p[b->at]));
        }
        return;
    }
    case MDM_FRAC:
        if (a->a == 1) { mdm_flat(t, one, o); vu_s(o, " over "); mdm_flat(t, two, o); return; }
        mdm_flat_in(t, one, o); vu_s(o, "/"); mdm_flat_in(t, two, o); return;
    case MDM_ROOT:
        if (t->node[two].kind != MDM_NONE) mdm_flat_script(t, two, 1, o);
        vu_s(o, "√"); mdm_flat_in(t, one, o); return;
    case MDM_SCRIPT: if (t->node[one].kind == MDM_FN || t->node[one].kind == MDM_OP) mdm_flat(t, one, o); else mdm_flat_in(t, one, o); mdm_flat_script(t, two, 0, o); mdm_flat_script(t, three, 1, o); return;
    case MDM_MULTI: {
        uint32_t k = two; const uint32_t base = one;
        while (k && t->node[k].kind != MDM_PRE) k = t->node[k].next;
        for (uint32_t i = k ? t->node[k].next : 0; i; i = t->node[t->node[i].next].next) { mdm_flat_script(t, i, 0, o); mdm_flat_script(t, t->node[i].next, 1, o); }
        mdm_flat_in(t, base, o);
        for (uint32_t i = two; i && i != k; i = t->node[t->node[i].next].next) { mdm_flat_script(t, i, 0, o); mdm_flat_script(t, t->node[i].next, 1, o); }
        return;
    }
    case MDM_FENCE: for (uint32_t k = one; k; k = t->node[k].next) mdm_flat(t, k, o); return;
    case MDM_ACCENT: {
        uint32_t in = one, c;
        while (t->node[in].kind == MDM_ROW && t->node[in].first && !t->node[t->node[in].first].next) in = t->node[in].first;
        const MdmNode *b = &t->node[in]; const MdmAccent *e = a->a & 4 ? NULL : &mdm_accent[a->b];
        if (e && *e->over && b->kind == MDM_SYM && mdv_cp(t->text.p + b->at, b->n, &c) == b->n) { mdm_flat(t, in, o); vu_s(o, e->over); return; }
        if (!e) { vu_s(o, "["); mdm_flat(t, one, o); vu_s(o, "]"); return; }
        vu_s(o, e->name); vu_s(o, "("); mdm_flat(t, one, o); vu_s(o, ")"); return;
    }
    case MDM_GRID:
        for (uint32_t l = one; l; l = t->node[l].next) { for (uint32_t k = t->node[l].first; k; k = t->node[k].next) { mdm_flat(t, k, o); if (t->node[k].next) vu_s(o, a->a == MDM_G_ALIGNED ? " " : ", "); } if (t->node[l].next) vu_s(o, "; "); }
        return;
    case MDM_SPACE: if (a->n && t->text.p[a->at] != '-') vu_s(o, " "); return;
    case MDM_NONE: case MDM_PRE: return;
    default: wjb_put(o, t->text.p + a->at, a->n);
    }
}

/* ================================================================ as text: over several lines. A box has h lines of w places; line `base` stands on the line of the text */

#define MDM_AREA 4000000u                                             /* places of all boxes together; beyond it the formula stays in one line */
typedef struct { WJBuf *r; int64_t h, base; uint64_t w; } MdmBox;
typedef struct { const MdmTree *t; uint64_t area; int too; } MdmB;
static void mdm_fill(WJBuf *o, const char *c, uint64_t n) { const uint64_t l = strlen(c); while (n--) wjb_put(o, c, l); }
static void mdm_box_free(MdmBox *b) { for (int64_t k = 0; k < b->h; k++) free(b->r[k].p); free(b->r); memset(b, 0, sizeof *b); }
static MdmBox mdm_box(MdmB *m, int64_t h, int64_t base) { MdmBox b = {(WJBuf *)edit_xcalloc((size_t)(h + 1) * sizeof(WJBuf)), h, base, 0}; if ((m->area += (uint64_t)h) > MDM_AREA) m->too = 1; return b; }
static MdmBox mdm_box_line(MdmB *m, const uint8_t *p, uint64_t n) { MdmBox b = mdm_box(m, 1, 0); wjb_put(&b.r[0], p, n); b.w = mdv_wide(p, n); return b; }
static void mdm_box_row(MdmB *m, MdmBox *to, int64_t at, const MdmBox *b, int64_t k, uint64_t w, int how) {      /* line k of b into line at, as wide as w. how: l, c, r */
    const uint64_t room = w - b->w, l = how == 'l' ? 0 : how == 'r' ? room : room / 2; WJBuf *o = &to->r[at];
    if ((m->area += w) > MDM_AREA) { m->too = 1; return; }
    if (k < 0 || k >= b->h) { mdm_fill(o, " ", w); return; }
    mdm_fill(o, " ", l); wjb_put(o, b->r[k].p, b->r[k].n); mdm_fill(o, " ", room - l);
}
static void mdm_beside(MdmB *m, MdmBox *a, MdmBox *b) {               /* b goes to the right of a, and is gone */
    const int64_t up = a->base > b->base ? a->base : b->base, da = a->h - a->base, db = b->h - b->base, down = da > db ? da : db;
    if (up > a->base || down > da) {
        MdmBox c = mdm_box(m, up + down, up);
        for (int64_t k = 0; k < c.h && !m->too; k++) { const int64_t i = k - (up - a->base); if (i >= 0 && i < a->h) { c.r[k] = a->r[i]; memset(&a->r[i], 0, sizeof a->r[i]); } else mdm_box_row(m, &c, k, a, -1, a->w, 'l'); }
        c.w = a->w; mdm_box_free(a); *a = c;
    }
    for (int64_t k = 0; k < a->h && !m->too; k++) mdm_box_row(m, a, k, b, k - (a->base - b->base), b->w, 'l');
    a->w += b->w; mdm_box_free(b);
}
static int mdm_tall(const MdmTree *t, uint32_t x) {                  /* it needs several lines */
    const MdmNode *a = &t->node[x]; const uint32_t two = a->first ? t->node[a->first].next : 0;
    if (a->kind == MDM_GRID || (a->kind == MDM_FRAC && a->a != 2) || (a->kind == MDM_SCRIPT && a->a && two)) return 1;
    for (uint32_t k = a->first; k; k = t->node[k].next) if (mdm_tall(t, k)) return 1;
    return 0;
}
static MdmBox mdm_draw(MdmB *m, uint32_t x);
static MdmBox mdm_bar(MdmB *m, const MdmBox *in, const uint8_t *p, uint64_t n) {      /* a bracket as high as what it holds */
    static const char *const tall[][5] = {{"(", "⎛", "⎜", "⎝", "⎜"}, {")", "⎞", "⎟", "⎠", "⎟"}, {"[", "⎡", "⎢", "⎣", "⎢"}, {"]", "⎤", "⎥", "⎦", "⎥"}, {"{", "⎧", "⎪", "⎩", "⎨"}, {"}", "⎫", "⎪", "⎭", "⎬"}, {"|", "│", "│", "│", "│"}, {"‖", "║", "║", "║", "║"},
        {"⌊", "⎢", "⎢", "⎣", "⎢"}, {"⌋", "⎥", "⎥", "⎦", "⎥"}, {"⌈", "⎡", "⎢", "⎢", "⎢"}, {"⌉", "⎤", "⎥", "⎥", "⎥"}};
    size_t k = 0; const size_t kinds = sizeof tall / sizeof *tall;
    while (k < kinds && !mdm_is(p, n, tall[k][0])) k++;
    if (in->h < 2 || k == kinds) return mdm_box_line(m, p, n);
    const int brace = k == 4 || k == 5; const int64_t h = brace && in->h < 3 ? 3 : in->h; MdmBox b = mdm_box(m, h, in->base);
    for (int64_t i = 0; i < h; i++) vu_s(&b.r[i], tall[k][!i ? 1 : i == h - 1 ? 3 : brace && i == h / 2 ? 4 : 2]);
    b.w = 1; return b;
}
static MdmBox mdm_stack(MdmB *m, MdmBox *a, MdmBox *mid, MdmBox *b) { /* a over mid over b, in the middle; a and b may be empty */
    const uint64_t w = a->w > mid->w ? (a->w > b->w ? a->w : b->w) : mid->w > b->w ? mid->w : b->w; MdmBox c = mdm_box(m, a->h + mid->h + b->h, a->h + mid->base); int64_t at = 0; MdmBox *const l[3] = {a, mid, b};
    for (int k = 0; k < 3; k++) { for (int64_t i = 0; i < l[k]->h && !m->too; i++) mdm_box_row(m, &c, at++, l[k], i, w, 'c'); mdm_box_free(l[k]); }
    c.w = w; return c;
}
static MdmBox mdm_draw_grid(MdmB *m, uint32_t x) {
    const MdmTree *t = m->t; const MdmNode *a = &t->node[x]; uint32_t rows = 0, cols = 0, r = 0; int64_t h = 0;
    for (uint32_t l = a->first; l; l = t->node[l].next) { uint32_t c = 0; for (uint32_t k = t->node[l].first; k; k = t->node[k].next) c++; if (c > cols) cols = c; rows++; }
    MdmBox none; memset(&none, 0, sizeof none);
    if ((uint64_t)rows * cols > MDM_AREA / 8) { m->too = 1; return none; }
    MdmBox *b = (MdmBox *)edit_xcalloc(((size_t)rows * cols + 1) * sizeof *b); uint64_t *w = (uint64_t *)edit_xcalloc((cols + 1) * sizeof *w); int64_t *up = (int64_t *)edit_xcalloc((rows + 1) * sizeof *up), *down = (int64_t *)edit_xcalloc((rows + 1) * sizeof *down);
    for (uint32_t l = a->first; l; l = t->node[l].next, r++) {
        uint32_t c = 0;
        for (uint32_t k = t->node[l].first; k; k = t->node[k].next, c++) { MdmBox *q = &b[(size_t)r * cols + c]; *q = mdm_draw(m, k); if (q->w > w[c]) w[c] = q->w; if (q->base > up[r]) up[r] = q->base; if (q->h - q->base > down[r]) down[r] = q->h - q->base; }
        if (!down[r]) down[r] = 1;
        h += up[r] + down[r];
    }
    MdmBox o = mdm_box(m, h, h / 2); int64_t at = 0;
    for (r = 0; r < rows; r++) {
        for (int64_t i = 0; i < up[r] + down[r] && !m->too; i++, at++) for (uint32_t c = 0; c < cols && !m->too; c++) {
            const MdmBox *q = &b[(size_t)r * cols + c]; const char how = a->a == MDM_G_LEFT ? 'l' : a->a == MDM_G_ALIGNED ? (c & 1 ? 'l' : 'r') : a->a == MDM_G_GIVEN && c < a->n ? (char)t->text.p[a->at + c] : 'c';
            if (c) vu_s(&o.r[at], a->a == MDM_G_ALIGNED ? " " : "  ");
            mdm_box_row(m, &o, at, q, i - (up[r] - q->base), w[c], how);
        }
    }
    for (uint32_t c = 0; c < cols; c++) o.w += w[c] + (c ? a->a == MDM_G_ALIGNED ? 1 : 2 : 0);
    for (size_t k = 0; k < (size_t)rows * cols; k++) mdm_box_free(&b[k]);
    free(b); free(w); free(up); free(down); return o;
}
static MdmBox mdm_draw(MdmB *m, uint32_t x) {
    const MdmTree *t = m->t; const MdmNode *a = &t->node[x]; const uint32_t one = a->first, two = one ? t->node[one].next : 0, three = two ? t->node[two].next : 0; MdmBox none; memset(&none, 0, sizeof none);
    if (m->too) return none;
    if (!mdm_tall(t, x)) { WJBuf b = {NULL, 0, 0}; mdm_flat(t, x, &b); MdmBox o = mdm_box_line(m, b.p ? b.p : (const uint8_t *)"", b.n); free(b.p); return o; }
    switch (a->kind) {
    case MDM_ROW: case MDM_LINE: case MDM_STYLE: {
        MdmBox o = mdm_box_line(m, (const uint8_t *)"", 0); int some = 0;
        for (uint32_t k = one; k && !m->too; k = t->node[k].next) {
            const int apart = t->node[k].kind == MDM_OP && t->node[k].a & MDM_O_APART && some && t->node[k].next; MdmBox b, s;
            if (apart) { s = mdm_box_line(m, (const uint8_t *)" ", 1); mdm_beside(m, &o, &s); }
            b = mdm_draw(m, k); mdm_beside(m, &o, &b); some = 1;
            if (apart || (t->node[k].next && (mdm_named(t, k) || (t->node[k].kind == MDM_SCRIPT && t->node[k].a)))) { s = mdm_box_line(m, (const uint8_t *)" ", 1); mdm_beside(m, &o, &s); }
        }
        return o;
    }
    case MDM_FRAC: {
        MdmBox p = mdm_draw(m, one), q = mdm_draw(m, two), l = mdm_box(m, 1, 0); l.w = p.w > q.w ? p.w : q.w; if (l.w < 1) l.w = 1;
        if (!m->too) mdm_fill(&l.r[0], a->a == 1 ? " " : "─", l.w);
        return mdm_stack(m, &p, &l, &q);
    }
    case MDM_ROOT: {
        MdmBox in = mdm_draw(m, one), o = mdm_box(m, in.h + 1, in.base + 1), d; WJBuf b = {NULL, 0, 0};
        for (int64_t k = 0; k <= in.h && !m->too; k++) { vu_s(&o.r[k], !k ? " ┌" : k == in.h ? "╲│" : " │"); if (!k) mdm_fill(&o.r[k], "─", in.w); else mdm_box_row(m, &o, k, &in, k - 1, in.w, 'l'); }
        o.w = in.w + 2; mdm_box_free(&in);
        if (t->node[two].kind != MDM_NONE) { mdm_flat(t, two, &b); d = mdm_box_line(m, b.p ? b.p : (const uint8_t *)"", b.n); free(b.p); mdm_beside(m, &d, &o); return d; }
        return o;
    }
    case MDM_SCRIPT: {
        MdmBox base = mdm_draw(m, one), sub = t->node[two].kind == MDM_NONE ? none : mdm_draw(m, two), sup = t->node[three].kind == MDM_NONE ? none : mdm_draw(m, three);
        if (a->a) return mdm_stack(m, &sup, &base, &sub);
        const uint64_t w = sup.w > sub.w ? sup.w : sub.w; MdmBox c = mdm_box(m, sup.h + base.h + sub.h, sup.h + base.base);
        for (int64_t k = 0; k < c.h && !m->too; k++) { if (k < sup.h) mdm_box_row(m, &c, k, &sup, k, w, 'l'); else mdm_box_row(m, &c, k, &sub, k - sup.h - base.h, w, 'l'); }
        c.w = w; mdm_box_free(&sup); mdm_box_free(&sub); mdm_beside(m, &base, &c); return base;
    }
    case MDM_FENCE: {
        MdmBox in = mdm_draw(m, two), o; const MdmNode *l = &t->node[one], *r = &t->node[three];
        o = l->kind == MDM_OP ? mdm_bar(m, &in, t->text.p + l->at, l->n) : mdm_box_line(m, (const uint8_t *)"", 0);
        MdmBox z = r->kind == MDM_OP ? mdm_bar(m, &in, t->text.p + r->at, r->n) : mdm_box_line(m, (const uint8_t *)"", 0);
        mdm_beside(m, &o, &in); mdm_beside(m, &o, &z); return o;
    }
    case MDM_GRID: return mdm_draw_grid(m, x);
    case MDM_ACCENT: {                                                /* a line over or under it, or a box */
        MdmBox in = mdm_draw(m, one), l = mdm_box(m, 1, 0), no = none; l.w = in.w; if (!m->too) mdm_fill(&l.r[0], "─", l.w);
        if (a->a & 1) return mdm_stack(m, &no, &in, &l);
        return mdm_stack(m, &l, &in, &no);
    }
    default: { WJBuf b = {NULL, 0, 0}; mdm_flat(t, x, &b); MdmBox o = mdm_box_line(m, b.p ? b.p : (const uint8_t *)"", b.n); free(b.p); return o; }
    }
}
/* the formula as lines, each with a line end. wide: places there are; what needs more, or does not have to be high, is one line */
static void mdm_lines(const MdmTree *t, uint64_t wide, WJBuf *o) {
    if (mdm_tall(t, t->root)) {
        MdmB m = {t, 0, 0}; MdmBox b = mdm_draw(&m, t->root); const int fits = !m.too && b.w <= wide;
        for (int64_t k = 0; fits && k < b.h; k++) { uint64_t n = b.r[k].n; while (n && b.r[k].p[n - 1] == ' ') n--; wjb_put(o, b.r[k].p, n); vu_s(o, "\n"); }
        mdm_box_free(&b);
        if (fits) return;
    }
    mdm_flat(t, t->root, o); vu_s(o, "\n");
}
