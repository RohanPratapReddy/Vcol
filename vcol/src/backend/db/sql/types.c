/* types.c: the types of Vcol itself in CREATE TABLE and ALTER TABLE. sql.c includes it. Each is written as JSON the way schemas have it (SPEC 19.24), and utils/forms.c tests it:
 *
 *   i1 .. i8, u1 .. u8, f2, f4, f8, nominal, bytes, bytes(16), complex, complex(f4), fraction, fraction(u4)
 *   struct(x f8, y f8, tag text, inner struct(..)), and in it also enum('a', 'b')
 *   matrix, matrix(3, 3), tensor, tensor(2, 3, 4), with the type of the numbers behind: matrix(3, 3) of f8, vector(3) of u1
 *   graph, tree, machine, image, video, audio */

static int sq_no(Sq *q, int code, const char *f, ...) { va_list v; if (!q->bad) { va_start(v, f); vsnprintf(q->err, q->errlen, f, v); va_end(v); q->bad = vt_code = code; } return -1; }
static void so_name(const char *n, WJBuf *o) { int plain = isalpha((unsigned char)*n) || *n == '_'; for (const char *p = n; *p && plain; p++) plain = isdigit((unsigned char)*p) || *p == '_' || (*p >= 'a' && *p <= 'z'); if (plain) vu_s(o, n); else sq_out_name(VDB_POSTGRES, n, o); }
static int so_num(const char *t, char *k, int *w) { return vu_num_type(t, k, w) && (*w == 1 || *w == 2 || *w == 4 || *w == 8) && (*k != 'f' || *w > 1); }
/* numbers in brackets, at most 8; -1: not that */
static int so_dims(Sq *q, WJBuf *src, WJBuf *o, int most) {
    int n = 0;
    if (!sq_take(q, "(")) return 0;
    vu_s(src, "("); vu_s(o, ",\"shape\":[");
    do {
        char *e; sq_next(q); const long long v = q->t == SQ_NUM ? strtoll((const char *)q->s.p, &e, 10) : -1;
        if (v < 1 || v > UINT32_MAX || *e || n == most) return sq_no(q, VU_E_ARG, "a shape is a list of at most %d whole numbers", most);
        vu_f(o, "%s%lld", n ? "," : "", v); vu_f(src, "%s%lld", n++ ? "," : "", v);
    } while (sq_take(q, ","));
    if (!sq_take(q, ")")) return sq_no(q, VU_E_ARG, "')' was expected behind the shape");
    vu_s(o, "]"); vu_s(src, ")");
    return n;
}
static int so_of(Sq *q, WJBuf *src, WJBuf *o) {                      /* OF f8 */
    char k; int w;
    if (!sq_take(q, "of")) return 0;
    sq_next(q);
    if (q->t != SQ_WORD || !so_num((const char *)q->s.p, &k, &w)) return sq_no(q, VU_E_ARG, "a type of numbers was expected behind OF: i1 .. i8, u1 .. u8, f2, f4 or f8");
    vu_f(o, ",\"of\":\"%c%d\"", k, w); vu_f(src, " of %c%d", k, w);
    return 0;
}
static int so_type(Sq *q, int inside, int deep, WJBuf *src, WJBuf *o);
static int so_fields(Sq *q, int deep, WJBuf *src, WJBuf *o) {        /* struct was read */
    int n;
    if (!sq_take(q, "(")) { sq_no(q, VU_E_ARG, "a struct needs its fields: struct(x f8, y f8)"); return -1; }
    vu_s(o, ",\"fields\":["); vu_s(src, "("); int any = 0;
    do {
        sq_next(q); if (q->t != SQ_WORD && q->t != SQ_NAME) { sq_no(q, VU_E_ARG, "the name of a field was expected"); return -1; }
        char *name = sq_text(q); vu_s(o, any ? ",{\"name\":" : "{\"name\":"); vu_q(o, name); vu_s(o, ","); if (any++) vu_s(src, ", "); so_name(name, src); vu_s(src, " ");
        sq_next(q); n = so_type(q, 1, deep + 1, src, o);
        if (!n) sq_no(q, VU_E_ARG, "field '%.60s': type '%.60s' is not known", name, (const char *)q->s.p);
        free(name); if (n <= 0) return -1;
        vu_s(o, "}");
    } while (sq_take(q, ","));
    if (!sq_take(q, ")")) { sq_no(q, VU_E_ARG, "',' or ')' was expected in the struct"); return -1; }
    vu_s(o, "]"); vu_s(src, ")"); return 1;
}
/* the word at hand is a type -> its members in o, its text in src. 1; 0: a type that is not from here, nothing was read; -1: q->bad. inside: a field of a struct, which has the usual words of SQL as well */
static char *so_kept(Sq *q, const char *name);
static int so_type(Sq *q, int inside, int deep, WJBuf *src, WJBuf *o) {
    static const struct { const char *w, *t, *more; } sql[] = {{"int", "i4", ""}, {"integer", "i4", ""}, {"int4", "i4", ""}, {"tinyint", "i1", ""}, {"smallint", "i2", ""}, {"int2", "i2", ""}, {"bigint", "i8", ""}, {"int8", "i8", ""}, {"real", "f4", ""}, {"float4", "f4", ""},
        {"float", "f8", ""}, {"float8", "f8", ""}, {"double", "f8", ""}, {"boolean", "bool", ""}, {"bool", "bool", ""}, {"text", "text", ""}, {"varchar", "text", ""}, {"string", "text", ""}, {"json", "json", ""}, {"jsonb", "json", ""}, {"date", "datetime", ",\"unit\":\"D\""},
        {"timestamp", "datetime", ",\"unit\":\"us\""}, {"datetime", "datetime", ",\"unit\":\"us\""}, {"bytea", "bytes", ""}, {"blob", "bytes", ""}};
    static const char *const whole[] = {"graph", "tree", "machine", "image", "video", "audio", "nominal", "vcol"};      /* the first three can also stand in a struct */
    char w[24], k; int n; if (q->t != SQ_WORD || q->s.n >= sizeof w) return 0;
    snprintf(w, sizeof w, "%s", (const char *)q->s.p); for (char *z = w; *z; z++) *z = (char)tolower((unsigned char)*z);
    if (deep > 60) { sq_no(q, VU_E_LIMIT, "structs stand too deep in each other"); return -1; }
    const uint64_t s0 = src->n, o0 = o->n;
    vu_s(src, w); vu_f(o, "\"type\":\"%s\"", w);
    if (so_num(w, &k, &n)) return 1;
    for (size_t z = 0; z < sizeof whole / sizeof *whole; z++) if (!strcmp(w, whole[z])) {
        if (inside != 1 || z < 3) return 1;
        sq_no(q, VU_E_UNSUPPORTED, "%s cannot be the field of a struct: give it a column", w); return -1;
    }
    const int vec = !strcmp(w, "vector"), mat = !strcmp(w, "matrix"), ten = !strcmp(w, "tensor");
    if (vec || mat || ten) {
        WJBuf x = {0}; n = so_dims(q, &x, o, vec ? 1 : 8);
        if (n >= 0 && mat && n && n != 2) n = sq_no(q, VU_E_ARG, "a matrix has two dimensions: matrix(rows, columns)");
        wjb_put(src, x.p, x.n); free(x.p);
        if (n < 0 || so_of(q, src, o)) return -1;
        return 1;
    }
    if (!strcmp(w, "bytes")) {
        if (!sq_take(q, "(")) return 1;
        sq_next(q); const long long v = q->t == SQ_NUM ? strtoll((const char *)q->s.p, NULL, 10) : 0;
        if (v < 1 || v > INT32_MAX || !sq_take(q, ")")) { sq_no(q, VU_E_ARG, "bytes(n): n is how many every row has"); return -1; }
        vu_f(o, ",\"size\":%lld", v); vu_f(src, "(%lld)", v); return 1;
    }
    if (!strcmp(w, "complex") || !strcmp(w, "fraction")) {
        if (!sq_take(q, "(")) return 1;
        sq_next(q); if (q->t != SQ_WORD || !so_num((const char *)q->s.p, &k, &n) || !sq_take(q, ")")) { sq_no(q, VU_E_ARG, "%s(type): the type of its numbers, like %s", w, *w == 'c' ? "f8" : "u8"); return -1; }
        vu_f(o, ",\"of\":\"%c%d\"", k, n); vu_f(src, "(%c%d)", k, n); return 1;
    }
    if (!strcmp(w, "struct")) return so_fields(q, deep, src, o);
    if (inside && !strcmp(w, "enum")) {
        if (!sq_take(q, "(")) { sq_no(q, VU_E_ARG, "an enum needs its names: enum('a', 'b')"); return -1; }
        vu_s(o, ",\"names\":["); vu_s(src, "("); int any = 0;
        do { sq_next(q); if (q->t != SQ_STR) { sq_no(q, VU_E_ARG, "the names of an enum are texts"); return -1; } char *t = sq_text(q); if (any++) { vu_s(o, ","); vu_s(src, ","); } vu_q(o, t); sq_out_text(VDB_POSTGRES, (const uint8_t *)t, strlen(t), src); free(t); } while (sq_take(q, ","));
        if (!sq_take(q, ")")) { sq_no(q, VU_E_ARG, "')' was expected behind the names"); return -1; }
        vu_s(o, "]"); vu_s(src, ")"); return 1;
    }
    if (inside && (!strcmp(w, "decimal") || !strcmp(w, "numeric"))) {
        long long p[2] = {18, 0}; int m = 0; if (sq_take(q, "(")) { do { sq_next(q); if (q->t != SQ_NUM || m == 2) { m = 9; break; } p[m++] = strtoll((const char *)q->s.p, NULL, 10); } while (sq_take(q, ",")); if (m == 9 || !sq_take(q, ")")) m = 9; }
        if (m == 9 || p[0] < 1 || p[0] > 18 || p[1] < 0 || p[1] > p[0]) { sq_no(q, VU_E_ARG, "decimal(digits, places) in a struct has at most 18 digits"); return -1; }
        o->n = o0; vu_f(o, "\"type\":\"decimal\",\"places\":%lld", p[1]); vu_f(src, "(%lld,%lld)", p[0], p[1]); return 1;
    }
    if (inside) for (size_t z = 0; z < sizeof sql / sizeof *sql; z++) if (!strcmp(w, sql[z].w)) {
        if (!strcmp(w, "double")) sq_take(q, "precision");
        if (!strcmp(w, "varchar") && sq_take(q, "(")) { sq_next(q); if (!sq_take(q, ")")) { sq_no(q, VU_E_ARG, "')' was expected"); return -1; } }
        o->n = o0; vu_f(o, "\"type\":\"%s\"%s", sql[z].t, sql[z].more); return 1;
    }
    src->n = s0; o->n = o0;
    char *own = so_kept(q, w);                                         /* CREATE TYPE: what it is, with its name beside it */
    if (!own || (!inside && !strncmp(own, "enum(", 5))) { free(own); return 0; }
    CvIn in; Sq y; memset(&y, 0, sizeof y); cv_mem(&in, own, strlen(own)); y.in = &in; y.kind = SQ_VCOL; y.max = strlen(own) + 1; y.err = q->err; y.errlen = q->errlen;
    sq_next(&y); n = so_type(&y, inside, deep + 1, src, o); if (y.bad) q->bad = y.bad;
    if (n > 0 && !strncmp(own, "struct(", 7)) { vu_s(o, ",\"called\":"); vu_q(o, w); }
    free(y.s.p); cv_close(&in); free(own);
    return n;
}
/* the type that CREATE TYPE has kept under this name, or NULL */
static char *so_kept(Sq *q, const char *name) {
    WJBuf note = {0}; char e[200], *own = NULL; WJDoc j; wj_init(&j);
    if (q->v && vdb_note_get(q->v, NULL, &note, NULL, e, sizeof e) == 1) { const int64_t x = wj_parse(&j, note.p, note.n), t = x < 0 ? -1 : ov_get(&j, x, "types"); if (t >= 0) own = vj_dup(&j, ov_get(&j, t, name)); }
    wj_free(&j); free(note.p); vt_code = 0;
    return own;
}
/* text of a type -> f, whose name is kept. 1, 0: not from here, -1: err */
static int so_field(const char *text, int inside, VuField *f, char *err, size_t errlen) {
    CvIn in; Sq q; WJBuf src = {0}, o = {0}; memset(&q, 0, sizeof q); cv_mem(&in, text, strlen(text)); q.in = &in; q.kind = SQ_VCOL; q.max = strlen(text) + 1; q.err = err; q.errlen = errlen;
    vu_s(&o, "{\"name\":\"x\","); sq_next(&q); int r = so_type(&q, inside, 0, &src, &o); vu_s(&o, "}");
    if (r > 0) { WJDoc d; wj_init(&d); VuField g; const int64_t x = wj_parse(&d, o.p, o.n); if (x < 0 || form_field(&d, x, &g, 0, err, errlen)) { r = -1; if (x >= 0) vu_field_free(&g); } else { free(f->form); f->form = g.form; g.form = NULL; memcpy(f->type, g.type, sizeof f->type); vu_field_free(&g); } wj_free(&d); }
    free(src.p); free(o.p); free(q.s.p); cv_close(&in);
    return r;
}
/* a column of such a type; the same answers as so_type */
static int so_column(Sq *q, CvTab *t, const char *name) {
    WJBuf src = {0}, o = {0}; vu_s(&o, "{\"name\":"); vu_q(&o, name); vu_s(&o, ",");
    int r = so_type(q, 0, 0, &src, &o); vu_s(&o, "}");
    if (r > 0) {
        WJDoc d; wj_init(&d); VuField g; memset(&g, 0, sizeof g); char e[300] = ""; const int64_t x = wj_parse(&d, o.p, o.n);
        if (x < 0 || form_field(&d, x, &g, 0, e, sizeof e)) { sq_no(q, VU_E_ARG, "%s", e); r = -1; }
        else {
            CvCol *k = cv_new_col(t, name, g.type, 0); char c; int w; k->f.form = g.form; g.form = NULL; wjb_put(&src, "", 1); k->source = v9_strdup((const char *)src.p);
            k->how = vu_num_type(g.type, &c, &w) ? CC_CAST : !strcmp(g.type, "nominal") ? CC_LABEL : !strcmp(g.type, "vector") && strstr(k->f.form, "\"f4\"") ? CC_FLOATS : CC_OWN;
        }
        vu_field_free(&g); wj_free(&d);
    }
    free(src.p); free(o.p);
    return r;
}
/* types that commands keep as their text, with the name beside it. Any other word is a mistake, and used to become a text too */
static int so_text(const char *w) {
    static const char *const t[] = {"uuid", "inet", "cidr", "macaddr", "macaddr8", "xml", "point", "line", "lseg", "box", "path", "polygon", "circle", "money", "tsvector", "tsquery", "hstore", "ltree", "yaml", "string", "clob", "nclob", "varchar2", "geometry", "geography", "int4range", "int8range", "numrange", "daterange", "tsrange", "tstzrange", "any", "oid", "regclass", "jsonpath"};
    for (size_t k = 0; k < sizeof t / sizeof *t; k++) if (!strcmp(w, t[k])) return 1;
    return 0;
}
