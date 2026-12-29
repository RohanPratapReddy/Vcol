/* utils/graphs/code.c: methods as values of a column (SPEC 19.23), see code.h. Part of vcol.c, which includes it after tree.c, graph.c and statemachine.c and uses their helpers.
 * NOTHING HERE RUNS A WORD, and nothing may be added that does: tests/forbidden.py looks for it. */
#include "code.h"

/* ---------------------------------------------------------------- the table: what there is, what it takes from the pile of values and leaves there */

enum { C_SEAL = 1, C_CONST, C_INT, C_FIXED, C_GET = 0x10, C_PUT, C_DEL, C_TAKE, C_DROP = 0x18, C_COPY, C_SWAP, C_MATH = 0x20, C_ONE, C_TEST, C_MAKE = 0x28, C_ADD, C_SPLIT, C_TEXT, C_CALL = 0x30, C_FUNC, C_CELL, C_FREE, C_INNER,
       C_GO = 0x38, C_NEXT, C_ITER, C_WAIT, C_RETURN = 0x40, C_RAISE, C_AGAIN, C_HANDLER, C_IMPORT = 0x48, C_MATCH = 0x50, C_OPS };
#define CODE_WORDS (1u << 20)
#define CODE_NAMES (1u << 16)
#define CODE_DEEP 1000
#define CODE_INSIDE 64
typedef struct { const char *name; uint8_t kinds; const char *kind[14]; } CodeOp;      /* kinds 0: one, without a name */
static const CodeOp CODE_OP[C_OPS] = {
    [C_SEAL] = {"seal", 0, {0}}, [C_CONST] = {"const", 0, {0}}, [C_INT] = {"int", 0, {0}},
    [C_FIXED] = {"fixed", 7, {"nothing", "class builder", "AssertionError", "NotImplementedError", "tuple", "all", "any"}},
    [C_GET] = {"get", 14, {"local", "cell", "global", "name", "attribute", "method", "item", "slice", "parent attribute", "parent method", "special method", "locals", "table or global", "table or cell"}},
    [C_PUT] = {"put", 8, {"local", "cell", "global", "name", "attribute", NULL, "item", "slice"}}, [C_DEL] = {"del", 7, {"local", "cell", "global", "name", "attribute", NULL, "item"}},
    [C_TAKE] = {"take", 0, {0}}, [C_DROP] = {"drop", 3, {"value", "iterator", "end of loop"}}, [C_COPY] = {"copy", 0, {0}}, [C_SWAP] = {"swap", 0, {0}},
    [C_MATH] = {"math", 13, {"+", "and", "//", "<<", "@", "*", "%", "or", "**", ">>", "-", "/", "xor"}}, [C_ONE] = {"one", 4, {"minus", "not", "invert", "truth"}},
    [C_TEST] = {"test", 10, {"<", "<=", "==", "!=", ">", ">=", "is", "is not", "in", "not in"}},
    [C_MAKE] = {"make", 8, {"tuple", "list", "set", "map", "text", "slice", "template", "piece"}}, [C_ADD] = {"add", 7, {"to list", "to set", "to map", "many to list", "many to set", "many to map", "keyword map"}},
    [C_SPLIT] = {"split", 2, {"exact", "with rest"}}, [C_TEXT] = {"text", 3, {"plain", "with format", "convert"}}, [C_CALL] = {"call", 3, {"plain", "with names", "spread"}},
    [C_FUNC] = {"func", 2, {"make", "set property"}}, [C_CELL] = {"cell", 0, {0}}, [C_FREE] = {"free", 0, {0}}, [C_INNER] = {"inner", 2, {"one value", "two values"}},
    [C_GO] = {"go", 5, {"always", "if true", "if false", "if nothing", "if not nothing"}}, [C_NEXT] = {"next", 0, {0}}, [C_ITER] = {"iter", 5, {"for loop", "yield from", "await", "async loop", "async next"}},
    [C_WAIT] = {"wait", 5, {"send", "end", "clean up", "yield", "start"}}, [C_RETURN] = {"return", 0, {0}}, [C_RAISE] = {"raise", 0, {0}}, [C_AGAIN] = {"again", 0, {0}},
    [C_HANDLER] = {"handler", 6, {"begin", "end", "leave with", "matches", "group matches", "end of async loop"}}, [C_IMPORT] = {"import", 2, {"module", "name"}},
    [C_MATCH] = {"match", 5, {"class", "map", "sequence", "keys", "length"}}};

static int code_known(unsigned op, unsigned kind) { return op < C_OPS && CODE_OP[op].name && (CODE_OP[op].kinds ? kind < CODE_OP[op].kinds && CODE_OP[op].kind[kind] : !kind); }
static int code_goes(unsigned op, unsigned kind) { return op == C_GO || op == C_NEXT || (op == C_WAIT && !kind); }
static int code_stops(unsigned op, unsigned kind) { return op == C_RETURN || op == C_RAISE || op == C_AGAIN || (op == C_GO && !kind); }
/* 1: the number is one of a name */
static int code_names(unsigned op, unsigned kind) {
    return op == C_TAKE || op == C_CELL || op == C_IMPORT || ((op == C_GET || op == C_PUT || op == C_DEL) && kind != 6 && kind != 7 && kind != 10 && kind != 11);
}
static int code_number(unsigned op, unsigned kind, uint32_t x, uint64_t names, uint64_t constants) {       /* what the table allows; distances are looked at where they lead */
    if (code_names(op, kind)) return x < names;
    switch (op) {
    case C_CONST: return x < constants;
    case C_INT: return 1;
    case C_GET: return kind == 10 ? x < 4 : !x;                        /* special methods */
    case C_COPY: case C_SWAP: return x >= 1 && x <= CODE_DEEP;
    case C_ADD: return x >= 1 && x <= CODE_DEEP;
    case C_MATH: return x < 2;
    case C_TEST: return x < (kind < 6 ? 2u : 1u);
    case C_MAKE: return kind == 5 ? x == 2 || x == 3 : kind == 6 ? !x : kind == 7 ? x < 16 : x <= CODE_NAMES;
    case C_SPLIT: return kind ? x <= 0xFFFFFF : x <= CODE_NAMES;
    case C_TEXT: return kind == 2 ? x >= 1 && x <= 3 : !x;
    case C_CALL: return kind == 2 ? !x : x <= CODE_NAMES;
    case C_FUNC: return kind ? x == 1 || x == 2 || x == 4 || x == 8 || x == 16 : !x;
    case C_FREE: return x <= CODE_NAMES;
    case C_INNER: return x < 256;
    case C_GO: case C_NEXT: return 1;
    case C_ITER: return kind == 2 ? x < 3 : !x;
    case C_WAIT: return !kind || (kind == 3 ? x < 2 : !x);
    case C_RAISE: return x < 3;
    case C_AGAIN: return x < 3;
    case C_MATCH: return kind ? !x : x <= CODE_NAMES;
    }
    return !x;
}
static void code_effect(unsigned op, unsigned kind, uint32_t x, uint64_t *takes, uint64_t *leaves) {
    static const uint8_t get[14][2] = {{0, 1}, {0, 1}, {0, 1}, {0, 1}, {1, 1}, {1, 2}, {2, 1}, {3, 1}, {3, 1}, {3, 2}, {1, 2}, {0, 1}, {1, 1}, {1, 1}}, put[8] = {1, 1, 1, 1, 2, 0, 3, 4}, del[7] = {0, 0, 0, 0, 1, 0, 2};
    static const uint8_t wait[5][2] = {{2, 2}, {2, 1}, {3, 2}, {1, 1}, {0, 1}}, handler[6][2] = {{1, 2}, {1, 0}, {5, 6}, {2, 2}, {2, 2}, {2, 0}}, match[5][2] = {{3, 1}, {1, 2}, {1, 2}, {2, 3}, {1, 2}};
    uint64_t t = 0, l = 0, n = x;
#define E(a, b) do { t = (a); l = (b); } while (0)
    switch (op) {
    case C_CONST: case C_INT: case C_FIXED: case C_TAKE: E(0, 1); break;
    case C_GET: E(get[kind][0], get[kind][1]); break;
    case C_PUT: E(put[kind], 0); break;
    case C_DEL: E(del[kind], 0); break;
    case C_DROP: case C_RETURN: case C_AGAIN: E(1, 0); break;
    case C_COPY: E(n, n + 1); break;
    case C_SWAP: E(n, n); break;
    case C_MATH: case C_TEST: E(2, 1); break;
    case C_ONE: E(1, 1); break;
    case C_MAKE: E(kind == 3 ? 2 * n : kind == 6 ? 2 : kind == 7 ? 2 + (n & 1) : n, 1); break;
    case C_ADD: E(n + (kind == 2 ? 2 : 1) + (kind == 6 ? 2 : 0), n + (kind == 6 ? 2 : 0)); break;
    case C_SPLIT: E(1, kind ? (n & 255) + (n >> 8) + 1 : n); break;
    case C_TEXT: E(kind == 1 ? 2 : 1, 1); break;
    case C_CALL: E(kind == 0 ? n + 2 : kind == 1 ? n + 3 : 4, 1); break;
    case C_FUNC: case C_INNER: E(kind ? 2 : 1, 1); break;
    case C_GO: E(kind ? 1 : 0, 0); break;
    case C_NEXT: E(1, 2); break;
    case C_ITER: E(1, kind == 4 ? 2 : 1); break;
    case C_WAIT: E(wait[kind][0], wait[kind][1]); break;
    case C_RAISE: E(n, 0); break;
    case C_HANDLER: E(handler[kind][0], handler[kind][1]); break;
    case C_IMPORT: E(kind ? 1 : 2, kind ? 2 : 1); break;
    case C_MATCH: E(match[kind][0], match[kind][1]); break;
    default: break;
    }
#undef E
    *takes = t; *leaves = l;
}
const char *w5c_word_name(uint64_t w, char out[48]) {
    const unsigned op = W5C_OP(w), kind = W5C_KIND(w);
    if (w >> 56 != 0x1F || (w >> 32 & 0xFF) || !code_known(op, kind)) return NULL;
    snprintf(out, 48, CODE_OP[op].kinds ? "%s %s" : "%s", CODE_OP[op].name, CODE_OP[op].kinds ? CODE_OP[op].kind[kind] : "");
    return out;
}

/* ---------------------------------------------------------------- the verifier: the writer asks it before anything is stored, the reader before a word is handed out. It compares heights and computes no value */

/* -> NULL, or what is wrong; *where: the word. room: 4 numbers for each word. Each word is taken from the list once, so it ends */
static const char *code_method(const uint64_t *w, uint64_t n, const uint64_t *c, uint64_t nc, uint64_t names, uint64_t constants, uint32_t *room, uint32_t *most, uint64_t *where) {
    *where = 0; *most = 0;
    if (!n) return nc ? "a method without words has catches" : NULL;    /* only its name is known */
    if (n > CODE_WORDS) return "too many words";
    if (names > CODE_NAMES || constants > CODE_NAMES) return "too many names or constants";
    if (w[0] != W5C_WORD(C_SEAL, 0, 0)) return "it does not begin with a seal";
    for (uint64_t i = 0; i < n; i++) {
        const unsigned op = W5C_OP(w[i]), kind = W5C_KIND(w[i]);
        *where = i;
        if (w[i] >> 56 != 0x1F || (w[i] >> 32 & 0xFF)) return "this is no word";
        if (!code_known(op, kind) || (op == C_SEAL && i)) return "there is no such word, or it is a second seal";
        if (!code_number(op, kind, W5C_NUMBER(w[i]), names, constants)) return "its number is not allowed";
        if (code_goes(op, kind)) { const int64_t t = (int64_t)i + W5C_FAR(W5C_NUMBER(w[i])); if (t < 1 || (uint64_t)t >= n) return "it leads out of the method"; }
    }
    uint32_t *high = room, *list = room + n, *cover = room + 2 * n;    /* height + 1, 0: not seen; words to look at; its catch + 1 */
    memset(room, 0, n * 12);
    uint64_t last = 1, have = 0;
    for (uint64_t k = 0; k < nc; k++, c += 5) {
        *where = c[0] < n ? c[0] : 0;
        if (c[0] < last || c[0] >= c[1] || c[1] > n || !c[2] || c[2] >= n || c[3] > CODE_DEEP || c[4] > 1) return "a catch that is not in order, or leads out of the method";
        for (uint64_t i = c[0]; i < c[1]; i++) cover[i] = (uint32_t)k + 1;
        last = c[1];
    }
    if (nc) c -= 5 * nc;
#define REACH(to, h) do { const uint64_t t_ = (to), h_ = (h); if (t_ >= n) return "it runs off the end"; if (h_ > CODE_DEEP) return "too many values on the pile"; \
        if (!high[t_]) { high[t_] = (uint32_t)h_ + 1; list[have++] = (uint32_t)t_; } else if (high[t_] != h_ + 1) { *where = t_; return "the pile is not equally high on every way to it"; } if (h_ > *most) *most = (uint32_t)h_; } while (0)
    REACH(0, 0);
    for (uint64_t at = 0; at < have; at++) {
        const uint64_t i = list[at], h = high[i] - 1;
        const unsigned op = W5C_OP(w[i]), kind = W5C_KIND(w[i]);
        uint64_t takes, leaves;
        *where = i;
        code_effect(op, kind, W5C_NUMBER(w[i]), &takes, &leaves);
        if (takes > h) return "it takes more than there is";
        if (cover[i]) { const uint64_t *x = c + 5 * (cover[i] - 1ull); if (x[3] > h) return "its catch is deeper than the pile"; REACH(x[2], x[3] + x[4] + 1); }
        const uint64_t now = h - takes + leaves;
        if (code_goes(op, kind)) REACH((uint64_t)((int64_t)i + W5C_FAR(W5C_NUMBER(w[i]))), now);
        if (!code_stops(op, kind)) REACH(i + 1, now);
    }
#undef REACH
    return NULL;
}
int w5c_verify(const uint64_t *w, uint64_t n, const uint64_t *c, uint64_t nc, uint64_t names, uint64_t constants, uint32_t *most, char *err, size_t errlen) {
    uint64_t where; uint32_t m;
    uint32_t *room = (uint32_t *)malloc((n > CODE_WORDS ? 1 : n) * 12 + 4);
    if (!room) return rd_fail(err, errlen, "out of memory");
    const char *no = code_method(w, n, c, nc, names, constants, room, &m, &where);
    free(room);
    if (most) *most = m;
    return no ? rd_fail(err, errlen, "word %llu: %s", (unsigned long long)where, no) : 0;
}
/* one bundle: n of each part. to, word .. of this bundle */
typedef struct { uint64_t n[W5C_PARTS]; const uint64_t *to, *word, *catches; const int64_t *inner; } CodeView;
static const char *code_bundle(const CodeView *v, uint64_t *method, uint64_t *where) {
    const uint64_t m = v->n[W5C_METHODS];
    uint64_t was[4] = {0}, most = 0;
    const char *no = NULL;
    *method = *where = 0;
    for (uint64_t k = 0; k < m; k++) for (int z = 0; z < 4; z++) {
        const uint64_t x = v->to[4 * k + (uint64_t)z];
        *method = k;
        if (x < was[z] || x > v->n[1 + z]) return "its parts end where they do not";
        if (!z && x - was[z] > most) most = x - was[z];
        was[z] = x;
    }
    for (int z = 0; z < 4; z++) if (was[z] != v->n[1 + z]) return "parts that are in no method";
    if (most > CODE_WORDS) return "too many words";
    uint32_t *room = (uint32_t *)xmalloc(most * 12 + 4), high;
    uint8_t *deep = (uint8_t *)xcalloc(m + 1);
    memset(was, 0, sizeof was);
    for (uint64_t k = 0; k < m && !no; k++) {
        const uint64_t *t = v->to + 4 * k;
        *method = k;
        no = code_method(v->word ? v->word + was[0] : NULL, t[0] - was[0], v->catches ? v->catches + 5 * was[1] : NULL, t[1] - was[1], t[2] - was[2], t[3] - was[3], room, &high, where);
        for (uint64_t c = was[3]; !no && v->inner && c < t[3]; c++) {
            const int64_t x = v->inner[c];
            if (x == -1) continue;
            *where = 0;
            if (x < 0 || (uint64_t)x <= k || (uint64_t)x >= m) no = "a constant is a method that does not come later";
            else if (deep[k] + 1 >= CODE_INSIDE) no = "methods inside each other, too deep";
            else if (deep[x] < deep[k] + 1) deep[x] = (uint8_t)(deep[k] + 1);
        }
        memcpy(was, t, sizeof was);
    }
    free(room); free(deep);
    return no;
}

/* ---------------------------------------------------------------- writing */

static const uint8_t CODE_ROLE[W5C_PARTS] = {W5R_METHODS, W5R_WORDS, W5R_CATCHES, W5R_NAMES, W5R_CONSTANTS};
static const char *const CODE_PART[W5C_PARTS] = {"methods", "words", "catches", "names", "constants"};
static const char CODE_TAIL[] = "{\"code\": 1}";
static int code_docs(const W5In *x, uint64_t n) { return !x || (x->kind == W5I_DOCS && !x->yaml && !x->mode && x->rows == n); }
static int code_texts(const W5In *x, uint64_t n, int nulls) {
    if (!x || x->kind != W5I_TEXT || x->rows != n) return !n && !x;
    for (uint64_t k = 0; !nulls && x->valid && k < n; k++) if (!x->valid[k]) return 0;
    return 1;
}
static int code_child(W5B *b, uint32_t parent, uint32_t space, const char *label, int role, const W5In *x) {
    At c; W5In y = *x;
    c.name = kid(b, parent, label, (uint32_t)strlen(label), &c.nl); c.parent = parent; c.space = space; c.role = (uint8_t)role;
    y.name = c.name; y.name_len = c.nl;
    return column_in(b, &y, &c) < 0 ? -1 : 0;
}
/* all bundles of an input whose arrays are there. name: of the column, or NULL */
static int code_bundles(const W5CodeIn *t, uint64_t rows, char *err, size_t errlen, const uint8_t *name, int nl) {
    uint64_t at[W5C_PARTS] = {0};
    for (uint64_t r = 0; r < rows; r++) {
        CodeView v; uint64_t m, w;
        for (int p = 0; p < W5C_PARTS; p++) v.n[p] = t->ends[p] ? t->ends[p][r] - at[p] : 0;
        v.to = t->to ? t->to + 4 * at[0] : NULL; v.word = t->word ? t->word + at[1] : NULL; v.catches = t->catches ? t->catches + 5 * at[2] : NULL; v.inner = t->inner ? t->inner + at[4] : NULL;
        const char *no = code_bundle(&v, &m, &w);
        if (no) return rd_fail(err, errlen, "%s%.*s%srow %llu, method %llu, word %llu: %s", name ? "column '" : "", name ? nl : 0, name ? (const char *)name : "", name ? "', " : "", (unsigned long long)r, (unsigned long long)m, (unsigned long long)w, no);
        for (int p = 0; p < W5C_PARTS; p++) at[p] += v.n[p];
    }
    return 0;
}
static int code_col(W5B *b, const W5In *in, const At *at) {
    const W5CodeIn *t = in->code;
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t rows = in->rows;
    uint64_t total[W5C_PARTS] = {0}, most = rows;
#define NO(...) return bld_fail(b, "column '%.*s': " __VA_ARGS__)
    if (!t || (rows && !t->ends[0])) NO("no code given", cl, in->name);
    for (int p = 0; p < W5C_PARTS; p++) { if (t->ends[p] && graph_ends(b, in, t->ends[p], CODE_PART[p], &total[p])) return -1; if (total[p] > most) most = total[p]; }
    const uint64_t nm = total[W5C_METHODS], nw = total[W5C_WORDS], nk = total[W5C_CONSTANTS];
    if ((nm && !t->to) || (nw && !t->word) || (total[W5C_CATCHES] && !t->catches)) NO("methods, words or catches are missing", cl, in->name);
    if (!code_texts(t->name, nm, 0) || !code_texts(t->names, total[W5C_NAMES], 0) || (t->source && !code_texts(t->source, nm, 1))) NO("names are texts without nulls, one for each", cl, in->name);
    if (!code_docs(t->about, rows) || !code_docs(t->method_about, nm) || !code_docs(t->constant, nk) || (nk && !t->constant)) NO("constants and what is said about methods are JSON documents, one for each", cl, in->name);
#undef NO
    for (uint64_t k = 0; k < nk; k++) if ((t->inner && t->inner[k] >= 0) == (!t->constant->valid || t->constant->valid[k])) return bld_fail(b, "column '%.*s', constant %llu: it is a document, or a method, not both", cl, in->name, (unsigned long long)k);
    if (code_bundles(t, rows, b->err, b->errlen, in->name, cl)) return -1;
    Kw kw = {0};
    kw.tail = text_of(b, CODE_TAIL, &kw.tail_len);
    const uint32_t i = add_at(b, at, W5T_CODE, NULL, NULL, 0, &kw);
    valid_col(b, i, at->space, in->valid, rows);
    if (t->about && code_child(b, i, at->space, "about", W5R_ABOUT, t->about)) return -1;
    uint64_t *tmp = (uint64_t *)w5_alloc(most * 8 + 8);
    int rc = -1;
    for (int p = 0; p < W5C_PARTS; p++) {
        At c;
        c.name = kid(b, i, CODE_PART[p], (uint32_t)strlen(CODE_PART[p]), &c.nl); c.parent = i; c.space = at->space; c.role = CODE_ROLE[p];
        const uint32_t q = add_at(b, &c, W5T_TABLE, NULL, NULL, 0, NULL);
        for (uint64_t r = 0; r < rows; r++) tmp[r] = t->ends[p] ? t->ends[p][r] - (r ? t->ends[p][r - 1] : 0) : 0;
        const uint32_t s = ends_col(b, q, at->space, tmp, rows);
        static const uint64_t none[1] = {0};
        static const W5In no_texts = {.kind = W5I_TEXT, .bytes = (const uint8_t *)"", .ends = none}, no_docs = {.kind = W5I_DOCS, .bytes = (const uint8_t *)"", .ends = none};
        if (p == W5C_METHODS) {
            static const char *const label[] = {"to words", "to catches", "to names", "to constants"};
            for (int z = 0; z < 4; z++) { for (uint64_t k = 0; k < nm; k++) tmp[k] = t->to[4 * k + (uint64_t)z]; tree_part(b, q, s, label[z], (uint8_t)(W5R_TO_WORDS + z), tmp, nm); }
            if (code_child(b, q, s, "key", W5R_KEY, nm ? t->name : &no_texts) || (nm && t->method_about && code_child(b, q, s, "about", W5R_ABOUT, t->method_about))) goto out;
            if (nm && t->source && code_child(b, q, s, "source", W5R_SOURCE_TEXT, t->source)) goto out;
        } else if (p == W5C_WORDS) {
            W5A x = owned(b, nw, 8, 'u');                              /* always 8 bytes, whatever is in them */
            uint32_t nl; const uint8_t *nm_ = kid(b, q, "word", 4, &nl);
            if (nw) memcpy(x.p, t->word, nw * 8);
            add_data(b, nm_, nl, 0x53, q, s, W5R_WORD, x);
            uint64_t any = 0;
            for (uint64_t k = 0; t->line && k < nw; k++) any |= t->line[k];
            if (any) tree_part(b, q, s, "line", W5R_LINE, t->line, nw);
        } else if (p == W5C_CATCHES) {
            static const char *const label[] = {"from", "until", "handler", "depth"};
            for (int z = 0; z < 4; z++) {
                for (uint64_t k = 0; k < total[p]; k++) { const uint64_t *x = t->catches + 5 * k; tmp[k] = z < 3 ? x[z] : x[3] * 2 + x[4]; }
                tree_part(b, q, s, label[z], (uint8_t)(W5R_FROM + z), tmp, total[p]);
            }
        } else if (p == W5C_NAMES) { if (code_child(b, q, s, "key", W5R_KEY, total[p] ? t->names : &no_texts)) goto out; }
        else {
            uint64_t any = 0;
            if (code_child(b, q, s, "about", W5R_ABOUT, nk ? t->constant : &no_docs)) goto out;
            for (uint64_t k = 0; k < nk; k++) any |= tmp[k] = t->inner ? (uint64_t)(t->inner[k] + 1) : 0;
            if (any) tree_part(b, q, s, "inner", W5R_INNER, tmp, nk);
        }
    }
    rc = (int)i;
out:
    free(tmp);
    return rc;
}

/* rows o[0 .. n) of the bundles */
static int code_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen) {
    const W5CodeIn *t = c->code;
    if (!t || (c->rows && !t->ends[0])) { snprintf(err, errlen, "no code given"); return -1; }
    W5CodeIn *q = (W5CodeIn *)kept(k, w5_alloc(sizeof *q));
    *q = *t;
    const uint64_t *at[W5C_PARTS] = {NULL};
    uint64_t had[W5C_PARTS] = {0}, m[W5C_PARTS] = {0};
    for (int p = 0; p < W5C_PARTS; p++) {
        if (!t->ends[p]) continue;
        for (uint64_t r = 0; r < c->rows; r++) { if (t->ends[p][r] < had[p]) { snprintf(err, errlen, "ends of code go back"); return -1; } had[p] = t->ends[p][r]; }
        at[p] = graph_pick_rows(t->ends[p], o, n, k, &q->ends[p], &m[p]);
    }
#define TAKE(p, x, type, w) q->x = (const type *)perm_fixed(k, at[p] ? t->x : NULL, m[p], w, at[p])
    TAKE(W5C_METHODS, to, uint64_t, 32); TAKE(W5C_WORDS, word, uint64_t, 8); TAKE(W5C_WORDS, line, uint64_t, 8); TAKE(W5C_CATCHES, catches, uint64_t, 40); TAKE(W5C_CONSTANTS, inner, int64_t, 8);
#undef TAKE
    const struct { int p; const W5In *from; const W5In **to; } get[] = {{-1, t->about, &q->about}, {W5C_METHODS, t->name, &q->name}, {W5C_METHODS, t->method_about, &q->method_about}, {W5C_METHODS, t->source, &q->source},
                                                                       {W5C_NAMES, t->names, &q->names}, {W5C_CONSTANTS, t->constant, &q->constant}};
    for (unsigned z = 0; z < sizeof get / sizeof *get; z++) {
        const int p = get[z].p;
        const uint64_t *a = p < 0 ? o : at[p];
        if (!get[z].from || (p >= 0 && !a)) continue;
        if (get[z].from->rows != (p < 0 ? c->rows : had[p])) { snprintf(err, errlen, "a column of code has the wrong number of rows"); return -1; }
        W5In *x = (W5In *)kept(k, w5_alloc(sizeof *x));
        if (in_pick(get[z].from, a, p < 0 ? n : m[p], x, k, err, errlen)) return -1;
        *get[z].to = x;
    }
    out->code = q;
    return 0;
}

/* ---------------------------------------------------------------- reading */

static int code_rules(W5R *r, uint32_t i, char *err, size_t errlen) {
    enum { NUMBER, TEXT, TEXT0, DOC, U8 };                             /* what a part is: whole numbers; text without nulls, with; JSON; exactly u8 */
    static const struct { uint8_t part, role, what, must; } has[] = {
        {W5C_METHODS, W5R_KEY, TEXT, 1}, {W5C_METHODS, W5R_ABOUT, DOC, 0}, {W5C_METHODS, W5R_SOURCE_TEXT, TEXT0, 0}, {W5C_METHODS, W5R_TO_WORDS, NUMBER, 1}, {W5C_METHODS, W5R_TO_CATCHES, NUMBER, 1},
        {W5C_METHODS, W5R_TO_NAMES, NUMBER, 1}, {W5C_METHODS, W5R_TO_CONSTANTS, NUMBER, 1}, {W5C_WORDS, W5R_WORD, U8, 1}, {W5C_WORDS, W5R_LINE, NUMBER, 0}, {W5C_CATCHES, W5R_FROM, NUMBER, 1}, {W5C_CATCHES, W5R_UNTIL, NUMBER, 1},
        {W5C_CATCHES, W5R_HANDLER, NUMBER, 1}, {W5C_CATCHES, W5R_PILE, NUMBER, 1}, {W5C_NAMES, W5R_KEY, TEXT, 1}, {W5C_CONSTANTS, W5R_ABOUT, DOC, 1}, {W5C_CONSTANTS, W5R_INNER, NUMBER, 0},
        {W5C_METHODS, ENDS, U8, 1}, {W5C_WORDS, ENDS, U8, 1}, {W5C_CATCHES, ENDS, U8, 1}, {W5C_NAMES, ENDS, U8, 1}, {W5C_CONSTANTS, ENDS, U8, 1}};
    const V5Col *c = &r->c[i];
    uint32_t n, seen[NROLES] = {0};
    const uint8_t *t = tail_of(r, i, &n);
    if (c->elem || c->rank || n != sizeof CODE_TAIL - 1 || memcmp(t, CODE_TAIL, n)) return rd_fail(err, errlen, "code with settings that this program does not know");
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) {
        const V5Col *k = &r->c[r->kids[q]];
        const int table = k->role >= W5R_METHODS && k->role <= W5R_CONSTANTS;
        (void)tail_of(r, r->kids[q], &n);
        if (k->role >= NROLES || seen[k->role]++ || !(k->role == VALID || k->role == ABOUT || table) || k->space != c->space) return rd_fail(err, errlen, "code: a part it does not have");
        if (k->role == VALID && (k->dtype != 0x50 || k->elem != 0x50 || k->rank || n || k->nulls || r->kstart[r->kids[q]] != r->kstart[r->kids[q] + 1])) return rd_fail(err, errlen, "code: a bad part");
        if ((table && (k->dtype != W5T_TABLE || k->elem || k->rank || n || k->nulls)) || (k->role == ABOUT && k->dtype != W5T_JSON)) return rd_fail(err, errlen, "code: a bad part");
    }
    for (int p = 0; p < W5C_PARTS; p++) {
        const int q = rd_kid(r, i, CODE_ROLE[p]);
        const int64_t s = q < 0 ? -1 : tree_space(r, (uint32_t)q);
        if (s < 0 || r->sp[s][0] != c->space) return rd_fail(err, errlen, "code: a part is missing, or has no rows of its own");
        memset(seen, 0, sizeof seen);
        for (uint32_t z = r->kstart[q]; z < r->kstart[q + 1]; z++) {
            const uint32_t j = r->kids[z];
            const V5Col *k = &r->c[j];
            unsigned h = 0;
            while (h < sizeof has / sizeof *has && (has[h].part != p || has[h].role != k->role)) h++;
            if (h == sizeof has / sizeof *has || seen[k->role]++ || k->space != (k->role == ENDS ? c->space : (uint64_t)s)) return rd_fail(err, errlen, "code: a part it does not have");
            (void)tail_of(r, j, &n);
            const int what = has[h].what, plain = k->dtype == k->elem && k->elem >= 0x50 && k->elem <= 0x53 && !k->rank && !n && !k->nulls && r->kstart[j] == r->kstart[j + 1];
            if (what == NUMBER ? !plain : what == U8 ? !plain || k->elem != 0x53 : what == DOC ? k->dtype != W5T_JSON : k->dtype != W5T_TEXT || k->rank || n || (what == TEXT && (k->nulls || rd_kid(r, j, VALID) >= 0)))
                return rd_fail(err, errlen, "code: a bad part");
        }
        for (unsigned h = 0; h < sizeof has / sizeof *has; h++) if (has[h].part == p && has[h].must && !seen[has[h].role]) return rd_fail(err, errlen, "code: a part is missing");
    }
    return 0;
}
void w5c_free(W5Code *c) {
    if (!c) return;
    for (int p = 0; p < W5C_PARTS; p++) free(c->ends[p]);
    free(c->valid); free(c->to); free(c->word); free(c->line); free(c->catches); free(c->inner);
    w5v_free(&c->about); w5v_free(&c->name); w5v_free(&c->method_about); w5v_free(&c->source); w5v_free(&c->names); w5v_free(&c->constant);
    memset(c, 0, sizeof *c);
}
static int code_load(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Code *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (start > r->c[i].rows || count > r->c[i].rows - start) return rd_fail(err, errlen, "rows out of range");
    int part[W5C_PARTS], bad = 0, rc = -1;
    uint64_t first[W5C_PARTS] = {0}, total[W5C_PARTS] = {0}, all = 0, *x = NULL;
    o->rows = count;
    o->valid = valid_of(r, i, start, count, err, errlen, &bad);
    if (bad) goto out;
    for (int p = 0; p < W5C_PARTS; p++) {
        uint64_t *b, *n;
        part[p] = rd_kid(r, i, CODE_ROLE[p]);
        o->ends[p] = (uint64_t *)xcalloc(count * 8 + 8);
        if (spans(r, (uint32_t)part[p], start, count, &b, &n, err, errlen)) goto out;
        if (count) first[p] = b[0];
        for (uint64_t q = 0; q < count; q++) { if (n[q] >= 1ull << 40 || (n[q] && o->valid && !o->valid[q])) bad = 1; o->ends[p][q] = total[p] += n[q]; }
        free(b); free(n);
        if (bad) { rd_fail(err, errlen, "code: a null row with methods, or one with too many"); goto out; }
        all += total[p];
    }
    if (all > default_limit() / 128) { rd_fail(err, errlen, "the code is larger than the limit: read fewer rows at once"); goto out; }
#define NUMBERS(to, p, role) if (!((to) = tree_numbers(r, rd_kid(r, (uint32_t)part[p], role), first[p], total[p], err, errlen))) goto out
    o->to = (uint64_t *)xcalloc(total[W5C_METHODS] * 32 + 8); o->catches = (uint64_t *)xcalloc(total[W5C_CATCHES] * 40 + 8); o->inner = (int64_t *)xmalloc(total[W5C_CONSTANTS] * 8 + 8);
    for (int z = 0; z < 4; z++) { NUMBERS(x, W5C_METHODS, W5R_TO_WORDS + z); for (uint64_t k = 0; k < total[W5C_METHODS]; k++) o->to[4 * k + (uint64_t)z] = x[k]; free(x); x = NULL; }
    for (int z = 0; z < 4; z++) {
        NUMBERS(x, W5C_CATCHES, W5R_FROM + z);
        for (uint64_t k = 0; k < total[W5C_CATCHES]; k++) { uint64_t *c = o->catches + 5 * k; if (z < 3) c[z] = x[k]; else { c[3] = x[k] >> 1; c[4] = x[k] & 1; } }
        free(x); x = NULL;
    }
    NUMBERS(o->word, W5C_WORDS, W5R_WORD);
    if (rd_kid(r, (uint32_t)part[W5C_WORDS], W5R_LINE) >= 0) NUMBERS(o->line, W5C_WORDS, W5R_LINE);
    if (rd_kid(r, (uint32_t)part[W5C_CONSTANTS], W5R_INNER) >= 0) NUMBERS(x, W5C_CONSTANTS, W5R_INNER);
#undef NUMBERS
    for (uint64_t k = 0; k < total[W5C_CONSTANTS]; k++) o->inner[k] = !x ? -1 : x[k] > INT64_MAX ? INT64_MAX : (int64_t)x[k] - 1;
    uint64_t at[W5C_PARTS] = {0};
    for (uint64_t q = 0; q < count; q++) {
        CodeView v; uint64_t m, w;
        for (int p = 0; p < W5C_PARTS; p++) v.n[p] = o->ends[p][q] - at[p];
        v.to = o->to + 4 * at[0]; v.word = o->word + at[1]; v.catches = o->catches + 5 * at[2]; v.inner = o->inner + at[4];
        const char *no = code_bundle(&v, &m, &w);
        if (no) { rd_fail(err, errlen, "code, method %llu, word %llu: %s", (unsigned long long)m, (unsigned long long)w, no); goto out; }
        for (int p = 0; p < W5C_PARTS; p++) at[p] += v.n[p];
    }
    const struct { int p, role; W5Val *v; int *has; } get[] = {{-1, ABOUT, &o->about, &o->has_about}, {W5C_METHODS, KEY, &o->name, NULL}, {W5C_METHODS, ABOUT, &o->method_about, &o->has_method_about}, {W5C_METHODS, W5R_SOURCE_TEXT, &o->source, &o->has_source},
                                                                {W5C_NAMES, KEY, &o->names, NULL}, {W5C_CONSTANTS, ABOUT, &o->constant, NULL}};
    for (unsigned z = 0; z < sizeof get / sizeof *get; z++) {
        const int p = get[z].p, c = rd_kid(r, p < 0 ? i : (uint32_t)part[p], get[z].role);
        if (c < 0) continue;
        if (rd_values(r, (uint32_t)c, p < 0 ? start : first[p], p < 0 ? count : total[p], get[z].v, err, errlen)) goto out;
        if (get[z].has) *get[z].has = 1;
    }
    for (uint64_t k = 0; k < total[W5C_CONSTANTS]; k++) if ((o->inner[k] >= 0) == (!o->constant.valid || o->constant.valid[k])) { rd_fail(err, errlen, "code: a constant is a document, or a method, not both"); goto out; }
    rc = 0;
out:
    free(x);
    if (rc) w5c_free(o);
    return rc;
}
int w5c_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Code *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (!r || k >= r->nnamed || r->c[r->named[k]].dtype != W5T_CODE) return rd_fail(err, errlen, "not a column of code");
    return code_load(r, r->named[k], start, count, o, err, errlen);
}
static int codes_verify(W5R *r, char *err, size_t errlen) {
    for (uint32_t i = 0; i < r->ncol; i++) {
        if (r->c[i].dtype != W5T_CODE) continue;
        uint64_t nulls = 0, end[W5C_PARTS] = {0}, step = 4096;
        for (uint64_t at = 0; at < r->c[i].rows;) {
            const uint64_t m = r->c[i].rows - at < step ? r->c[i].rows - at : step;
            W5Code o;
            if (code_load(r, i, at, m, &o, err, errlen)) {
                if (m > 1 && err && strstr(err, "larger than the limit")) { step = m / 2; continue; }
                return -1;
            }
            for (uint64_t x = 0; o.valid && x < m; x++) nulls += !o.valid[x];
            for (int p = 0; p < W5C_PARTS; p++) end[p] += o.ends[p][m - 1];
            w5c_free(&o);
            at += m;
        }
        for (int p = 0; p < W5C_PARTS; p++) if (end[p] != r->sp[tree_space(r, (uint32_t)rd_kid(r, i, CODE_ROLE[p]))][1]) return rd_fail(err, errlen, "code: parts that are in no row");
        if (nulls != r->c[i].nulls) return rd_fail(err, errlen, "code: wrong null count");
    }
    return 0;
}

/* ---- {"about": .., "methods": [{"id": name, "about": .., "words": [["get local", 1], ..], "lines": [..], "catches": [[from, to, handler, depth, 0 or 1], ..], "names": [..],
 * "constants": [.., {"method": k}], "source": ..}]}. A distance is written as one, with its sign. What is not there is left out */
static void code_put(WJBuf *o, const char *s) { wjb_put(o, s, strlen(s)); }
static void code_u64(WJBuf *o, uint64_t x) { char t[24]; wjb_put(o, t, (uint64_t)snprintf(t, sizeof t, "%llu", (unsigned long long)x)); }
static int code_json_one(const W5Code *c, uint64_t q, WJBuf *o) {
    uint64_t a[W5C_PARTS], was[4] = {0};
    int rc = 0;
    for (int p = 0; p < W5C_PARTS; p++) a[p] = q ? c->ends[p][q - 1] : 0;
    code_put(o, "{");
    if (c->has_about && (!c->about.valid || c->about.valid[q])) { code_put(o, "\"about\":"); rc |= w5v_json(&c->about, q, 0, o); code_put(o, ","); }
    code_put(o, "\"methods\":[");
    for (uint64_t m = a[0]; m < c->ends[0][q]; m++) {
        const uint64_t *t = c->to + 4 * m;
        code_put(o, m > a[0] ? ",{\"id\":" : "{\"id\":"); rc |= w5v_json(&c->name, m, 0, o);
        if (c->has_method_about && (!c->method_about.valid || c->method_about.valid[m])) { code_put(o, ",\"about\":"); rc |= w5v_json(&c->method_about, m, 0, o); }
        if (t[0] > was[0]) {
            int lines = 0;
            code_put(o, ",\"words\":[");
            for (uint64_t k = was[0]; k < t[0]; k++) {
                char s[48], n[24]; const uint64_t w = c->word[a[1] + k];
                code_put(o, k > was[0] ? ",[\"" : "[\""); code_put(o, w5c_word_name(w, s)); code_put(o, "\",");
                snprintf(n, sizeof n, "%lld]", code_goes(W5C_OP(w), W5C_KIND(w)) ? (long long)W5C_FAR(W5C_NUMBER(w)) : (long long)W5C_NUMBER(w)); code_put(o, n);
                lines |= c->line && c->line[a[1] + k];
            }
            code_put(o, "]");
            if (lines) { code_put(o, ",\"lines\":["); for (uint64_t k = was[0]; k < t[0]; k++) { if (k > was[0]) code_put(o, ","); code_u64(o, c->line[a[1] + k]); } code_put(o, "]"); }
        }
        if (t[1] > was[1]) {
            code_put(o, ",\"catches\":[");
            for (uint64_t k = was[1]; k < t[1]; k++) for (int z = 0; z < 5; z++) { code_put(o, z ? "," : k > was[1] ? ",[" : "["); code_u64(o, c->catches[5 * (a[2] + k) + (uint64_t)z]); if (z == 4) code_put(o, "]"); }
            code_put(o, "]");
        }
        if (t[2] > was[2]) { code_put(o, ",\"names\":["); for (uint64_t k = was[2]; k < t[2]; k++) { if (k > was[2]) code_put(o, ","); rc |= w5v_json(&c->names, a[3] + k, 0, o); } code_put(o, "]"); }
        if (t[3] > was[3]) {
            code_put(o, ",\"constants\":[");
            for (uint64_t k = was[3]; k < t[3]; k++) {
                if (k > was[3]) code_put(o, ",");
                if (c->inner[a[4] + k] < 0) rc |= w5v_json(&c->constant, a[4] + k, 0, o); else { code_put(o, "{\"method\":"); code_u64(o, (uint64_t)c->inner[a[4] + k]); code_put(o, "}"); }
            }
            code_put(o, "]");
        }
        if (c->has_source && (!c->source.valid || c->source.valid[m])) { code_put(o, ",\"source\":"); rc |= w5v_json(&c->source, m, 0, o); }
        code_put(o, "}");
        memcpy(was, t, sizeof was);
    }
    code_put(o, "]}");
    return rc;
}
static int code_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    W5Code c;
    if (code_load(r, i, start, count, &c, err, errlen)) return -1;
    WJBuf out = {0};
    uint64_t *ends = (uint64_t *)xmalloc(count * 8 + 8);
    int rc = 0;
    for (uint64_t q = 0; q < count; q++) { if (!c.valid || c.valid[q]) rc |= code_json_one(&c, q, &out); ends[q] = out.n; }
    w5c_free(&c);
    if (rc) { free(out.p); free(ends); return rd_fail(err, errlen, "a value JSON cannot hold"); }
    o->kind = W5V_BYTES; o->json = 1; o->rows = count; o->ends = ends; o->bytes = out.p ? out.p : (uint8_t *)xmalloc(1);
    return 0;
}
