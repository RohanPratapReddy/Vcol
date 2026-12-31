/* sets.c: sets of characters: ranges that rise and do not touch. Part of ../regex.c */
typedef struct { uint32_t (*r)[2]; uint32_t n, cap; } RgxSet;
#define RGX_TOP 0x10FFFFu
#define RGX_CATEGORIES 28u                                            /* so many of rgx_u_names are categories: the first ones, with two letters */

static void rgx_set_add(RgxSet *s, uint32_t a, uint32_t b) {
    if (s->n == s->cap) { s->cap = s->cap ? 2 * s->cap : 8; s->r = (uint32_t(*)[2])edit_xrealloc(s->r, (size_t)s->cap * sizeof *s->r); }
    s->r[s->n][0] = a; s->r[s->n++][1] = b;
}
static int rgx_set_cmp(const void *x, const void *y) { const uint32_t a = *(const uint32_t *)x, b = *(const uint32_t *)y; return a < b ? -1 : a > b; }
static void rgx_set_tidy(RgxSet *s) {
    uint32_t w = 0, k; for (k = 1; k < s->n && s->r[k][0] > s->r[k - 1][1]; k++) { }
    if (k < s->n) qsort(s->r, s->n, sizeof *s->r, rgx_set_cmp);
    for (k = 0; k < s->n; k++) {
        if (w && s->r[k][0] <= s->r[w - 1][1] + 1) { if (s->r[k][1] > s->r[w - 1][1]) s->r[w - 1][1] = s->r[k][1]; }
        else { s->r[w][0] = s->r[k][0]; s->r[w++][1] = s->r[k][1]; }
    }
    s->n = w;
}
static void rgx_set_join(RgxSet *s, const RgxSet *b) { for (uint32_t k = 0; k < b->n; k++) rgx_set_add(s, b->r[k][0], b->r[k][1]); rgx_set_tidy(s); }
/* what is in a and in b, or (less) in a and not in b */
static void rgx_set_cut(RgxSet *a, const RgxSet *b, int less) {
    RgxSet o = {NULL, 0, 0}; uint32_t j = 0;
    for (uint32_t i = 0; i < a->n; i++) {
        uint32_t lo = a->r[i][0]; const uint32_t hi = a->r[i][1]; int over = 0;
        while (j < b->n && b->r[j][1] < lo) j++;
        for (uint32_t k = j; k < b->n && b->r[k][0] <= hi; k++) {
            const uint32_t x = b->r[k][0] > lo ? b->r[k][0] : lo, y = b->r[k][1] < hi ? b->r[k][1] : hi;
            if (!less) rgx_set_add(&o, x, y); else if (x > lo) rgx_set_add(&o, lo, x - 1);
            if (y == hi) { over = 1; break; }
            lo = y + 1;
        }
        if (less && !over) rgx_set_add(&o, lo, hi);
    }
    free(a->r); *a = o;
}
static void rgx_set_not(RgxSet *a, int bytes) {                       /* all others; no halves of UTF-16 */
    RgxSet all = {NULL, 0, 0}; if (bytes) rgx_set_add(&all, 0, 255); else { rgx_set_add(&all, 0, 0xD7FF); rgx_set_add(&all, 0xE000, RGX_TOP); }
    rgx_set_cut(&all, a, 1); free(a->r); *a = all;
}
static uint32_t rgx_case_at(uint32_t c) {                             /* the first one in the table that is not below c */
    uint32_t a = 0, z = sizeof rgx_u_case / sizeof *rgx_u_case; while (a < z) { const uint32_t h = (a + z) / 2; if (rgx_u_case[h][0] < c) a = h + 1; else z = h; }
    return a;
}
/* every character with all that differ from it only in case */
static void rgx_set_nocase(RgxSet *s, int ascii) {
    const uint32_t n = s->n;
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t lo = s->r[k][0], hi = s->r[k][1];
        if (ascii) {
            const uint32_t a = lo > 'A' ? lo : 'A', b = hi < 'Z' ? hi : 'Z', c = lo > 'a' ? lo : 'a', d = hi < 'z' ? hi : 'z';
            if (a <= b) rgx_set_add(s, a + 32, b + 32);
            if (c <= d) rgx_set_add(s, c - 32, d - 32);
        } else for (uint32_t i = rgx_case_at(lo); i < sizeof rgx_u_case / sizeof *rgx_u_case && rgx_u_case[i][0] <= hi; i++) {
            const uint32_t me = rgx_u_case[i][0];
            for (uint32_t o = rgx_u_case[i][1]; o != me; o = rgx_u_case[rgx_case_at(o)][1]) if (o < lo || o > hi) rgx_set_add(s, o, o);
        }
    }
    rgx_set_tidy(s);
}
static void rgx_set_table(RgxSet *s, uint32_t k) { for (uint32_t i = 0; i < rgx_u_names[k].n; i++) rgx_set_add(s, rgx_u_pool[rgx_u_names[k].at + i][0], rgx_u_pool[rgx_u_names[k].at + i][1]); }
/* a name of Unicode without blanks and lines below: a category (l, lu, letter), a script, any, ascii. 0: there is none */
static int rgx_set_named(RgxSet *s, const char *name) {
    static const char *const lon[][2] = {{"letter", "l"}, {"mark", "m"}, {"number", "n"}, {"digit", "nd"}, {"punctuation", "p"}, {"punct", "p"}, {"symbol", "s"}, {"separator", "z"}, {"other", "c"}, {"uppercaseletter", "lu"},
        {"lowercaseletter", "ll"}, {"titlecaseletter", "lt"}, {"decimalnumber", "nd"}, {"mathsymbol", "sm"}, {"currencysymbol", "sc"}, {"control", "cc"}, {"cntrl", "cc"}, {"format", "cf"}, {"space", "whitespace"},
        {"alpha", "alphabetic"}, {"upper", "uppercase"}, {"lower", "lowercase"}, {"isalphabetic", "alphabetic"}};
    int some = 0;
    for (uint32_t k = 0; k < sizeof lon / sizeof *lon; k++) if (!strcmp(name, lon[k][0])) { name = lon[k][1]; break; }
    if (!strcmp(name, "any")) { rgx_set_add(s, 0, 0xD7FF); rgx_set_add(s, 0xE000, RGX_TOP); return 1; }
    if (!strcmp(name, "ascii")) { rgx_set_add(s, 0, 127); return 1; }
    if (!strcmp(name, "lc") || !strcmp(name, "l&")) return rgx_set_named(s, "lu") + rgx_set_named(s, "ll") + rgx_set_named(s, "lt") > 0;
    for (uint32_t k = 0; k < sizeof rgx_u_names / sizeof *rgx_u_names; k++) {
        const char *t = rgx_u_names[k].name;
        if (!strcmp(t, name) || (k < RGX_CATEGORIES && name[0] && !name[1] && t[0] == name[0])) { rgx_set_table(s, k); some = 1; }
    }
    rgx_set_tidy(s); return some;
}
