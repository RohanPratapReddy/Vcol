/* utils/graphs/disasm.c: methods as JSON -> a column of code (SPEC 19.23), the instructions that Python's dis lists -> words, and words as a listing for people. Part of vcol.c, after text.c.
 * The input says what the instructions are. Nothing here has or takes the bytes of a method, makes any, or runs a word: tests/forbidden.py looks for it. */

typedef struct { uint64_t *v; uint64_t n, cap; } CodeNums;
typedef struct { WJBuf text, valid; CodeNums ends; int nulls; } CodeCol;
typedef struct {
    CodeNums ends[W5C_PARTS], to, word, line, catches; CodeNums inner;
    CodeCol about, name, method_about, source, names, constant;
    int lines, inners;
    W5Map in; uint64_t nnames, nconst;                                 /* of the method that is being read: its names, how many constants */
} CodeMake;
static void code_num(CodeNums *a, uint64_t x) { if (a->n == a->cap) { a->cap = a->cap * 2 + 64; a->v = (uint64_t *)nj_grow(a->v, a->cap * 8); } a->v[a->n++] = x; }
static void code_end(CodeCol *c, int is) { const uint8_t v = is != 0; code_num(&c->ends, c->text.n); wjb_put(&c->valid, &v, 1); c->nulls |= !is; }
static void code_text(CodeCol *c, const void *p, uint64_t n) { if (n) wjb_put(&c->text, p, n); code_end(c, 1); }
static int code_doc(CodeCol *c, const WJDoc *d, int64_t v) { if (v >= 0 && wj_dump(d, (uint64_t)v, 0, &c->text)) return -1; code_end(c, v >= 0); return 0; }
static uint32_t code_name(CodeMake *m, const void *p, uint64_t n) {
    int added = 0;
    const uint32_t k = (uint32_t)w5map_put(&m->in, (const uint8_t *)p, n, &added);
    if (added) { code_text(&m->names, p, n); m->nnames++; }
    return k;
}
static const W5In *code_column(CodeCol *c, int kind, W5Keep *k) {
    if (!c->ends.n) return NULL;
    W5In *x = (W5In *)kept(k, w5_alloc(sizeof *x));
    memset(x, 0, sizeof *x);
    x->kind = kind; x->rows = c->ends.n; x->ends = c->ends.v; x->bytes = c->text.p ? c->text.p : (const uint8_t *)""; x->valid = c->nulls ? c->valid.p : NULL;
    return x;
}
/* the member of an object, -1: not there or null */
static int64_t code_get(const WJDoc *d, int64_t o, const char *key) { const int64_t v = o >= 0 && d->node[o].t == WJ_OBJ ? meta_get(d, o, key) : -1; return v >= 0 && d->node[v].t == WJ_NULL ? -1 : v; }
static int code_is(const WJDoc *d, int64_t v, const char *s) { return v >= 0 && d->node[v].t == WJ_STR && d->node[v].v.s.b == strlen(s) && !memcmp(d->text + d->node[v].v.s.a, s, strlen(s)); }
static int code_whole(const WJDoc *d, uint64_t v, int64_t low, int64_t high, int64_t *x) { if (d->node[v].t != WJ_INT || d->node[v].v.i < low || d->node[v].v.i > high) return -1; *x = d->node[v].v.i; return 0; }

/* ---------------------------------------------------------------- what CPython 3.14 calls it -> the words for it */

enum { D_NONE, D_ARG, D_NAME, D_GOES, D_TWO, D_GLOBAL, D_METHOD, D_COMMON, D_MATH, D_TEST, D_WHICH, D_NOTES, D_SKIP };
typedef struct { const char *name; uint8_t op, kind, how, op2, kind2; } CodeFrom;      /* D_TWO: two words, each with its own name. D_METHOD: kind, or the next kind when the number is odd. D_WHICH: kind + number */
static const CodeFrom PY314[] = {
    {"NOP", 0, 0, D_SKIP, 0, 0}, {"RESUME", 0, 0, D_SKIP, 0, 0}, {"CACHE", 0, 0, D_SKIP, 0, 0}, {"EXTENDED_ARG", 0, 0, D_SKIP, 0, 0}, {"NOT_TAKEN", 0, 0, D_SKIP, 0, 0},
    {"LOAD_FAST", C_GET, 0, D_NAME, 0, 0}, {"LOAD_FAST_BORROW", C_GET, 0, D_NAME, 0, 0}, {"LOAD_FAST_CHECK", C_GET, 0, D_NAME, 0, 0}, {"LOAD_FAST_AND_CLEAR", C_TAKE, 0, D_NAME, 0, 0},
    {"LOAD_FAST_LOAD_FAST", C_GET, 0, D_TWO, C_GET, 0}, {"LOAD_FAST_BORROW_LOAD_FAST_BORROW", C_GET, 0, D_TWO, C_GET, 0}, {"STORE_FAST_LOAD_FAST", C_PUT, 0, D_TWO, C_GET, 0}, {"STORE_FAST_STORE_FAST", C_PUT, 0, D_TWO, C_PUT, 0},
    {"STORE_FAST", C_PUT, 0, D_NAME, 0, 0}, {"DELETE_FAST", C_DEL, 0, D_NAME, 0, 0}, {"LOAD_CONST", C_CONST, 0, D_ARG, 0, 0}, {"LOAD_SMALL_INT", C_INT, 0, D_ARG, 0, 0},
    {"PUSH_NULL", C_FIXED, 0, D_NONE, 0, 0}, {"LOAD_BUILD_CLASS", C_FIXED, 1, D_NONE, 0, 0}, {"LOAD_COMMON_CONSTANT", C_FIXED, 2, D_COMMON, 0, 0}, {"LOAD_GLOBAL", C_GET, 2, D_GLOBAL, 0, 0},
    {"LOAD_NAME", C_GET, 3, D_NAME, 0, 0}, {"LOAD_DEREF", C_GET, 1, D_NAME, 0, 0}, {"STORE_NAME", C_PUT, 3, D_NAME, 0, 0}, {"STORE_GLOBAL", C_PUT, 2, D_NAME, 0, 0}, {"STORE_DEREF", C_PUT, 1, D_NAME, 0, 0},
    {"DELETE_NAME", C_DEL, 3, D_NAME, 0, 0}, {"DELETE_GLOBAL", C_DEL, 2, D_NAME, 0, 0}, {"DELETE_DEREF", C_DEL, 1, D_NAME, 0, 0}, {"LOAD_ATTR", C_GET, 4, D_METHOD, 0, 0}, {"LOAD_SUPER_ATTR", C_GET, 8, D_METHOD, 0, 0},
    {"STORE_ATTR", C_PUT, 4, D_NAME, 0, 0}, {"DELETE_ATTR", C_DEL, 4, D_NAME, 0, 0}, {"STORE_SUBSCR", C_PUT, 6, D_NONE, 0, 0}, {"DELETE_SUBSCR", C_DEL, 6, D_NONE, 0, 0}, {"BINARY_SLICE", C_GET, 7, D_NONE, 0, 0},
    {"STORE_SLICE", C_PUT, 7, D_NONE, 0, 0}, {"LOAD_SPECIAL", C_GET, 10, D_ARG, 0, 0}, {"LOAD_LOCALS", C_GET, 11, D_NONE, 0, 0}, {"LOAD_FROM_DICT_OR_GLOBALS", C_GET, 12, D_NAME, 0, 0}, {"LOAD_FROM_DICT_OR_DEREF", C_GET, 13, D_NAME, 0, 0},
    {"POP_TOP", C_DROP, 0, D_NONE, 0, 0}, {"POP_ITER", C_DROP, 1, D_NONE, 0, 0}, {"END_FOR", C_DROP, 2, D_NONE, 0, 0}, {"COPY", C_COPY, 0, D_ARG, 0, 0}, {"SWAP", C_SWAP, 0, D_ARG, 0, 0}, {"BINARY_OP", C_MATH, 0, D_MATH, 0, 0},
    {"UNARY_NEGATIVE", C_ONE, 0, D_NONE, 0, 0}, {"UNARY_NOT", C_ONE, 1, D_NONE, 0, 0}, {"UNARY_INVERT", C_ONE, 2, D_NONE, 0, 0}, {"TO_BOOL", C_ONE, 3, D_NONE, 0, 0}, {"COMPARE_OP", C_TEST, 0, D_TEST, 0, 0},
    {"IS_OP", C_TEST, 6, D_WHICH, 0, 0}, {"CONTAINS_OP", C_TEST, 8, D_WHICH, 0, 0}, {"BUILD_TUPLE", C_MAKE, 0, D_ARG, 0, 0}, {"BUILD_LIST", C_MAKE, 1, D_ARG, 0, 0}, {"BUILD_SET", C_MAKE, 2, D_ARG, 0, 0}, {"BUILD_MAP", C_MAKE, 3, D_ARG, 0, 0},
    {"BUILD_STRING", C_MAKE, 4, D_ARG, 0, 0}, {"BUILD_SLICE", C_MAKE, 5, D_ARG, 0, 0}, {"BUILD_TEMPLATE", C_MAKE, 6, D_NONE, 0, 0}, {"BUILD_INTERPOLATION", C_MAKE, 7, D_ARG, 0, 0}, {"LIST_APPEND", C_ADD, 0, D_ARG, 0, 0}, {"SET_ADD", C_ADD, 1, D_ARG, 0, 0},
    {"MAP_ADD", C_ADD, 2, D_ARG, 0, 0}, {"LIST_EXTEND", C_ADD, 3, D_ARG, 0, 0}, {"SET_UPDATE", C_ADD, 4, D_ARG, 0, 0}, {"DICT_UPDATE", C_ADD, 5, D_ARG, 0, 0}, {"DICT_MERGE", C_ADD, 6, D_ARG, 0, 0}, {"UNPACK_SEQUENCE", C_SPLIT, 0, D_ARG, 0, 0},
    {"UNPACK_EX", C_SPLIT, 1, D_ARG, 0, 0}, {"FORMAT_SIMPLE", C_TEXT, 0, D_NONE, 0, 0}, {"FORMAT_WITH_SPEC", C_TEXT, 1, D_NONE, 0, 0}, {"CONVERT_VALUE", C_TEXT, 2, D_ARG, 0, 0}, {"CALL", C_CALL, 0, D_ARG, 0, 0}, {"CALL_KW", C_CALL, 1, D_ARG, 0, 0},
    {"CALL_FUNCTION_EX", C_CALL, 2, D_NONE, 0, 0}, {"MAKE_FUNCTION", C_FUNC, 0, D_NONE, 0, 0}, {"SET_FUNCTION_ATTRIBUTE", C_FUNC, 1, D_ARG, 0, 0}, {"MAKE_CELL", C_CELL, 0, D_NAME, 0, 0}, {"COPY_FREE_VARS", C_FREE, 0, D_ARG, 0, 0},
    {"CALL_INTRINSIC_1", C_INNER, 0, D_ARG, 0, 0}, {"CALL_INTRINSIC_2", C_INNER, 1, D_ARG, 0, 0}, {"JUMP_FORWARD", C_GO, 0, D_GOES, 0, 0}, {"JUMP_BACKWARD", C_GO, 0, D_GOES, 0, 0}, {"JUMP_BACKWARD_NO_INTERRUPT", C_GO, 0, D_GOES, 0, 0},
    {"POP_JUMP_IF_TRUE", C_GO, 1, D_GOES, 0, 0}, {"POP_JUMP_IF_FALSE", C_GO, 2, D_GOES, 0, 0}, {"POP_JUMP_IF_NONE", C_GO, 3, D_GOES, 0, 0}, {"POP_JUMP_IF_NOT_NONE", C_GO, 4, D_GOES, 0, 0}, {"FOR_ITER", C_NEXT, 0, D_GOES, 0, 0},
    {"GET_ITER", C_ITER, 0, D_NONE, 0, 0}, {"GET_YIELD_FROM_ITER", C_ITER, 1, D_NONE, 0, 0}, {"GET_AWAITABLE", C_ITER, 2, D_ARG, 0, 0}, {"GET_AITER", C_ITER, 3, D_NONE, 0, 0}, {"GET_ANEXT", C_ITER, 4, D_NONE, 0, 0}, {"SEND", C_WAIT, 0, D_GOES, 0, 0},
    {"END_SEND", C_WAIT, 1, D_NONE, 0, 0}, {"CLEANUP_THROW", C_WAIT, 2, D_NONE, 0, 0}, {"YIELD_VALUE", C_WAIT, 3, D_ARG, 0, 0}, {"RETURN_GENERATOR", C_WAIT, 4, D_NONE, 0, 0}, {"RETURN_VALUE", C_RETURN, 0, D_NONE, 0, 0},
    {"RAISE_VARARGS", C_RAISE, 0, D_ARG, 0, 0}, {"RERAISE", C_AGAIN, 0, D_ARG, 0, 0}, {"PUSH_EXC_INFO", C_HANDLER, 0, D_NONE, 0, 0}, {"POP_EXCEPT", C_HANDLER, 1, D_NONE, 0, 0}, {"WITH_EXCEPT_START", C_HANDLER, 2, D_NONE, 0, 0},
    {"CHECK_EXC_MATCH", C_HANDLER, 3, D_NONE, 0, 0}, {"CHECK_EG_MATCH", C_HANDLER, 4, D_NONE, 0, 0}, {"END_ASYNC_FOR", C_HANDLER, 5, D_NONE, 0, 0}, {"IMPORT_NAME", C_IMPORT, 0, D_NAME, 0, 0}, {"IMPORT_FROM", C_IMPORT, 1, D_NAME, 0, 0},
    {"MATCH_CLASS", C_MATCH, 0, D_ARG, 0, 0}, {"MATCH_MAPPING", C_MATCH, 1, D_NONE, 0, 0}, {"MATCH_SEQUENCE", C_MATCH, 2, D_NONE, 0, 0}, {"MATCH_KEYS", C_MATCH, 3, D_NONE, 0, 0}, {"GET_LEN", C_MATCH, 4, D_NONE, 0, 0},
    {"SETUP_ANNOTATIONS", 0, 0, D_NOTES, 0, 0}};
/* the names of both lists by hash, made once */
static struct { W5Map py, words; uint32_t *of; } code_all;            /* of: operation << 16 | kind of a word */
static pthread_once_t code_all_once = PTHREAD_ONCE_INIT;
static void code_all_fill(void) {
    int added; uint32_t cap = 0;
    w5map_init(&code_all.py); w5map_init(&code_all.words);
    for (size_t z = 0; z < sizeof PY314 / sizeof *PY314; z++) w5map_put(&code_all.py, PY314[z].name, strlen(PY314[z].name), &added);
    for (unsigned o = 1; o < C_OPS; o++) for (unsigned k = 0; CODE_OP[o].name && k < (CODE_OP[o].kinds ? CODE_OP[o].kinds : 1u); k++) {
        char t[48]; const char *w = w5c_word_name(W5C_WORD(o, k, 0), t);
        const uint64_t e = w ? w5map_put(&code_all.words, w, strlen(w), &added) : 0;
        if (!w || !added) continue;                                  /* the first of a name counts */
        if (e == cap) code_all.of = nj_grow(code_all.of, (cap = cap * 2 + 64) * sizeof *code_all.of);
        code_all.of[e] = o << 16 | k;
    }
}
#define code_by_name() (pthread_once(&code_all_once, code_all_fill), &code_all)

typedef struct { uint64_t words, lines, names, name_text, consts, const_text, catches; } CodeMark;
static CodeMark code_mark(const CodeMake *m) { return (CodeMark){m->word.n, m->line.n, m->names.ends.n, m->names.text.n, m->constant.ends.n, m->constant.text.n, m->catches.n}; }
static void code_back(CodeMake *m, const CodeMark *k) {
    m->word.n = k->words; m->line.n = k->lines; m->names.ends.n = m->names.valid.n = k->names; m->names.text.n = k->name_text; m->constant.ends.n = m->constant.valid.n = k->consts; m->constant.text.n = k->const_text;
    m->inner.n = k->consts; m->catches.n = k->catches; m->nnames = m->nconst = 0;
    w5map_free(&m->in); memset(&m->in, 0, sizeof m->in);
}
/* [[name, number, what, where, line, effect], ..]: what: a name, two names or null; where: the instruction it leads to, or null; effect: what CPython says it adds to its pile, or null.
 * -> 0, 1: this cannot be said in words (why), -1: the input is wrong */
static int code_from(CodeMake *m, const WJDoc *d, int64_t list, uint64_t **at_, char *why, size_t n_why) {
    const uint64_t n = d->node[list].n, first = m->word.n;
    uint64_t *at = (uint64_t *)edit_xcalloc(n * 8 + 16), v = (uint64_t)list + 1;
    struct { uint64_t word; int64_t to; } *jump = NULL; uint64_t nj = 0, cj = 0;
    *at_ = NULL;
#define WHY(ret, ...) do { snprintf(why, n_why, __VA_ARGS__); free(jump); free(at); return ret; } while (0)
    code_num(&m->word, W5C_WORD(C_SEAL, 0, 0)); code_num(&m->line, 0);
    for (uint64_t i = 0; i < n; i++, v = d->node[v].end) {
        uint64_t x[6], q = v + 1;
        int64_t arg = 0, line = 0, effect = 0, to = -1;
        if (d->node[v].t != WJ_ARR || d->node[v].n != 6) WHY(-1, "instruction %llu is not a list of six", (unsigned long long)i);
        for (int z = 0; z < 6; z++) { x[z] = q; q = d->node[q].end; }
        if (d->node[x[0]].t != WJ_STR || (d->node[x[1]].t != WJ_NULL && code_whole(d, x[1], 0, UINT32_MAX, &arg)) || (d->node[x[3]].t != WJ_NULL && code_whole(d, x[3], 0, (int64_t)n - 1, &to))
            || (d->node[x[4]].t != WJ_NULL && code_whole(d, x[4], 0, INT32_MAX, &line)) || (d->node[x[5]].t != WJ_NULL && code_whole(d, x[5], -INT32_MAX, INT32_MAX, &effect))) WHY(-1, "instruction %llu has a value of the wrong type", (unsigned long long)i);
        const WJNode *nm = &d->node[x[0]];
        const char *name = (const char *)d->text + nm->v.s.a; const int nl = (int)(nm->v.s.b > 60 ? 60 : nm->v.s.b);
        const CodeFrom *f = NULL;
        const int64_t line_no = w5map_get(&code_by_name()->py, name, nm->v.s.b);
        if (line_no >= 0) f = &PY314[line_no];
        at[i] = m->word.n - first;
        if (!f) WHY(1, "no words for %.*s", nl, name);
        const char *said[2] = {NULL, NULL}; uint64_t sl[2] = {0, 0};
        if (d->node[x[2]].t == WJ_STR) { said[0] = (const char *)d->text + d->node[x[2]].v.s.a; sl[0] = d->node[x[2]].v.s.b; }
        else if (d->node[x[2]].t == WJ_ARR && d->node[x[2]].n == 2) for (uint64_t z = 0, y = x[2] + 1; z < 2; z++, y = d->node[y].end) if (d->node[y].t == WJ_STR) { said[z] = (const char *)d->text + d->node[y].v.s.a; sl[z] = d->node[y].v.s.b; }
        const int named = f->how == D_NAME || f->how == D_TWO || f->how == D_GLOBAL || f->how == D_METHOD;
        if ((named && !said[0]) || (f->how == D_TWO && !said[1])) WHY(-1, "instruction %llu, %s, needs a name", (unsigned long long)i, f->name);
        const uint64_t was = m->word.n;
        unsigned op = f->op, kind = f->kind; uint32_t num = 0;
#define SAY(o, k, x_) do { code_num(&m->word, W5C_WORD(o, k, x_)); code_num(&m->line, (uint64_t)line); m->lines |= line != 0; } while (0)
        switch (f->how) {
        case D_SKIP: break;
        case D_ARG: num = (uint32_t)arg; break;
        case D_NAME: case D_TWO: case D_GLOBAL: num = code_name(m, said[0], sl[0]); break;
        case D_METHOD: num = code_name(m, said[0], sl[0]); kind += (unsigned)(arg & 1); break;
        case D_COMMON: case D_WHICH: if (arg >= (f->how == D_COMMON ? 5 : 2)) WHY(1, "no words for %s %lld", f->name, (long long)arg); kind += (unsigned)arg; break;
        case D_MATH: if (arg > 26) WHY(1, "no words for %s %lld", f->name, (long long)arg); if (arg == 26) { op = C_GET; kind = 6; } else { kind = (unsigned)(arg % 13); num = (uint32_t)(arg / 13); } break;
        case D_TEST: if (arg >> 5 > 5) WHY(1, "no words for %s %lld", f->name, (long long)arg); kind = (unsigned)(arg >> 5); num = (uint32_t)(arg >> 4 & 1); break;
        case D_GOES:
            if (to < 0) WHY(-1, "instruction %llu, %s, does not say where it leads", (unsigned long long)i, f->name);
            if (nj == cj) { cj = cj * 2 + 16; jump = nj_grow(jump, cj * sizeof *jump); }
            jump[nj].word = was; jump[nj++].to = to;
            break;
        case D_NOTES: {                                                 /* if "__annotations__" not in locals: __annotations__ = {} */
            static const char notes[] = "__annotations__";
            if (m->nconst >= CODE_NAMES) WHY(1, "too many constants");
            code_text(&m->constant, "\"__annotations__\"", 17); code_num(&m->inner, UINT64_MAX);
            SAY(C_CONST, 0, m->nconst); m->nconst++; SAY(C_GET, 11, 0); SAY(C_TEST, 9, 0); SAY(C_GO, 2, 6); SAY(C_MAKE, 3, 0); SAY(C_PUT, 3, code_name(m, notes, sizeof notes - 1));
            break;
        }
        }
        if (f->how != D_SKIP && f->how != D_NOTES) SAY(op, kind, num);
        if (f->how == D_TWO) SAY(f->op2, f->kind2, code_name(m, said[1], sl[1]));
        if (f->how == D_GLOBAL && (arg & 1)) SAY(C_FIXED, 0, 0);
#undef SAY
        int64_t sum = 0;                                               /* our own table against what CPython says about its own instruction */
        for (uint64_t w = was; w < m->word.n; w++) {
            uint64_t t, l;
            const unsigned o = W5C_OP(m->word.v[w]), kd = W5C_KIND(m->word.v[w]);
            if (!code_number(o, kd, W5C_NUMBER(m->word.v[w]), UINT64_MAX, m->nconst)) WHY(1, "no words for %s %lld", f->name, (long long)arg);
            code_effect(o, kd, W5C_NUMBER(m->word.v[w]), &t, &l);
            sum += (int64_t)l - (int64_t)t;
        }
        if (d->node[x[5]].t != WJ_NULL && sum != effect && op != C_RETURN) WHY(1, "%s %lld changes the pile by %lld, not by %lld", f->name, (long long)arg, (long long)effect, (long long)sum);
        if (m->word.n - first > CODE_WORDS) WHY(1, "more than %u words", CODE_WORDS);
    }
    at[n] = m->word.n - first;
    for (uint64_t j = 0; j < nj; j++) {
        const int64_t far = (int64_t)at[jump[j].to] - (int64_t)(jump[j].word - first);
        m->word.v[jump[j].word] |= (uint32_t)(far < 0 ? -2 * far - 1 : 2 * far);
    }
    free(jump);
    *at_ = at;
    return 0;
#undef WHY
}

/* ---------------------------------------------------------------- from JSON */

/* [["get local", 1], ..] -> words. -> -1 with why */
static int code_said(CodeMake *m, const WJDoc *d, int64_t list, char *why, size_t n_why) {
    uint64_t v = (uint64_t)list + 1;
    for (uint64_t i = 0; i < d->node[list].n; i++, v = d->node[v].end) {
        int64_t num;
        if (d->node[v].t != WJ_ARR || d->node[v].n != 2 || d->node[v + 1].t != WJ_STR || code_whole(d, v + 2, -INT32_MAX, UINT32_MAX, &num)) { snprintf(why, n_why, "word %llu is not a list of a name and a number", (unsigned long long)i); return -1; }
        const uint8_t *s = d->text + d->node[v + 1].v.s.a; const uint64_t sl = d->node[v + 1].v.s.b;
        const int64_t no = w5map_get(&code_by_name()->words, s, sl);
        const unsigned op = no < 0 ? 0 : code_all.of[no] >> 16, kind = no < 0 ? 0 : code_all.of[no] & 0xFFFF;
        if (no < 0) { snprintf(why, n_why, "there is no word '%.*s'", (int)(sl > 60 ? 60 : sl), (const char *)s); return -1; }
        const int goes = code_goes(op, kind);
        if (goes ? num > INT32_MAX - 1 : num < 0) { snprintf(why, n_why, "word %llu: its number is not allowed", (unsigned long long)i); return -1; }
        code_num(&m->word, W5C_WORD(op, kind, goes ? (uint32_t)(num < 0 ? -2 * num - 1 : 2 * num) : (uint32_t)num));
    }
    return 0;
}
static int nj_code(const W5In *src, const WJDoc *types, int64_t troot, W5In *o, W5Keep *k, char *err, size_t errlen) {
    CodeMake m; memset(&m, 0, sizeof m);
    WJDoc d; wj_init(&d);
    int rc = -1, abouts = 0, method_abouts = 0, sources = 0;
    uint64_t *at = NULL;
    (void)types; (void)troot;
#define U(x) (unsigned long long)(x)
#define NO(...) do { edit_fail(err, errlen, __VA_ARGS__); goto out; } while (0)
#define LIST(v, what) if ((v) >= 0 && d.node[v].t != WJ_ARR) NO("row %llu, method %llu: '%s' is a list", U(r), U(q), what)
    for (uint64_t r = 0; r < src->rows; r++) {
        const uint64_t a = r ? src->ends[r - 1] : 0, word0 = m.word.n, catch0 = m.catches.n, name0 = m.names.ends.n, const0 = m.constant.ends.n;
        int64_t root = -1, about = -1, methods = -1;
        if (!src->valid || src->valid[r]) {
            wj_clear(&d);
            if ((root = wj_parse(&d, src->bytes + a, src->ends[r] - a)) < 0) NO("row %llu: %s", U(r), d.err);
            about = code_get(&d, root, "about"); methods = code_get(&d, root, "methods");
            if (methods < 0 || d.node[methods].t != WJ_ARR) NO("row %llu: this is an object with a list of 'methods'", U(r));
        }
        abouts |= about >= 0;
        if (code_doc(&m.about, &d, about)) NO("row %llu: 'about' has text that is not UTF-8", U(r));
        const int64_t lang = code_get(&d, root, "language"), strict = code_get(&d, root, "strict");
        uint64_t v = methods < 0 ? 0 : (uint64_t)methods + 1;
        for (uint64_t q = 0; methods >= 0 && q < d.node[methods].n; q++, v = d.node[v].end) {
            const int64_t e = (int64_t)v, id = code_get(&d, e, "id"), ab = code_get(&d, e, "about"), sc = code_get(&d, e, "source"), words = code_get(&d, e, "words"), lines = code_get(&d, e, "lines"), from = code_get(&d, e, "instructions"),
                          names = code_get(&d, e, "names"), consts = code_get(&d, e, "constants"), catches = code_get(&d, e, "catches");
            const CodeMark mark = code_mark(&m);
            char why[200] = "";
            int not_said = 0;
            if (id < 0 || d.node[id].t != WJ_STR) NO("row %llu, method %llu has no 'id', its name", U(r), U(q));
            LIST(words, "words"); LIST(lines, "lines"); LIST(from, "instructions"); LIST(names, "names"); LIST(consts, "constants"); LIST(catches, "catches");
            if (from >= 0 && (words >= 0 || names >= 0)) NO("row %llu, method %llu has words or names, and instructions as well", U(r), U(q));
            if (from >= 0 && ab >= 0 && d.node[ab].t != WJ_OBJ) NO("row %llu, method %llu: 'about' is an object", U(r), U(q));
            code_text(&m.name, d.text + d.node[id].v.s.a, d.node[id].v.s.b);
            m.nnames = m.nconst = 0; w5map_free(&m.in); memset(&m.in, 0, sizeof m.in);
            uint64_t x = (uint64_t)consts + 1;
            for (uint64_t c = 0; consts >= 0 && c < d.node[consts].n; c++, x = d.node[x].end) {
                const int64_t to = d.node[x].t == WJ_OBJ && d.node[x].n == 2 ? code_get(&d, (int64_t)x, "method") : -1;
                int64_t inner = -1;
                if (to >= 0 && code_whole(&d, (uint64_t)to, 0, INT32_MAX, &inner)) NO("row %llu, method %llu: constant %llu says no number of a method", U(r), U(q), U(c));
                if (code_doc(&m.constant, &d, inner >= 0 ? -1 : (int64_t)x)) NO("row %llu, method %llu: constant %llu has text that is not UTF-8", U(r), U(q), U(c));
                code_num(&m.inner, (uint64_t)inner); m.inners |= inner >= 0; m.nconst++;
            }
            x = (uint64_t)names + 1;
            for (uint64_t c = 0; names >= 0 && c < d.node[names].n; c++, x = d.node[x].end) {
                if (d.node[x].t != WJ_STR) NO("row %llu, method %llu: name %llu is no text", U(r), U(q), U(c));
                code_text(&m.names, d.text + d.node[x].v.s.a, d.node[x].v.s.b); m.nnames++;
            }
            if (from >= 0) {
                if (!code_is(&d, lang, "cpython 3.14")) { snprintf(why, sizeof why, "instructions of another language than cpython 3.14"); not_said = 1; }
                else if ((not_said = code_from(&m, &d, from, &at, why, sizeof why)) < 0) NO("row %llu, method %llu: %s", U(r), U(q), why);
            } else if (words >= 0) {
                if (code_said(&m, &d, words, why, sizeof why)) NO("row %llu, method %llu: %s", U(r), U(q), why);
                if (lines >= 0 && d.node[lines].n != d.node[words].n) NO("row %llu, method %llu: there is one line for each word", U(r), U(q));
                x = (uint64_t)lines + 1;
                for (uint64_t c = 0; c < d.node[words].n; c++) { int64_t l = 0; if (lines >= 0) { if (code_whole(&d, x, 0, INT64_MAX, &l)) NO("row %llu, method %llu: a line is no number", U(r), U(q)); x = d.node[x].end; } code_num(&m.line, (uint64_t)l); m.lines |= l != 0; }
            }
            x = (uint64_t)catches + 1;
            for (uint64_t c = 0; !not_said && catches >= 0 && c < d.node[catches].n; c++, x = d.node[x].end) {
                int64_t t[5]; uint64_t y = x + 1;
                if (d.node[x].t != WJ_ARR || d.node[x].n != 5) NO("row %llu, method %llu: a catch is a list of five numbers", U(r), U(q));
                for (int z = 0; z < 5; z++, y = d.node[y].end) if (code_whole(&d, y, 0, INT32_MAX, &t[z])) NO("row %llu, method %llu: a catch is a list of five numbers", U(r), U(q));
                if (at) {                                              /* instructions -> words */
                    const int64_t n = (int64_t)d.node[from].n;
                    if (t[0] > n || t[1] > n || t[2] >= n) NO("row %llu, method %llu: a catch leads out of the method", U(r), U(q));
                    for (int z = 0; z < 3; z++) t[z] = (int64_t)at[t[z]];
                    if (t[0] >= t[1]) continue;                        /* of instructions that do nothing */
                }
                for (int z = 0; z < 5; z++) code_num(&m.catches, (uint64_t)t[z]);
            }
            free(at); at = NULL;
            if (from >= 0 && !not_said) {                              /* a method that our own rules refuse is kept without words as well */
                const uint64_t n = m.word.n - mark.words;
                if (w5c_verify(m.word.v + mark.words, n, m.catches.v ? m.catches.v + mark.catches : NULL, (m.catches.n - mark.catches) / 5, m.nnames, m.nconst, NULL, why, sizeof why)) not_said = 1;
            }
            if (not_said) {
                if (strict >= 0 && d.node[strict].t == WJ_TRUE) NO("row %llu, method %llu, '%.*s': %s", U(r), U(q), (int)(d.node[id].v.s.b > 100 ? 100 : d.node[id].v.s.b), (const char *)d.text + d.node[id].v.s.a, why);
                /* its constants stay, they may be methods that others are inside of */
                const uint64_t c0 = mark.consts, had = consts >= 0 ? d.node[consts].n : 0;
                CodeMark only = mark;
                only.consts = c0 + had; only.const_text = had ? m.constant.ends.v[c0 + had - 1] : mark.const_text;
                code_back(&m, &only);
                m.nconst = had;
                wjb_put(&m.method_about.text, "{\"unknown\":", 11); wj_quote((const uint8_t *)why, strlen(why), 0, &m.method_about.text);
                if (ab >= 0 && d.node[ab].n) {
                    const uint64_t p = m.method_about.text.n;
                    if (wj_dump(&d, (uint64_t)ab, 0, &m.method_about.text)) NO("row %llu, method %llu: 'about' has text that is not UTF-8", U(r), U(q));
                    m.method_about.text.p[p] = ',';                    /* its first brace */
                } else wjb_put(&m.method_about.text, "}", 1);
                code_end(&m.method_about, 1); method_abouts = 1;
            } else { if (code_doc(&m.method_about, &d, ab)) NO("row %llu, method %llu: 'about' has text that is not UTF-8", U(r), U(q)); method_abouts |= ab >= 0; }
            if (sc >= 0 && d.node[sc].t != WJ_STR) NO("row %llu, method %llu: 'source' is a text", U(r), U(q));
            if (sc >= 0) { code_text(&m.source, d.text + d.node[sc].v.s.a, d.node[sc].v.s.b); sources = 1; } else code_end(&m.source, 0);
            code_num(&m.to, m.word.n - word0); code_num(&m.to, (m.catches.n - catch0) / 5); code_num(&m.to, m.names.ends.n - name0); code_num(&m.to, m.constant.ends.n - const0);
        }
        code_num(&m.ends[W5C_METHODS], m.name.ends.n); code_num(&m.ends[W5C_WORDS], m.word.n); code_num(&m.ends[W5C_CATCHES], m.catches.n / 5); code_num(&m.ends[W5C_NAMES], m.names.ends.n); code_num(&m.ends[W5C_CONSTANTS], m.constant.ends.n);
    }
#undef LIST
#undef NO
#undef U
    W5CodeIn *t = (W5CodeIn *)kept(k, w5_alloc(sizeof *t));
    memset(t, 0, sizeof *t);
    static const uint64_t none[1] = {0};
    for (int p = 0; p < W5C_PARTS; p++) t->ends[p] = m.ends[p].v ? m.ends[p].v : none;
    t->about = abouts ? code_column(&m.about, W5I_DOCS, k) : NULL; t->name = code_column(&m.name, W5I_TEXT, k); t->method_about = method_abouts ? code_column(&m.method_about, W5I_DOCS, k) : NULL;
    t->source = sources ? code_column(&m.source, W5I_TEXT, k) : NULL; t->names = code_column(&m.names, W5I_TEXT, k); t->constant = code_column(&m.constant, W5I_DOCS, k);
    t->to = m.to.v; t->word = m.word.v; t->line = m.lines ? m.line.v : NULL; t->catches = m.catches.v; t->inner = m.inners ? (const int64_t *)m.inner.v : NULL;
    o->code = t;
    rc = code_bundles(t, src->rows, err, errlen, NULL, 0);
out:;
    void *all[] = {m.to.v, m.word.v, m.line.v, m.catches.v, m.inner.v, m.about.text.p, m.about.valid.p, m.about.ends.v, m.name.text.p, m.name.valid.p, m.name.ends.v, m.method_about.text.p, m.method_about.valid.p, m.method_about.ends.v,
                   m.source.text.p, m.source.valid.p, m.source.ends.v, m.names.text.p, m.names.valid.p, m.names.ends.v, m.constant.text.p, m.constant.valid.p, m.constant.ends.v, m.ends[0].v, m.ends[1].v, m.ends[2].v, m.ends[3].v, m.ends[4].v};
    for (size_t z = 0; z < sizeof all / sizeof *all; z++) if (all[z]) kept(k, all[z]);
    free(at); w5map_free(&m.in); wj_free(&d);
    return rc;
}

/* ---------------------------------------------------------------- for people */

/* a text from a file on a terminal: plain when it is made of ordinary ASCII signs, else in quotes with everything else as \u.... */
static void code_show(WJBuf *o, const uint8_t *s, uint64_t n) {
    int plain = n > 0;
    for (uint64_t k = 0; k < n; k++) plain &= s[k] > 32 && s[k] < 127 && s[k] != '"' && s[k] != '\\';
    if (plain) wjb_put(o, s, n); else wj_quote(s, n, 1, o);
}
static void code_show_text(WJBuf *o, const W5Val *v, uint64_t k) { const uint64_t a = k ? v->ends[k - 1] : 0; code_show(o, v->bytes + a, v->ends[k] - a); }
static void code_show_json(WJBuf *o, const W5Val *v, uint64_t k, uint64_t most) {
    WJBuf t = {0}, u = {0}; WJDoc d; wj_init(&d);
    int64_t root = -1;
    if (!w5v_json(v, k, 0, &t) && (root = wj_parse(&d, t.p, t.n)) >= 0 && !wj_dump(&d, (uint64_t)root, 1, &u)) { wjb_put(o, u.p, u.n > most ? most : u.n); if (u.n > most) code_put(o, " .."); } else code_put(o, "?");
    wj_free(&d); free(t.p); free(u.p);
}
static void code_show_num(WJBuf *o, const char *form, long long x) { char t[80]; wjb_put(o, t, (uint64_t)snprintf(t, sizeof t, form, x)); }
int w5c_print(W5Many *s, uint32_t col, uint64_t row, const char *name, int touches, WJBuf *o, char *err, size_t errlen) {
    W5R *r; uint32_t lc; uint64_t at; W5Code c;
    if (col >= w5set_ncols(s) || row >= w5set_rows(s)) return edit_fail(err, errlen, "no such column or row");
    if (w5set_col_dtype(s, col) != W5T_CODE) return edit_fail(err, errlen, "this column holds no code");
    if (ov_one(s, col, row, &r, &lc, &at, err, errlen) || code_load(r, r->named[lc], at, 1, &c, err, errlen)) return -1;
    if (c.valid && !c.valid[0]) { w5c_free(&c); if (name) return edit_fail(err, errlen, "no method '%.100s' in this row", name); code_put(o, "null\n"); return 0; }
    const uint64_t nm = c.ends[0][0];
    uint64_t was[4] = {0}, shown = 0;
    if (c.has_about && (!c.about.valid || c.about.valid[0]) && !name) { code_put(o, "about "); code_show_json(o, &c.about, 0, 1000); code_put(o, "\n"); }
    static const char *const heads[4] = {"modules", "global names", "attributes and methods", "bytes that begin like"};
    W5Map seen[4]; memset(seen, 0, sizeof seen);
    WJBuf lists[4]; memset(lists, 0, sizeof lists);
    for (uint64_t m = 0; m < nm; m++) {
        const uint64_t *t = c.to + 4 * m, n = t[0] - was[0], a = m ? c.name.ends[m - 1] : 0, l = c.name.ends[m] - a;
        const uint8_t *id = c.name.bytes + a;
        const size_t want = name ? strlen(name) : 0;
        if (!name || (l == want && !memcmp(id, name, l)) || (l > want && id[l - want - 1] == '.' && !memcmp(id + l - want, name, want))) {
            shown++;
            for (uint64_t x = was[3]; touches && x < t[3]; x++) {       /* bytes stay bytes; what they look like is said */
                static const char *const head[][2] = {{"7f454c46", "a program (ELF)"}, {"4d5a", "a program (Windows)"}, {"cffaedfe", "a program (macOS)"}, {"cafebabe", "a program (Java or macOS)"}, {"0061736d", "a program (WebAssembly)"}, {"2321", "a script"},
                    {"e300000000", "code of Python (marshal)"}, {"6300000000", "code of Python (marshal)"}, {"8002", "a pickle"}, {"8003", "a pickle"}, {"8004", "a pickle"}, {"8005", "a pickle"}, {"504b0304", "a zip file"}};
                WJBuf q = {0}; static const char is[] = "{\"bytes\":\"";
                if (c.inner[x] < 0 && !w5v_json(&c.constant, x, 0, &q) && q.n > sizeof is && !memcmp(q.p, is, sizeof is - 1))
                    for (size_t z = 0; z < sizeof head / sizeof *head; z++) {
                        const uint64_t hl = strlen(head[z][0]); int added = 0;
                        if (q.n < hl + sizeof is || memcmp(q.p + sizeof is - 1, head[z][0], hl)) continue;
                        w5map_put(&seen[3], (const uint8_t *)head[z][1], strlen(head[z][1]), &added);
                        if (added) { code_put(&lists[3], "\n  "); code_put(&lists[3], head[z][1]); }
                    }
                free(q.p);
            }
            if (touches) for (uint64_t k = was[0]; k < t[0]; k++) {
                const uint64_t w = c.word[k]; const unsigned op = W5C_OP(w), kind = W5C_KIND(w);
                const int to = op == C_IMPORT ? (kind ? 2 : 0) : op == C_GET && (kind == 2 || kind == 3 || kind == 12) ? 1 : (op == C_GET && (kind == 4 || kind == 5 || kind == 8 || kind == 9)) || ((op == C_PUT || op == C_DEL) && kind == 4) ? 2 : -1;
                if (to < 0) continue;
                const uint64_t x = was[2] + W5C_NUMBER(w), b = x ? c.names.ends[x - 1] : 0; int added = 0;
                w5map_put(&seen[to], c.names.bytes + b, c.names.ends[x] - b, &added);
                if (added) { code_put(&lists[to], "\n  "); code_show_text(&lists[to], &c.names, x); }
            } else {
                uint32_t most = 0;
                w5c_verify(c.word + was[0], n, c.catches + 5 * was[1], t[1] - was[1], t[2] - was[2], t[3] - was[3], &most, err, errlen);
                code_show_text(o, &c.name, m); code_show_num(o, "  %lld words", (long long)n); if (n) code_show_num(o, ", at most %lld values", most);
                if (c.has_source && (!c.source.valid || c.source.valid[m])) code_put(o, ", with its source");
                code_put(o, "\n");
                if (name || !n) { if (c.has_method_about && (!c.method_about.valid || c.method_about.valid[m])) { code_put(o, "  "); code_show_json(o, &c.method_about, m, 1000); code_put(o, "\n"); } }
                uint64_t line = 0;
                for (uint64_t k = was[0]; name && k < t[0]; k++) {
                    const uint64_t w = c.word[k], num = W5C_NUMBER(w), i = k - was[0]; const unsigned op = W5C_OP(w), kind = W5C_KIND(w); char b[48];
                    if (c.line && c.line[k] && c.line[k] != line) { line = c.line[k]; code_show_num(o, "  %6lld", (long long)line); } else code_put(o, "        ");
                    code_show_num(o, " %5lld  ", (long long)i); code_put(o, w5c_word_name(w, b));
                    if (code_goes(op, kind)) code_show_num(o, " -> %lld", (long long)i + W5C_FAR(num));
                    else if (code_names(op, kind)) { code_put(o, "  "); code_show_text(o, &c.names, was[2] + num); }
                    else if (op == C_CONST) { const uint64_t x = was[3] + num; code_put(o, "  "); if (c.inner[x] >= 0) { code_put(o, "method "); code_show_text(o, &c.name, (uint64_t)c.inner[x]); } else code_show_json(o, &c.constant, x, 120); }
                    else if (op == C_INT || num) code_show_num(o, "  %lld", (long long)num);
                    code_put(o, "\n");
                }
                for (uint64_t k = was[1]; name && k < t[1]; k++) { const uint64_t *x = c.catches + 5 * k; code_show_num(o, "  catch %lld", (long long)x[0]); code_show_num(o, " .. %lld", (long long)x[1]); code_show_num(o, " -> %lld", (long long)x[2]); code_show_num(o, ", down to %lld values\n", (long long)x[3]); }
            }
        }
        memcpy(was, t, sizeof was);
    }
    for (int z = 0; z < 4; z++) { if (touches && lists[z].n) { code_put(o, heads[z]); wjb_put(o, lists[z].p, lists[z].n); code_put(o, "\n"); } free(lists[z].p); w5map_free(&seen[z]); }
    w5c_free(&c);
    return name && !shown ? edit_fail(err, errlen, "no method '%.100s' in this row", name) : 0;
}
