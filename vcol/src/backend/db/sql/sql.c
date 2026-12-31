/* sql.c: see sql.h. Dumps as SQL text, read and written. db.c includes this file; compiled by itself it is empty. */
#ifndef VCOL_UTILS_INSIDE
typedef int vdb_sql_part_of_vcol_c;
#else
#include "sql.h"

/* ================================================================ 1. words */

enum { SQ_END, SQ_WORD, SQ_NAME, SQ_STR, SQ_NUM, SQ_BYTES, SQ_SIGN };  /* a bare word, a quoted name, a text, a number, x'..', one character or :: */
typedef struct { CvIn *in; uint64_t from, upto; int kind, t, back, deep; WJBuf s; uint64_t max; int bad; WJBuf *cond; char *err; size_t errlen; Vdb *v; /* v: whose types (CREATE TYPE), or NULL */ } Sq;      /* t, s: the word at hand (a zero byte follows). cond: what stands in the comments that MySQL runs */
#define SQ_NO(code, ...) (q->bad = vu_fail(q->err, q->errlen, (code), __VA_ARGS__))

static inline void sq_c(Sq *q, int c) { uint8_t b = (uint8_t)c; if (q->s.n < q->max) wjb_put(&q->s, &b, 1); else if (!q->bad) SQ_NO(VU_E_LIMIT, "a value of more than %llu bytes", VU_U(q->max)); }
static inline int sq_wordy(int c) { return c == '_' || c == '$' || c >= 128 || isalnum(c); }
static void sq_utf8(Sq *q, uint32_t c) {
    if (c < 0x80) sq_c(q, (int)c);
    else if (c < 0x800) { sq_c(q, 0xC0 | (int)(c >> 6)); sq_c(q, 0x80 | (c & 63)); }
    else if (c < 0x10000) { sq_c(q, 0xE0 | (int)(c >> 12)); sq_c(q, 0x80 | (c >> 6 & 63)); sq_c(q, 0x80 | (c & 63)); }
    else { sq_c(q, 0xF0 | (int)(c >> 18 & 7)); sq_c(q, 0x80 | (c >> 12 & 63)); sq_c(q, 0x80 | (c >> 6 & 63)); sq_c(q, 0x80 | (c & 63)); }
}
/* up to the closing quote, which stands for itself when it is there twice. esc: 1 MySQL, 2 E'..' of PostgreSQL */
static void sq_quoted(Sq *q, int end, int esc) {
    for (;;) {
        int c = cv_get(q->in);
        if (c < 0) { SQ_NO(VU_E_CORRUPT, "the text ends inside a quoted text"); return; }
        if (c == end) { if (cv_peek(q->in, 0) != end) return; cv_get(q->in); sq_c(q, end); continue; }
        if (c != '\\' || !esc) { sq_c(q, c); continue; }
        c = cv_get(q->in);
        if (c < 0) continue;
        if (esc == 1) switch (c) {
            case '0': sq_c(q, 0); break; case 'n': sq_c(q, '\n'); break; case 'r': sq_c(q, '\r'); break; case 't': sq_c(q, '\t'); break; case 'b': sq_c(q, '\b'); break; case 'Z': sq_c(q, 26); break;
            case '%': case '_': sq_c(q, '\\'); sq_c(q, c); break;
            default: sq_c(q, c);
        } else {
            static const char from[] = "bfnrt", to[] = "\b\f\n\r\t";
            const char *z = strchr(from, c);
            if (z) sq_c(q, to[z - from]);
            else if (c == 'x' || c == 'u' || c == 'U') { uint32_t v = 0; int most = c == 'x' ? 2 : c == 'u' ? 4 : 8, k = 0; for (int p; k < most && (p = cv_peek(q->in, 0)) >= 0 && isxdigit(p); k++) { v = v << 4 | (uint32_t)hexv((uint32_t)p); cv_get(q->in); } if (c == 'x') sq_c(q, (int)v); else sq_utf8(q, v); }
            else if (c >= '0' && c <= '7') { int v = c - '0'; for (int k = 0, p; k < 2 && (p = cv_peek(q->in, 0)) >= '0' && p <= '7'; k++) { v = v * 8 + p - '0'; cv_get(q->in); } sq_c(q, v & 255); }
            else sq_c(q, c);
        }
    }
}
static int sq_dollar(const Sq *q) { return q->kind == VDB_POSTGRES || q->kind == SQ_VCOL; }      /* $tag$ .. $tag$, and comments inside comments */
static int sq_space(Sq *q) {                                         /* spaces and comments */
    for (;;) {
        int c = cv_peek(q->in, 0), d;
        if (c < 0) return -1;
        if (isspace(c)) { cv_get(q->in); continue; }
        if ((c == '-' && cv_peek(q->in, 1) == '-') || (c == '#' && q->kind == VDB_MYSQL)) { while ((c = cv_get(q->in)) >= 0 && c != '\n') {} continue; }
        if (c != '/' || cv_peek(q->in, 1) != '*') return c;
        cv_get(q->in); cv_get(q->in);
        int run = q->kind == VDB_MYSQL && cv_peek(q->in, 0) == '!' && q->cond, deep = 1;
        uint64_t from = run ? q->cond->n : 0;
        while (deep && (c = cv_get(q->in)) >= 0) {
            d = cv_peek(q->in, 0);
            if (c == '*' && d == '/') { cv_get(q->in); deep--; }
            else if (c == '/' && d == '*' && sq_dollar(q)) { cv_get(q->in); deep++; }
            else if (run && q->cond->n < q->in->max) { uint8_t b = (uint8_t)c; wjb_put(q->cond, &b, 1); }
        }
        if (deep) { SQ_NO(VU_E_CORRUPT, "the text ends inside a comment"); return -1; }
        if (run) {                                                   /* !40101 SET ..: a setting of the session, no loss */
            uint64_t k = from + 1;
            while (k < q->cond->n && (isdigit(q->cond->p[k]) || isspace(q->cond->p[k]))) k++;
            uint64_t left = q->cond->n - k;
            int quiet = (left >= 3 && ieq(q->cond->p + k, 3, "set")) || (left >= 5 && ieq(q->cond->p + k, 5, "alter")) || (left >= 2 && ieq(q->cond->p + k, 2, "if")) || (left >= 7 && ieq(q->cond->p + k, 7, "default"));
            if (quiet) q->cond->n = from; else vu_s(q->cond, ";\n");
        }
    }
}
static int sq_next(Sq *q) {
    if (q->back) { q->back = 0; return q->t; }
    q->s.n = 0; q->upto = q->in->at;                                  /* from: where the word begins, upto: where the last one ended */
    int c = q->bad ? -1 : sq_space(q);
    q->from = q->in->at;
    if (c < 0) q->t = SQ_END;
    else if (c == '\'' || (c == '"' && q->kind == VDB_MYSQL)) { cv_get(q->in); sq_quoted(q, c, q->kind == VDB_MYSQL); q->t = SQ_STR; }
    else if (c == '"' || c == '`') { cv_get(q->in); sq_quoted(q, c, 0); q->t = SQ_NAME; }
    else if (c == '[' && q->kind == VDB_SQLITE) { cv_get(q->in); while ((c = cv_get(q->in)) >= 0 && c != ']') sq_c(q, c); q->t = SQ_NAME; }
    else if (isdigit(c) || (c == '.' && isdigit(cv_peek(q->in, 1)))) {
        if (c == '0' && (cv_peek(q->in, 1) | 32) == 'x') {           /* 0x..: bytes, as mysqldump --hex-blob writes them */
            WJBuf h = {0};
            cv_get(q->in); cv_get(q->in);
            while ((c = cv_peek(q->in, 0)) >= 0 && isxdigit(c)) { uint8_t b = (uint8_t)c; wjb_put(&h, &b, 1); cv_get(q->in); if (h.n > 2 * q->max) { SQ_NO(VU_E_LIMIT, "a value of more than %llu bytes", VU_U(q->max)); break; } }
            if (h.n % 2 && q->kind == VDB_SQLITE) { WJBuf z = {0}; vu_s(&z, "0"); wjb_put(&z, h.p, h.n); free(h.p); h = z; }
            if (!q->bad && cv_unhex(h.p, h.n, &q->s)) SQ_NO(VU_E_DATA, "a hexadecimal value with half a byte");
            free(h.p);
            q->t = SQ_BYTES;
            if (q->kind == VDB_SQLITE && !q->bad) {                  /* there it is a whole number of 64 bits */
                uint64_t v = 0; char num[24];
                if (q->s.n > 8) SQ_NO(VU_E_DATA, "a hexadecimal number of more than 8 bytes");
                for (uint64_t k = 0; k < q->s.n; k++) v = v << 8 | q->s.p[k];
                snprintf(num, sizeof num, "%lld", (long long)(int64_t)v);
                q->s.n = 0; wjb_put(&q->s, num, strlen(num)); q->t = SQ_NUM;
            }
        } else {
            int last = 0;
            while ((c = cv_peek(q->in, 0)) >= 0 && (isalnum(c) || c == '.' || ((c == '+' || c == '-') && (last | 32) == 'e'))) { sq_c(q, c); last = c; cv_get(q->in); }
            q->t = SQ_NUM;
        }
    } else if (sq_wordy(c) && c != '$') {
        while ((c = cv_peek(q->in, 0)) >= 0 && sq_wordy(c)) { sq_c(q, c); cv_get(q->in); }
        q->t = SQ_WORD;
        int one = q->s.n == 1 ? q->s.p[0] | 32 : 0, wide = q->s.n && q->s.p[0] == '_' && q->kind == VDB_MYSQL;
        if (c == '\'' && one == 'x') {
            cv_get(q->in); q->s.n = 0; sq_quoted(q, '\'', 0);
            WJBuf h = {0};
            if (cv_unhex(q->s.p, q->s.n, &h)) SQ_NO(VU_E_DATA, "x'..' with something that is not hexadecimal");
            q->s.n = 0; wjb_put(&q->s, h.p, h.n); free(h.p);
            q->t = SQ_BYTES;
        } else if (c == '\'' && (one == 'e' || one == 'n')) { cv_get(q->in); q->s.n = 0; sq_quoted(q, '\'', one == 'e' ? 2 : q->kind == VDB_MYSQL); q->t = SQ_STR; }
        else if (wide && (c == '\'' || c == ' ')) {                  /* _binary 'text': the character set of what follows */
            int bin = ieq(q->s.p, q->s.n, "_binary");
            if (c == ' ' && cv_peek(q->in, 1) != '\'') goto done;
            if (c == ' ') cv_get(q->in);
            cv_get(q->in); q->s.n = 0; sq_quoted(q, '\'', 1); q->t = bin ? SQ_BYTES : SQ_STR;
        }
    } else if (c == '$' && sq_dollar(q) && (cv_peek(q->in, 1) == '$' || (sq_wordy(cv_peek(q->in, 1)) && !isdigit(cv_peek(q->in, 1))))) {      /* $tag$ .. $tag$ */
        char tag[70]; size_t n = 0;
        tag[n++] = (char)cv_get(q->in);
        while (n < 65 && (c = cv_get(q->in)) >= 0) { tag[n++] = (char)c; if (c == '$') break; }
        uint64_t hit = 0;
        while (hit < n && (c = cv_get(q->in)) >= 0) { sq_c(q, c); hit = 0; if (c == '$' && q->s.n >= n && !memcmp(q->s.p + q->s.n - n, tag, n)) hit = n; }
        if (hit == n) q->s.n -= n; else SQ_NO(VU_E_CORRUPT, "the text ends inside a quoted text");
        q->t = SQ_STR;
    } else {
        cv_get(q->in); sq_c(q, c);
        int d = cv_peek(q->in, 0);
        if ((c == ':' && d == ':') || (c == '<' && (d == '=' || d == '>')) || (c == '>' && d == '=') || (c == '!' && d == '=') || (c == '~' && d == '~') || (c == '|' && d == '|')) { cv_get(q->in); sq_c(q, d); }
        if (q->kind == SQ_VCOL && ((c == '~' && d == '*') || (c == '!' && d == '~') || (c == '@' && d == '>') || (c == '<' && (d == '@' || d == '<')) || (c == '>' && d == '>') || (c == '#' && d == '>'))) {
            cv_get(q->in); sq_c(q, d);
            const int f = cv_peek(q->in, 0);
            if ((c == '!' && f == '*') || (c == '#' && f == '>')) { cv_get(q->in); sq_c(q, f); }      /* !~* #>> */
        }
        q->t = SQ_SIGN;
    }
done:
    wjb_put(&q->s, "", 1); q->s.n--;
    if (q->bad) q->t = SQ_END;
    return q->t;
}
static inline int sq_is(const Sq *q, const char *w) { return q->t == SQ_WORD ? ieq(q->s.p, q->s.n, w) : q->t == SQ_SIGN && !strcmp((const char *)q->s.p, w); }
static int sq_take(Sq *q, const char *w) { sq_next(q); if (sq_is(q, w)) return 1; q->back = 1; return 0; }      /* the next word, if it is this one */
static int sq_word2(Sq *q, const char *a, const char *b) { if (!sq_take(q, a)) return 0; return sq_take(q, b) ? 1 : -1; }
static char *sq_text(const Sq *q) {                                  /* a bare word of a command is a name in small letters, as everywhere in db/sql/query.c; dumps keep what they say */
    char *s = vu_dup(q->s.p, (size_t)q->s.n);
    if (q->kind == SQ_VCOL && q->t == SQ_WORD) for (char *z = s; *z; z++) *z = (char)tolower((unsigned char)*z);
    return s;
}
static int sq_named(const Sq *q) { return (q->t == SQ_WORD || q->t == SQ_NAME || (q->t == SQ_STR && !sq_dollar(q))) && q->s.n && !memchr(q->s.p, 0, (size_t)q->s.n); }
/* a name; a.b keeps both but for the schema "public" and, in MySQL, the database */
static char *sq_name(Sq *q) {
    sq_next(q);
    if (!sq_named(q)) { if (!q->bad) SQ_NO(VU_E_UNSUPPORTED, "a name was expected, not '%.40s'", (const char *)q->s.p); return NULL; }
    char *a = sq_text(q);
    while (cv_peek(q->in, 0) == '.') {
        cv_get(q->in);
        sq_next(q);
        if (!sq_named(q)) { free(a); SQ_NO(VU_E_UNSUPPORTED, "a name was expected after the dot"); return NULL; }
        char *b = sq_text(q), *w = NULL;
        if (!strcmp(a, "public") || !strcmp(a, "main") || q->kind == VDB_MYSQL) w = v9_strdup(b);
        else { char *x = vu_join(a, "."); w = vu_join(x, b); free(x); }
        free(a); free(b); a = w;
    }
    return a;
}
static void sq_skip(Sq *q) {                                         /* what is left of a pair of brackets; the first one was read */
    for (int deep = 1; deep && sq_next(q) != SQ_END;) { if (sq_is(q, "(")) deep++; if (sq_is(q, ")")) deep--; }
}
static int sq_names(Sq *q, VNames *v) {                              /* (a, b, c): 0; 1: there is more in it than names */
    int odd = 0;
    if (!sq_take(q, "(")) return 1;
    for (;;) {
        sq_next(q);
        if (sq_is(q, ")") || q->t == SQ_END) return odd || !v->n;
        if (sq_is(q, ",")) continue;
        if (sq_is(q, "(")) { odd = 1; sq_skip(q); continue; }
        if (q->t == SQ_WORD && (sq_is(q, "asc") || sq_is(q, "desc")) && v->n) continue;
        if (!sq_named(q)) { odd = 1; continue; }
        char *n = sq_text(q);
        vn_add(v, n); free(n);
    }
}
static void sq_json(const VNames *v, WJBuf *o) { vu_s(o, "["); for (uint32_t k = 0; k < v->n; k++) { if (k) vu_s(o, ","); vu_q(o, v->c[k]); } vu_s(o, "]"); }

/* ================================================================ 2. conditions */

static int sq_or(Sq *q, WJBuf *o);
static int sq_cast(Sq *q) {                                          /* ::type, ::character varying(20)[]: says nothing that a test needs */
    while (sq_take(q, "::")) {
        sq_next(q);
        if (!sq_named(q)) return -1;
        while (sq_take(q, "varying") || sq_take(q, "precision") || sq_take(q, "without") || sq_take(q, "with") || sq_take(q, "time") || sq_take(q, "zone")) {}
        if (sq_take(q, "(")) sq_skip(q);
        while (sq_take(q, "[")) if (!sq_take(q, "]")) return -1;
    }
    return q->bad ? -1 : 0;
}
static int sq_value(Sq *q, WJBuf *o) {                               /* a column, a constant, length(..) */
    if (++q->deep > VB_DEEP) return -1;
    sq_next(q);
    if (sq_is(q, "(")) { if (sq_value(q, o) || !sq_take(q, ")")) return -1; }
    else if (sq_is(q, "-") || sq_is(q, "+")) { int neg = sq_is(q, "-"); if (sq_next(q) != SQ_NUM) return -1; if (neg) vu_s(o, "-"); wjb_put(o, q->s.p, q->s.n); }
    else if (q->t == SQ_NUM) { double d; if (!as_float(q->s.p, q->s.n, &d) || q->s.p[0] == '.' || q->s.p[q->s.n - 1] == '.') return -1; wjb_put(o, q->s.p, q->s.n); }
    else if (q->t == SQ_STR) { if (!wj_utf8(q->s.p, q->s.n)) return -1; wj_quote(q->s.p, q->s.n, 0, o); }
    else if (sq_is(q, "true") || sq_is(q, "false") || sq_is(q, "null")) { char *t = sq_text(q); for (char *z = t; *z; z++) *z |= 32; vu_s(o, t); free(t); }
    else if (sq_named(q)) {
        char *n = sq_text(q);
        int bare = q->t == SQ_WORD;
        if (bare && (ieq((uint8_t *)n, strlen(n), "date") || ieq((uint8_t *)n, strlen(n), "timestamp")) && sq_space(q) == '\'') {      /* DATE '2024-05-01': a test compares with the text of it */
            free(n); if (sq_next(q) != SQ_STR || !wj_utf8(q->s.p, q->s.n)) return -1;
            wj_quote(q->s.p, q->s.n, 0, o);
        } else if (sq_take(q, "(")) {
            int len = bare && (ieq((uint8_t *)n, strlen(n), "length") || ieq((uint8_t *)n, strlen(n), "char_length") || ieq((uint8_t *)n, strlen(n), "character_length"));
            if (q->kind == VDB_MYSQL && ieq((uint8_t *)n, strlen(n), "length")) len = 0;      /* counts bytes there */
            free(n);
            if (!len) return -1;
            vu_s(o, "[\"length\",");
            if (sq_value(q, o) || !sq_take(q, ")")) return -1;
            vu_s(o, "]");
        } else { vu_s(o, "{\"col\":"); vu_q(o, n); vu_s(o, "}"); free(n); }
    } else return -1;
    q->deep--;
    return sq_cast(q);
}
static int sq_compare(Sq *q, WJBuf *o) {
    static const char *const sign[] = {"=", "<>", "!=", "<", "<=", ">", ">=", "=="}, *const word[] = {"eq", "ne", "ne", "lt", "le", "gt", "ge", "eq"};
    if (++q->deep > VB_DEEP) return -1;
    if (sq_take(q, "not")) { vu_s(o, "[\"not\","); if (sq_compare(q, o)) return -1; vu_s(o, "]"); q->deep--; return 0; }
    WJBuf a = {0};
    int rc = -1;
    if (sq_take(q, "(")) {                                           /* a condition or a value in brackets: whatever it turns out to be */
        WJBuf in = {0};
        if (sq_or(q, &in) || !sq_take(q, ")")) { free(in.p); return -1; }
        wjb_put(&a, in.p, in.n); free(in.p);
        if (sq_cast(q)) goto out;
    } else if (sq_value(q, &a)) goto out;
    sq_next(q);
    int no = sq_is(q, "not");
    if (no) sq_next(q);
    if (no) vu_s(o, "[\"not\",");
    if (sq_is(q, "is") && !no) {
        int n = sq_take(q, "not");
        if (!sq_take(q, "null")) goto out;
        vu_s(o, n ? "[\"not_null\"," : "[\"is_null\","); wjb_put(o, a.p, a.n); vu_s(o, "]");
    } else if (sq_is(q, "between")) {
        vu_s(o, "[\"between\","); wjb_put(o, a.p, a.n); vu_s(o, ",");
        if (sq_value(q, o) || !sq_take(q, "and")) goto out;
        vu_s(o, ",");
        if (sq_value(q, o)) goto out;
        vu_s(o, "]");
    } else if (sq_is(q, "in")) {
        vu_s(o, "[\"in\","); wjb_put(o, a.p, a.n);
        if (!sq_take(q, "(")) goto out;
        do { vu_s(o, ","); if (sq_value(q, o)) goto out; } while (sq_take(q, ","));
        if (!sq_take(q, ")")) goto out;
        vu_s(o, "]");
    } else if (q->t == SQ_SIGN && !no) {
        int k = 0;
        while (k < 8 && strcmp((const char *)q->s.p, sign[k])) k++;
        if (k == 8) { q->back = 1; if (a.n && a.p[0] != '[' && a.p[0] != '{' && a.p[0] != 't' && a.p[0] != 'f') goto out; wjb_put(o, a.p, a.n); rc = 0; goto out; }
        if (k == 0 && sq_take(q, "any")) {                           /* = ANY (ARRAY[..]): how PostgreSQL writes IN */
            int two = 0;
            if (!sq_take(q, "(")) goto out;
            two = sq_take(q, "(");
            if (!sq_take(q, "array") || !sq_take(q, "[")) goto out;
            vu_s(o, "[\"in\","); wjb_put(o, a.p, a.n);
            do { vu_s(o, ","); if (sq_value(q, o)) goto out; } while (sq_take(q, ","));
            if (!sq_take(q, "]") || (two && !sq_take(q, ")")) || sq_cast(q) || !sq_take(q, ")")) goto out;
            vu_s(o, "]");
        } else {
            vu_s(o, "[\""); vu_s(o, word[k]); vu_s(o, "\","); wjb_put(o, a.p, a.n); vu_s(o, ",");
            if (sq_value(q, o)) goto out;
            vu_s(o, "]");
        }
    } else if (no) goto out;
    else { q->back = 1; if (a.n && a.p[0] != '[' && a.p[0] != '{' && a.p[0] != 't' && a.p[0] != 'f') goto out; wjb_put(o, a.p, a.n); }      /* a condition in brackets, or a column of truth values */
    if (no) vu_s(o, "]");
    rc = 0;
out:
    free(a.p);
    q->deep--;
    return rc;
}
static int sq_chain(Sq *q, WJBuf *o, const char *word, int (*part)(Sq *, WJBuf *)) {
    WJBuf a = {0}; uint32_t n = 0;
    int rc;
    do { if (n++) vu_s(&a, ","); rc = part(q, &a); } while (!rc && sq_take(q, word));
    if (!rc && n > 1) { vu_s(o, "[\""); vu_s(o, word); vu_s(o, "\","); }
    if (!rc) wjb_put(o, a.p, a.n);
    if (!rc && n > 1) vu_s(o, "]");
    free(a.p);
    return rc;
}
static int sq_and(Sq *q, WJBuf *o) { return sq_chain(q, o, "and", sq_compare); }
static int sq_or(Sq *q, WJBuf *o) { return sq_chain(q, o, "or", sq_and); }
static int sq_condition(const void *p, uint64_t n, int kind, WJBuf *o) {
    CvIn in; char e[200] = "";
    cv_mem(&in, p, n);
    Sq q = {.in = &in, .kind = kind, .max = 1 << 20, .err = e, .errlen = sizeof e};
    WJBuf t = {0};
    int rc = sq_or(&q, &t);
    if (!rc && sq_next(&q) != SQ_END) rc = -1;
    if (!rc) {                                                       /* what came out must be a test for the block too */
        WJDoc d; wj_init(&d); uint32_t nodes = 0;
        int64_t x = wj_parse(&d, t.p, t.n);
        if (x < 0 || vb_test_ok(&d, (uint64_t)x, 0, 0, &nodes)) rc = -1;
        wj_free(&d);
    }
    if (!rc && !q.bad) wjb_put(o, t.p, t.n);
    free(t.p); free(q.s.p);
    return rc || q.bad ? -1 : 0;
}
int vdb_sql_to_test(const char *sql, int kind, WJBuf *o, char *err, size_t errlen) {
    VU_ERR;
    if (!sql || !o || kind < VDB_POSTGRES || kind > VDB_SQLITE) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    return sq_condition(sql, strlen(sql), kind, o) ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "this condition is more than a test can say") : VU_OK;
}

/* ---- and back */
static void sq_out_name(int kind, const char *n, WJBuf *o) { const char *m = kind == VDB_MYSQL ? "`" : "\""; vu_s(o, m); for (; *n; n++) { if (*n == *m) vu_s(o, m); wjb_put(o, n, 1); } vu_s(o, m); }
static void sq_out_text(int kind, const uint8_t *p, uint64_t n, WJBuf *o) {
    int e = 0;
    for (uint64_t k = 0; k < n && kind == VDB_POSTGRES; k++) e |= p[k] == '\\';
    vu_s(o, e ? "E'" : "'");
    for (uint64_t k = 0; k < n; k++) {
        if (p[k] == '\'') vu_s(o, "''");
        else if (p[k] == '\\' && (e || kind == VDB_MYSQL)) vu_s(o, "\\\\");
        else if (p[k] == 0 && kind == VDB_MYSQL) vu_s(o, "\\0");
        else if (p[k] == 26 && kind == VDB_MYSQL) vu_s(o, "\\Z");
        else if (p[k] == '\n' && kind == VDB_MYSQL) vu_s(o, "\\n");
        else if (p[k] == '\r' && kind == VDB_MYSQL) vu_s(o, "\\r");
        else wjb_put(o, p + k, 1);
    }
    vu_s(o, "'");
}
static int sq_out_test(const WJDoc *d, uint64_t x, int kind, WJBuf *o) {
    static const char *const word[] = {"eq", "ne", "lt", "le", "gt", "ge"}, *const sign[] = {" = ", " <> ", " < ", " <= ", " > ", " >= "};
    const WJNode *n = &d->node[x];
    if (n->t == WJ_OBJ) { if (ov_get(d, (int64_t)x, "path") >= 0) return -1; char *c = vj_dup(d, ov_get(d, (int64_t)x, "col")); if (!c) return -1; sq_out_name(kind, c, o); free(c); return 0; }
    if (n->t == WJ_STR) { sq_out_text(kind, d->text + n->v.s.a, n->v.s.b, o); return 0; }
    if (n->t == WJ_TRUE || n->t == WJ_FALSE) { vu_s(o, kind == VDB_SQLITE ? (n->t == WJ_TRUE ? "1" : "0") : n->t == WJ_TRUE ? "TRUE" : "FALSE"); return 0; }
    if (n->t == WJ_NULL) { vu_s(o, "NULL"); return 0; }
    if (n->t != WJ_ARR) { wj_dump(d, x, 0, o); return 0; }
    int64_t op = (int64_t)x + 1;
    uint32_t args = n->n - 1; uint64_t a = wj_next(d, x + 1);
    const char *mid = NULL;
    for (int k = 0; k < 6; k++) if (ov_is(d, op, word[k])) mid = sign[k];
    if (ov_is(d, op, "and") || ov_is(d, op, "or")) mid = ov_is(d, op, "and") ? " AND " : " OR ";
    vu_s(o, "(");
    if (mid) { for (uint32_t k = 0; k < args; k++, a = wj_next(d, a)) { if (k) vu_s(o, mid); if (sq_out_test(d, a, kind, o)) return -1; } }
    else if (ov_is(d, op, "not")) { vu_s(o, "NOT "); if (sq_out_test(d, a, kind, o)) return -1; }
    else if (ov_is(d, op, "is_null") || ov_is(d, op, "not_null")) { if (sq_out_test(d, a, kind, o)) return -1; vu_s(o, ov_is(d, op, "is_null") ? " IS NULL" : " IS NOT NULL"); }
    else if (ov_is(d, op, "length")) { vu_s(o, kind == VDB_SQLITE ? "length(" : "char_length("); if (sq_out_test(d, a, kind, o)) return -1; vu_s(o, ")"); }
    else if (ov_is(d, op, "between") || ov_is(d, op, "in")) {
        int in = ov_is(d, op, "in");
        if (sq_out_test(d, a, kind, o)) return -1;
        vu_s(o, in ? " IN (" : " BETWEEN ");
        a = wj_next(d, a);
        for (uint32_t k = 1; k < args; k++, a = wj_next(d, a)) { if (k > 1) vu_s(o, in ? ", " : " AND "); if (sq_out_test(d, a, kind, o)) return -1; }
        if (in) vu_s(o, ")");
    } else return -1;                                                /* prefix, type: no form that means the same everywhere */
    vu_s(o, ")");
    return 0;
}
int vdb_test_to_sql(const char *json, int kind, WJBuf *o, char *err, size_t errlen) {
    VU_ERR;
    if (!json || !o || kind < VDB_POSTGRES || kind > VDB_SQLITE) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    WJDoc d; wj_init(&d); uint32_t nodes = 0;
    WJBuf t = {0};
    int64_t x = wj_parse(&d, (const uint8_t *)json, strlen(json));
    int rc = x < 0 || vb_test_ok(&d, (uint64_t)x, 0, 0, &nodes) ? vu_fail(err, errlen, VU_E_ARG, "this is no test") : sq_out_test(&d, (uint64_t)x, kind, &t) ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "this test has no form in SQL") : VU_OK;
    if (!rc) wjb_put(o, t.p, t.n);
    free(t.p); wj_free(&d);
    return rc;
}

/* ================================================================ 3. reading a dump */

typedef struct { Cv *c; Sq q; WJBuf raw, cond; char delim[16]; } SqDump;

#include "types.c"
/* a type -> a column. The word at hand is the first one of the type */
static int sq_type(SqDump *s, CvTab *t, const char *name) {
    Sq *q = &s->q; Cv *c = s->c;
    char w[64]; long a[2] = {-1, -1}; int na = 0, uns = 0, list = 0, tz = 0, bin = 0;
    VNames lev = {0};
    WJBuf src = {0};
    if (c->kind == SQ_VCOL && so_column(q, t, name)) return q->bad;
    snprintf(w, sizeof w, "%s", q->t == SQ_WORD || q->t == SQ_NAME ? (const char *)q->s.p : "");
    wjb_put(&src, q->s.p, q->s.n);
    if (q->t == SQ_WORD) for (char *z = w; *z; z++) *z = (char)tolower((unsigned char)*z);
    while (cv_peek(q->in, 0) == '.') { cv_get(q->in); sq_next(q); snprintf(w, sizeof w, "%s", (const char *)q->s.p); src.n = 0; wjb_put(&src, q->s.p, q->s.n); }      /* a type of a schema */
    for (;;) {
        sq_next(q);
        if (sq_is(q, "(")) {
            WJBuf in = {0};
            while (sq_next(q) != SQ_END && !sq_is(q, ")")) {
                if (q->t == SQ_NUM && na < 2) { a[na] = strtol((const char *)q->s.p, NULL, 10); if (na++) vu_s(&in, ","); wjb_put(&in, q->s.p, q->s.n); }
                else if (q->t == SQ_STR) { char *l = sq_text(q); vn_add(&lev, l); free(l); }
            }
            if (in.n) { vu_s(&src, "("); wjb_put(&src, in.p, in.n); vu_s(&src, ")"); }
            free(in.p);
        } else if (sq_is(q, "precision") || sq_is(q, "varying") || sq_is(q, "large") || sq_is(q, "object")) { vu_s(&src, " "); wjb_put(&src, q->s.p, q->s.n); if (sq_is(q, "varying") && !strcmp(w, "bit")) snprintf(w, sizeof w, "varbit"); }
        else if (sq_is(q, "unsigned")) uns = 1;
        else if (sq_is(q, "zerofill") || sq_is(q, "signed")) {}
        else if (sq_is(q, "with") || sq_is(q, "without")) { tz = sq_is(q, "with"); if (!sq_take(q, "time") || !sq_take(q, "zone")) break; }
        else if (sq_is(q, "[")) { list = 1; while (sq_next(q) != SQ_END && !sq_is(q, "]")) {} }
        else if (sq_is(q, "array")) list = 1;
        else if (q->t == SQ_WORD && c->kind == VDB_SQLITE && !sq_is(q, "not") && !sq_is(q, "null") && !sq_is(q, "primary") && !sq_is(q, "unique") && !sq_is(q, "default") && !sq_is(q, "check") && !sq_is(q, "references")
                 && !sq_is(q, "collate") && !sq_is(q, "constraint") && !sq_is(q, "generated") && !sq_is(q, "as")) { vu_s(&src, " "); wjb_put(&src, q->s.p, q->s.n); }      /* any words can be a type there */
        else break;
    }
    q->back = 1;
    wjb_put(&src, "", 1);
    const char *type = "text", *as = NULL; int more = 0, how = CC_CAST, may = 0, keep = 0, sqlite = c->kind == VDB_SQLITE, my = c->kind == VDB_MYSQL;
#define IS(x) (!strcmp(w, x))
    if (sqlite) {                                                    /* the rules of SQLite: parts of the name decide */
        for (char *z = w; *z; z++) *z = (char)tolower((unsigned char)*z);
        char all[200]; snprintf(all, sizeof all, "%s", (const char *)src.p);
        for (char *z = all; *z; z++) *z = (char)tolower((unsigned char)*z);
        if (strstr(all, "int")) type = "i8";
        else if (strstr(all, "char") || strstr(all, "clob") || strstr(all, "text")) type = "text";
        else if (strstr(all, "blob")) { how = CC_BYTES; type = "vector"; as = "bytes"; }
        else if (strstr(all, "real") || strstr(all, "floa") || strstr(all, "doub")) type = "f8";
        else { type = strstr(all, "bool") ? "i8" : strstr(all, "date") || strstr(all, "time") ? "text" : "f8"; keep = 1; }
    }
    else if (IS("tinyint") || IS("int1")) { type = uns ? "u1" : "i1"; may = my && a[0] == 1 && !uns; }
    else if (IS("smallint") || IS("int2") || IS("smallserial") || IS("serial2") || IS("year")) type = uns ? "u2" : "i2";
    else if (IS("mediumint") || IS("int") || IS("integer") || IS("int4") || IS("serial4") || (IS("serial") && !my)) type = uns ? "u4" : "i4";
    else if (IS("bigint") || IS("int8") || IS("bigserial") || IS("serial8")) type = uns ? "u8" : "i8";
    else if (IS("serial") || (IS("bit") && my)) { type = "u8"; if (IS("bit")) { type = "vector"; how = CC_BYTES; as = "bits"; } }
    else if (IS("bool") || IS("boolean")) { type = my ? "i1" : "bool"; may = my; }
    else if (IS("real")) type = my ? "f8" : "f4";
    else if (IS("float4")) type = "f4";
    else if (IS("float")) type = my ? (a[0] > 24 ? "f8" : "f4") : a[0] > 0 && a[0] < 25 ? "f4" : "f8";
    else if (IS("double") || IS("float8")) type = "f8";
    else if (IS("numeric") || IS("decimal") || IS("dec") || IS("fixed")) {
        if (my && a[0] < 0) { a[0] = 10; a[1] = 0; }
        if (a[0] > 0 && a[0] <= 18 && a[1] <= a[0]) { type = "decimal"; more = a[1] > 0 ? (int)a[1] : 0; } else { as = "decimal"; keep = 1; }
    }
    else if (IS("date")) { type = "datetime"; more = 3; }
    else if (IS("timestamp") || IS("timestamptz") || IS("datetime")) {
        type = "datetime"; more = my ? (a[0] <= 0 ? 6 : a[0] <= 3 ? 7 : 8) : 8;
        tz |= IS("timestamptz") || (my && IS("timestamp"));          /* mysqldump writes TIMESTAMP in UTC */
        keep = tz;
    }
    else if (IS("time") || IS("timetz") || IS("interval")) { as = tz ? "timetz" : IS("time") ? "time" : IS("timetz") ? "timetz" : "interval"; }
    else if (IS("json") || IS("jsonb")) { type = "json"; keep = IS("jsonb"); }
    else if (IS("bytea") || IS("blob") || IS("tinyblob") || IS("mediumblob") || IS("longblob") || IS("binary") || IS("varbinary")) { how = CC_BYTES; type = "vector"; as = "bytes"; }
    else if (IS("enum") && lev.n) { how = CC_LABEL; type = "ordinal"; }
    else if (IS("set")) { as = "set"; keep = 1; }
    else if (IS("vector") || IS("halfvec")) { how = CC_FLOATS; type = "vector"; keep = 1; }
    else if (IS("char") || IS("varchar") || IS("character") || IS("text") || IS("bpchar") || IS("nchar") || IS("nvarchar") || IS("tinytext") || IS("mediumtext") || IS("longtext") || IS("citext") || IS("name")) bin = 1;
    else {
        for (uint32_t k = 0; k < c->nen; k++) if (!strcmp(c->en[k].name, w)) { how = CC_LABEL; type = "ordinal"; for (uint32_t z = 0; z < c->en[k].lev.n; z++) vn_add(&lev, c->en[k].lev.c[z]); }
        char *own = how != CC_LABEL && c->kind == SQ_VCOL ? so_kept(q, w) : NULL;
        if (own) { CvIn in; Sq y; memset(&y, 0, sizeof y); cv_mem(&in, own, strlen(own)); y.in = &in; y.kind = SQ_VCOL; y.max = strlen(own) + 1; y.err = q->err; y.errlen = q->errlen; how = CC_LABEL; type = "ordinal"; while (sq_next(&y) != SQ_END) if (y.t == SQ_STR) { char *l = sq_text(&y); vn_add(&lev, l); free(l); } free(y.s.p); cv_close(&in); free(own); }
        if (how != CC_LABEL && c->kind == SQ_VCOL && !so_text(w)) sq_no(q, VU_E_ARG, "column '%.60s': type '%.60s' is not known", name, w);
        if (how != CC_LABEL) { as = w; keep = 1; }                   /* uuid, inet, xml, a type of the user: its text */
    }
    int numbers = type[0] == 'i' || type[0] == 'u' || type[0] == 'f' ? 1 : !strcmp(type, "bool") ? 2 : 0;
    if (list) { how = CC_LIST; type = "json"; more = 0; as = NULL; keep = 1; tz = 0; vu_s((src.n--, &src), "[]"); wjb_put(&src, "", 1); }
    CvCol *k = cv_new_col(t, name, type, more);
    k->how = how; k->tz = tz; k->may_bool = may; k->mixed = sqlite && how != CC_BYTES;
    if (sqlite && how == CC_BYTES) { k->mixed = 0; }
    k->ident = strstr(w, "serial") != NULL;
    if (k->ident) k->not_null = 1;
    if (list) k->digits = (uint32_t)numbers;
    if (as && !strcmp(as, "decimal")) { k->digits = a[0] > 0 ? (uint32_t)a[0] : 0; k->places = a[1] > 0 ? (uint32_t)a[1] : 0; }
    if (as) k->as = v9_strdup(as);
    if (keep || sqlite) k->source = v9_strdup((const char *)src.p);
    if (bin && a[0] > 0) {                                           /* varchar(20): a test for the length */
        WJBuf o = {0};
        k->maxlen = (uint32_t)a[0];
        vu_s(&o, "{\"name\":"); WJBuf nm = {0}; vu_s(&nm, name); vu_s(&nm, "_length"); wj_quote(nm.p, nm.n, 0, &o); free(nm.p);
        vu_s(&o, ",\"test\":[\"le\",[\"length\",{\"col\":"); vu_q(&o, name); vu_f(&o, "}],%ld]}", a[0]);
        cv_item(&t->check, (const char *)o.p, o.n);
        free(o.p);
    }
    if (how == CC_LABEL) for (uint32_t z = 0; z < lev.n; z++) cv_level(k, lev.c[z]);
#undef IS
    vnames_free(&lev); free(src.p);
    return q->bad;
}
/* the text of what stands in brackets; the first bracket was read */
static WJBuf sq_inside(SqDump *s) {
    Sq *q = &s->q;
    WJBuf *was = q->in->rec, got = {0};
    q->in->rec = &got;
    sq_skip(q);
    q->in->rec = was;
    if (was) wjb_put(was, got.p, got.n);
    if (got.n) got.n--;                                              /* the last bracket */
    return got;
}
static void sq_check(SqDump *s, CvTab *t, const char *name) {
    WJBuf in = sq_inside(s), j = {0}, o = {0};
    if (!sq_condition(in.p, in.n, s->c->kind, &j)) {
        vu_s(&o, "{\"name\":"); vu_q(&o, name && *name ? name : "check"); vu_s(&o, ",\"test\":"); wjb_put(&o, j.p, j.n); vu_s(&o, "}");
        cv_item(&t->check, (const char *)o.p, o.n);
    } else {                                                         /* kept as text, beside the file */
        cv_lost(t, s->c->kind == SQ_VCOL ? "this rule cannot be kept: a CHECK may compare columns of the row with values (=, <>, <, <=, >, >=, BETWEEN, IN, IS NULL), use length(..), AND, OR and NOT, but not compute or call other functions" : "a check: its text is in the companion file", (const char *)in.p, in.n);
        if (wj_utf8(in.p, in.n)) {
            WJBuf one = {0};
            wj_quote(in.p, in.n, 0, &one);
            if (!t->note.n) { vu_s(&t->note, "\"checks\":["); wjb_put(&t->note, one.p, one.n); vu_s(&t->note, "]"); }
            else { t->note.n--; vu_s(&t->note, ","); wjb_put(&t->note, one.p, one.n); vu_s(&t->note, "]"); }
            free(one.p);
        }
    }
    free(in.p); free(j.p); free(o.p);
}
static void sq_named_rule(CvTab *t, const char *name, const VNames *v, int foreign) {
    WJBuf j = {0};
    if (!name || !v->n) return;
    vu_q(&j, name); vu_s(&j, foreign ? ":{\"foreign\":" : ":"); sq_json(v, &j); if (foreign) vu_s(&j, "}");
    cv_item(&t->named, (const char *)j.p, j.n); free(j.p);
}
static void sq_unique(CvTab *t, const VNames *v, int key, int odd) {
    WJBuf j = {0};
    sq_json(v, &j);
    if (odd) cv_lost(t, key ? "a primary key over parts of columns or expressions" : "a unique rule over parts of columns or expressions", (const char *)j.p, j.n);
    else if (key && !t->key.n) wjb_put(&t->key, j.p, j.n);
    else cv_item(&t->uniq, (const char *)j.p, j.n);
    free(j.p);
}
/* the table that is called name in the database in use: the very spelling, else the only one that differs in capital letters alone. NULL: none, or several. cols: its columns. The caller frees it */
static char *sd_like(Vdb *d, const char *name, VNames *cols) {
    WJBuf b = {0}; WJDoc j; char e[300], *one = NULL; int many = 0; int64_t at = -1; wj_init(&j);
    const int64_t l = vdb_tables(d, &b, e, sizeof e) || !b.n ? -1 : wj_parse(&j, b.p, b.n);
    uint64_t c = (uint64_t)l + 1;
    for (uint32_t k = 0; l >= 0 && j.node[l].t == WJ_ARR && k < j.node[l].n; k++, c = wj_next(&j, c)) {
        char *z = vj_dup(&j, ov_get(&j, (int64_t)c, "name"));
        const int same = z && !strcmp(z, name);
        if (same || (z && !strcasecmp(z, name) && !many++)) { free(one); one = z; z = NULL; at = (int64_t)c; }
        free(z);
        if (same) { many = 1; break; }
    }
    if (many > 1) { free(one); one = NULL; }
    if (one && cols && (at = ov_get(&j, at, "columns")) >= 0 && (j.node[at].t == WJ_ARR || j.node[at].t == WJ_OBJ)) {
        if (j.node[at].t == WJ_OBJ) { uint64_t *kk, *vv; const uint32_t m = wj_items(&j, (uint64_t)at, &kk, &vv); for (uint32_t k = 0; k < m; k++) { char *z = vj_dup(&j, (int64_t)kk[k]); if (z) vn_add(cols, z); free(z); } free(kk); free(vv); }
        else { c = (uint64_t)at + 1; for (uint32_t k = 0; k < j.node[at].n; k++, c = wj_next(&j, c)) { char *z = vj_dup(&j, j.node[c].t == WJ_STR ? (int64_t)c : ov_get(&j, (int64_t)c, "name")); if (z) vn_add(cols, z); free(z); } }
    }
    wj_free(&j); free(b.p);
    return one;
}
static const char *sd_col(const VNames *v, const char *name) {      /* the column of v that is meant by name; name itself when there is none, or several */
    const char *one = NULL; int many = 0;
    for (uint32_t k = 0; k < v->n; k++) { if (!strcmp(v->c[k], name)) return v->c[k]; if (!strcasecmp(v->c[k], name)) { one = v->c[k]; many++; } }
    return many == 1 ? one : name;
}
static void sd_spell(WJBuf *body, const VNames *v) {                 /* rules name columns as the table does: a bare word came in small letters */
    for (uint32_t k = 0; k < v->n; k++) {
        char *low = v9_strdup(v->c[k]); WJDoc j; WJBuf o = {0};
        for (char *z = low; *z; z++) *z = (char)tolower((unsigned char)*z);
        if (strcmp(low, v->c[k]) && !strcmp(sd_col(v, low), v->c[k])) {
            wj_init(&j);
            const int64_t x = wj_parse(&j, body->p, body->n);
            if (x >= 0) { vr_named(&j, (uint64_t)x, 6, low, v->c[k], &o); free(body->p); *body = o; }
            wj_free(&j);
        }
        free(low);
    }
}
static void sq_foreign(SqDump *s, CvTab *t, const VNames *col) {     /* after REFERENCES */
    Sq *q = &s->q;
    VNames to = {0};
    int hard = 0;
    char *up = sq_name(q);
    if (!up) return;
    if (sq_take(q, "(")) { q->back = 1; sq_names(q, &to); }
    for (;;) {
        if (sq_take(q, "on")) { int del = sq_take(q, "delete"); if (!del) sq_next(q); sq_next(q); if (sq_is(q, "set")) { sq_next(q); hard = 1; } else if (sq_is(q, "no")) sq_next(q); else if (!sq_is(q, "restrict")) hard = 1; }
        else if (sq_take(q, "match")) sq_next(q);
        else if (sq_take(q, "deferrable") || sq_take(q, "initially")) { if (!sq_take(q, "deferred")) sq_take(q, "immediate"); }
        else break;
    }
    WJBuf j = {0};
    if (q->kind == SQ_VCOL) {                                        /* the other table and its columns as they are spelled there */
        CvTab *u = cv_tab(s->c, up); VNames had = {0}, now = {0};
        char *z = u ? NULL : s->c->v ? sd_like(s->c->v, up, &had) : NULL;
        for (uint32_t k = 0; u && k < u->n; k++) vn_add(&had, u->c[k].f.name);
        for (uint32_t k = 0; k < to.n; k++) vn_add(&now, sd_col(&had, to.c[k]));
        if (z) { free(up); up = z; }
        vnames_free(&to); vnames_free(&had); to = now;
    }
    if (!to.n) {                                                     /* the key of the other table */
        CvTab *u = cv_tab(s->c, up);
        WJDoc d; wj_init(&d);
        int64_t x = u && u->key.n ? wj_parse(&d, u->key.p, u->key.n) : -1;
        if (x >= 0) vj_names(&d, x, &to);
        wj_free(&d);
        VdbBlock b; char e[200];
        if (!u && s->c->v && !vdb_block(s->c->v, up, &b, e, sizeof e)) { wj_init(&d); if (b.len && (x = wj_parse(&d, (const uint8_t *)b.body, b.len)) >= 0 && ov_get(&d, x, "key") >= 0) vj_names(&d, ov_get(&d, x, "key"), &to); wj_free(&d); vdb_block_free(&b); }
    }
    vu_s(&j, "{\"columns\":"); sq_json(col, &j); vu_s(&j, ",\"table\":"); vu_q(&j, up); vu_s(&j, ",\"to\":"); sq_json(&to, &j); vu_s(&j, "}");
    if (hard) cv_lost(t, "a foreign key that changes rows by itself (CASCADE, SET NULL): only RESTRICT is known here", (const char *)j.p, j.n);
    else if (!to.n || to.n != col->n) cv_lost(t, "a foreign key without columns to point to", (const char *)j.p, j.n);
    else cv_item(&t->fk, (const char *)j.p, j.n);
    free(j.p); free(up); vnames_free(&to);
}
/* DEFAULT ..: constants are kept, the rest is not */
static void sq_default(SqDump *s, CvTab *t, CvCol *k) {
    Sq *q = &s->q;
    WJBuf j = {0};
    int ok = 0, neg = 0, open = 0;
    while (sq_take(q, "(")) open++;
    sq_next(q);
    if (sq_is(q, "-") || sq_is(q, "+")) { neg = sq_is(q, "-"); sq_next(q); }
    double d;
    if (q->t == SQ_NUM && as_float(q->s.p, q->s.n, &d) && q->s.p[0] != '.') { if (neg) vu_s(&j, "-"); wjb_put(&j, q->s.p, q->s.n); ok = 1; }
    else if (q->t == SQ_STR && wj_utf8(q->s.p, q->s.n)) { wj_quote(q->s.p, q->s.n, 0, &j); ok = 1; }
    else if (sq_is(q, "true") || sq_is(q, "false")) { vu_s(&j, sq_is(q, "true") ? "true" : "false"); ok = 1; }
    else if (sq_is(q, "null")) ok = 2;
    else if (sq_named(q)) {
        char *n = sq_text(q);
        if (sq_take(q, "(")) { sq_skip(q); }
        if (!strcmp(n, "nextval")) { ok = 3; k->ident = 1; } else cv_lost(t, "a default that is computed", n, strlen(n));
        free(n);
    } else { char *n = sq_text(q); cv_lost(t, "a default that is computed", n, strlen(n)); free(n); }
    if (sq_cast(q)) {}
    while (open-- > 0) { while (sq_next(q) != SQ_END && !sq_is(q, ")")) {} }
    if (ok == 1) {                                                   /* it must fit the type, or no row could use it */
        VuField f = k->f; uint8_t v[8]; WJDoc doc; wj_init(&doc);
        int64_t x = wj_parse(&doc, j.p, j.n);
        const uint8_t *p = x >= 0 && doc.node[x].t == WJ_STR ? doc.text + doc.node[x].v.s.a : j.p; uint64_t n = x >= 0 && doc.node[x].t == WJ_STR ? doc.node[x].v.s.b : j.n;
        int fits = k->how == CC_LABEL ? w5map_get(&k->levmap, p, n) >= 0 : k->how == CC_CAST && vu_cast(&f, p, n, v) >= 0;
        if (fits && !strcmp(f.type, "json")) { k->dflt.n = 0; wjb_put(&k->dflt, p, n); } else if (fits) { k->dflt.n = 0; wjb_put(&k->dflt, j.p, j.n); } else cv_lost(t, "a default that does not fit the type", (const char *)j.p, j.n);
        wj_free(&doc);
    }
    free(j.p);
}
static void sq_nulls(CvTab *t, const VNames *v) { for (uint32_t k = 0; k < v->n; k++) { vn_add(&t->nwant, v->c[k]); int64_t at = cv_col(t, v->c[k]); if (at >= 0) t->c[at].not_null = 1; } }
/* PRIMARY KEY, UNIQUE, FOREIGN KEY, CHECK of a table. 1: it was one */
static int sq_rule(SqDump *s, CvTab *t) {
    Sq *q = &s->q;
    char *name = NULL;
    int rc = 1, odd, foreign = 0;
    VNames v = {0};
    if (sq_take(q, "constraint")) { sq_next(q); if (sq_is(q, "primary") || sq_is(q, "unique") || sq_is(q, "foreign") || sq_is(q, "check")) q->back = 1; else name = sq_text(q); }
    sq_next(q);
    int word = q->t == SQ_WORD;
    if (word && sq_is(q, "primary")) { sq_take(q, "key"); if (sq_take(q, "using")) sq_next(q); odd = sq_names(q, &v); if (s->c->kind != VDB_SQLITE) sq_nulls(t, &v); sq_unique(t, &v, 1, odd); }
    else if (word && sq_is(q, "unique")) { if (!sq_take(q, "key")) sq_take(q, "index"); sq_next(q); q->back = 1; if (!sq_is(q, "(")) { char *x = sq_name(q); free(x); } odd = sq_names(q, &v); sq_unique(t, &v, 0, odd); }
    else if (word && sq_is(q, "foreign")) { foreign = 1; sq_take(q, "key"); sq_next(q); q->back = 1; if (!sq_is(q, "(")) { char *x = sq_name(q); free(x); } sq_names(q, &v); if (sq_take(q, "references")) sq_foreign(s, t, &v); }
    else if (word && sq_is(q, "check") && sq_take(q, "(")) sq_check(s, t, name);
    else if (word && s->c->kind == VDB_MYSQL && (sq_is(q, "key") || sq_is(q, "index") || sq_is(q, "fulltext") || sq_is(q, "spatial"))) {
        char *kind = sq_text(q);
        while (sq_next(q) != SQ_END && !sq_is(q, "(")) {}
        WJBuf in = sq_inside(s);
        cv_lost(t, "an index", (const char *)in.p, in.n);
        free(in.p); free(kind);
    }
    else if (name || (word && (sq_is(q, "exclude") || sq_is(q, "like") || sq_is(q, "period")))) { char *x = sq_text(q); cv_lost(t, "a rule of this kind is not known here", x, strlen(x)); free(x); q->back = 1; }
    else { q->back = 1; rc = 0; }
    if (v.n) sq_named_rule(t, name, &v, foreign);
    vnames_free(&v); free(name);
    while (rc && sq_next(q) != SQ_END) { if (sq_is(q, ",") || sq_is(q, ")") || sq_is(q, ";")) { q->back = 1; break; } if (sq_is(q, "(")) sq_skip(q); }      /* options behind it */
    return rc;
}
static int sq_column(SqDump *s, CvTab *t) {                          /* name, type and what is said about the column */
    Sq *q = &s->q; Cv *c = s->c;
    char *col = sq_name(q);
    if (!col) return q->bad;
    sq_next(q);
    int none = sq_is(q, ",") || sq_is(q, ")") || (c->kind == VDB_SQLITE && (sq_is(q, "primary") || sq_is(q, "not") || sq_is(q, "unique") || sq_is(q, "default") || sq_is(q, "check") || sq_is(q, "references")));
    if (cv_col(t, col) >= 0) { SQ_NO(VU_E_DATA, "table '%s' has two columns '%s'", t->name, col); free(col); return q->bad; }
    if (none) { q->back = 1; CvCol *k = cv_new_col(t, col, "text", 0); k->mixed = 1; k->source = v9_strdup("ANY"); }
    else sq_type(s, t, col);
    uint32_t at = t->n - 1;
    VNames one = {0};
    vn_add(&one, col);
    while (!q->bad) {
        char *cn = NULL;
        if (sq_take(q, "constraint")) { sq_next(q); cn = sq_text(q); }
        sq_next(q);
        if (q->t == SQ_END || sq_is(q, ",") || sq_is(q, ")")) { q->back = 1; free(cn); break; }
        if (sq_is(q, "unique") || sq_is(q, "primary") || sq_is(q, "references")) sq_named_rule(t, cn, &one, sq_is(q, "references"));
        if (sq_is(q, "not")) { sq_take(q, "null"); t->c[at].not_null = 1; }
        else if (sq_is(q, "primary")) { sq_take(q, "key"); if (c->kind != VDB_SQLITE || strstr(t->c[at].source ? t->c[at].source : "", "INT") || strstr(t->c[at].source ? t->c[at].source : "", "int")) t->c[at].not_null = 1; if (c->kind == VDB_SQLITE && t->c[at].source && !strcasecmp(t->c[at].source, "integer")) t->c[at].ident = 1; sq_unique(t, &one, 1, 0); }
        else if (sq_is(q, "auto_increment") || sq_is(q, "autoincrement")) t->c[at].ident = 1;
        else if (sq_is(q, "unique")) { sq_take(q, "key"); sq_unique(t, &one, 0, 0); }
        else if (sq_is(q, "default")) sq_default(s, t, &t->c[at]);
        else if (sq_is(q, "references")) sq_foreign(s, t, &one);
        else if (sq_is(q, "check") && sq_take(q, "(")) sq_check(s, t, cn ? cn : col);
        else if (sq_is(q, "collate") || sq_is(q, "comment") || sq_is(q, "charset")) { char *x = sq_name(q); free(x); }
        else if (sq_is(q, "character") && sq_take(q, "set")) sq_next(q);
        else if (sq_is(q, "on")) { sq_next(q); sq_next(q); if (sq_take(q, "(")) sq_skip(q); }      /* ON UPDATE CURRENT_TIMESTAMP */
        else if (sq_is(q, "generated") || sq_is(q, "as")) {
            int same = sq_is(q, "as");
            if (!same) { if (sq_take(q, "by")) sq_take(q, "default"); else sq_take(q, "always"); sq_take(q, "as"); }
            if (sq_take(q, "identity")) { t->c[at].ident = 1; t->c[at].not_null = 1; if (sq_take(q, "(")) sq_skip(q); }
            else if (c->kind == SQ_VCOL && sq_take(q, "(")) { WJBuf in = sq_inside(s); wjb_put(&in, "", 1); free(t->c[at].calc); t->c[at].calc = (char *)in.p; if (!sq_take(q, "stored") && !sq_take(q, "persisted")) sq_take(q, "virtual"); }      /* always kept in the file: reading is the same */
            else { if (sq_take(q, "(")) sq_skip(q); t->c[at].how = CC_SKIP; }
        }
        else if (sq_is(q, "(")) sq_skip(q);
        free(cn);                                            /* NULL, AUTO_INCREMENT, STORED, ASC ..: nothing to keep */
    }
    vnames_free(&one); free(col);
    return q->bad;
}
/* BY RANGE (a) STEP 100 | STEP YEAR, MONTH, DAY, HOUR; BY LIST (a, b); BY HASH (a) PARTITIONS 16: PARTITION was read. The partitions are made by themselves when rows come */
static int sq_divided(Sq *q, CvTab *t) {
    if (!sq_take(q, "by")) return SQ_NO(VU_E_ARG, "PARTITION BY was expected");
    sq_next(q); const int kind = sq_is(q, "range") ? 1 : sq_is(q, "list") ? 2 : sq_is(q, "hash") ? 3 : 0; static const char *const nm[] = {"", "range", "list", "hash"};
    if (!kind) return SQ_NO(VU_E_ARG, "PARTITION BY RANGE, LIST or HASH was expected, not '%.40s'", (const char *)q->s.p);
    if (!sq_take(q, "(")) return SQ_NO(VU_E_ARG, "'(' was expected: PARTITION BY %s (column)", nm[kind]);
    WJBuf *o = &t->part; o->n = 0; vu_f(o, "{\"layout\":\"partitioned\",\"kind\":\"%s\",\"by\":[", nm[kind]); int n = 0;
    do {
        char *c = sq_name(q); uint32_t k = 0; if (!c) return q->bad;
        while (k < t->n && !(strlen(t->c[k].f.name) == strlen(c) && ieq((const uint8_t *)c, strlen(c), t->c[k].f.name))) k++;
        if (k == t->n) { SQ_NO(VU_E_NOTFOUND, "table '%s' has no column '%s' to be divided by", t->name, c); free(c); return q->bad; }
        free(c); if (n++) vu_s(o, ","); vu_q(o, t->c[k].f.name);
    } while (sq_take(q, ","));
    if (!sq_take(q, ")")) return SQ_NO(VU_E_ARG, "')' was expected behind the columns of PARTITION BY");
    vu_s(o, "]");
    if (kind == 1) {
        if (n > 1) return SQ_NO(VU_E_UNSUPPORTED, "a range has one column");
        if (!sq_take(q, "step")) return SQ_NO(VU_E_ARG, "PARTITION BY RANGE (column) needs STEP: a number, or YEAR, MONTH, DAY or HOUR");
        sq_next(q); static const char *const u[] = {"year", "month", "day", "hour"}; int hit = 0;
        for (int k = 0; k < 4; k++) if (sq_is(q, u[k])) { vu_f(o, ",\"step\":\"1 %s\"", u[k]); hit = 1; }
        if (!hit && q->t == SQ_NUM) { vu_s(o, ",\"step\":"); wjb_put(o, q->s.p, q->s.n); hit = 1; }
        if (!hit) return SQ_NO(VU_E_ARG, "STEP is a number, or YEAR, MONTH, DAY or HOUR, not '%.40s'", (const char *)q->s.p);
    } else if (kind == 3) {
        if (!sq_take(q, "partitions")) return SQ_NO(VU_E_ARG, "PARTITION BY HASH (column) needs PARTITIONS and how many");
        int64_t v; if (sq_next(q) != SQ_NUM || !as_int(q->s.p, q->s.n, &v) || v < 1 || v > 4096) return SQ_NO(VU_E_ARG, "1 to 4096 partitions, not '%.40s'", (const char *)q->s.p);
        vu_f(o, ",\"parts\":%lld", (long long)v);
    }
    vu_s(o, "}"); return VU_OK;
}
static int sq_create_table(SqDump *s) {
    Sq *q = &s->q; Cv *c = s->c;
    if (sq_take(q, "if")) { sq_next(q); sq_next(q); }
    char *name = sq_name(q);
    if (!name) return q->bad;
    if (!sq_take(q, "(")) { free(name); return 1; }                  /* PARTITION OF, AS SELECT: not known here */
    CvTab *t = cv_new_tab(c, name);
    free(name);
    if (!t) return VU_E_DATA;
    for (;;) {
        if (!sq_rule(s, t)) {
            if (sq_column(s, t)) return q->bad;
        }
        if (q->bad) return q->bad;
        sq_next(q);
        if (sq_is(q, ",")) continue;
        if (sq_is(q, ")")) break;
        return SQ_NO(VU_E_UNSUPPORTED, "table '%s': '%.40s' was not expected here", t->name, (const char *)q->s.p);
    }
    while (sq_next(q) != SQ_END && !sq_is(q, ";")) { if (q->kind == SQ_VCOL && sq_is(q, "partition")) { if (sq_divided(q, t)) return q->bad; } else if (sq_is(q, "partition") || sq_is(q, "inherits")) { cv_lost(t, "how the table is divided (PARTITION BY, INHERITS)", t->name, strlen(t->name)); } }
    return q->bad;
}

/* a value of an INSERT: constants, and the few functions sqlite3 writes around texts with odd characters */
typedef struct { int kind; WJBuf b; } SqVal;
static int sq_expr(Sq *q, SqVal *o) {
    int neg = 0;
    o->b.n = 0;
    if (++q->deep > 16) return -1;
    sq_next(q);
    while (sq_is(q, "-") || sq_is(q, "+")) { neg ^= sq_is(q, "-"); sq_next(q); }
    if (sq_is(q, "(")) { if (sq_expr(q, o) || !sq_take(q, ")")) return -1; }
    else if (q->t == SQ_STR || q->t == SQ_BYTES) { o->kind = q->t == SQ_STR ? CV_TEXT : CV_BYTES; wjb_put(&o->b, q->s.p, q->s.n); }
    else if (q->t == SQ_NUM) { o->kind = CV_NUM; if (neg) vu_s(&o->b, "-"); wjb_put(&o->b, q->s.p, q->s.n); neg = 0; }
    else if (sq_is(q, "null") || sq_is(q, "default")) o->kind = CV_NULL;
    else if (sq_is(q, "true") || sq_is(q, "false")) { o->kind = CV_NUM; vu_s(&o->b, sq_is(q, "true") ? "1" : "0"); }
    else if (sq_is(q, "replace") || sq_is(q, "char") || sq_is(q, "unistr") || sq_is(q, "cast")) {
        int f = sq_is(q, "replace") ? 0 : sq_is(q, "char") ? 1 : sq_is(q, "unistr") ? 2 : 3, n = 0;
        SqVal a[3] = {{0}};
        int bad = !sq_take(q, "(");
        while (!bad && n < 3) { bad = sq_expr(q, &a[n++]); if (bad || !sq_take(q, ",")) break; }
        if (!bad && f == 3) { bad = !sq_take(q, "as"); if (!bad) sq_next(q); if (!bad && sq_take(q, "(")) sq_skip(q); }
        if (!bad) bad = !sq_take(q, ")");
        o->kind = CV_TEXT;
        if (!bad && f == 0 && n == 3 && a[1].b.n) {
            for (uint64_t k = 0; k < a[0].b.n;) if (a[0].b.n - k >= a[1].b.n && !memcmp(a[0].b.p + k, a[1].b.p, (size_t)a[1].b.n)) { wjb_put(&o->b, a[2].b.p, a[2].b.n); k += a[1].b.n; } else wjb_put(&o->b, a[0].b.p + k++, 1);
        } else if (!bad && f == 1 && n == 1) { int64_t v = -1; WJBuf keep = q->s; memset(&q->s, 0, sizeof q->s); if (as_int(a[0].b.p, a[0].b.n, &v) && v >= 0 && v < 0x110000) sq_utf8(q, (uint32_t)v); else bad = 1; wjb_put(&o->b, q->s.p, q->s.n); free(q->s.p); q->s = keep; }
        else if (!bad && f == 2 && n == 1) {                         /* \u000a, \+01F600, \\ */
            WJBuf keep = q->s; memset(&q->s, 0, sizeof q->s);
            const uint8_t *p = a[0].b.p; uint64_t m = a[0].b.n;
            for (uint64_t k = 0; k < m && !bad; k++) {
                if (p[k] != '\\') { sq_c(q, p[k]); continue; }
                if (++k >= m) { bad = 1; break; }
                if (p[k] == '\\') { sq_c(q, '\\'); continue; }
                int len = p[k] == 'u' ? 4 : p[k] == 'U' ? 8 : p[k] == '+' ? 6 : 4; uint32_t v = 0;
                if (p[k] == 'u' || p[k] == 'U' || p[k] == '+') k++;
                for (int z = 0; z < len; z++, k++) { if (k >= m || !isxdigit(p[k])) { bad = 1; break; } v = v << 4 | (uint32_t)hexv(p[k]); }
                k--;
                if (!bad) sq_utf8(q, v);
            }
            wjb_put(&o->b, q->s.p, q->s.n); free(q->s.p); q->s = keep;
        } else if (!bad && f == 3 && n == 1) { o->kind = a[0].kind; wjb_put(&o->b, a[0].b.p, a[0].b.n); }
        else bad = 1;
        for (int k = 0; k < 3; k++) free(a[k].b.p);
        if (bad) return -1;
    } else return -1;
    q->deep--;
    return neg || sq_cast(q) ? -1 : 0;
}
/* the default of a column an INSERT leaves out */
static int sq_absent(Cv *c, CvTab *t, CvCol *k) {
    if (!k->dflt.n) return cv_cell(c, t, k, CV_NULL, NULL, 0);
    WJDoc d; wj_init(&d);
    int64_t x = wj_parse(&d, k->dflt.p, k->dflt.n);
    int s = x >= 0 && d.node[x].t == WJ_STR && strcmp(k->f.type, "json"), rc = cv_cell(c, t, k, s ? CV_TEXT : CV_NUM, s ? d.text + d.node[x].v.s.a : k->dflt.p, s ? d.node[x].v.s.b : k->dflt.n);
    wj_free(&d);
    return rc;
}
/* (a, b, c) of an INSERT or COPY -> which column each value is for; NULL: a name that is not there */
static uint32_t *sq_which(SqDump *s, CvTab *t, const VNames *v, uint32_t *n) {
    uint32_t *w = (uint32_t *)edit_xmalloc(((size_t)(v->n > t->n ? v->n : t->n) + 1) * 4);
    Sq *q = &s->q;
    *n = v->n ? v->n : 0;
    if (!v->n) for (uint32_t k = 0; k < t->n; k++) if (t->c[k].how != CC_SKIP || s->c->kind == VDB_MYSQL) w[(*n)++] = k;
    for (uint32_t k = 0; k < v->n; k++) { int64_t at = cv_col(t, v->c[k]); if (at < 0) { SQ_NO(VU_E_DATA, "table '%s' has no column '%s'", t->name, v->c[k]); free(w); return NULL; } w[k] = (uint32_t)at; }
    return w;
}
static int sq_absents(Cv *c, CvTab *t, const uint32_t *w, uint32_t n) {
    int rc = VU_OK;
    if (n == t->n) return rc;
    uint8_t *has = (uint8_t *)edit_xcalloc((size_t)t->n + 1);
    for (uint32_t k = 0; k < n; k++) has[w[k]] = 1;
    for (uint32_t k = 0; k < t->n && !rc; k++) if (!has[k]) rc = sq_absent(c, t, &t->c[k]);
    free(has);
    return rc;
}
static int sq_insert(SqDump *s) {                                    /* 1: not for a table that is known */
    Sq *q = &s->q; Cv *c = s->c;
    while (!sq_take(q, "into")) if (sq_next(q) == SQ_END || sq_is(q, ";")) return SQ_NO(VU_E_UNSUPPORTED, "an INSERT without INTO");
    char *name = sq_name(q);
    if (!name) return q->bad;
    CvTab *t = cv_tab(c, name);
    if (!t) { int inner = c->kind == VDB_SQLITE && !strncmp(name, "sqlite_", 7); if (!inner) SQ_NO(VU_E_DATA, "rows for a table '%s' that the dump has not made", name); free(name); return inner ? 1 : q->bad; }
    free(name);
    q->in->rec = NULL;                                               /* rows are no statement to keep */
    VNames v = {0};
    if (sq_take(q, "(")) { q->back = 1; sq_names(q, &v); }
    if (sq_take(q, "overriding")) { sq_next(q); sq_next(q); }
    if (!sq_take(q, "values") && !sq_take(q, "value")) { vnames_free(&v); return SQ_NO(VU_E_UNSUPPORTED, "table '%s': an INSERT that computes its rows cannot be read", t->name); }
    uint32_t n, *w = sq_which(s, t, &v, &n);
    int rc = w ? VU_OK : q->bad;
    SqVal val = {0};
    while (!rc && !q->bad) {
        if (!sq_take(q, "(")) { rc = SQ_NO(VU_E_UNSUPPORTED, "table '%s', row %llu: a list of values was expected", t->name, VU_U(c->pass == 1 ? t->rows : t->again)); break; }
        for (uint32_t k = 0; k < n && !rc; k++) {
            q->deep = 0;
            if (sq_expr(q, &val)) { rc = q->bad ? q->bad : SQ_NO(VU_E_UNSUPPORTED, "table '%s', row %llu, column '%s': only constants can be read, not an expression", t->name, VU_U(c->pass == 1 ? t->rows : t->again), t->c[w[k]].f.name); break; }
            if (!t->skip) rc = cv_cell(c, t, &t->c[w[k]], val.kind, val.b.p ? val.b.p : (const uint8_t *)"", val.b.n);
            if (!rc && !sq_take(q, k + 1 < n ? "," : ")")) rc = SQ_NO(VU_E_DATA, "table '%s', row %llu: the number of values does not fit", t->name, VU_U(c->pass == 1 ? t->rows : t->again));
        }
        if (!rc && !t->skip) rc = sq_absents(c, t, w, n);
        if (!rc) { if (t->skip) t->rows += c->pass == 1; else rc = cv_row_done(c, t); }
        if (!rc && !sq_take(q, ",")) break;
    }
    if (!rc) while (sq_next(q) != SQ_END && !sq_is(q, ";")) {}       /* ON CONFLICT .. */
    free(val.b.p); free(w); vnames_free(&v);
    return rc ? rc : q->bad;
}
static int sq_copy(SqDump *s) {                                      /* COPY t (a, b) FROM stdin; then the rows as text */
    Sq *q = &s->q; Cv *c = s->c;
    char *name = sq_name(q);
    if (!name) return q->bad;
    CvTab *t = cv_tab(c, name);
    VNames v = {0};
    if (!t) { SQ_NO(VU_E_DATA, "rows for a table '%s' that the dump has not made", name); free(name); return q->bad; }
    free(name);
    if (sq_take(q, "(")) { q->back = 1; sq_names(q, &v); }
    if (!sq_take(q, "from") || !sq_take(q, "stdin")) { vnames_free(&v); return SQ_NO(VU_E_UNSUPPORTED, "table '%s': only COPY .. FROM stdin can be read", t->name); }
    while (sq_next(q) != SQ_END && !sq_is(q, ";")) if (sq_is(q, "csv") || sq_is(q, "binary") || sq_is(q, "delimiter")) { vnames_free(&v); return SQ_NO(VU_E_UNSUPPORTED, "table '%s': only the text form of COPY can be read", t->name); }
    q->in->rec = NULL;
    uint32_t n, *w = sq_which(s, t, &v, &n);
    int rc = w ? VU_OK : q->bad, ch;
    while (!rc && (ch = cv_get(q->in)) >= 0 && ch != '\n') {}
    WJBuf b = {0};
    while (!rc) {
        uint32_t k = 0; int end = 0;
        if (cv_peek(q->in, 0) == '\\' && cv_peek(q->in, 1) == '.') { while ((ch = cv_get(q->in)) >= 0 && ch != '\n') {} break; }
        while (!rc && !end) {
            int null = 0;
            b.n = 0;
            for (;;) {
                ch = cv_get(q->in);
                if (ch < 0) { rc = SQ_NO(VU_E_CORRUPT, "table '%s': the text ends inside its rows", t->name); break; }
                if (ch == '\t') break;
                if (ch == '\n') { end = 1; break; }
                if (ch == '\\') {
                    static const char from[] = "bfnrtv", to[] = "\b\f\n\r\t\v";
                    ch = cv_get(q->in);
                    const char *z = ch > 0 ? strchr(from, ch) : NULL;
                    if (ch == 'N' && !b.n) { null = 1; continue; }
                    if (z) ch = to[z - from];
                    else if (ch >= '0' && ch <= '7') { int x = ch - '0'; for (int y = 0; y < 2 && cv_peek(q->in, 0) >= '0' && cv_peek(q->in, 0) <= '7'; y++) x = x * 8 + cv_get(q->in) - '0'; ch = x & 255; }
                    else if (ch == 'x' && cv_peek(q->in, 0) >= 0 && isxdigit(cv_peek(q->in, 0))) { int x = 0; for (int y = 0; y < 2 && cv_peek(q->in, 0) >= 0 && isxdigit(cv_peek(q->in, 0)); y++) x = x << 4 | hexv((uint32_t)cv_get(q->in)); ch = x; }
                    if (ch < 0) continue;
                }
                uint8_t y = (uint8_t)ch;
                wjb_put(&b, &y, 1);
                if (b.n > q->max) { rc = SQ_NO(VU_E_LIMIT, "a value of more than %llu bytes", VU_U(q->max)); break; }
            }
            if (rc) break;
            if (k >= n && !(n == 0 && end)) { rc = SQ_NO(VU_E_DATA, "table '%s', row %llu: too many values", t->name, VU_U(c->pass == 1 ? t->rows : t->again)); break; }
            if (k < n && !t->skip) rc = cv_cell(c, t, &t->c[w[k]], null ? CV_NULL : CV_TEXT, b.p ? b.p : (const uint8_t *)"", b.n);
            k++;
        }
        if (!rc && k < n) rc = SQ_NO(VU_E_DATA, "table '%s', row %llu: too few values", t->name, VU_U(c->pass == 1 ? t->rows : t->again));
        if (!rc && !t->skip) rc = sq_absents(c, t, w, n);
        if (!rc) { if (t->skip) t->rows += c->pass == 1; else rc = cv_row_done(c, t); }
    }
    free(b.p); free(w); vnames_free(&v);
    return rc;
}
static int sq_alter(SqDump *s) {                                     /* 1: not known here */
    Sq *q = &s->q; Cv *c = s->c;
    if (!sq_take(q, "table")) return 1;
    sq_take(q, "only");
    if (sq_take(q, "if")) sq_next(q);
    char *name = sq_name(q);
    if (!name) return q->bad;
    CvTab *t = cv_tab(c, name);
    free(name);
    if (!t) return 1;
    if (sq_take(q, "add")) {
        do { sq_take(q, "add"); if (!sq_rule(s, t)) return 1; } while (sq_take(q, ","));
        return 0;
    }
    if (sq_take(q, "alter")) {
        sq_take(q, "column");
        char *col = sq_name(q);
        int64_t at = col ? cv_col(t, col) : -1;
        free(col);
        if (at < 0) return 1;
        if (sq_take(q, "set")) { if (sq_take(q, "default")) { sq_default(s, t, &t->c[at]); return 0; } if (sq_word2(q, "not", "null") == 1) { t->c[at].not_null = 1; return 0; } return 1; }
        if (sq_take(q, "add")) { while (sq_next(q) != SQ_END && !sq_is(q, ";") && !sq_is(q, "identity")) {} if (sq_is(q, "identity")) { while (sq_next(q) != SQ_END && !sq_is(q, ";")) {} q->back = 1; return 0; } q->back = 1; }
    }
    return 1;
}
static int sq_create(SqDump *s) {
    Sq *q = &s->q; Cv *c = s->c;
    int uniq = 0;
    for (;;) {
        sq_next(q);
        if (sq_is(q, "global") || sq_is(q, "local") || sq_is(q, "temp") || sq_is(q, "temporary") || sq_is(q, "unlogged")) continue;
        break;
    }
    if (sq_is(q, "table")) return sq_create_table(s);
    if (sq_is(q, "schema") && c->kind == VDB_POSTGRES) return 0;
    if (sq_is(q, "database") || sq_is(q, "schema")) {                /* an empty one is there too */
        if (sq_take(q, "if")) { sq_next(q); sq_next(q); }
        char *n = sq_name(q);
        if (n) vn_add(&c->dbs, n);
        free(n);
        return q->bad;
    }
    if (sq_is(q, "type")) {
        char *n = sq_name(q);
        if (!n) return q->bad;
        if (!sq_take(q, "as") || !sq_take(q, "enum") || !sq_take(q, "(")) { free(n); return 1; }
        const char *dot = strrchr(n, '.');
        c->en = conv_xrealloc(c->en, ((size_t)c->nen + 1) * sizeof *c->en);
        memset(&c->en[c->nen], 0, sizeof *c->en);
        c->en[c->nen].name = v9_strdup(dot ? dot + 1 : n);
        while (sq_next(q) != SQ_END && !sq_is(q, ")")) if (q->t == SQ_STR) { char *l = sq_text(q); vn_add(&c->en[c->nen].lev, l); free(l); }
        c->nen++; free(n);
        return q->bad;
    }
    if (sq_is(q, "unique")) { uniq = 1; sq_next(q); }
    if (sq_is(q, "index")) {
        VNames v = {0};
        while (sq_next(q) != SQ_END && !sq_is(q, "on") && !sq_is(q, ";")) {}
        sq_take(q, "only");
        char *n = sq_is(q, ";") || q->t == SQ_END ? NULL : sq_name(q);
        CvTab *t = n ? cv_tab(c, n) : NULL;
        free(n);
        if (!t) return 1;
        if (sq_take(q, "using")) sq_next(q);
        int odd = sq_names(q, &v), more = 0;
        while (sq_next(q) != SQ_END && !sq_is(q, ";")) more = 1;     /* WHERE: for some rows only */
        if (uniq) sq_unique(t, &v, 0, odd || more); else { WJBuf j = {0}; sq_json(&v, &j); cv_lost(t, "an index", (const char *)j.p, j.n); free(j.p); }
        vnames_free(&v);
        q->back = 1;
        return 0;
    }
    return 1;
}
/* the whole dump, once */
static int sq_pass(Cv *c, const char *path) {
    CvIn in;
    SqDump s = {.c = c};
    Sq *q = &s.q;
    int rc = cv_open(&in, path, c->err, c->errlen);
    if (rc) return rc;
    q->in = &in; q->kind = c->kind; q->max = c->max_value; q->err = c->err; q->errlen = c->errlen; q->cond = &s.cond;
    cv_db(c, c->deflt);
    snprintf(s.delim, sizeof s.delim, ";");
    while (!rc && !q->bad) {
        s.raw.n = 0; s.cond.n = 0; q->back = 0; q->deep = 0;
        in.rec = NULL;
        int ch = sq_space(q);
        if (ch < 0) break;
        if (ch == '\\') {                                            /* a command of psql: only \connect says something */
            WJBuf l = {0};
            while ((ch = cv_get(&in)) >= 0 && ch != '\n') { uint8_t b = (uint8_t)ch; wjb_put(&l, &b, 1); }
            wjb_put(&l, "", 1);
            char *p = (char *)l.p;
            size_t w = strcspn(p, " \t\r");
            if ((w == 8 && !strncmp(p, "\\connect", 8)) || (w == 2 && !strncmp(p, "\\c", 2))) {
                CvIn m; cv_mem(&m, p + w, strlen(p + w));
                Sq z = {.in = &m, .kind = VDB_POSTGRES, .max = 1000, .err = c->err, .errlen = c->errlen};
                do sq_next(&z); while (z.t == SQ_SIGN || (z.t == SQ_WORD && ieq(z.s.p, z.s.n, "reuse")));
                char *n = z.t == SQ_END ? NULL : sq_text(&z);
                if (n && strstr(n, "dbname=")) { char *x = v9_strdup(strstr(n, "dbname=") + 7); x[strcspn(x, " '")] = 0; free(n); n = x; }
                if (n && *n) { cv_db(c, n); vn_add(&c->dbs, n); }
                free(n); free(z.s.p);
            } else if (strncmp(p, "\\restrict", 9) && strncmp(p, "\\unrestrict", 11) && c->pass == 1) { c->nother++; vu_s(&c->other, p); vu_s(&c->other, "\n"); }
            free(l.p);
            continue;
        }
        in.rec = &s.raw;
        sq_next(q);
        int known = 1;                                               /* 0: goes to other.sql */
        if (sq_is(q, "delimiter")) {                                 /* the end of statements in what follows, for bodies of triggers */
            size_t n = 0;
            while ((ch = cv_get(&in)) >= 0 && ch != '\n') if (!isspace(ch) && n < sizeof s.delim - 1) s.delim[n++] = (char)ch;
            s.delim[n] = 0;
            if (!n) snprintf(s.delim, sizeof s.delim, ";");
            if (c->pass == 1) { vu_s(&c->other, "DELIMITER "); vu_s(&c->other, s.delim); vu_s(&c->other, "\n"); }
            continue;
        }
        if (strcmp(s.delim, ";")) {                                  /* inside such a part nothing is understood */
            size_t n = strlen(s.delim);
            while ((s.raw.n < n || memcmp(s.raw.p + s.raw.n - n, s.delim, n)) && (ch = cv_get(&in)) >= 0) if (s.raw.n >= in.max) { rc = vu_fail(c->err, c->errlen, VU_E_LIMIT, "a statement of more than %llu bytes", VU_U(in.max)); break; }
            known = 0; goto said;
        }
        if (sq_is(q, ";")) known = 2;
        else if (sq_is(q, "insert") || sq_is(q, "replace")) { rc = sq_insert(&s); known = rc == 1 ? 0 : 2; if (rc == 1) rc = 0; }
        else if (sq_is(q, "copy")) { rc = sq_copy(&s); known = 2; }
        else if (sq_is(q, "use")) { char *n = sq_name(q); if (n) { cv_db(c, n); vn_add(&c->dbs, n); } free(n); }
        else if (c->pass == 1 && sq_is(q, "create")) { rc = sq_create(&s); if (rc == 1) { rc = 0; known = 0; } }
        else if (c->pass == 1 && sq_is(q, "alter")) { rc = sq_alter(&s); if (rc == 1) { rc = 0; known = 0; } }
        else if (sq_is(q, "set") || sq_is(q, "begin") || sq_is(q, "start") || sq_is(q, "commit") || sq_is(q, "lock") || sq_is(q, "unlock") || sq_is(q, "pragma") || sq_is(q, "analyze") || sq_is(q, "drop") || sq_is(q, "reset") || sq_is(q, "end")) {}
        else known = c->pass != 1;
        if (known == 1 && q->t == SQ_SIGN && sq_is(q, ";") && !q->back) known = 2;
        /* the rest of the statement. CREATE TRIGGER of SQLite has statements inside: BEGIN .. END */
        if (known != 2 && !rc) {
            int body = 0, trig = 0;
            if (!known && c->kind == VDB_SQLITE) { char *z = vu_dup(s.raw.p, (size_t)(s.raw.n > 200 ? 200 : s.raw.n)); for (char *y = z; *y; y++) *y = (char)tolower((unsigned char)*y); trig = strstr(z, "trigger") != NULL; free(z); }
            if (!(sq_is(q, ";") && !q->back && q->t == SQ_SIGN)) while (sq_next(q) != SQ_END) {
                if (sq_is(q, "trigger")) trig = c->kind == VDB_SQLITE;
                if (trig && (sq_is(q, "begin") || sq_is(q, "case"))) body++;
                if (trig && sq_is(q, "end") && body) body--;
                if (sq_is(q, ";") && !body) break;
            }
        }
said:
        if (!rc && !known && c->pass == 1) {
            uint64_t k = 0;
            while (k < s.raw.n && isspace(s.raw.p[k])) k++;
            if (s.raw.n > k) { c->nother++; wjb_put(&c->other, s.raw.p + k, s.raw.n - k); vu_s(&c->other, "\n"); }
        }
        if (s.cond.n && c->pass == 1) { c->nother++; vu_s(&c->other, "/* from comments that MySQL runs */\n"); wjb_put(&c->other, s.cond.p, s.cond.n); }
        if (c->other.n > (1ull << 30)) rc = vu_fail(c->err, c->errlen, VU_E_LIMIT, "more than 1 GiB of statements that are not known here");
        if (!rc && c->o->strict && c->nother && c->pass == 1) rc = vu_fail(c->err, c->errlen, VU_E_UNSUPPORTED, "a statement that cannot be carried over: %.200s", s.raw.p ? (const char *)(wjb_put(&s.raw, "", 1), s.raw.p) : "");
    }
    if (!rc) rc = q->bad;
    if (!rc && in.bad) rc = vu_fail(c->err, c->errlen, VU_E_CORRUPT, "%s: the compressed dump is damaged or cut short", path);
    in.rec = NULL;
    free(s.raw.p); free(s.cond.p); free(q->s.p);
    cv_close(&in);
    return rc;
}

/* ================================================================ 4. writing a dump */

typedef struct { CvOut *c; const CvOutTab *t; WJBuf b, v; int copy; uint64_t in_one, nulls, cut; const char **as; const uint8_t *zone; } SqOut;      /* zone: columns that are a time with a time zone */

static void sq_out_type(const CvOut *c, const CvOutTab *t, const VuField *f, const char *as, const char *src, int key, WJBuf *o) {
    int pg = c->kind == VDB_POSTGRES, my = c->kind == VDB_MYSQL;
    static const struct { const char *t, *pg, *my, *lite; } map[] = {
        {"bool", "boolean", "tinyint(1)", "BOOLEAN"}, {"i1", "smallint", "tinyint", "INTEGER"}, {"i2", "smallint", "smallint", "INTEGER"}, {"i4", "integer", "int", "INTEGER"}, {"i8", "bigint", "bigint", "INTEGER"},
        {"u1", "smallint", "tinyint unsigned", "INTEGER"}, {"u2", "integer", "smallint unsigned", "INTEGER"}, {"u4", "bigint", "int unsigned", "INTEGER"}, {"u8", "numeric(20,0)", "bigint unsigned", "TEXT"},
        {"f2", "real", "float", "REAL"}, {"f4", "real", "float", "REAL"}, {"f8", "double precision", "double", "REAL"}, {"json", "json", "json", "TEXT"}, {"yaml", "text", "longtext", "TEXT"},
        {"image", "bytea", "longblob", "BLOB"}, {"bytes", "bytea", "longblob", "BLOB"}, {"video", "bytea", "longblob", "BLOB"}, {"audio", "bytea", "longblob", "BLOB"}, {"vcol", "bytea", "longblob", "BLOB"}};
    (void)t;
    if (!strcmp(f->type, "decimal")) { if (pg || my) vu_f(o, "%s(19,%d)", pg ? "numeric" : "decimal", f->places); else vu_s(o, "TEXT"); return; }
    if (!strcmp(f->type, "datetime")) { vu_s(o, f->unit <= 3 ? (pg || my ? "date" : "TEXT") : pg ? (src && (strstr(src, "tz") || strstr(src, "with time zone") || !strncmp(src, "TIMESTAMP", 9)) ? "timestamp with time zone" : "timestamp without time zone") : my ? (f->unit <= 6 ? "datetime" : f->unit == 7 ? "datetime(3)" : "datetime(6)") : "TEXT"); return; }
    if (as && (!strcmp(as, "bytes") || !strcmp(as, "bits"))) { vu_s(o, pg ? "bytea" : my ? "longblob" : "BLOB"); return; }
    if (as && pg && (!strcmp(as, "uuid") || !strcmp(as, "inet") || !strcmp(as, "cidr") || !strcmp(as, "macaddr") || !strcmp(as, "xml") || !strcmp(as, "time") || !strcmp(as, "timetz") || !strcmp(as, "interval"))) { vu_s(o, as); return; }
    if (as && !strcmp(as, "decimal") && pg) { vu_s(o, "numeric"); return; }
    if (as && !strcmp(as, "any") && !pg && !my) { vu_s(o, "BLOB"); return; }
    for (size_t k = 0; k < sizeof map / sizeof *map; k++) if (!strcmp(map[k].t, f->type)) { vu_s(o, pg ? map[k].pg : my ? map[k].my : map[k].lite); return; }
    int text = vt_structured(f->type);
    if (text) vu_s(o, pg ? "text" : my ? (key ? "varchar(255) CHARACTER SET utf8mb4 COLLATE utf8mb4_bin" : "longtext CHARACTER SET utf8mb4 COLLATE utf8mb4_bin") : "TEXT");
    else vu_s(o, pg || my ? "json" : "TEXT");                        /* vectors and tables as JSON */
}
static void sq_copy_text(const uint8_t *p, uint64_t n, WJBuf *o) {
    for (uint64_t k = 0; k < n; k++) switch (p[k]) {
        case '\\': vu_s(o, "\\\\"); break; case '\n': vu_s(o, "\\n"); break; case '\r': vu_s(o, "\\r"); break; case '\t': vu_s(o, "\\t"); break; case '\b': vu_s(o, "\\b"); break; case '\f': vu_s(o, "\\f"); break; case '\v': vu_s(o, "\\v"); break;
        default: wjb_put(o, p + k, 1);
    }
}
static void sq_hex(const uint8_t *p, uint64_t n, WJBuf *o) { static const char d[] = "0123456789abcdef"; for (uint64_t k = 0; k < n; k++) { char h[2] = {d[p[k] >> 4], d[p[k] & 15]}; wjb_put(o, h, 2); } }
static int sq_put_cell(SqOut *s, const W5In *in, uint32_t at, uint64_t r) {
    CvOut *c = s->c;
    WJBuf *o = &s->b;
    int kind = c->kind;
    s->v.n = 0;
    if (vu_null(in, r)) { vu_s(o, s->copy ? "\\N" : "NULL"); return VU_OK; }
    const uint8_t *p = NULL; uint64_t n = 0; int bytes = in->kind == W5I_FILES, quote = 1;
    if (s->as[at] && in->kind == W5I_ARRAY && in->arr.ek == 'u' && in->arr.ew == 1 && (!strcmp(s->as[at], "bytes") || !strcmp(s->as[at], "bits"))) bytes = 2;
    if (in->kind == W5I_BYTES) { bytes = 3; const uint64_t a = in->nw ? r * (uint64_t)in->nw : r ? in->ends[r - 1] : 0; p = (in->nw ? (const uint8_t *)in->values : in->bytes) + a; n = in->nw ? (uint64_t)in->nw : in->ends[r] - a; }
    else if (bytes == 2) {
        uint64_t a = 0;                                              /* rows are asked for in order: where this one starts is remembered */
        if (in->arr.shapes) { for (uint64_t k = 0; k < r; k++) if (!in->valid || in->valid[k]) a += in->arr.shapes[k]; n = in->arr.shapes[r]; } else { n = in->arr.shape[0]; a = n * r; }
        p = (const uint8_t *)in->arr.data + a;
    } else if (vu_cell_text(in, r, &s->v, &p, &n)) return vu_fail(c->err, c->errlen, VU_E_UNSUPPORTED, "table '%s', column '%s': a value of this kind cannot be written as SQL", s->t->name, s->t->c.f[at].name);
    if (bytes) {
        vu_s(o, s->copy ? "\\\\x" : kind == VDB_MYSQL ? (n ? "0x" : "''") : "X'");
        sq_hex(p, n, o);
        if (!s->copy && kind != VDB_MYSQL) vu_s(o, "'");
        return VU_OK;
    }
    if (in->kind == W5I_NUMBERS) {
        quote = 0;
        if (in->nk == 'b') { int y = ((const uint8_t *)in->values)[r] != 0; vu_s(o, s->copy ? (y ? "t" : "f") : y ? "1" : "0"); return VU_OK; }
        if (in->nk == 'f') {
            VCell v; vc_cell(in, r, &s->v, &v);
            if (!isfinite(v.f)) {
                if (kind == VDB_POSTGRES) { vu_s(o, isnan(v.f) ? "NaN" : v.f < 0 ? "-Infinity" : "Infinity"); return VU_OK; }
                if (kind == VDB_SQLITE && !isnan(v.f)) { vu_s(o, v.f < 0 ? "-9.0e+999" : "9.0e+999"); return VU_OK; }
                s->nulls++; vu_s(o, "NULL"); return c->o->strict ? vu_fail(c->err, c->errlen, VU_E_DATA, "table '%s', column '%s': there is no NaN or infinity in that database", s->t->name, s->t->c.f[at].name) : VU_OK;
            }
            if (kind == VDB_SQLITE && v.f == floor(v.f) && fabs(v.f) < 1e15) { vu_f(o, "%.1f", v.f); return VU_OK; }
        }
        if (in->nk == 'u' && in->nw == 8 && kind == VDB_SQLITE) quote = 1;
    }
    if (in->kind == W5I_DATETIME) {
        uint64_t most = in->unit <= 6 || kind == VDB_SQLITE ? n : 26; char *t;
        s->v.n = 0;
        w5_iso(((const int64_t *)in->values)[r], in->unit, &s->v);
        p = s->v.p; n = s->v.n;
        if (in->unit == 0 || in->unit == 1) { vu_s(&s->v, in->unit ? "-01" : "-01-01"); p = s->v.p; n = s->v.n; }
        if (in->unit == 4) vu_s(&s->v, ":00:00");
        if (in->unit == 5) vu_s(&s->v, ":00");
        p = s->v.p; n = s->v.n;
        if ((t = (char *)memchr(s->v.p, 'T', (size_t)n)) != NULL) *t = ' ';
        if (kind != VDB_SQLITE && in->unit == 9 && n > (most = 26)) { for (uint64_t k = most; k < n; k++) if (p[k] != '0') { if (!s->cut++ && c->o->strict) return vu_fail(c->err, c->errlen, VU_E_DATA, "table '%s', column '%s': nanoseconds do not fit there", s->t->name, s->t->c.f[at].name); break; } n = most; }
        if (s->zone && s->zone[at] && in->unit > 3) { s->v.n = n; vu_s(&s->v, "+00"); p = s->v.p; n = s->v.n; }
    }
    if (memchr(p, 0, (size_t)n) && kind != VDB_MYSQL && n) {
        if (kind == VDB_POSTGRES) return vu_fail(c->err, c->errlen, VU_E_DATA, "table '%s', column '%s': PostgreSQL cannot hold a text with a zero byte", s->t->name, s->t->c.f[at].name);
        vu_s(o, "CAST(X'"); sq_hex(p, n, o); vu_s(o, "' AS TEXT)");
        return VU_OK;
    }
    if (s->as[at] && !strcmp(s->as[at], "any") && kind == VDB_SQLITE) {      /* the values as they were: numbers, texts and bytes */
        WJDoc d; wj_init(&d);
        int64_t x = wj_parse(&d, p, n), b = ov_get(&d, x, "$b64");
        if (x >= 0 && d.node[x].t == WJ_STR) sq_out_text(kind, d.text + d.node[x].v.s.a, d.node[x].v.s.b, o);
        else if (b >= 0) { WJBuf raw = {0}; cv_unb64(d.text + d.node[b].v.s.a, d.node[b].v.s.b, &raw); vu_s(o, "X'"); sq_hex(raw.p, raw.n, o); vu_s(o, "'"); free(raw.p); }
        else wjb_put(o, p, n);
        wj_free(&d);
        return VU_OK;
    }
    if (s->copy) sq_copy_text(p, n, o); else if (quote) sq_out_text(kind, p, n, o); else wjb_put(o, p, n);
    return VU_OK;
}
static int sq_out_flush(SqOut *s) { int bad = s->b.n && fwrite(s->b.p, 1, (size_t)s->b.n, s->c->f) != s->b.n; s->b.n = 0; return bad ? vu_fail(s->c->err, s->c->errlen, VU_E_IO, "the dump cannot be written: %s", strerror(errno)) : VU_OK; }
typedef struct { const SqOut *s; const W5In *in; uint32_t n; uint64_t rows; const WJBuf *head; const uint64_t *start; struct SqPart { SqOut o; CvOut c; char err[600]; int rc; } *p; } SqRows;
enum { SQ_PART = 1000 };                                             /* rows for one thread: two commands */
static void sq_out_part(uint64_t i, void *arg) {
    SqRows *q = (SqRows *)arg; struct SqPart *p = &q->p[i]; SqOut *s = &p->o; const W5In *in = q->in;
    const uint64_t to = (i + 1) * SQ_PART < q->rows ? (i + 1) * SQ_PART : q->rows; uint64_t from = 0, *start = (uint64_t *)edit_xmalloc(((size_t)q->n + 1) * 8);
    memcpy(start, q->start + i * q->n, (size_t)q->n * 8);
    for (uint64_t r = i * SQ_PART; r < to && !p->rc; r++) {
        if (!s->copy) { if (!s->in_one) { from = s->b.n; wjb_put(&s->b, q->head->p, q->head->n); } vu_s(&s->b, s->in_one ? ",\n(" : "\n("); }
        for (uint32_t k = 0; k < q->n && !p->rc; k++) {
            if (k) vu_s(&s->b, s->copy ? "\t" : ",");
            if (in[k].kind == W5I_ARRAY && in[k].arr.shapes) {      /* one row alone, at its place */
                W5In one = in[k];
                uint64_t size = 1;
                int none = vu_null(&in[k], r);
                for (uint32_t z = 0; z < in[k].arr.ndim; z++) size *= in[k].arr.shapes[r * in[k].arr.ndim + z];
                one.rows = 1; one.valid = in[k].valid ? in[k].valid + r : NULL; one.arr.shapes = in[k].arr.shapes + r * in[k].arr.ndim; one.arr.data = (const uint8_t *)in[k].arr.data + start[k];
                p->rc = sq_put_cell(s, &one, k, 0);
                if (!none) start[k] += size * (uint64_t)in[k].arr.ew;
            } else p->rc = sq_put_cell(s, &in[k], k, r);
        }
        if (s->copy) vu_s(&s->b, "\n"); else { vu_s(&s->b, ")"); if (++s->in_one == 500 || r + 1 == to || s->b.n - from > (1u << 20)) { vu_s(&s->b, ";\n"); s->in_one = 0; } }
    }
    free(start);
}
static int sq_out_rows(void *ctx, const W5In *in, uint32_t n, uint64_t rows) {
    SqOut *s = (SqOut *)ctx;
    int rc = sq_out_flush(s);
    WJBuf head = {0};
    if (rc || !rows) return rc;
    if (!s->copy) {
        vu_s(&head, "INSERT INTO "); sq_out_name(s->c->kind, s->t->name, &head); vu_s(&head, " (");
        for (uint32_t k = 0; k < n; k++) { if (k) vu_s(&head, ", "); sq_out_name(s->c->kind, s->t->c.f[k].name, &head); }
        vu_s(&head, ") VALUES ");
    }
    /* where the rows of a column of arrays start in every part */
    const uint64_t parts = (rows + SQ_PART - 1) / SQ_PART;
    uint64_t *start = (uint64_t *)edit_xcalloc((size_t)(parts * n + 1) * 8);
    for (uint32_t k = 0; k < n; k++) if (in[k].kind == W5I_ARRAY && in[k].arr.shapes) {
        uint64_t at = 0;
        for (uint64_t r = 0; r < rows; r++) {
            if (r % SQ_PART == 0) start[r / SQ_PART * n + k] = at;
            if (vu_null(&in[k], r)) continue;
            uint64_t size = 1; for (uint32_t z = 0; z < in[k].arr.ndim; z++) size *= in[k].arr.shapes[r * in[k].arr.ndim + z];
            at += size * (uint64_t)in[k].arr.ew;
        }
    }
    SqRows q = {.s = s, .in = in, .n = n, .rows = rows, .head = &head, .start = start};
    q.p = (struct SqPart *)edit_xcalloc((size_t)parts * sizeof *q.p);
    for (uint64_t i = 0; i < parts; i++) { struct SqPart *p = &q.p[i]; p->c = *s->c; p->c.err = p->err; p->c.errlen = sizeof p->err; p->o = *s; p->o.c = &p->c; p->o.in_one = p->o.nulls = p->o.cut = 0; memset(&p->o.b, 0, sizeof p->o.b); memset(&p->o.v, 0, sizeof p->o.v); }
    w5_map(threads_for(0), parts, sq_out_part, &q);
    for (uint64_t i = 0; i < parts; i++) {                           /* in their order; the first mistake is the one that is told */
        struct SqPart *p = &q.p[i];
        s->nulls += p->o.nulls; s->cut += p->o.cut;
        if (!rc && p->rc) rc = vu_fail(s->c->err, s->c->errlen, p->rc, "%s", p->err);
        if (!rc && p->o.b.n && fwrite(p->o.b.p, 1, (size_t)p->o.b.n, s->c->f) != p->o.b.n) rc = vu_fail(s->c->err, s->c->errlen, VU_E_IO, "the dump cannot be written: %s", strerror(errno));
        free(p->o.b.p); free(p->o.v.p);
    }
    free(q.p); free(start); free(head.p);
    return rc;
}
static void sq_out_names(int kind, const VNames *v, WJBuf *o) { vu_s(o, "("); for (uint32_t k = 0; k < v->n; k++) { if (k) vu_s(o, ", "); sq_out_name(kind, v->c[k], o); } vu_s(o, ")"); }
static int sq_export(CvOut *c, const char *database) {
    char *err = c->err; size_t errlen = c->errlen;
    int kind = c->kind, rc = VU_OK, pg = kind == VDB_POSTGRES, my = kind == VDB_MYSQL;
    WJBuf last = {0}, h = {0};                                       /* last: foreign keys, when all rows are in */
    if (my) { vu_s(&h, "-- written by vcol\nSET NAMES utf8mb4;\nSET FOREIGN_KEY_CHECKS = 0;\nSET SQL_MODE = 'NO_AUTO_VALUE_ON_ZERO';\nSET TIME_ZONE = '+00:00';\nCREATE DATABASE IF NOT EXISTS "); sq_out_name(kind, database, &h); vu_s(&h, ";\nUSE "); sq_out_name(kind, database, &h); vu_s(&h, ";\n"); }
    else if (pg) vu_s(&h, "-- written by vcol\nSET client_encoding = 'UTF8';\nSET standard_conforming_strings = on;\nSET check_function_bodies = false;\n");
    else vu_s(&h, "-- written by vcol\nPRAGMA foreign_keys=OFF;\nBEGIN TRANSACTION;\n");
    for (uint32_t k = 0; k < c->b->nt && !rc; k++) {
        VrTab *t = &c->b->t[k];
        CvOutTab o = {0};
        VRules *r;
        if (t->parent != VR_NONE) continue;
        if ((rc = vt_rules(c->r, t, &r, err, errlen))) break;
        int want = !c->o->ntables;
        for (uint32_t q = 0; q < c->o->ntables; q++) want |= !strcmp(c->o->tables[q], t->name);
        if (!want) continue;
        if ((rc = vt_fields(c->v->file, c->r, c->b, t, &o.c, err, errlen))) break;
        o.name = t->name; o.r = r; o.no = t->no;
        if (!o.c.n) { cv_out_lost(c, t->name, "a table without columns", ""); continue; }
        SqOut s = {.c = c, .t = &o, .copy = pg};
        char **as = (char **)edit_xcalloc(((size_t)o.c.n + 1) * sizeof *as);
        uint8_t *zone = (uint8_t *)edit_xcalloc((size_t)o.c.n + 1);
        VNames keys = {0};
        for (uint32_t q = 0; q < r->nuniq; q++) for (uint32_t z = 0; z < r->uniq[q].n && r->uif[q] < 0; z++) vn_add(&keys, r->uniq[q].c[z]);
        for (uint32_t q = 0; q < r->nfk; q++) for (uint32_t z = 0; z < r->fk[q].col.n; z++) vn_add(&keys, r->fk[q].col.c[z]);
        vu_s(&h, "\nCREATE TABLE "); sq_out_name(kind, t->name, &h); vu_s(&h, " (\n");
        for (uint32_t q = 0; q < o.c.n; q++) {
            const VuField *f = &o.c.f[q];
            const VrCol *rc1 = cv_rule_col(r, f->name);
            char *src = cv_rule_text(r, f->name, "source");
            as[q] = cv_rule_text(r, f->name, "as");
            vu_s(&h, q ? ",\n    " : "    "); sq_out_name(kind, f->name, &h); vu_s(&h, " ");
            sq_out_type(c, &o, f, as[q], src, vn_has(&keys, f->name), &h);
            zone[q] = pg && src && (strstr(src, "tz") || strstr(src, "with time zone") || !strncmp(src, "TIMESTAMP", 9));
            free(src);
            if (rc1 && rc1->calc) cv_out_lost(c, t->name, "how a column is computed (its values are written)", f->name);
            if (rc1 && rc1->not_null) vu_s(&h, " NOT NULL");
            if (rc1 && rc1->deflt >= 0) {
                const WJNode *d = &r->d.node[rc1->deflt];
                if ((my && !vt_structured(f->type)) || d->t == WJ_ARR || d->t == WJ_OBJ) cv_out_lost(c, t->name, "a default that this database cannot have", f->name);
                else { vu_s(&h, " DEFAULT "); if (d->t == WJ_TRUE || d->t == WJ_FALSE) vu_s(&h, pg ? (d->t == WJ_TRUE ? "true" : "false") : d->t == WJ_TRUE ? "1" : "0"); else if (my && d->t == WJ_STR && !strcmp(f->type, "text")) { vu_s(&h, "("); sq_out_test(&r->d, (uint64_t)rc1->deflt, kind, &h); vu_s(&h, ")"); } else sq_out_test(&r->d, (uint64_t)rc1->deflt, kind, &h); }
            }
        }
        for (uint32_t q = 0; q < r->nuniq; q++) {
            if (r->uif[q] >= 0) {                                    /* a command of its own, behind the rows */
                WJBuf x = {0}; char *z = vu_join(t->name, "_only_"), no[16]; snprintf(no, sizeof no, "%u", q); char *nm = vu_join(z, no);
                if (my || sq_out_test(&r->d, (uint64_t)r->uif[q], kind, &x)) cv_out_lost(c, t->name, "a unique rule for some rows", r->uniq[q].c[0]);
                else { vu_s(&last, "CREATE UNIQUE INDEX "); sq_out_name(kind, nm, &last); vu_s(&last, " ON "); sq_out_name(kind, t->name, &last); vu_s(&last, " "); sq_out_names(kind, &r->uniq[q], &last); vu_s(&last, " WHERE "); wjb_put(&last, x.p, x.n); vu_s(&last, ";\n"); }
                free(x.p); free(z); free(nm); continue;
            }
            vu_s(&h, r->has_key && !q ? ",\n    PRIMARY KEY " : ",\n    UNIQUE "); sq_out_names(kind, &r->uniq[q], &h); }
        for (uint32_t q = 0; q < r->ncol; q++) if (r->col[q].values >= 0 && r->d.node[r->col[q].values].n) {
            uint64_t x = (uint64_t)r->col[q].values + 1;
            vu_s(&h, ",\n    CHECK ("); sq_out_name(kind, r->col[q].name, &h); vu_s(&h, " IN (");
            for (uint32_t z = 0; z < r->d.node[r->col[q].values].n; z++, x = wj_next(&r->d, x)) { if (z) vu_s(&h, ", "); sq_out_test(&r->d, x, kind, &h); }
            vu_s(&h, "))");
        }
        for (uint32_t q = 0; q < r->nchk; q++) {
            WJBuf x = {0};
            if (sq_out_test(&r->d, (uint64_t)r->chk[q], kind, &x)) cv_out_lost(c, t->name, "a check that SQL cannot say", r->chk_name[q]);
            else { vu_s(&h, ",\n    CHECK "); int in = x.n && x.p[0] == '('; if (!in) vu_s(&h, "("); wjb_put(&h, x.p, x.n); if (!in) vu_s(&h, ")"); }
            free(x.p);
        }
        for (uint32_t q = 0; q < r->nfk && !rc; q++) {
            VrTab *u = vr_find_no(c->b, r->fk[q].table);
            WJBuf *to = kind == VDB_SQLITE ? &h : &last;
            if (!u || (rc = vr_head(c->r, u, err, errlen))) continue;
            if (kind == VDB_SQLITE) vu_s(to, ",\n    "); else { vu_s(to, "ALTER TABLE "); sq_out_name(kind, t->name, to); vu_s(to, " ADD "); }
            vu_s(to, "FOREIGN KEY "); sq_out_names(kind, &r->fk[q].col, to); vu_s(to, " REFERENCES "); sq_out_name(kind, u->name, to); vu_s(to, " "); sq_out_names(kind, &r->fk[q].to, to);
            if (kind != VDB_SQLITE) vu_s(to, ";\n");
        }
        vu_s(&h, my ? "\n) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;\n" : "\n);\n");
        s.as = (const char **)as; s.zone = zone; s.b = h; memset(&h, 0, sizeof h);
        if (pg) { vu_s(&s.b, "COPY "); sq_out_name(kind, t->name, &s.b); vu_s(&s.b, " ("); for (uint32_t q = 0; q < o.c.n; q++) { if (q) vu_s(&s.b, ", "); sq_out_name(kind, o.c.f[q].name, &s.b); } vu_s(&s.b, ") FROM stdin;\n"); }
        if (!rc) rc = cv_rows(c, t, sq_out_rows, &s);
        if (pg) vu_s(&s.b, "\\.\n"); else if (s.in_one) vu_s(&s.b, ";\n");
        if (!rc) rc = sq_out_flush(&s);
        if (s.nulls) { char n[60]; snprintf(n, sizeof n, "%llu values", VU_U(s.nulls)); cv_out_lost(c, t->name, "NaN and infinity became null", n); }
        if (s.cut) { char n[60]; snprintf(n, sizeof n, "%llu values", VU_U(s.cut)); cv_out_lost(c, t->name, "nanoseconds were cut to microseconds", n); }
        for (uint32_t q = 0; q < o.c.n; q++) free(as[q]);
        free(as); free(zone); free(s.b.p); free(s.v.p); vnames_free(&keys); vu_schema_free(&o.c);
    }
    vu_s(&h, "\n"); if (last.n) wjb_put(&h, last.p, last.n);
    if (my) vu_s(&h, "SET FOREIGN_KEY_CHECKS = 1;\n");
    if (kind == VDB_SQLITE) vu_s(&h, "COMMIT;\n");
    if (!rc && fwrite(h.p, 1, (size_t)h.n, c->f) != h.n) rc = VU_SYS("the dump");
    free(h.p); free(last.p);
    return rc;
}
#endif
