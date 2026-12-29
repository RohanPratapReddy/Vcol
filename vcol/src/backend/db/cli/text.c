/* text.c: what people type for documents -> the JSON that the library takes, and its answers as text.
 *
 *   {find: 'orders', filter: {price: {$gt: 10}}}         a command: JSON, or as in a program: names without quotes, '..', trailing commas, ObjectId("..") and the like
 *   db.orders.find({price: {$gt: 10}}).sort({price: -1}).limit(5)       the same
 *   show tables   show databases   use shop */

typedef struct {
    const char *p, *e; char err[200];
    WJBuf *more; uint32_t nmore, at; int loose;                        /* the other commands of a bulkWrite; loose: one that fails does not end it */
} CJs;
static int js_bad(CJs *j, const char *what) { if (!j->err[0]) snprintf(j->err, sizeof j->err, "%s near '%.30s'", what, j->p < j->e ? j->p : ""); return -1; }
static void js_blank(CJs *j) {
    for (;;) {
        while (j->p < j->e && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r')) j->p++;
        if (j->p + 1 < j->e && j->p[0] == '/' && j->p[1] == '/') { while (j->p < j->e && *j->p != '\n') j->p++; continue; }
        return;
    }
}
static int js_id(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$' || (uint8_t)c >= 128; }
static int js_take(CJs *j, char c) { js_blank(j); if (j->p < j->e && *j->p == c) { j->p++; return 1; } return 0; }
static size_t js_name(CJs *j, const char **s) { js_blank(j); *s = j->p; while (j->p < j->e && js_id(*j->p)) j->p++; return (size_t)(j->p - *s); }
static int js_text(CJs *j, WJBuf *o) {                                 /* '..' or ".." -> ".." */
    char q = *j->p++;
    c_put(o, "\"");
    for (; j->p < j->e && *j->p != q; j->p++) {
        char c = *j->p;
        if (c == '\\') {
            if (++j->p == j->e) return js_bad(j, "a text without its end");
            c = *j->p;
            if (c == 'x' && j->p + 2 < j->e) { c_putf(o, "\\u00%.2s", j->p + 1); j->p += 2; }
            else if (strchr("\"\\/bfnrtu", c)) { wjb_put(o, "\\", 1); wjb_put(o, &c, 1); }
            else wjb_put(o, &c, 1);                                    /* \' */
        } else if (c == '"') c_put(o, "\\\"");
        else if ((uint8_t)c < 32) c_putf(o, "\\u%04x", c);
        else wjb_put(o, &c, 1);
    }
    if (j->p >= j->e) return js_bad(j, "a text without its end");
    j->p++;
    c_put(o, "\"");
    return 0;
}
static int js_value(CJs *j, WJBuf *o, int depth);
static int js_list(CJs *j, WJBuf *arg, uint32_t most, uint32_t *n) {    /* (a, b) behind a name; each one as JSON in arg[] */
    *n = 0;
    if (!js_take(j, '(')) return js_bad(j, "'(' is missing");
    while (!js_take(j, ')')) {
        if (*n && !js_take(j, ',')) return js_bad(j, "',' or ')' is missing");
        if (js_take(j, ')')) break;
        if (*n == most) return js_bad(j, "too many arguments");
        if (js_value(j, &arg[(*n)++], 1)) return -1;
    }
    return 0;
}
static void js_quoted(WJBuf *o, const WJBuf *v) { if (v->n && v->p[0] == '"') wjb_put(o, v->p, v->n); else { c_put(o, "\""); wjb_put(o, v->p, v->n); c_put(o, "\""); } }
static int js_word(CJs *j, WJBuf *o) {
    static const struct { const char *name, *key; } kinds[] = {{"ObjectId", "$oid"}, {"ISODate", "$date"}, {"Date", "$date"}, {"NumberLong", "$numberLong"}, {"Long", "$numberLong"}, {"NumberInt", "$numberInt"},
        {"Int32", "$numberInt"}, {"NumberDecimal", "$numberDecimal"}, {"Decimal128", "$numberDecimal"}, {"Double", "$numberDouble"}, {"UUID", "$uuid"}};
    const char *s;
    size_t n = js_name(j, &s);
    if (n == 3 && !memcmp(s, "new", 3)) n = js_name(j, &s);
#define JS_IS(t) (n == sizeof t - 1 && !memcmp(s, t, n))
    if (JS_IS("true") || JS_IS("false") || JS_IS("null")) { wjb_put(o, s, n); return 0; }
    if (JS_IS("undefined")) { c_put(o, "null"); return 0; }
    if (JS_IS("NaN") || JS_IS("Infinity")) { c_putf(o, "{\"$numberDouble\":\"%.*s\"}", (int)n, s); return 0; }
    WJBuf a[2] = {{NULL, 0, 0}, {NULL, 0, 0}};
    uint32_t na = 0;
    int rc = 0;
    if (JS_IS("MinKey") || JS_IS("MaxKey")) { js_blank(j); if (j->p < j->e && *j->p == '(') rc = js_list(j, a, 0, &na); c_putf(o, "{\"$%s\":1}", *s == 'M' && s[1] == 'i' ? "minKey" : "maxKey"); return rc; }
    size_t k = 0;
    while (k < sizeof kinds / sizeof *kinds && (strlen(kinds[k].name) != n || memcmp(kinds[k].name, s, n))) k++;
    if (k == sizeof kinds / sizeof *kinds && !JS_IS("Timestamp")) { j->p = s; return js_bad(j, "a value is expected; texts stand in quotes"); }
    if (js_list(j, a, 2, &na)) rc = -1;
    else if (JS_IS("Timestamp")) { if (na != 2) rc = js_bad(j, "Timestamp(seconds, number)"); else { c_put(o, "{\"$timestamp\":{\"t\":"); wjb_put(o, a[0].p, a[0].n); c_put(o, ",\"i\":"); wjb_put(o, a[1].p, a[1].n); c_put(o, "}}"); } }
    else if (!na && !strcmp(kinds[k].key, "$date")) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); c_putf(o, "{\"$date\":{\"$numberLong\":\"%lld\"}}", (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000); }
    else if (na != 1) rc = js_bad(j, "one argument is expected");
    else if (!strcmp(kinds[k].key, "$date") && a[0].p[0] != '"') { c_put(o, "{\"$date\":{\"$numberLong\":"); js_quoted(o, &a[0]); c_put(o, "}}"); }
    else { c_putf(o, "{\"%s\":", kinds[k].key); js_quoted(o, &a[0]); c_put(o, "}"); }
#undef JS_IS
    free(a[0].p); free(a[1].p);
    return rc;
}
static int js_value(CJs *j, WJBuf *o, int depth) {
    js_blank(j);
    if (j->p >= j->e) return js_bad(j, "a value is missing");
    if (depth > 100) return js_bad(j, "too deep");
    char c = *j->p;
    if (c == '"' || c == '\'') return js_text(j, o);
    if (c == '{' || c == '[') {
        char end = c == '{' ? '}' : ']';
        int first = 1;
        wjb_put(o, &c, 1); j->p++;
        while (!js_take(j, end)) {
            if (!first) { if (!js_take(j, ',')) return js_bad(j, c == '{' ? "',' or '}' is missing" : "',' or ']' is missing"); if (js_take(j, end)) break; c_put(o, ","); }
            first = 0;
            if (c == '{') {
                js_blank(j);
                if (j->p < j->e && (*j->p == '"' || *j->p == '\'')) { if (js_text(j, o)) return -1; }
                else { const char *s; size_t n = js_name(j, &s); if (!n) return js_bad(j, "a name is missing"); wj_quote((const uint8_t *)s, n, 0, o); }
                if (!js_take(j, ':')) return js_bad(j, "':' is missing");
                c_put(o, ":");
            }
            if (js_value(j, o, depth + 1)) return -1;
        }
        wjb_put(o, &end, 1);
        return 0;
    }
    if (c == '/') {                                                    /* /pattern/i */
        const char *s = ++j->p;
        while (j->p < j->e && *j->p != '/') j->p += *j->p == '\\' && j->p + 1 < j->e ? 2 : 1;
        if (j->p >= j->e) return js_bad(j, "a pattern without its end");
        c_put(o, "{\"$regularExpression\":{\"pattern\":"); wj_quote((const uint8_t *)s, (uint64_t)(j->p - s), 0, o);
        j->p++;
        size_t n = js_name(j, &s);
        c_put(o, ",\"options\":"); wj_quote((const uint8_t *)s, n, 0, o); c_put(o, "}}");
        return 0;
    }
    if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
        const char *s = j->p;
        if (c == '+') s = ++j->p;
        if (c == '-' && j->p + 1 < j->e && j->p[1] == 'I') { j->p++; const char *w; size_t n = js_name(j, &w); if (n == 8 && !memcmp(w, "Infinity", 8)) { c_put(o, "{\"$numberDouble\":\"-Infinity\"}"); return 0; } return js_bad(j, "a number is expected"); }
        while (j->p < j->e && ((*j->p >= '0' && *j->p <= '9') || *j->p == '.' || *j->p == 'e' || *j->p == 'E' || ((*j->p == '-' || *j->p == '+') && (j->p == s || j->p[-1] == 'e' || j->p[-1] == 'E')))) j->p++;
        if (j->p == s) return js_bad(j, "a number is expected");
        if (*s == '.') c_put(o, "0");
        wjb_put(o, s, (uint64_t)(j->p - s));                           /* whether it is a number the library says */
        if (j->p[-1] == '.') c_put(o, "0");
        return 0;
    }
    return js_word(j, o);
}
/* the members of an object behind others: ,"a":1,"b":2. but: a member that is left out */
static void js_inner(WJBuf *o, const WJBuf *obj, const char *but) {
    WJDoc d;
    uint64_t *k = NULL, *v = NULL;
    wj_init(&d);
    int64_t x = obj->n ? wj_parse(&d, obj->p, obj->n) : -1;
    uint32_t n = x >= 0 && d.node[x].t == WJ_OBJ ? wj_items(&d, (uint64_t)x, &k, &v) : 0;
    for (uint32_t q = 0; q < n; q++) {
        const WJNode *a = &d.node[k[q]];
        if (but && a->v.s.b == strlen(but) && !memcmp(d.text + a->v.s.a, but, (size_t)a->v.s.b)) continue;
        c_put(o, ","); wj_dump(&d, k[q], 0, o); c_put(o, ":"); wj_dump(&d, v[q], 0, o);
    }
    free(k); free(v); wj_free(&d);
}
static char *js_text_of(const WJBuf *b, const char *key) {              /* b is a text (key NULL), or an object with a text under key */
    WJDoc d;
    wj_init(&d);
    int64_t x = b->n ? wj_parse(&d, b->p, b->n) : -1;
    if (key) x = c_member(&d, x, key);
    char *r = x >= 0 && d.node[x].t == WJ_STR ? c_dup((const char *)d.text + d.node[x].v.s.a, (size_t)d.node[x].v.s.b) : NULL;
    wj_free(&d);
    return r;
}
static void js_index_name(WJBuf *o, const WJBuf *keys) {               /* {a: 1, b: -1} -> a_1_b_-1 */
    WJDoc d;
    WJBuf s = {NULL, 0, 0};
    uint64_t *k = NULL, *v = NULL;
    wj_init(&d);
    int64_t x = keys->n ? wj_parse(&d, keys->p, keys->n) : -1;
    uint32_t n = x >= 0 && d.node[x].t == WJ_OBJ ? wj_items(&d, (uint64_t)x, &k, &v) : 0;
    for (uint32_t q = 0; q < n; q++) {
        if (q) c_put(&s, "_");
        wjb_put(&s, d.text + d.node[k[q]].v.s.a, d.node[k[q]].v.s.b); c_put(&s, "_");
        if (d.node[v[q]].t == WJ_STR) wjb_put(&s, d.text + d.node[v[q]].v.s.a, d.node[v[q]].v.s.b); else wj_dump(&d, v[q], 0, &s);
    }
    wj_quote(s.p, s.n, 0, o);
    free(k); free(v); free(s.p); wj_free(&d);
}
static void js_member(WJBuf *o, const WJBuf *obj, const char *key, const char *as, const char *none) {      /* ,"as":obj[key], or none */
    WJDoc d;
    wj_init(&d);
    int64_t x = c_member(&d, obj->n ? wj_parse(&d, obj->p, obj->n) : -1, key);
    if (x >= 0 || none) { c_putf(o, ",\"%s\":", as); if (x >= 0) wj_dump(&d, (uint64_t)x, 0, o); else c_put(o, none); }
    wj_free(&d);
}
/* {a: 1} or [{a: 1}, {b: 1}], and options that hold for all of them -> "indexes":[..] */
static int js_indexes(CJs *j, WJBuf *o, const WJBuf *keys, const WJBuf *opt) {
    WJDoc d;
    wj_init(&d);
    int64_t x = keys->n ? wj_parse(&d, keys->p, keys->n) : -1;
    uint32_t n = x >= 0 && d.node[x].t == WJ_ARR ? d.node[x].n : 1;
    uint64_t c = x >= 0 && d.node[x].t == WJ_ARR ? (uint64_t)x + 1 : (uint64_t)x;
    int rc = x < 0 || !n ? js_bad(j, "the keys of an index are expected, {a: 1}") : 0;
    char *name = opt ? js_text_of(opt, "name") : NULL;
    if (!rc && name && n > 1) rc = js_bad(j, "one name for several indexes");
    c_put(o, ",\"indexes\":[");
    for (uint32_t k = 0; k < n && !rc; k++, c = wj_next(&d, c)) {
        WJBuf one = {NULL, 0, 0};
        wj_dump(&d, c, 0, &one);
        if (d.node[c].t != WJ_OBJ) rc = js_bad(j, "the keys of an index are expected, {a: 1}");
        c_put(o, k ? ",{\"key\":" : "{\"key\":"); wjb_put(o, one.p, one.n);
        if (!name) { c_put(o, ",\"name\":"); js_index_name(o, &one); }
        if (opt) js_inner(o, opt, NULL);
        c_put(o, "}");
        free(one.p);
    }
    c_put(o, "]");
    free(name); wj_free(&d);
    return rc;
}
/* [{insertOne: {document: {..}}}, {updateOne: {filter, update}}, ..]: one command each; the first goes to o, the others wait in j->more */
static int js_bulk(CJs *j, const WJBuf *coll, const WJBuf *ops, WJBuf *o) {
    static const char *const kinds[] = {"insertOne", "updateOne", "updateMany", "replaceOne", "deleteOne", "deleteMany"};
    WJDoc d;
    wj_init(&d);
    int64_t x = ops->n ? wj_parse(&d, ops->p, ops->n) : -1;
    int rc = x < 0 || d.node[x].t != WJ_ARR || !d.node[x].n ? js_bad(j, "bulkWrite takes a list, [{insertOne: {document: {..}}}, ..]") : 0;
    uint64_t c = (uint64_t)x + 1;
    if (!rc) j->more = (WJBuf *)c_get(d.node[x].n * sizeof *j->more);
    for (uint32_t k = 0; !rc && k < d.node[x].n; k++, c = wj_next(&d, c)) {
        int64_t in = -1;
        int kind = 0;
        while (kind < 6 && (in = c_member(&d, (int64_t)c, kinds[kind])) < 0) kind++;
        if (kind == 6 || d.node[c].n != 2 || d.node[in].t != WJ_OBJ) { rc = js_bad(j, "bulkWrite knows insertOne, updateOne, updateMany, replaceOne, deleteOne and deleteMany"); break; }
        if (c_member(&d, in, kind ? "filter" : "document") < 0 || (kind && kind < 4 && c_member(&d, in, kind == 3 ? "replacement" : "update") < 0)) { rc = js_bad(j, kind ? "bulkWrite: a filter, an update or a replacement is missing" : "bulkWrite: insertOne needs a document"); break; }
        WJBuf m = {NULL, 0, 0}, q = {NULL, 0, 0}, *to = k ? &j->more[j->nmore++] : o;
        wj_dump(&d, (uint64_t)in, 0, &m);
        c_put(to, !kind ? "{\"insert\":" : kind < 4 ? "{\"update\":" : "{\"delete\":"); wjb_put(to, coll->p, coll->n);
        if (!kind) { js_member(&q, &m, "document", "x", NULL); c_put(to, ",\"documents\":["); wjb_put(to, q.p + 5, q.n - 5); c_put(to, "]}"); }      /* behind ,"x": */
        else {
            js_member(&q, &m, "filter", "q", NULL);
            if (kind < 4) { js_member(&q, &m, kind == 3 ? "replacement" : "update", "u", NULL); js_member(&q, &m, "upsert", "upsert", "false"); js_member(&q, &m, "arrayFilters", "arrayFilters", NULL); c_put(&q, kind == 2 ? ",\"multi\":true" : ",\"multi\":false"); }
            else c_put(&q, kind == 4 ? ",\"limit\":1" : ",\"limit\":0");
            c_put(to, kind < 4 ? ",\"updates\":[{" : ",\"deletes\":[{"); wjb_put(to, q.p + 1, q.n - 1); c_put(to, "}]}");
        }
        free(m.p); free(q.p);
    }
    wj_free(&d);
    return rc;
}
static int js_true(const WJBuf *b, const char *key) {                  /* b, or the member key of it, is true or a number that is not 0 */
    WJDoc d;
    wj_init(&d);
    int64_t x = b->n ? wj_parse(&d, b->p, b->n) : -1;
    if (key) x = c_member(&d, x, key);
    int r = x >= 0 && (d.node[x].t == WJ_TRUE || (d.node[x].t == WJ_INT && d.node[x].v.i));
    wj_free(&d);
    return r;
}
static void js_done(CJs *j) { for (uint32_t k = 0; k < j->nmore; k++) free(j->more[k].p); free(j->more); j->more = NULL; j->nmore = j->at = 0; j->loose = 0; }
#define JS_ARGS 4
/* collection.method(arguments).. -> a command */
static int js_method(CJs *j, const char *db, const WJBuf *coll, const char *m, WJBuf *a, uint32_t n, WJBuf *o) {
#define M(t) !strcmp(m, t)
#define A(k) wjb_put(o, a[k].p, a[k].n)
#define HEAD(cmd) do { c_put(o, "{\"" cmd "\":"); wjb_put(o, coll->p, coll->n); } while (0)
#define NEED(k) if (n < (k)) return js_bad(j, "too few arguments")
    static const char *const plain[][2] = {{"drop", "drop"}, {"getIndexes", "listIndexes"}, {"validate", "validate"}, {"versions", "versions"}, {"estimatedDocumentCount", "count"}, {"stats", "collStats"}, {"scopes", "scopes"}};
    uint64_t from = o->n;
    int explain = 0;                                                   /* the plan instead of the documents */
    if (M("find") || M("findOne")) {
        HEAD("find");
        c_put(o, ",\"filter\":"); if (n) A(0); else c_put(o, "{}");
        if (n > 1 && a[1].n > 2) { c_put(o, ",\"projection\":"); A(1); }
        if (n > 2) js_inner(o, &a[2], NULL);
        if (M("findOne")) c_put(o, ",\"limit\":1");
        int count = 0;
        while (M("find") && js_take(j, '.')) {
            const char *s;
            WJBuf b[1] = {{NULL, 0, 0}};
            uint32_t nb;
            size_t l = js_name(j, &s);
            char w[32] = "";
            if (l < sizeof w) memcpy(w, s, l);
            if (js_list(j, b, 1, &nb)) { free(b[0].p); return -1; }
            if (!strcmp(w, "sort") || !strcmp(w, "limit") || !strcmp(w, "skip") || !strcmp(w, "projection") || !strcmp(w, "hint") || !strcmp(w, "maxTimeMS") || !strcmp(w, "comment")) { if (!nb) { js_bad(j, "an argument is missing"); return -1; } c_putf(o, ",\"%s\":", w); wjb_put(o, b[0].p, b[0].n); }
            else if (!strcmp(w, "count") || !strcmp(w, "size")) count = 1;
            else if (!strcmp(w, "explain")) explain = 1;
            else if (strcmp(w, "toArray") && strcmp(w, "pretty") && strcmp(w, "batchSize")) { free(b[0].p); return js_bad(j, "behind find: sort, limit, skip, projection, hint, maxTimeMS, count, explain"); }
            free(b[0].p);
        }
        if (count) {                                                   /* count() alone counts what the filter finds, size() also minds limit and skip: here both do */
            WJBuf q = {NULL, 0, 0};
            wjb_put(&q, o->p + from, o->n - from); c_put(&q, "}");
            o->n = from; HEAD("count"); js_member(o, &q, "filter", "query", NULL); js_member(o, &q, "skip", "skip", NULL); js_member(o, &q, "limit", "limit", NULL); js_member(o, &q, "maxTimeMS", "maxTimeMS", NULL);
            free(q.p);
        }
    }
    else if (M("aggregate")) { NEED(1); HEAD("aggregate"); c_put(o, ",\"pipeline\":"); A(0); c_put(o, ",\"cursor\":{}"); if (n > 1) js_inner(o, &a[1], "cursor");
        while (js_take(j, '.')) {
            const char *s;
            WJBuf b[1] = {{NULL, 0, 0}};
            uint32_t nb;
            size_t l = js_name(j, &s);
            int bad = js_list(j, b, 1, &nb), time = l == 9 && !memcmp(s, "maxTimeMS", 9), plan = l == 7 && !memcmp(s, "explain", 7);
            explain |= plan;
            if (!bad && time && nb) { c_put(o, ",\"maxTimeMS\":"); wjb_put(o, b[0].p, b[0].n); }
            free(b[0].p);
            if (bad) return -1;
            if ((time && !nb) || (!time && !plan && (l != 7 || memcmp(s, "toArray", 7)) && (l != 6 || memcmp(s, "pretty", 6)) && (l != 9 || memcmp(s, "batchSize", 9)))) return js_bad(j, "behind aggregate: toArray, pretty, maxTimeMS");
        }
    }
    else if (M("bulkWrite")) {
        NEED(1);
        if (n > 1) { WJBuf t = {NULL, 0, 0}; js_member(&t, &a[1], "ordered", "x", "true"); j->loose = t.n >= 5 && !memcmp(t.p + t.n - 5, "false", 5); free(t.p); }
        return js_bulk(j, coll, &a[0], o);
    }
    else if (M("update")) { NEED(2); HEAD("update"); c_put(o, ",\"updates\":[{\"q\":"); A(0); c_put(o, ",\"u\":"); A(1); if (n > 2) js_inner(o, &a[2], NULL); c_put(o, "}]"); }
    else if (M("remove")) { NEED(1); int one = n > 1 && (a[1].p[0] == '{' ? js_true(&a[1], "justOne") : js_true(&a[1], NULL)); HEAD("delete"); c_put(o, ",\"deletes\":[{\"q\":"); A(0); c_put(o, one ? ",\"limit\":1}]" : ",\"limit\":0}]"); }
    else if (M("save")) {                                              /* with an _id: in the place of the document that has it, or a new one */
        NEED(1);
        WJBuf id = {NULL, 0, 0};
        js_member(&id, &a[0], "_id", "_id", NULL);
        if (id.n) { HEAD("update"); c_put(o, ",\"updates\":[{\"q\":{"); wjb_put(o, id.p + 1, id.n - 1); c_put(o, "},\"u\":"); A(0); c_put(o, ",\"upsert\":true,\"multi\":false}]"); }
        else { HEAD("insert"); c_put(o, ",\"documents\":["); A(0); c_put(o, "]"); }
        free(id.p);
    }
    else if (M("findAndModify")) { NEED(1); HEAD("findAndModify"); js_inner(o, &a[0], NULL); }
    else if (M("diffVersions")) { NEED(1); HEAD("diffVersions"); c_put(o, ",\"from\":"); A(0); if (n > 1 && a[1].p[0] != '{') { c_put(o, ",\"to\":"); A(1); } if (n > 1 && a[n - 1].p[0] == '{') js_inner(o, &a[n - 1], NULL); }
    else if (M("restoreVersion")) { NEED(1); HEAD("restoreVersion"); c_put(o, ",\"version\":"); A(0); if (n > 1) js_inner(o, &a[1], NULL); }
    else if (M("dropVersions")) { HEAD("dropVersions"); if (n) { c_put(o, ",\"before\":"); A(0); } }
    else if (M("createScope") || M("dropScope")) { NEED(1); if (M("dropScope")) HEAD("dropScope"); else HEAD("createScope"); c_put(o, ",\"name\":"); A(0); if (n > 1 && M("createScope")) js_inner(o, &a[1], NULL); }
    else if (M("countDocuments") || M("count")) { HEAD("count"); if (n) { c_put(o, ",\"query\":"); A(0); } if (n > 1) js_inner(o, &a[1], NULL); }
    else if (M("distinct")) { NEED(1); HEAD("distinct"); c_put(o, ",\"key\":"); A(0); if (n > 1) { c_put(o, ",\"query\":"); A(1); } }
    else if (M("insertOne")) { NEED(1); HEAD("insert"); c_put(o, ",\"documents\":["); A(0); c_put(o, "]"); if (n > 1) js_inner(o, &a[1], NULL); }
    else if (M("insertMany") || M("insert")) {
        NEED(1); HEAD("insert"); c_put(o, ",\"documents\":");
        if (a[0].p[0] == '[') A(0); else { c_put(o, "["); A(0); c_put(o, "]"); }
        if (n > 1) js_inner(o, &a[1], NULL);
    }
    else if (M("updateOne") || M("updateMany") || M("replaceOne")) { NEED(2); HEAD("update"); c_put(o, ",\"updates\":[{\"q\":"); A(0); c_put(o, ",\"u\":"); A(1); c_put(o, M("updateMany") ? ",\"multi\":true" : ",\"multi\":false"); if (n > 2) js_inner(o, &a[2], NULL); c_put(o, "}]"); }
    else if (M("deleteOne") || M("deleteMany")) { NEED(1); HEAD("delete"); c_put(o, ",\"deletes\":[{\"q\":"); A(0); c_put(o, M("deleteOne") ? ",\"limit\":1}]" : ",\"limit\":0}]"); }      /* deleteMany() without {} is refused: it would empty the table */
    else if (M("findOneAndUpdate") || M("findOneAndReplace") || M("findOneAndDelete")) {
        int del = M("findOneAndDelete"), opt = del ? 1 : 2;
        NEED((uint32_t)opt); HEAD("findAndModify"); c_put(o, ",\"query\":"); A(0);
        if (del) c_put(o, ",\"remove\":true"); else { c_put(o, ",\"update\":"); A(1); }
        if (n > (uint32_t)opt) { char *r = js_text_of(&a[opt], "returnDocument"); if (r && !strcmp(r, "after")) c_put(o, ",\"new\":true"); free(r); js_inner(o, &a[opt], "returnDocument"); }
    }
    else if (M("createIndex") || M("createIndexes")) {
        NEED(1); HEAD("createIndexes");
        if (js_indexes(j, o, &a[0], n > 1 ? &a[1] : NULL)) return -1;
    }
    else if (M("dropIndexes")) { HEAD("dropIndexes"); c_put(o, ",\"index\":"); if (n) A(0); else c_put(o, "\"*\""); }
    else if (M("dropIndex")) { NEED(1); HEAD("dropIndexes"); c_put(o, ",\"index\":"); A(0); }
    else if (M("renameCollection")) {
        NEED(1);
        char *from = js_text_of(coll, NULL), *to = js_text_of(&a[0], NULL);
        if (from && to) {
            WJBuf x = {NULL, 0, 0}, y = {NULL, 0, 0};
            c_put(&x, db); c_put(&x, "."); c_put(&x, from); c_put(&y, db); c_put(&y, "."); c_put(&y, to);
            c_put(o, "{\"renameCollection\":"); wj_quote(x.p, x.n, 0, o); c_put(o, ",\"to\":"); wj_quote(y.p, y.n, 0, o);
            free(x.p); free(y.p);
        }
        int bad = !from || !to;
        free(from); free(to);
        if (bad) return js_bad(j, "a name is expected");
    }
    else {
        size_t k = 0;
        while (k < sizeof plain / sizeof *plain && strcmp(plain[k][0], m)) k++;
        if (k == sizeof plain / sizeof *plain) { snprintf(j->err, sizeof j->err, "'%.40s' has no short form here: write the command as {name: 'collection', ..}", m); return -1; }
        c_putf(o, "{\"%s\":", plain[k][1]); wjb_put(o, coll->p, coll->n);
    }
    c_put(o, "}");
    if (explain) {
        WJBuf q = {NULL, 0, 0};
        wjb_put(&q, o->p + from, o->n - from);
        o->n = from; c_put(o, "{\"explain\":"); wjb_put(o, q.p, q.n); c_put(o, "}");
        free(q.p);
    }
    return 0;
#undef M
#undef A
#undef HEAD
#undef NEED
}
/* the next command of a text: 1: a command in out, 2: out is the name of the database to use, 0: the end, -1: j->err */
static int c_doc_next(CJs *j, const char *db, WJBuf *o) {
    const char *s;
    o->n = 0; j->err[0] = 0;
    if (j->at < j->nmore) { wjb_put(o, j->more[j->at].p, j->more[j->at].n); j->at++; return 1; }
    js_done(j);
    for (js_blank(j); j->p < j->e && *j->p == ';'; js_blank(j)) j->p++;
    if (j->p >= j->e) return 0;
    if (*j->p == '{') return js_value(j, o, 0) ? -1 : 1;
    size_t n = js_name(j, &s);
    if (n == 4 && !memcmp(s, "show", 4)) {
        n = js_name(j, &s);
        if ((n == 3 && !memcmp(s, "dbs", 3)) || (n == 9 && !memcmp(s, "databases", 9))) c_put(o, "{\"listDatabases\":1}");
        else if ((n == 6 && !memcmp(s, "tables", 6)) || (n == 11 && !memcmp(s, "collections", 11))) c_put(o, "{\"listCollections\":1,\"nameOnly\":true}");
        else return js_bad(j, "show databases, or show tables");
        return 1;
    }
    if (n == 3 && !memcmp(s, "use", 3)) {
        js_blank(j); s = j->p;
        while (j->p < j->e && !strchr(" \t\r\n;", *j->p)) j->p++;
        if (j->p == s) return js_bad(j, "use which database?");
        wjb_put(o, s, (uint64_t)(j->p - s));
        return 2;
    }
    if (n != 2 || memcmp(s, "db", 2)) { j->p = s; return js_bad(j, "a command is {find: 'orders'} or db.orders.find()"); }
    WJBuf coll = {NULL, 0, 0}, a[JS_ARGS];
    char m[40] = "";
    uint32_t na = 0;
    int rc = 0, quoted = 0;
    memset(a, 0, sizeof a);
    if (js_take(j, '[')) { js_blank(j); if (j->p >= j->e || (*j->p != '"' && *j->p != '\'') || js_text(j, &coll) || !js_take(j, ']')) rc = js_bad(j, "db['name'] is expected"); quoted = 1; }
    else {                                                             /* db.a.b.find(: the last name is the method, a.b the collection */
        const char *from = NULL, *cut = NULL;
        while (!rc && js_take(j, '.')) {
            n = js_name(j, &s);
            if (!n) { rc = js_bad(j, "a name is missing"); break; }
            js_blank(j);
            if (j->p < j->e && *j->p == '(') {
                if (n >= sizeof m) { rc = js_bad(j, "no such method"); break; }
                memcpy(m, s, n); m[n] = 0;
                break;
            }
            if (!from) from = s;
            cut = s + n;
        }
        if (!rc && !m[0]) rc = js_bad(j, "'(' is missing");
        if (!rc && from) wj_quote((const uint8_t *)from, (uint64_t)(cut - from), 0, &coll);
        if (!rc && !from && !strcmp(m, "getCollection")) {
            if (js_list(j, a, 1, &na) || na != 1 || a[0].p[0] != '"') rc = js_bad(j, "getCollection('name') is expected");
            else { wjb_put(&coll, a[0].p, a[0].n); quoted = 1; }
            free(a[0].p); memset(a, 0, sizeof a);
        }
    }
    if (!rc && quoted) {
        m[0] = 0;
        if (!js_take(j, '.') || !(n = js_name(j, &s)) || n >= sizeof m) rc = js_bad(j, "a method is missing"); else { memcpy(m, s, n); m[n] = 0; }
    }
    if (!rc) rc = js_list(j, a, JS_ARGS, &na);
    if (!rc && coll.n) rc = js_method(j, db, &coll, m, a, na, o);
    else if (!rc) {
        if ((!strcmp(m, "runCommand") || !strcmp(m, "adminCommand")) && na == 1) wjb_put(o, a[0].p, a[0].n);
        else if (!strcmp(m, "createCollection") && na) { c_put(o, "{\"create\":"); wjb_put(o, a[0].p, a[0].n); if (na > 1) js_inner(o, &a[1], NULL); c_put(o, "}"); }
        else if (!strcmp(m, "createView") && na > 2) { c_put(o, "{\"create\":"); wjb_put(o, a[0].p, a[0].n); c_put(o, ",\"viewOn\":"); wjb_put(o, a[1].p, a[1].n); c_put(o, ",\"pipeline\":"); wjb_put(o, a[2].p, a[2].n); if (na > 3) js_inner(o, &a[3], NULL); c_put(o, "}"); }
        else if (!strcmp(m, "stats")) c_put(o, "{\"dbStats\":1}");
        else if (!strcmp(m, "dropDatabase")) c_put(o, "{\"dropDatabase\":1}");
        else if (!strcmp(m, "getCollectionNames")) c_put(o, "{\"listCollections\":1,\"nameOnly\":true}");
        else { snprintf(j->err, sizeof j->err, "db.%s has no short form here: write the command as {..}", m); rc = -1; }
    }
    free(coll.p);
    for (int k = 0; k < JS_ARGS; k++) free(a[k].p);
    return rc ? -1 : 1;
}
/* is a text whole, or does the next line belong to it? */
static int c_doc_whole(const char *s) {
    int depth = 0;
    for (; *s; s++) {
        if (*s == '"' || *s == '\'') { char q = *s++; while (*s && *s != q) s += *s == '\\' && s[1] ? 2 : 1; if (!*s) return 0; }
        else if (*s == '{' || *s == '[' || *s == '(') depth++;
        else if (*s == '}' || *s == ']' || *s == ')') depth--;
        else if (*s == '/' && s[1] == '/') { while (s[1] && s[1] != '\n') s++; }
    }
    return depth <= 0;
}

/* ================================================================ answers */

/* a node of an answer as people read it: {"$numberInt":"5"} is 5. Whoever needs the types says --types. pad < 0: in one line */
static void c_doc_put(const WJDoc *d, uint64_t x, int types, int pad, WJBuf *o) {
    const WJNode *n = &d->node[x];
    if (n->t == WJ_OBJ) {
        uint64_t *k = NULL, *v = NULL;
        uint32_t m = wj_items(d, x, &k, &v);
        if (m == 1 && !types) {
            const WJNode *a = &d->node[k[0]], *b = &d->node[v[0]];
            const char *s = (const char *)d->text + a->v.s.a, *t = (const char *)d->text + b->v.s.a;
            size_t l = (size_t)a->v.s.b;
#define IS(w) (l == sizeof w - 1 && !memcmp(s, w, l))
            int num = b->t == WJ_STR && b->v.s.b && (*t == '-' || (*t >= '0' && *t <= '9')) && t[b->v.s.b - 1] >= '0' && t[b->v.s.b - 1] <= '9';
            if (num && (IS("$numberInt") || IS("$numberLong") || IS("$numberDouble"))) { wjb_put(o, t, b->v.s.b); free(k); free(v); return; }
            if (IS("$date") && b->t == WJ_OBJ) {
                char *ms = c_member_text(d, (int64_t)v[0], "$numberLong"), out[48];
                long long z = ms ? strtoll(ms, NULL, 10) : -1;
                time_t sec = (time_t)(z / 1000);
                struct tm g;
                int ok = ms && z >= 0 && z < 253402300800000ll;
                free(ms);
#ifdef _WIN32
                ok = ok && !gmtime_s(&g, &sec);
#else
                ok = ok && gmtime_r(&sec, &g);
#endif
                if (ok) { size_t w = strftime(out, sizeof out, "{\"$date\":\"%Y-%m-%dT%H:%M:%S", &g); wjb_put(o, out, w); c_putf(o, ".%03dZ\"}", (int)(z % 1000)); free(k); free(v); return; }
            }
#undef IS
        }
        c_put(o, "{");
        for (uint32_t q = 0; q < m; q++) {
            if (q) c_put(o, ",");
            if (pad >= 0) { c_put(o, "\n"); c_pad(o, (uint32_t)pad + 2); }
            wj_dump(d, k[q], 0, o); c_put(o, pad >= 0 ? ": " : ":");
            c_doc_put(d, v[q], types, pad >= 0 ? pad + 2 : -1, o);
        }
        if (m && pad >= 0) { c_put(o, "\n"); c_pad(o, (uint32_t)pad); }
        c_put(o, "}");
        free(k); free(v);
    } else if (n->t == WJ_ARR) {
        uint64_t c = x + 1;
        c_put(o, "[");
        for (uint32_t q = 0; q < n->n; q++, c = wj_next(d, c)) {
            if (q) c_put(o, ",");
            if (pad >= 0) { c_put(o, "\n"); c_pad(o, (uint32_t)pad + 2); }
            c_doc_put(d, c, types, pad >= 0 ? pad + 2 : -1, o);
        }
        if (n->n && pad >= 0) { c_put(o, "\n"); c_pad(o, (uint32_t)pad); }
        c_put(o, "]");
    } else wj_dump(d, x, 0, o);
}
static void c_doc_line(const WJDoc *d, uint64_t x, int types, int pretty) {
    WJBuf b = {NULL, 0, 0}, t = {NULL, 0, 0};
    FILE *f = c_file ? c_file : stdout;
    c_doc_put(d, x, types, pretty ? 0 : -1, &b);
    if (c_tty(f)) { for (uint64_t k = 0, from = 0; k <= b.n; k++) if (k == b.n || b.p[k] == '\n') { if (from) c_put(&t, "\n"); c_clean(b.p + from, k - from, 0, &t); from = k + 1; } fwrite(t.p, 1, (size_t)t.n, f); }      /* a line end inside a text is \n in JSON */
    else fwrite(b.p, 1, (size_t)b.n, f);
    fputc('\n', f);
    free(b.p); free(t.p);
}
/* the documents of an answer, one in a line, or the answer itself. -> 0, or -1: some of the writes in it failed */
/* documents as a table, for whoever asks for --csv, --tsv or --grid: a column for every name on the outside, in the order in which they come first; a document without it has null there */
static void c_doc_table(const WJDoc *d, uint64_t first, uint32_t n, int form, int types) {
    CNames nm = {NULL, 0};
    COut o;
    uint64_t c = first;
    for (uint32_t q = 0; q < n; q++, c = wj_next(d, c)) {
        uint64_t *k = NULL, *v = NULL;
        uint32_t m = d->node[c].t == WJ_OBJ ? wj_items(d, c, &k, &v) : 0, at = 0;
        for (uint32_t i = 0; i < m; i++) {
            const char *s = (const char *)d->text + d->node[k[i]].v.s.a;
            size_t l = (size_t)d->node[k[i]].v.s.b;
            uint32_t z = 0;
            for (; z < nm.n; z++, at++) { if (at >= nm.n) at = 0; if (strlen(nm.p[at]) == l && !memcmp(nm.p[at], s, l)) break; }      /* mostly the next one */
            if (z < nm.n) { at++; continue; }
            nm.p = (char **)c_more(nm.p, (nm.n + 1) * sizeof *nm.p); nm.p[nm.n++] = c_dup(s, l);
        }
        free(k); free(v);
    }
    if (nm.n) {
        c_out_open(&o, form, nm.n, (const char *const *)nm.p);
        c = first;
        for (uint32_t q = 0; q < n; q++, c = wj_next(d, c)) for (uint32_t z = 0; z < nm.n; z++) {
            int64_t x = c_member(d, (int64_t)c, nm.p[z]);
            WJBuf b = {NULL, 0, 0};
            if (x >= 0) c_doc_put(d, (uint64_t)x, types, -1, &b);
            c_out_json(&o, (const char *)b.p, b.n);
            free(b.p);
        }
        c_out_close(&o);
    }
    c_names_free(&nm);
}
static int c_doc_answer(const WJBuf *r, int types, int pretty, int form) {
    WJDoc d;
    wj_init(&d);
    int64_t x = r->n ? wj_parse(&d, r->p, r->n) : -1, c = c_member(&d, x, "cursor"), l = c_member(&d, c, "firstBatch");
    if (form == CP_CSV || form == CP_TSV || form == CP_TABLE) { if (l >= 0 && d.node[l].t == WJ_ARR) c_doc_table(&d, (uint64_t)l + 1, d.node[l].n, form, types); else if (x >= 0) c_doc_table(&d, (uint64_t)x, 1, form, types); }
    else if (l >= 0 && d.node[l].t == WJ_ARR) { uint64_t k = (uint64_t)l + 1; for (uint32_t q = 0; q < d.node[l].n; q++, k = wj_next(&d, k)) c_doc_line(&d, k, types, pretty); }
    else if (x >= 0) c_doc_line(&d, (uint64_t)x, types, pretty);
    int bad = c_member(&d, x, "writeErrors") >= 0;
    wj_free(&d);
    return bad ? -1 : 0;
}

/* ---- keys: an answer as text. p: one value of the protocol -> behind it, NULL: it is not whole */
static const uint8_t *c_key_line(const uint8_t *p, const uint8_t *e) { while (p + 1 < e && (p[0] != '\r' || p[1] != '\n')) p++; return p + 1 < e ? p : NULL; }
static const uint8_t *c_key_put(const uint8_t *p, const uint8_t *e, int raw, int json, uint32_t pad, WJBuf *o) {
    if (p >= e) return NULL;
    char t = (char)*p++;
    const uint8_t *end = c_key_line(p, e);
    if (!end) return NULL;
    char num[32] = "";
    size_t l = (size_t)(end - p);
    if (l < sizeof num) memcpy(num, p, l);
    long long n = strtoll(num, NULL, 10);
    const uint8_t *q = end + 2;
    switch (t) {
    case '+': case '-': case '(': case ',':
        if (json) { if (t == '-') c_put(o, "{\"error\":"); if (t == ',' || t == '(') wjb_put(o, p, l); else c_text_json(p, l, o); if (t == '-') c_put(o, "}"); }
        else { if (t == '-') c_put(o, "(error) "); wjb_put(o, p, l); }
        return q;
    case ':': if (!json && !raw) c_put(o, "(integer) "); wjb_put(o, p, l); return q;
    case '_': c_put(o, json ? "null" : raw ? "" : "(nil)"); return q;
    case '#': c_put(o, l && *p == 't' ? "true" : "false"); return q;
    case '$': case '=':
        if (n < 0) { c_put(o, json ? "null" : raw ? "" : "(nil)"); return q; }
        if ((uint64_t)n + 2 > (uint64_t)(e - q)) return NULL;
        { const uint8_t *s = q; uint64_t m = (uint64_t)n; if (t == '=' && m >= 4) { s += 4; m -= 4; }
        if (json) c_text_json(s, m, o); else if (raw) wjb_put(o, s, m); else { c_put(o, "\""); for (uint64_t k = 0, from = 0; k <= m; k++) if (k == m || s[k] == '"' || s[k] == '\\') { c_clean(s + from, k - from, 0, o); if (k < m) { c_put(o, "\\"); wjb_put(o, s + k, 1); } from = k + 1; } c_put(o, "\""); } }
        return q + n + 2;
    case '*': case '%': case '~': case '>': {
        if (n < 0) { c_put(o, json ? "null" : raw ? "" : "(nil)"); return q; }
        int pairs = t == '%';
        if (!n) { c_put(o, json ? pairs ? "{}" : "[]" : raw ? "" : "(empty)"); return q; }
        if (pad > 200) return NULL;
        uint32_t w = (uint32_t)snprintf(num, sizeof num, "%lld", n) + 2;
        if (json) c_put(o, pairs ? "[[" : "[");
        for (long long k = 0; q && k < n * (pairs ? 2 : 1); k++) {
            int second = pairs && k & 1;
            if (json) { if (k) c_put(o, pairs && !second ? "],[" : ","); }
            else if (raw) { if (k) c_put(o, "\n"); }
            else if (second) c_put(o, " => ");
            else { if (k) { c_put(o, "\n"); c_pad(o, pad); } char at[40]; int m = snprintf(at, sizeof at, "%lld) ", pairs ? k / 2 + 1 : k + 1); c_pad(o, w > (uint32_t)m ? w - (uint32_t)m : 0); c_put(o, at); }
            q = c_key_put(q, e, raw, json, pad + w, o);
        }
        if (json) c_put(o, pairs ? "]]" : "]");
        return q;
    }
    default: return NULL;
    }
}
static int c_key_answer(const WJBuf *r, int form) {                    /* -1: it is an error */
    FILE *f = c_file ? c_file : stdout;
    int json = form == CP_JSON, raw = !json && (form == CP_TSV || (form == CP_AUTO && !c_tty(f))), bad = 0;
    for (const uint8_t *p = r->p, *e = r->p + r->n; p && p < e;) {
        WJBuf b = {NULL, 0, 0};
        bad |= *p == '-';
        const uint8_t *q = c_key_put(p, e, raw, json, 0, &b);
        if (q) {                                                       /* lines of errors and states come from the library; texts were cleaned where they were put in */
            if (c_tty(f)) { WJBuf t = {NULL, 0, 0}; for (uint64_t k = 0, from = 0; k <= b.n; k++) if (k == b.n || b.p[k] == '\n') { if (from) c_put(&t, "\n"); c_clean(b.p + from, k - from, 0, &t); from = k + 1; } fwrite(t.p, 1, (size_t)t.n, f); free(t.p); }
            else if (b.n) fwrite(b.p, 1, (size_t)b.n, f);
            fputc('\n', f);
        }
        free(b.p);
        p = q;
    }
    return bad ? -1 : 0;
}
/* a line as words: a "b c" 'd e' "\x00" -> free each and the list. -1: a quote without its end */
static int c_key_words(const char *s, char ***out, uint64_t **len, uint32_t *n) {
    *out = NULL; *len = NULL; *n = 0;
    for (;;) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
        if (!*s) return 0;
        WJBuf b = {NULL, 0, 0};
        char q = 0;
        for (; *s && (q || (*s != ' ' && *s != '\t' && *s != '\r' && *s != '\n')); s++) {
            char c = *s;
            if (!q && (c == '"' || c == '\'')) { q = c; continue; }
            if (q && c == q) { q = 0; continue; }
            if (q && c == '\\' && s[1]) {
                c = *++s;
                if (q == '"') {
                    unsigned x;
                    if (c == 'x' && s[1] && s[2] && sscanf(s + 1, "%2x", &x) == 1) { c = (char)x; s += 2; } else c = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c == 'a' ? '\a' : c == 'b' ? '\b' : c;
                } else if (c != '\'') wjb_put(&b, "\\", 1);
            }
            wjb_put(&b, &c, 1);
        }
        *out = (char **)c_more(*out, (*n + 1) * sizeof **out); *len = (uint64_t *)c_more(*len, (*n + 1) * sizeof **len);
        (*out)[*n] = c_dup((const char *)b.p, (size_t)b.n); (*len)[(*n)++] = b.n;
        free(b.p);
        if (q) return -1;
    }
}
