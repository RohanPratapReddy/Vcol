/* Code that nothing runs (SPEC 19.23), tested with the tools of trees.c: every word there is and many there are not, one bad file for every rule, random methods there and back as JSON, tables that
 * are changed, many damaged files. The library and the independent checker, which has a table of words and a verifier of its own, must give the same verdict.
 *   code [HOW_MANY [SEED [PART]]]      PART r: rules and inputs, w: words, t: random ones, c: changes, d: damaged ones, x: under a filter for system calls; else all */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define TREES_NO_MAIN
#include "trees.c"
#include "../backend/utils/graphs/code.h"
#include <signal.h>
#include <sys/stat.h>
#include <stdarg.h>

/* ---- a column from texts of JSON; NULL: a null row */
typedef struct { W5In in; W5Keep keep; WJBuf b; uint64_t *ends; uint8_t *valid; } Code;
static int code_make(Code *c, const char *const *t, uint64_t n) {
    memset(c, 0, sizeof *c);
    c->ends = malloc(n * 8 + 8); c->valid = malloc(n + 1);
    for (uint64_t k = 0; k < n; k++) { c->valid[k] = t[k] != NULL; if (t[k]) wjb_put(&c->b, t[k], strlen(t[k])); c->ends[k] = c->b.n; }
    const W5In x = {.name = (const uint8_t *)"code", .name_len = 4, .kind = W5I_TEXT, .rows = n, .bytes = c->b.p ? c->b.p : (const uint8_t *)"", .ends = c->ends, .valid = c->valid};
    er[0] = 0;
    return w5_nested_json(&x, W5I_CODE, NULL, 0, &c->in, &c->keep, er, sizeof er);
}
static void code_free(Code *c) { w5b_keep_free(&c->keep); free(c->b.p); free(c->ends); free(c->valid); }
static void code_same(const char *what, const char *const *t, uint64_t n, uint64_t at, uint64_t m) {
    W5Many *s = w5set_open(path, 2, er, sizeof er);
    W5Val v;
    CHECK(s && w5set_rows(s) == n, "%s: %s", what, er);
    if (!s) return;
    if (w5set_values(s, 0, at, m, &v, er, sizeof er)) { CHECK(0, "%s: %s", what, er); w5set_close(s); return; }
    for (uint64_t k = 0; k < m; k++) {
        const uint64_t a = k ? v.ends[k - 1] : 0, l = v.ends[k] - a; const char *x = t[at + k];
        const int is = !v.valid || v.valid[k];
        CHECK(is == (x != NULL) && (!x || (strlen(x) == l && !memcmp(x, v.bytes + a, l))), "%s, row %llu:\n  %.600s\n  %.*s", what, (unsigned long long)(at + k), x ? x : "null", (int)(l > 600 ? 600 : l), is ? (const char *)v.bytes + a : "null");
    }
    w5v_free(&v); w5set_close(s);
}

/* ---- random methods: nothing but whole blocks, so that every way to a word has the same height */
typedef struct { char *p; size_t n, cap; } Text;
static void say(Text *t, const char *f, ...) {
    va_list v; va_start(v, f);
    char b[400]; const int n = vsnprintf(b, sizeof b, f, v); va_end(v);
    if (t->n + (size_t)n + 1 > t->cap) { t->cap = (t->cap + (size_t)n) * 2 + 64; t->p = realloc(t->p, t->cap); }
    memcpy(t->p + t->n, b, (size_t)n + 1); t->n += (size_t)n;
}
typedef struct { uint64_t w[4000]; uint64_t n; uint64_t c[100][5], nc; uint64_t names, consts; int in_try; } Method;
#define PUSH(o, k, x) (m->w[m->n++] = W5C_WORD(o, k, x))
static uint32_t far_to(uint64_t from, uint64_t to) { return to >= from ? (uint32_t)(2 * (to - from)) : (uint32_t)(2 * (from - to) - 1); }
/* what a word takes and leaves, found out by asking the verifier */
static int fits(uint64_t w, uint64_t before, uint64_t after, uint64_t names, uint64_t consts) {
    static uint64_t x[140000]; uint64_t n = 0;
    x[n++] = W5C_WORD(1, 0, 0);
    for (uint64_t k = 0; k < before; k++) x[n++] = W5C_WORD(3, 0, k);
    x[n++] = w;
    for (uint64_t k = 0; k < after; k++) x[n++] = W5C_WORD(0x18, 0, 0);
    x[n++] = W5C_WORD(3, 0, 0); x[n++] = W5C_WORD(0x40, 0, 0);
    return !w5c_verify(x, n, NULL, 0, names, consts, NULL, NULL, 0);
}
static uint64_t number_for(unsigned op, unsigned kind, const Method *m) {
    for (int k = 0; k < 40; k++) {
        const uint64_t x = rng() % 3 ? rng() % 6 : rng() % (op == 3 ? UINT32_MAX : 40);
        for (uint64_t b = 0; b < 100; b++) if (fits(W5C_WORD(op, kind, x), b, 0, m->names, m->consts)) return x;
    }
    return UINT64_MAX;
}
static void some_word(Method *m) {                                     /* any word that goes on, with what it needs before it and nothing left behind it */
    char t[48];
    for (;;) {
        const unsigned op = 2 + (unsigned)(rng() % 0x50), kind = (unsigned)(rng() % 14);
        if (!w5c_word_name(W5C_WORD(op, kind, 0), t) || (op >= 0x38 && op <= 0x42 && op != 0x3A) || (op == 0x3B)) continue;
        const uint64_t x = number_for(op, kind, m);
        if (x == UINT64_MAX) continue;
        uint64_t b = 0, a = 0;
        while (!fits(W5C_WORD(op, kind, x), b, 0, m->names, m->consts)) b++;
        while (fits(W5C_WORD(op, kind, x), b, a + 1, m->names, m->consts)) a++;
        for (uint64_t k = 0; k < b; k++) PUSH(3, 0, rng() & UINT32_MAX);
        PUSH(op, kind, x);
        for (uint64_t k = 0; k < a; k++) PUSH(0x18, 0, 0);
        return;
    }
}
static void block(Method *m, int deep, uint64_t high) {
    for (int k = (int)(rng() % 4); k >= 0 && m->n < 1500; k--) {
        const uint64_t what = deep > 4 ? 9 : rng() % 10;
        if (what == 0) {                                               /* if */
            PUSH(3, 0, 1); const uint64_t at = m->n; PUSH(0x38, 1 + rng() % 4, 0);
            block(m, deep + 1, high); m->w[at] |= far_to(at, m->n); PUSH(0x33, 0, 0);
        } else if (what == 1) {                                        /* for */
            PUSH(3, 0, 1); PUSH(0x3A, 0, 0); const uint64_t at = m->n; PUSH(0x39, 0, 0); PUSH(0x18, 0, 0);
            block(m, deep + 1, high + 1); const uint64_t back = m->n; PUSH(0x38, 0, far_to(back, at));
            m->w[at] |= far_to(at, m->n); PUSH(0x18, 2, 0); PUSH(0x18, 1, 0);
        } else if (what == 2 && !m->in_try && m->nc < 100) {           /* try */
            const uint64_t a = m->n, flag = rng() % 2;
            m->in_try = 1; block(m, deep + 1, high); PUSH(0x33, 0, 0); m->in_try = 0;
            const uint64_t end = m->n; PUSH(0x38, 0, 0);
            m->c[m->nc][0] = a; m->c[m->nc][1] = end; m->c[m->nc][2] = m->n; m->c[m->nc][3] = high; m->c[m->nc++][4] = flag;
            for (uint64_t z = 0; z < flag + 1; z++) PUSH(0x18, 0, 0);
            m->w[end] |= far_to(end, m->n); PUSH(0x33, 0, 0);
        } else some_word(m);
    }
}
static void one_method(Text *t, uint64_t number, uint64_t many) {
    static const char *const docs[] = {"null", "true", "-7", "1.5", "\"text \\\" \xC3\xA9\"", "{\"bytes\":\"00ff\"}", "[1,[2,null]]", "\"\"", "123456789012345678901234567890"};
    Method *m = calloc(1, sizeof *m);
    m->names = rng() % 5; m->consts = rng() % 6;
    say(t, "{\"id\":\"C.m%llu\"", (unsigned long long)number);
    if (rng() % 3 == 0) say(t, ",\"about\":{\"arguments\":%d}", (int)(rng() % 9));
    if (rng() % 6) {
        PUSH(1, 0, 0); block(m, 0, 0); PUSH(3, 0, 0); if (rng() % 5) PUSH(0x40, 0, 0); else PUSH(0x41 + rng() % 2, 0, 1);
        say(t, ",\"words\":[");
        for (uint64_t k = 0; k < m->n; k++) { char w[48]; const unsigned op = W5C_OP(m->w[k]); const int goes = op == 0x38 || op == 0x39; say(t, "%s[\"%s\",%lld]", k ? "," : "", w5c_word_name(m->w[k], w), goes ? (long long)W5C_FAR(W5C_NUMBER(m->w[k])) : (long long)W5C_NUMBER(m->w[k])); }
        say(t, "]");
        if (rng() % 2) { say(t, ",\"lines\":["); for (uint64_t k = 0; k < m->n; k++) say(t, "%s%llu", k ? "," : "", (unsigned long long)(1 + k / 3 + number * 100)); say(t, "]"); }
        for (uint64_t k = 0; k < m->nc; k++) say(t, "%s[%llu,%llu,%llu,%llu,%llu]", k ? "," : ",\"catches\":[", (unsigned long long)m->c[k][0], (unsigned long long)m->c[k][1], (unsigned long long)m->c[k][2], (unsigned long long)m->c[k][3], (unsigned long long)m->c[k][4]);
        if (m->nc) say(t, "]");
    }
    for (uint64_t k = 0; k < m->names; k++) say(t, "%s\"n%llu\"", k ? "," : ",\"names\":[", (unsigned long long)(rng() % 20 * 10 + k));
    if (m->names) say(t, "]");
    for (uint64_t k = 0; k < m->consts; k++) {
        say(t, "%s", k ? "," : ",\"constants\":[");
        if (number + 1 < many && rng() % 3 == 0) say(t, "{\"method\":%llu}", (unsigned long long)(number + 1 + rng() % (many - number - 1))); else say(t, "%s", docs[rng() % 9]);
    }
    if (m->consts) say(t, "]");
    if (rng() % 3 == 0) say(t, ",\"source\":\"def m%llu():\\n    pass\"", (unsigned long long)number);
    say(t, "}");
    free(m);
}
static char *bundle(int nulls) {
    Text t = {0};
    if (nulls && rng() % 7 == 0) return NULL;
    say(&t, "{");
    if (rng() % 2) say(&t, "\"about\":{\"class\":\"C\",\"language\":\"cpython 3.14\"},");
    say(&t, "\"methods\":[");
    const uint64_t many = rng() % 5;
    for (uint64_t k = 0; k < many; k++) { if (k) say(&t, ","); one_method(&t, k, many); }
    say(&t, "]}");
    return t.p;
}
static void random_ones(uint64_t many) {
    for (uint64_t round = 0; round < many; round++) {
        char *t[40], what[60]; const uint64_t n = 1 + rng() % 12; Code c;
        for (uint64_t k = 0; k < n; k++) t[k] = bundle(1);
        snprintf(what, sizeof what, "random %llu", (unsigned long long)round);
        if (code_make(&c, (const char *const *)t, n)) CHECK(0, "%s: %s", what, er);
        else {
            CHECK(!put(&c.in, 1, round % 7 ? 1 : 9), "%s: %s", what, er); CHECK(both(what, NULL) == 1, "%s", what);
            code_same(what, (const char *const *)t, n, 0, n);
            const uint64_t at = rng() % n; code_same(what, (const char *const *)t, n, at, 1 + rng() % (n - at));
            if (round % 4 == 0) { CHECK(!through_arrow(round % 8 ? 3 : 1), "%s, through Arrow: %s", what, er); }
        }
        code_free(&c);
        for (uint64_t k = 0; k < n; k++) free(t[k]);
    }
}
/* a table that is changed: every row is the text that it was given */
static void changes(uint64_t rounds) {
    for (uint64_t round = 0; round < rounds; round++) {
        char *t[400], what[80]; uint64_t n = 3 + rng() % 20; Code c;
        W5Write w = {.level = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20};
        for (uint64_t k = 0; k < n; k++) t[k] = bundle(1);
        CHECK(!code_make(&c, (const char *const *)t, n), "changes: %s", er); CHECK(!put(&c.in, 1, 1), "changes: %s", er); code_free(&c);
        for (int step = 0; step < 8; step++) {
            const uint64_t how = rng() % 4; int bad = 0; char *u[12]; const uint64_t m = 1 + rng() % 8;
            if (how < 2) for (uint64_t k = 0; k < m; k++) u[k] = bundle(how == 0 || rng() % 2);
            if (how == 0) { bad = code_make(&c, (const char *const *)u, m) || w5_append(path, &c.in, 1, &w, NULL, er, sizeof er); for (uint64_t k = 0; k < m; k++) t[n++] = u[k]; code_free(&c); }
            else if (how == 1) {
                uint64_t at[12], q = m < n ? m : n;
                for (uint64_t k = 0; k < q; k++) at[k] = k * (n / q);
                bad = code_make(&c, (const char *const *)u, q) || w5_update_rows(path, at, q, &c.in, 1, &w, er, sizeof er);
                for (uint64_t k = 0; k < m; k++) if (k < q) { free(t[at[k]]); t[at[k]] = u[k]; } else free(u[k]);
                code_free(&c);
            } else if (how == 2 && n > 4) {
                const uint64_t a = rng() % (n - 2);
                bad = w5_delete(path, a, 2, &w, er, sizeof er);
                free(t[a]); free(t[a + 1]); memmove(t + a, t + a + 2, (n - a - 2) * sizeof *t); n -= 2;
            } else if (how == 3) bad = w5_compact(path, &w, er, sizeof er);
            snprintf(what, sizeof what, "changes %llu, step %d, %llu", (unsigned long long)round, step, (unsigned long long)how);
            CHECK(!bad, "%s: %s", what, er);
            code_same(what, (const char *const *)t, n, 0, n);
        }
        CHECK(!w5_compact(path, &w, er, sizeof er), "changes: %s", er);
        CHECK(both("changes, at the end", NULL) == 1, "changes, at the end"); code_same("changes, at the end", (const char *const *)t, n, 0, n);
        for (uint64_t k = 0; k < n; k++) free(t[k]);
    }
}

/* ---- by hand: stored columns with something else in them */
static int c_hand(Hand *h, const char *const *t, uint64_t n) {
    static Code c;                                                    /* the stored columns look at the memory of the input: it stays until the next one */
    W5Opt o; w5_options(&o, 3, 100, 0, 0, 1, 0);
    memset(h, 0, sizeof *h);
    code_free(&c);
    if (code_make(&c, t, n)) { code_free(&c); memset(&c, 0, sizeof c); return -1; }
    if (!(h->b = w5b_build(&c.in, 1, &o, NULL, 0, er, sizeof er))) return -1;
    h->c = w5b_cols(h->b, &h->n); h->s = w5b_spaces(h->b, &h->ns);
    return 0;
}
static W5Col *in_part(Hand *h, int table, int role) {
    if (!table) return role ? part(h, role) : &h->c[0];
    for (uint32_t i = 0; i < h->n; i++) if (h->c[i].role == role && h->c[i].parent != W5_NONE && h->c[h->c[i].parent].role == table && h->c[h->c[i].parent].parent == 0) return &h->c[i];
    return NULL;
}
static const char SMALL[] = "{\"methods\":[{\"id\":\"f\",\"words\":[[\"seal\",0],[\"get local\",0],[\"go if false\",5],[\"const\",0],[\"get global\",1],[\"drop value\",0],[\"return\",0],[\"int\",7],[\"return\",0],[\"drop value\",0],[\"again\",0]],"
    "\"lines\":[1,1,1,2,2,2,2,3,3,4,4],\"catches\":[[3,6,9,0,1]],\"names\":[\"x\",\"y\"],\"constants\":[1,{\"method\":1},{\"method\":2}],\"source\":\"s\"},"
    "{\"id\":\"g\",\"words\":[[\"seal\",0],[\"const\",0],[\"return\",0]],\"constants\":[{\"method\":2}]},{\"id\":\"h\"}]}";
enum { C_NOTHING, C_NUMBER, C_ROLE, C_SPACE, C_TAIL, C_ELEM, C_NULLS };
static void c_rule(const char *what, int how, int table, int role, uint64_t at, uint64_t v, int want) {
    const char *const t[1] = {SMALL}; Hand h; char why[400] = "";
    if (c_hand(&h, t, 1)) { CHECK(0, "%s: %s", what, er); return; }
    W5Col *c = in_part(&h, table, role);
    if (!c) CHECK(0, "%s: the part is not there", what);
    else {
        if (how == C_NUMBER) set(c, at, v);
        if (how == C_ROLE) c->role = (uint8_t)v;
        if (how == C_SPACE) c->space = (uint32_t)v;
        if (how == C_TAIL) c->tail[at] = (uint8_t)v;
        if (how == C_ELEM) c->elem = c->dtype = (uint32_t)v;
        if (how == C_NULLS) c->nulls = v;
        if (hand_write(&h)) CHECK(want == 0, "%s: %s", what, er); else { const int got = both(what, why); CHECK(got == want, "%s: %s", what, got ? "accepted" : why); }
    }
    w5b_free(h.b);
}
static void word_at(const char *what, uint64_t at, unsigned op, unsigned kind, uint32_t x, int want) { c_rule(what, C_NUMBER, W5R_WORDS, W5R_WORD, at, W5C_WORD(op, kind, x), want); }
static void rules_(void) {
    const int W = W5R_WORDS, M = W5R_METHODS, C = W5R_CATCHES, K = W5R_CONSTANTS;
    c_rule("whole", C_NOTHING, 0, 0, 0, 0, 1);
    c_rule("no seal", C_NUMBER, W, W5R_WORD, 0, W5C_WORD(3, 0, 0), 0); word_at("a second seal", 1, 1, 0, 0, 0); word_at("a seal with a number", 0, 1, 0, 1, 0); c_rule("another classifier", C_NUMBER, W, W5R_WORD, 7, 0x1E03000000000000ull, 0);
    c_rule("the empty byte", C_NUMBER, W, W5R_WORD, 7, 0x1F03000100000000ull, 0); word_at("no such word", 7, 0x05, 0, 0, 0); word_at("no such kind", 1, 0x10, 14, 0, 0); word_at("put method", 1, 0x11, 5, 0, 0);
    word_at("a name that is not there", 1, 0x10, 0, 2, 0); word_at("a constant that is not there", 3, 2, 0, 3, 0); word_at("a constant that is a method", 3, 2, 0, 1, 1); word_at("return with a number", 6, 0x40, 0, 1, 0);
    word_at("takes more than there is", 1, 0x20, 0, 0, 0); word_at("another height", 5, 0x33, 0, 0, 1); word_at("a value left at the end is not wrong", 3, 0x19, 0, 1, 0); word_at("runs off the end", 10, 0x18, 0, 0, 0);
    word_at("leads to the seal", 2, 0x38, 2, 3, 0); word_at("leads before the method", 2, 0x38, 2, 7, 0); word_at("leads behind the method", 2, 0x38, 2, 18, 0); word_at("leads to itself", 2, 0x38, 2, 0, 0); word_at("leads very far", 2, 0x38, 2, UINT32_MAX, 0);
    word_at("two heights at one word", 2, 0x38, 2, 12, 0); word_at("on itself forever", 1, 0x38, 0, 0, 1); word_at("a bad distance where nothing gets to", 1, 0x38, 0, 0, 1);
    c_rule("a word that is no word where nothing gets to", C_NUMBER, W, W5R_WORD, 7, 0, 0);
    c_rule("a catch from the seal", C_NUMBER, C, W5R_FROM, 0, 0, 0); c_rule("a catch of nothing", C_NUMBER, C, W5R_FROM, 0, 6, 0); c_rule("a catch behind the method", C_NUMBER, C, W5R_UNTIL, 0, 12, 0); c_rule("a catch to the end", C_NUMBER, C, W5R_FROM, 0, 4, 1);
    c_rule("a handler that is the seal", C_NUMBER, C, W5R_HANDLER, 0, 0, 0); c_rule("a handler behind the method", C_NUMBER, C, W5R_HANDLER, 0, 11, 0); c_rule("a catch below the pile", C_NUMBER, C, W5R_PILE, 0, 3, 0); c_rule("a handler with another height", C_NUMBER, C, W5R_PILE, 0, 0, 0);
    c_rule("a catch down to 1001", C_NUMBER, C, W5R_PILE, 0, 2002, 0);
    c_rule("a method inside of itself", C_NUMBER, K, W5R_INNER, 1, 1, 0); c_rule("a method inside of a later one", C_NUMBER, K, W5R_INNER, 3, 1, 0); c_rule("a method that is not there", C_NUMBER, K, W5R_INNER, 1, 4, 0); c_rule("a document and a method", C_NUMBER, K, W5R_INNER, 0, 2, 0);
    c_rule("neither document nor method", C_NUMBER, K, W5R_INNER, 1, 0, 0); c_rule("another later method", C_NUMBER, K, W5R_INNER, 1, 3, 1);
    c_rule("words of no method", C_NUMBER, M, W5R_TO_WORDS, 2, 13, 0); c_rule("words that go back", C_NUMBER, M, W5R_TO_WORDS, 1, 10, 0); c_rule("too many words", C_NUMBER, M, W5R_TO_WORDS, 2, 15, 0); c_rule("names of another", C_NUMBER, M, W5R_TO_NAMES, 0, 1, 0);
    c_rule("constants of another", C_NUMBER, M, W5R_TO_CONSTANTS, 0, 4, 0); c_rule("a catch without words", C_NUMBER, M, W5R_TO_CATCHES, 0, 0, 0); c_rule("a method in no row", C_NUMBER, M, W5R_ENDS, 0, 2, 0); c_rule("words in no row", C_NUMBER, W, W5R_ENDS, 0, 13, 0);
    c_rule("settings", C_TAIL, 0, 0, 9, '2', 0); c_rule("nulls without any", C_NULLS, 0, 0, 0, 1, 0); c_rule("a table with nulls", C_NULLS, 0, W5R_WORDS, 0, 1, 0);
    c_rule("no words", C_ROLE, 0, W5R_WORDS, 0, W5R_NODES, 0); c_rule("words twice", C_ROLE, 0, W5R_CATCHES, 0, W5R_WORDS, 0); c_rule("a line that is a word", C_ROLE, W, W5R_LINE, 0, W5R_WORD, 0); c_rule("a line elsewhere", C_ROLE, W, W5R_LINE, 0, W5R_INNER, 0);
    c_rule("a source as a name", C_ROLE, M, W5R_SOURCE_TEXT, 0, W5R_KEY, 0); c_rule("a role nobody knows", C_ROLE, W, W5R_LINE, 0, 81, 0); c_rule("words that are signed", C_ELEM, W, W5R_WORD, 0, 0x43, 0);
    c_rule("a tree with parts of code", C_ELEM, 0, 0, 0, 0xED, 0); c_rule("lines in the space of the methods", C_SPACE, W, W5R_LINE, 0, 1, 0);
}
static void inputs_(void) {
    static const struct { const char *text, *why; } bad[] = {{"[]", "methods"}, {"{", "row 0"}, {"{\"methods\":3}", "methods"}, {"{\"methods\":[{}]}", "id"}, {"{\"methods\":[{\"id\":\"f\",\"words\":[[\"run\",0]]}]}", "no word 'run'"},
        {"{\"methods\":[{\"id\":\"f\",\"words\":[[\"seal\",-1]]}]}", "number"}, {"{\"methods\":[{\"id\":\"f\",\"words\":[[\"seal\"]]}]}", "list of a name"}, {"{\"methods\":[{\"id\":\"f\",\"words\":[[\"seal\",0]],\"lines\":[]}]}", "one line for each"},
        {"{\"methods\":[{\"id\":\"f\",\"catches\":[[1,2]]}]}", "five"}, {"{\"methods\":[{\"id\":\"f\",\"names\":[1]}]}", "no text"}, {"{\"methods\":[{\"id\":\"f\",\"constants\":[{\"method\":-1}]}]}", "no number"}, {"{\"methods\":[{\"id\":\"f\",\"words\":[],\"instructions\":[]}]}", "as well"},
        {"{\"language\":\"cpython 3.14\",\"methods\":[{\"id\":\"f\",\"instructions\":[[\"NOP\",0]]}]}", "six"}, {"{\"language\":\"cpython 3.14\",\"methods\":[{\"id\":\"f\",\"instructions\":[[\"LOAD_NAME\",0,null,null,1,1]]}]}", "needs a name"},
        {"{\"language\":\"cpython 3.14\",\"methods\":[{\"id\":\"f\",\"instructions\":[[\"JUMP_FORWARD\",0,null,null,1,0]]}]}", "where it leads"}, {"{\"language\":\"cpython 3.14\",\"strict\":true,\"methods\":[{\"id\":\"f\",\"instructions\":[[\"WHAT\",0,null,null,1,0]]}]}", "no words for WHAT"},
        {"{\"language\":\"cpython 3.14\",\"strict\":true,\"methods\":[{\"id\":\"f\",\"instructions\":[[\"POP_TOP\",0,null,null,1,-1]]}]}", "takes more"}, {"{\"language\":\"cpython 3.14\",\"strict\":true,\"methods\":[{\"id\":\"f\",\"instructions\":[[\"LOAD_SMALL_INT\",1,null,null,1,2]]}]}", "by 2, not by 1"},
        {"{\"language\":\"cpython 3.13\",\"strict\":true,\"methods\":[{\"id\":\"f\",\"instructions\":[]}]}", "another language"}, {"{\"language\":\"cpython 3.14\",\"methods\":[{\"id\":\"f\",\"instructions\":[[\"FOR_ITER\",0,null,9,1,1]]}]}", "wrong type"}};
    for (size_t k = 0; k < sizeof bad / sizeof *bad; k++) { Code c; const int rc = code_make(&c, &bad[k].text, 1); CHECK(rc && strstr(er, bad[k].why), "input %s: %s", bad[k].text, rc ? er : "accepted"); code_free(&c); }
    static const char *const late[] = {"{\"methods\":[{\"id\":\"f\",\"words\":[[\"seal\",0],[\"return\",0]]}]}", "{\"methods\":[{\"id\":\"f\",\"constants\":[{\"method\":0}]}]}", "{\"methods\":[{\"id\":\"f\",\"words\":[]  ,\"catches\":[[1,2,3,0,0]]}]}"};
    for (int k = 0; k < 3; k++) { Code c; CHECK(code_make(&c, &late[k], 1) && strstr(er, "method 0"), "%s: %s", late[k], er); code_free(&c); }
    /* from dis to words: the ways go to the right words, what cannot be said keeps its name and its constants */
    static const char *const from[] = {"{\"language\":\"cpython 3.14\",\"about\":{\"a\":1},\"methods\":[{\"id\":\"f\",\"instructions\":[[\"RESUME\",0,null,null,0,0],[\"LOAD_FAST_BORROW_LOAD_FAST_BORROW\",1,[\"a\",\"b\"],null,2,2],[\"COMPARE_OP\",2,null,null,2,-1],[\"POP_JUMP_IF_FALSE\",3,null,6,2,-1],"
        "[\"LOAD_GLOBAL\",1,\"g\",null,3,2],[\"RETURN_VALUE\",0,null,null,3,0],[\"NOP\",0,null,null,4,0],[\"LOAD_CONST\",0,null,null,4,1],[\"RETURN_VALUE\",0,null,null,4,0]],\"catches\":[[4,5,7,0,0]],\"constants\":[null]},"
        "{\"id\":\"g\",\"about\":{\"x\":2},\"instructions\":[[\"NEW_ONE\",0,null,null,0,0]],\"constants\":[{\"method\":2}],\"source\":\"s\"},{\"id\":\"h\",\"instructions\":[[\"NEW_ONE\",0,null,null,0,0]]}]}"},
        *const to[] = {"{\"about\":{\"a\":1},\"methods\":[{\"id\":\"f\",\"words\":[[\"seal\",0],[\"get local\",0],[\"get local\",1],[\"test <\",0],[\"go if false\",4],[\"get global\",2],[\"fixed nothing\",0],[\"return\",0],[\"const\",0],[\"return\",0]],\"lines\":[0,2,2,2,2,3,3,3,4,4],"
        "\"catches\":[[5,7,8,0,0]],\"names\":[\"a\",\"b\",\"g\"],\"constants\":[null]},{\"id\":\"g\",\"about\":{\"unknown\":\"no words for NEW_ONE\",\"x\":2},\"constants\":[{\"method\":2}],\"source\":\"s\"},{\"id\":\"h\",\"about\":{\"unknown\":\"no words for NEW_ONE\"}}]}"};
    Code c;
    /* the handler has one value, the word it leads to has none: refused by our own rules, so only its name stays */
    CHECK(!code_make(&c, from, 1), "from dis: %s", er); CHECK(!put(&c.in, 1, 1), "from dis: %s", er); CHECK(both("from dis", NULL) == 1, "from dis");
    W5Many *s = w5set_open(path, 2, er, sizeof er); W5Val v;
    if (s && !w5set_values(s, 0, 0, 1, &v, er, sizeof er)) { char *said = calloc(1, (size_t)v.ends[0] + 1); memcpy(said, v.bytes, (size_t)v.ends[0]); CHECK(strstr(said, "two heights") || strstr(said, "equally high"), "from dis: %s", said); free(said); w5v_free(&v); } else CHECK(0, "from dis: %s", er);
    if (s) w5set_close(s);
    code_free(&c);
    char *good = strdup(from[0]), *x = strstr(good, "\"catches\":[[4,5,7,0,0]]"); memcpy(x, "\"catches\":[[1,1,7,0,0]]", 23);
    char *want = strdup(to[0]), *y = strstr(want, "\"catches\":[[5,7,8,0,0]],"); memmove(y, y + 24, strlen(y + 24) + 1);
    CHECK(!code_make(&c, (const char *const *)&good, 1) && !put(&c.in, 1, 1), "from dis: %s", er); CHECK(both("from dis", NULL) == 1, "from dis"); code_same("from dis", (const char *const *)&want, 1, 0, 1); code_free(&c); free(good); free(want);
    /* the listing: no control characters, no ways out of a line */
    static const char *const odd[] = {"{\"methods\":[{\"id\":\"a\\u001b[2J\",\"words\":[[\"seal\",0],[\"fixed nothing\",0],[\"fixed nothing\",0],[\"import module\",0],[\"get global\",1],[\"get method\",2],[\"drop value\",0],[\"drop value\",0],[\"return\",0]],\"names\":[\"os\\npath\",\"\\u202eevil\",\"run\"]}]}"};
    CHECK(!code_make(&c, odd, 1) && !put(&c.in, 1, 1), "listing: %s", er); code_free(&c);
    s = w5set_open(path, 2, er, sizeof er);
    for (int k = 0; s && k < 3; k++) {
        WJBuf o = {0}; int clean = 1;
        CHECK(!w5c_print(s, 0, 0, k == 1 ? "a\033[2J" : NULL, k == 2, &o, er, sizeof er), "listing: %s", er);
        for (uint64_t q = 0; q < o.n; q++) clean &= (o.p[q] >= 32 && o.p[q] < 127) || o.p[q] == '\n';
        wjb_put(&o, "", 1); CHECK(clean && strstr((char *)o.p, k == 2 ? "\"os\\npath\"" : "\\u001b[2J"), "listing: %s", (char *)o.p); free(o.p);
    }
    WJBuf o = {0}; CHECK(s && w5c_print(s, 0, 0, "nobody", 0, &o, er, sizeof er) && strstr(er, "nobody"), "listing: %s", er); free(o.p);
    if (s) w5set_close(s);
}
/* every word: what the library says it takes and leaves, the checker says as well; and all that is no word */
static int file_of(const uint64_t *w, uint64_t n) {                    /* a file with one method, 40000 names and constants are not needed: 3 of each */
    static const char *const t[1] = {"{\"methods\":[{\"id\":\"f\",\"words\":[[\"seal\",0],[\"int\",0],[\"return\",0]],\"names\":[\"a\",\"b\",\"c\"],\"constants\":[1,2,3]}]}"};
    Hand h;
    if (c_hand(&h, t, 1)) { CHECK(0, "%s", er); return -2; }
    W5Col *c = in_part(&h, W5R_WORDS, W5R_WORD), *e = in_part(&h, W5R_WORDS, W5R_ENDS), *to = in_part(&h, W5R_METHODS, W5R_TO_WORDS);
    uint8_t *was = c->data.p; const uint32_t sp = c->space, ts = 0;
    (void)ts;
    c->data.p = (uint8_t *)(uintptr_t)w; c->data.n = c->rows = n; h.s[sp].rows = n; set(e, 0, n);
    uint32_t big = (uint32_t)n; uint8_t *tw = to->data.p; const int tow = (int)to->data.w; to->data.p = (uint8_t *)&big; to->data.w = 4; to->dtype = to->elem = 0x52;
    int rc = hand_write(&h) ? -2 : both("a word", NULL);
    c->data.p = was; to->data.p = tw; to->data.w = (uint32_t)tow;
    w5b_free(h.b);
    return rc;
}
static void words(int part_, int parts) {
    static const uint32_t some[] = {0, 1, 2, 3, 4, 5, 6, 8, 15, 16, 17, 255, 256, 1000, 1001, 65536, 65537, 0xFFFFFF, 0x1000000, UINT32_MAX};
    static uint64_t x[140000];
    uint64_t known = 0, unknown = 0;
    for (unsigned op = 0; op < 256; op++) for (unsigned kind = 0; kind < 16; kind++) {
        char t[48];
        if ((int)((op * 16 + kind) % (unsigned)parts) != part_) continue;
        const int is = w5c_word_name(W5C_WORD(op, kind, 0), t) != NULL, goes = op == 0x38 || op == 0x39 || (op == 0x3B && !kind);
        if (!is && op >= 0x60 && (op % 16 || kind)) continue;
        for (size_t z = 0; z < sizeof some / sizeof *some; z++) {
            const uint64_t w = W5C_WORD(op, kind, goes ? 2 : some[z]);
            if ((!is && z > 1) || (goes && z)) break;
            uint64_t b = 0, a = 0; const int ends = op >= 0x40 && op <= 0x42;
            while (b <= 1005 && !fits(w, b, 0, 3, 3)) b++;
            if (b > 1005) {                                            /* not allowed, or more than a pile holds */
                x[0] = W5C_WORD(1, 0, 0); for (uint64_t k = 0; k < 1000; k++) x[1 + k] = W5C_WORD(3, 0, 0);
                x[1001] = w; x[1002] = W5C_WORD(0x40, 0, 0);
                const int whole = !w5c_verify(x, 1003, NULL, 0, 3, 3, NULL, NULL, 0);          /* a swap of all 1000 */
                CHECK(file_of(x, 1003) == whole && (!whole || op == 0x1A), "word %x %x %x is taken", op, kind, some[z]); unknown++;
                continue;
            }
            while (!ends && a < 1100 && fits(w, b, a + 1, 3, 3)) a++;
            known++;
            for (int how = 0; how < 3; how++) {                        /* as it is; one value less; one taken too many behind it */
                if ((how == 1 && !b) || (how == 2 && ends)) continue;
                uint64_t n = 0;
                x[n++] = W5C_WORD(1, 0, 0);
                for (uint64_t k = how == 1; k < b; k++) x[n++] = W5C_WORD(3, 0, 0);
                x[n++] = w;
                for (uint64_t k = 0; k < a + (how == 2); k++) x[n++] = W5C_WORD(0x18, 0, 0);
                x[n++] = W5C_WORD(3, 0, 0); x[n++] = W5C_WORD(0x40, 0, 0);
                const int got = file_of(x, n);
                CHECK(got == (how == 0), "word %s %x, takes %llu, leaves %llu, case %d: %d", t, some[z], (unsigned long long)b, (unsigned long long)a, how, got);
            }
        }
    }
    printf("words: %llu taken, %llu refused\n", (unsigned long long)known, (unsigned long long)unknown);
}
static void c_damaged(uint64_t many) {
    uint64_t taken = 0; char why[400], name[60];
    for (uint64_t k = 0; k < many; k++) {
        char *t[6]; const uint64_t n = 1 + rng() % 5; Hand h;
        for (uint64_t q = 0; q < n; q++) t[q] = bundle(1);
        if (c_hand(&h, (const char *const *)t, n)) { CHECK(0, "%s", er); continue; }
        for (int z = 1 + (int)(rng() % 2); z--;) {
            W5Col *c = &h.c[rng() % h.n];
            for (int q = 0; q < 6 && !(c->parent != W5_NONE && c->parent && h.c[c->parent].parent == 0); q++) c = &h.c[rng() % h.n];
            const uint64_t what = rng() % 24;
            if (what == 0) c->role = (uint8_t)(rng() % 3 ? 62 + rng() % 20 : rng() % 34);
            else if (what == 1) { const uint32_t v = (uint32_t)(rng() % h.ns); if (h.s[v].rows <= h.s[c->space].rows && !c->ndims) { c->space = v; c->rows = h.s[v].rows; if (c->has_data) c->data.n = c->rows; } }
            else if (what == 2 && c->dtype == 0xF0) c->tail[rng() % c->tail_len] ^= (uint8_t)(1u << rng() % 7);
            else if (what == 3) c->nulls = rng() % 2;
            else if (what == 4 && c->parent != W5_NONE) c->parent = (uint32_t)(rng() % (uint64_t)(c - h.c));
            else if (what == 5 && !c->has_data) c->dtype = 0xEA + (uint32_t)(rng() % 7);
            else if (c->has_data && c->data.n) {
                const uint64_t at = rng() % c->data.n, v = get(c, at);
                if (c->role == W5R_WORD && rng() % 3) set(c, at, rng() % 2 ? v ^ 1ull << rng() % 56 : W5C_WORD(rng() % 0x51, rng() % 14, rng() % 5)); else set(c, at, rng() % 3 == 0 ? rng() % 30 : rng() % 2 ? v + 1 : v - 1);
            }
        }
        snprintf(name, sizeof name, "damaged %llu", (unsigned long long)k);
        if (!hand_write(&h)) {
            const int got = both(name, why);
            taken += got == 1;
            if (got == 1) { W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er); W5Val v; if (r) { CHECK(!w5r_values(r, 0, 0, w5r_rows(r), &v, er, sizeof er), "%s: verified, but: %s", name, er); w5v_free(&v); w5r_close(r); } }
        }
        w5b_free(h.b);
        for (uint64_t q = 0; q < n; q++) free(t[q]);
    }
    printf("damaged: %llu, still whole code: %llu, refused for something else than its code: %llu\n", (unsigned long long)many, (unsigned long long)taken, (unsigned long long)others);
}
/* the same work in a process that the system ends when it starts a program, makes memory executable or opens a connection, and that can open only what is in its own folder */
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__)) && __has_include(<linux/seccomp.h>)
#include <errno.h>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
static int only_folder(const char *folder) {                           /* Landlock, by its numbers: the headers may be older than the kernel. -> 1 it holds, 0 not here */
    struct { uint64_t files; } all = {0x1FFF};                         /* everything that the first version knows: run, read, write, list, make, delete */
    struct __attribute__((packed)) { uint64_t files; int32_t at; } in = {0x1FFE, open(folder, O_PATH | O_CLOEXEC)};      /* all but run */
    const int set = (int)syscall(444, &all, sizeof all, 0);
    if (set < 0 || in.at < 0) return 0;
    const int ok = !syscall(445, set, 1, &in, 0) && !syscall(446, set, 0);
    close(set); close(in.at);
    return ok;
}
#define LOAD(field) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (uint32_t)offsetof(struct seccomp_data, field))
#define ENDS(number) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, number, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS)
static int no_calls(void) {
    struct sock_filter f[] = {
        LOAD(nr), ENDS(__NR_execve), ENDS(__NR_execveat), ENDS(__NR_socket), ENDS(__NR_connect), ENDS(__NR_ptrace), ENDS(__NR_memfd_create),
#ifdef __NR_fork
        ENDS(__NR_fork), ENDS(__NR_vfork),
#endif
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone3, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS),      /* its flags cannot be seen from here; glibc then takes clone */
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone, 0, 4), LOAD(args[0]), BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_THREAD, 1, 0), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_mmap, 1, 0), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_mprotect, 0, 3),
        LOAD(args[2]), BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)};
    const struct sock_fprog p = {sizeof f / sizeof *f, f};
    return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p) ? -1 : 0;
}
static void dumps(void) {                                               /* pickles that start a program, open a file or a connection when Python loads them */
    static const char *const bad[] = {"cos\nsystem\n(Vtouch /tmp/ran\ntR.", "(Vtouch /tmp/ran\nios\nsystem\n.", "(cos\nsystem\nVtouch /tmp/ran\no.", "\x80\x04\x8c\x08" "builtins\x8c\x04" "eval\x93\x8c\x03" "1+1\x85R.",
        "cbuiltins\nopen\n(V/etc/passwd\ntR.", "csocket\ncreate_connection\n((V127.0.0.1\nI9\nttR.", ("\x80\x02" "cctypes\nCDLL\n(Vlibc.so.6\ntR."), "\x80\x02\x82\x05)R."};
    for (size_t k = 0; k < sizeof bad / sizeof *bad; k++) {
        W5In in[3]; W5Keep keep = {0}; uint32_t m = 0; char *notes = NULL, e[300] = ""; const W5FileOpt o = {0};
        memset(in, 0, sizeof in);
        const int rc = w5_graph_parse(W5FILE_PICKLE, (const uint8_t *)bad[k], strlen(bad[k]), &o, in, &m, &keep, &notes, e, sizeof e);
        CHECK(!rc && m == 2, "pickle %d: %s", (int)k, e);
        if (!rc) CHECK(!put(in, m, 1), "pickle %d is not written", (int)k);
        free(notes); w5b_keep_free(&keep);
    }
}
static void watched(uint64_t many) {
    char folder[260]; snprintf(folder, sizeof folder, "%.240s.watched", path);
    int held = 1;
    CHECK(!mkdir(folder, 0700), "%s", folder);
    for (int how = 0; how < 7; how++) {                                /* 0: the real work; the others show that the filter and the folder hold */
        fflush(stdout);
        const pid_t p = fork();
        if (!p) {
            snprintf(path, sizeof path, "%s/c.vcol", folder);
            put(&(W5In){.name = (const uint8_t *)"a", .name_len = 1, .kind = W5I_CHAR, .rows = 1, .codes = (const uint32_t[]){65}}, 1, 1);      /* what is loaded once is there */
            prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
            const int lock = only_folder(folder);
            if (no_calls()) _exit(77);
            if (how == 1) { char *none[] = {NULL}; execve("/bin/true", none, none); _exit(0); }
            if (how == 2) { mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); _exit(0); }
            if (how == 3) { socket(AF_INET, SOCK_STREAM, 0); _exit(0); }
            if (how == 4) { if (!fork()) _exit(0); _exit(0); }
            if (how == 5) { void *m = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); mprotect(m, 4096, PROT_READ | PROT_EXEC); _exit(0); }
            if (how == 6) _exit(lock ? open("/etc/passwd", O_RDONLY) >= 0 : 78);
            good_ = bad_ = 0; others = 0;
            rules_(); inputs_(); random_ones(many / 4); c_damaged(many); changes(3); dumps();
            fflush(stdout); _exit(bad_ ? 1 : 0);
        }
        int st = 0; waitpid(p, &st, 0);
        if (WIFEXITED(st) && WEXITSTATUS(st) == 77) { printf("watched: this system has no filter for system calls\n"); held = 0; break; }
        if (how == 6 && WIFEXITED(st) && WEXITSTATUS(st) == 78) printf("watched: this system has no Landlock: which files are opened was not looked at\n");
        else CHECK(how == 0 || how == 6 ? WIFEXITED(st) && !WEXITSTATUS(st) : WIFSIGNALED(st) && WTERMSIG(st) == SIGSYS, "watched, %d: %s %d", how, WIFSIGNALED(st) ? "ended by signal" : "ended with", WIFSIGNALED(st) ? WTERMSIG(st) : WEXITSTATUS(st));
    }
    if (held) printf("watched: no program, no connection, no executable memory\n");
    char f[280]; snprintf(f, sizeof f, "%s/c.vcol", folder); remove(f); rmdir(folder);
}
#else
static void watched(uint64_t many) { (void)many; }
#endif
int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 1500;
    const char *of = n > 3 ? a[3] : "rwtcdx";
    (void)special; (void)inputs; (void)damaged; (void)rules; (void)same;
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    snprintf(path, sizeof path, "%s/code_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    if (strchr(of, 'r')) { rules_(); CHECK(!others, "%llu rules that the checker did not see", (unsigned long long)others); inputs_(); }
    if (strchr(of, 'w')) words(n > 4 ? atoi(a[4]) : 0, n > 5 ? atoi(a[5]) : 1);
    if (strchr(of, 't')) random_ones(many / 3);
    if (strchr(of, 'c')) changes(many / 40);
    if (strchr(of, 'd')) c_damaged(many);
    if (strchr(of, 'x')) watched(many / 5);
    remove(path);
    printf("code: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
