/* Schemas and JSON values of structs, enums, bytes, complex numbers and fractions (internal; utils/utils.h, SPEC.md 19.24). VuField.form says what such a type consists of, as a JSON object:
 *   struct {"fields": [a schema], "called": "Point"}     enum {"names": [..], "numbers": [..], "withdrawn": [..]}
 *   bytes {"size": 16}: each row has as many; {}: any number     complex {"of": "f8", "shape": [2, 3]}     fraction {"of": "u8"}
 * Vectors, matrices and tensors inside a struct: {"of": "f4", "shape": [3]}, without a shape every row has its own */

static int form_is(const char *t) { return !strcmp(t, "struct") || !strcmp(t, "enum") || !strcmp(t, "bytes") || !strcmp(t, "complex") || !strcmp(t, "fraction"); }
static int form_array(const char *t) { return !strcmp(t, "vector") ? 1 : !strcmp(t, "matrix") ? 2 : !strcmp(t, "tensor") ? 3 : 0; }
static int cv_unb64(const uint8_t *p, uint64_t n, WJBuf *o);           /* db/nosql/nosql.c */
#define FORM_DEEP 64                                                 /* structs in structs, as table/structs.c */

/* ---- column -> form */
static void form_num(WJBuf *o, char k, int w) { vu_f(o, "\"of\":\"%c%d\"", k, w); }
static void form_shape(const W5Arr *a, WJBuf *o) {
    form_num(o, a->ek, a->ew);
    if (!a->shape) { if (a->ndim) vu_f(o, ",\"dims\":%u", a->ndim); return; }
    for (uint32_t j = 0; j < a->ndim; j++) vu_f(o, "%s%u", j ? "," : ",\"shape\":[", a->shape[j]);
    vu_s(o, a->ndim ? "]" : ",\"shape\":[]");
}
static void form_put(const W5In *c, WJBuf *o) {
    vu_s(o, "{");
    if (c->kind == W5I_STRUCT) {
        vu_s(o, "\"fields\":[");
        for (uint32_t k = 0; k < c->nfield; k++) {
            VuField f;
            if (k) vu_s(o, ",");
            vu_in_field(&c->field[k], &f);
            vu_field_json(&f, 0, o);
            vu_field_done(&f);
        }
        vu_s(o, "]");
        if (c->sname_len) { vu_s(o, ",\"called\":"); wj_quote(c->sname, c->sname_len, 1, o); }
    } else if (c->kind == W5I_ENUM) {
        int gone = 0;
        vu_s(o, "\"names\":[");
        for (uint32_t k = 0; k < c->nlevels; k++) { const uint64_t a = k ? c->lends[k - 1] : 0; if (k) vu_s(o, ","); wj_quote(c->lbytes + a, c->lends[k] - a, 1, o); gone |= c->states && c->states[k]; }
        vu_s(o, "]");
        if (c->numbers) { for (uint32_t k = 0; k < c->nlevels; k++) vu_f(o, "%s%lld", k ? "," : ",\"numbers\":[", (long long)c->numbers[k]); vu_s(o, "]"); }
        if (gone) {
            vu_s(o, ",\"withdrawn\":[");
            for (uint32_t k = 0, any = 0; k < c->nlevels; k++) if (c->states[k]) { const uint64_t a = k ? c->lends[k - 1] : 0; if (any++) vu_s(o, ","); wj_quote(c->lbytes + a, c->lends[k] - a, 1, o); }
            vu_s(o, "]");
        }
    } else if (c->kind == W5I_BYTES) { if (c->nw) vu_f(o, "\"size\":%d", c->nw); }
    else if (c->kind == W5I_COMPLEX && c->nfield == 2) { if (c->field[0].kind == W5I_ARRAY) form_shape(&c->field[0].arr, o); else form_num(o, c->field[0].nk, c->field[0].nw); }
    else if (c->kind == W5I_FRACTION && c->nfield == 3) form_num(o, 'u', c->field[1].nw);
    else if (c->kind == W5I_ARRAY) form_shape(&c->arr, o);
    vu_s(o, "}");
}
static char *form_of(const W5In *c) {                                 /* malloc'ed; NULL: a type without a form */
    if (c->kind != W5I_STRUCT && c->kind != W5I_ENUM && c->kind != W5I_BYTES && c->kind != W5I_COMPLEX && c->kind != W5I_FRACTION && c->kind != W5I_ARRAY) return NULL;
    WJBuf b = {0};
    form_put(c, &b);
    char *t = vu_dup(b.p, (size_t)b.n);
    free(b.p);
    return t;
}
/* the form of column c of a table, without its rows; NULL: it has none */
static char *form_col(W5Many *s, uint32_t c) {
    const uint32_t d = w5set_col_dtype(s, c);
    if (!W5T_IS_STRUCT(d) && d != W5T_ENUM && d != W5T_BYTE && d != W5T_BYTES) return NULL;
    W5Keep k = {0};
    W5In in;
    char e[200], *t = NULL;
    int bad;
    if (W5T_IS_STRUCT(d)) bad = native_in(s, c, NULL, 0, &in, &k, e, sizeof e);
    else {
        W5Val v;
        uint32_t lc;
        W5R *r = w5set_home(s, c, &lc);
        bad = w5r_values(r, lc, 0, 0, &v, e, sizeof e);
        if (!bad) { bad = val_in(r, lc, &v, &in, &k, e, sizeof e); w5v_free(&v); }
    }
    if (!bad && !enum_whole(s, c, NULL, 0, &in, &k, e, sizeof e)) t = form_of(&in);
    w5b_keep_free(&k);
    return t;
}

/* ---- the form somebody wrote -> checked, always written the same way. 0, -1: err says why */
static int form_check(const WJDoc *d, int64_t obj, const char *type, WJBuf *o, int deep, char *err, size_t errlen);
static int form_field_as(const WJDoc *d, int64_t key, int64_t obj, VuField *f, int deep, char *err, size_t errlen);
static int form_field(const WJDoc *d, int64_t obj, VuField *f, int deep, char *err, size_t errlen) { return form_field_as(d, -1, obj, f, deep, err, errlen); }      /* one column of a schema; vu_field_free it, also after an error */
/* key: the node of its name when that stands before it, as in {"x": "f8", "y": {"type": "decimal", "places": 2}}; -1: "name" says it */
static int form_field_as(const WJDoc *d, int64_t key, int64_t obj, VuField *f, int deep, char *err, size_t errlen) {
    memset(f, 0, sizeof *f);
    const int word = key >= 0 && d->node[obj].t == WJ_STR;
    char *type = word ? vu_dup(d->text + d->node[obj].v.s.a, (size_t)d->node[obj].v.s.b) : vu_get_str(d, obj, "type"), *unit = word ? NULL : vu_get_str(d, obj, "unit");
    if (word) obj = -1;
    int rc = 0;
    const int64_t nu = vu_get(d, obj, "nullable"), places = vu_get_int(d, obj, "places", 0);
    f->name = key >= 0 ? vu_dup(d->text + d->node[key].v.s.a, (size_t)d->node[key].v.s.b) : vu_get_str(d, obj, "name");
    f->name_len = f->name ? (uint32_t)strlen(f->name) : 0;
    if (key >= 0 && f->name_len != d->node[key].v.s.b) rc = edit_fail(err, errlen, "a zero byte in the name of a field");
    f->nullable = nu < 0 || d->node[nu].t != WJ_FALSE;
    if (!f->name || !type || !vu_type_known(type)) rc = edit_fail(err, errlen, "a field needs a name and a type that is known");
    if (!rc) snprintf(f->type, sizeof f->type, "%s", type);
    if (!rc && !strcmp(type, "datetime")) { f->unit = -1; for (int u = 0; unit && u < 10; u++) if (!strcmp(unit, vu_units[u])) f->unit = u; if (f->unit < 0) rc = edit_fail(err, errlen, "field '%s': a datetime needs a unit", f->name); }
    if (!rc && !strcmp(type, "decimal")) { if (places < 0 || places > 18) rc = edit_fail(err, errlen, "field '%s': 0 to 18 places", f->name); f->places = (int)places; }
    if (!rc && (form_is(type) || form_array(type))) {
        WJBuf b = {0};
        rc = form_check(d, obj, type, &b, deep, err, errlen);
        if (!rc) f->form = vu_dup(b.p, (size_t)b.n);
        free(b.p);
    }
    free(type); free(unit);
    return rc;
}
static int form_check(const WJDoc *d, int64_t obj, const char *type, WJBuf *o, int deep, char *err, size_t errlen) {
    if (deep > FORM_DEEP) return edit_fail(err, errlen, "structs stand more than %d deep in each other", FORM_DEEP);
    char *of = vu_get_str(d, obj, "of"), k = 0;
    int w = 0, rc = 0;
    vu_s(o, "{");
    if (!strcmp(type, "struct")) {
        const int64_t l = vu_get(d, obj, "fields"), nm = vu_get(d, obj, "called");
        W5Map seen; w5map_init(&seen);
        const int named = l >= 0 && d->node[l].t == WJ_OBJ;           /* name, value, name, value */
        if (l < 0 || (!named && d->node[l].t != WJ_ARR) || !d->node[l].n) rc = edit_fail(err, errlen, "a struct needs its fields: \"fields\": [{\"name\": .., \"type\": ..}]");
        vu_s(o, "\"fields\":[");
        uint64_t at = (uint64_t)l + 1;
        for (uint32_t q = 0; !rc && q < d->node[l].n / (named ? 2u : 1u); q++, at = wj_next(d, at)) {
            VuField f;
            int added = 0;
            const int64_t key = named ? (int64_t)at : -1;
            if (named) at = wj_next(d, at);
            rc = form_field_as(d, key, (int64_t)at, &f, deep + 1, err, errlen);
            if (!rc) { w5map_put(&seen, f.name, f.name_len, &added); if (!added) rc = edit_fail(err, errlen, "two fields '%s'", f.name); }
            if (!rc) { if (q) vu_s(o, ","); vu_field_json(&f, 0, o); }
            vu_field_free(&f);
        }
        w5map_free(&seen);
        vu_s(o, "]");
        if (!rc && nm >= 0 && d->node[nm].t == WJ_STR && d->node[nm].v.s.b) { vu_s(o, ",\"called\":"); wj_quote(d->text + d->node[nm].v.s.a, d->node[nm].v.s.b, 1, o); }
    } else if (!strcmp(type, "enum")) {
        const int64_t l = vu_get(d, obj, "names"), v = vu_get(d, obj, "numbers"), g = vu_get(d, obj, "withdrawn");
        const uint32_t n = l >= 0 && d->node[l].t == WJ_ARR ? d->node[l].n : 0;
        W5Map seen; w5map_init(&seen);
        if (!n) rc = edit_fail(err, errlen, "an enum needs its names: \"names\": [\"open\", \"paid\"]");
        vu_s(o, "\"names\":[");
        uint64_t at = (uint64_t)l + 1;
        for (uint32_t q = 0; !rc && q < n; q++, at = wj_next(d, at)) {
            const WJNode *x = &d->node[at]; int added = 0;
            if (x->t == WJ_STR && x->v.s.b) w5map_put(&seen, d->text + x->v.s.a, x->v.s.b, &added);
            if (!added) { rc = edit_fail(err, errlen, "the names of an enum are texts, not empty, each once"); break; }
            if (q) vu_s(o, ",");
            wj_quote(d->text + x->v.s.a, x->v.s.b, 1, o);
        }
        vu_s(o, "]");
        if (!rc && v >= 0 && d->node[v].t != WJ_NULL) {
            if (d->node[v].t != WJ_ARR || d->node[v].n != n) rc = edit_fail(err, errlen, "an enum has as many numbers as names");
            W5Map num; w5map_init(&num);
            at = (uint64_t)v + 1;
            for (uint32_t q = 0; !rc && q < n; q++, at = wj_next(d, at)) {
                int added = 0;
                if (d->node[at].t == WJ_INT) w5map_put(&num, &d->node[at].v.i, 8, &added);
                if (!added) rc = edit_fail(err, errlen, "the numbers of an enum are whole numbers, each once");
                else vu_f(o, "%s%lld", q ? "," : ",\"numbers\":[", (long long)d->node[at].v.i);
            }
            vu_s(o, "]");
            w5map_free(&num);
        }
        if (!rc && g >= 0 && d->node[g].t == WJ_ARR && d->node[g].n) {
            uint8_t *gone = (uint8_t *)edit_xcalloc((size_t)n + 1);
            at = (uint64_t)g + 1;
            for (uint32_t q = 0; !rc && q < d->node[g].n; q++, at = wj_next(d, at)) {
                const int64_t e = d->node[at].t == WJ_STR ? w5map_get(&seen, d->text + d->node[at].v.s.a, d->node[at].v.s.b) : -1;
                if (e < 0) rc = edit_fail(err, errlen, "a name that is withdrawn must be one of the names"); else gone[e] = 1;
            }
            at = (uint64_t)l + 1;
            for (uint32_t q = 0, any = 0; !rc && q < n; q++, at = wj_next(d, at)) if (gone[q]) { vu_s(o, any++ ? "," : ",\"withdrawn\":["); wj_quote(d->text + d->node[at].v.s.a, d->node[at].v.s.b, 1, o); }
            vu_s(o, "]");
            free(gone);
        }
        w5map_free(&seen);
    } else if (!strcmp(type, "bytes")) {
        const int64_t size = vu_get_int(d, obj, "size", 0);
        if (size < 0 || size > INT32_MAX) rc = edit_fail(err, errlen, "bytes: the size is not possible"); else if (size) vu_f(o, "\"size\":%lld", (long long)size);
    } else {
        const int frac = !strcmp(type, "fraction"), dims = form_array(type);
        const char *what = of ? of : frac ? "u8" : dims ? "f4" : "f8";
        if (!vu_num_type(what, &k, &w) || (w != 1 && w != 2 && w != 4 && w != 8) || (k == 'f' && w == 1) || (frac && k != 'u')) rc = edit_fail(err, errlen, "%s: \"of\" is %s", type, frac ? "u1, u2, u4 or u8" : "the type of its numbers, such as f4");
        else form_num(o, k, w);
        const int64_t s = frac ? -1 : vu_get(d, obj, "shape"), nd = vu_get_int(d, obj, "dims", 0);
        if (!rc && s >= 0 && d->node[s].t != WJ_NULL) {
            if (d->node[s].t != WJ_ARR || d->node[s].n > 8 || (dims == 1 && d->node[s].n != 1) || (dims == 2 && d->node[s].n != 2)) rc = edit_fail(err, errlen, "%s: this shape does not fit the type", type);
            for (uint32_t j = 0; !rc && j < d->node[s].n; j++) {
                const WJNode *x = &d->node[(uint64_t)s + 1 + j];
                if (x->t != WJ_INT || x->v.i < 0 || x->v.i > UINT32_MAX) rc = edit_fail(err, errlen, "%s: a shape is a list of whole numbers", type); else vu_f(o, "%s%lld", j ? "," : ",\"shape\":[", (long long)x->v.i);
            }
            vu_s(o, d->node[s].n ? "]" : ",\"shape\":[]");
        } else if (!rc && nd > 0 && nd <= 8 && !frac) vu_f(o, ",\"dims\":%lld", (long long)nd);
    }
    vu_s(o, "}");
    free(of);
    return rc;
}
/* two forms of one type: 1 = rows of one can stand beside rows of the other. An enum may have more names than the other */
static int form_nodes(const WJDoc *a, int64_t x, const WJDoc *b, int64_t y, const char *type) {
    if (x < 0 || y < 0) return x < 0 && y < 0;
    if (!strcmp(type, "enum")) {
        const int64_t l = vu_get(a, x, "names"), m = vu_get(b, y, "names"), v = vu_get(a, x, "numbers"), w = vu_get(b, y, "numbers");
        if (l < 0 || m < 0 || (v < 0) != (w < 0)) return 0;
        for (uint32_t q = 0; q < a->node[l].n && q < b->node[m].n; q++) {      /* neither names nor numbers have anything inside them */
            const WJNode *s = &a->node[(uint64_t)l + 1 + q], *t = &b->node[(uint64_t)m + 1 + q];
            if (s->v.s.b != t->v.s.b || memcmp(a->text + s->v.s.a, b->text + t->v.s.a, (size_t)s->v.s.b)) return 0;
            if (v >= 0 && a->node[(uint64_t)v + 1 + q].v.i != b->node[(uint64_t)w + 1 + q].v.i) return 0;
        }
        return 1;
    }
    if (strcmp(type, "struct")) {
        WJBuf s = {0}, t = {0};
        wj_dump(a, (uint64_t)x, 1, &s); wj_dump(b, (uint64_t)y, 1, &t);
        const int same = s.n == t.n && (!s.n || !memcmp(s.p, t.p, (size_t)s.n));
        free(s.p); free(t.p);
        return same;
    }
    const int64_t l = vu_get(a, x, "fields"), m = vu_get(b, y, "fields");
    if (l < 0 || m < 0 || a->node[l].n != b->node[m].n) return 0;
    uint64_t p = (uint64_t)l + 1, q = (uint64_t)m + 1;
    int same = 1;
    for (uint32_t k = 0; same && k < a->node[l].n; k++, p = wj_next(a, p), q = wj_next(b, q)) {
        VuField f, g;
        char e[8];
        same = !form_field(a, (int64_t)p, &f, 0, e, sizeof e) && !form_field(b, (int64_t)q, &g, 0, e, sizeof e);
        if (same) { same = f.name_len == g.name_len && !memcmp(f.name, g.name, f.name_len) && vu_same_type(&f, &g); vu_field_free(&g); }
        vu_field_free(&f);
    }
    return same;
}
static int form_same(const VuField *a, const VuField *b) {
    if (!form_is(a->type) || !a->form || !b->form || !strcmp(a->form, b->form)) return 1;
    WJDoc x, y;
    wj_init(&x); wj_init(&y);
    const int64_t p = wj_parse(&x, (const uint8_t *)a->form, strlen(a->form)), q = wj_parse(&y, (const uint8_t *)b->form, strlen(b->form));
    const int same = form_nodes(&x, p, &y, q, a->type);
    wj_free(&x); wj_free(&y);
    return same;
}

/* ---- cells -> JSON */
static int form_cell(const W5In *c, uint64_t r, WJBuf *o) {          /* 1: a type that has no form, nothing was written; 0; -1 */
    if (c->kind != W5I_STRUCT && c->kind != W5I_COMPLEX && c->kind != W5I_FRACTION && c->kind != W5I_BYTES) return 1;
    if (c->valid && !c->valid[r]) { vu_s(o, "null"); return 0; }
    if (c->kind == W5I_BYTES) {
        const uint64_t a = c->nw ? r * (uint64_t)c->nw : r ? c->ends[r - 1] : 0, n = c->nw ? (uint64_t)c->nw : c->ends[r] - a;
        vu_s(o, "\""); b64((c->nw ? (const uint8_t *)c->values : c->bytes) + a, n, o); vu_s(o, "\"");
        return 0;
    }
    if (c->kind == W5I_FRACTION) {
        if (c->nfield != 3) return -1;
        const uint64_t num = get_u((const uint8_t *)c->field[1].values + r * (uint64_t)c->field[1].nw, c->field[1].nw), den = get_u((const uint8_t *)c->field[2].values + r * (uint64_t)c->field[2].nw, c->field[2].nw);
        const uint64_t g = sx_gcd(num, den);
        if (!den) return -1;
        vu_f(o, ((const uint8_t *)c->field[0].values)[r] && num ? "\"-%llu" : "\"%llu", VU_U(num / g));
        if (den / g != 1) vu_f(o, "/%llu", VU_U(den / g));
        vu_s(o, "\"");
        return 0;
    }
    static const char *const part[] = {"\"re\": ", "\"im\": "};
    vu_s(o, "{");
    for (uint32_t k = 0; k < c->nfield; k++) {
        if (k) vu_s(o, ", ");
        if (c->kind == W5I_COMPLEX) vu_s(o, part[k & 1]); else { wj_quote(c->field[k].name, c->field[k].name_len, 0, o); vu_s(o, ": "); }
        if (vu_cell_json(&c->field[k], r, o)) return -1;
    }
    vu_s(o, "}");
    return 0;
}

/* ---- JSON -> a column */
typedef struct { const WJDoc *d; const int64_t *node; uint64_t n; uint8_t *bad; W5Keep *k; char *err; size_t errlen; int deep; } FormRows;      /* node[r]: the value of row r, -1 or null: none. bad[r]: it does not fit, the row gets a null */
static int form_rows(const FormRows *w, const VuField *f, W5In *o);

#ifdef __MINGW32__
#define FORM_LONG __mingw_snprintf               /* the one of Windows knows no long double */
#else
#define FORM_LONG snprintf
#endif
static int64_t form_at(const FormRows *w, uint64_t r) { const int64_t x = w->node[r]; return x >= 0 && w->d->node[x].t != WJ_NULL ? x : -1; }
static void form_set(W5In *o, const FormRows *w, uint8_t *valid) { o->rows = w->n; o->valid = w->n && memchr(valid, 0, (size_t)w->n) ? valid : NULL; }
static uint8_t *form_there(const FormRows *w) { uint8_t *v = (uint8_t *)kalloc(w->k, (size_t)w->n + 1); for (uint64_t r = 0; r < w->n; r++) v[r] = form_at(w, r) >= 0; return v; }
/* values that are written as one text */
static void form_plain(const FormRows *w, const VuField *f, W5In *o) {
    VuBuild b = {0};
    WJBuf t = {0};
    const int json = !strcmp(f->type, "json"), text = !strcmp(f->type, "text");
    for (uint64_t r = 0; r < w->n; r++) {
        const int64_t x = form_at(w, r);
        if (x < 0) { vu_build_null(&b, f); continue; }
        const WJNode *m = &w->d->node[x];
        const uint8_t *p = NULL; uint64_t n = 0;
        if (m->t == WJ_STR && !json) { p = w->d->text + m->v.s.a; n = m->v.s.b; } else { t.n = 0; wj_dump(w->d, (uint64_t)x, 0, &t); p = t.p; n = t.n; }
        if ((text && m->t != WJ_STR) || vu_build_put(&b, f, p, n)) { vu_build_null(&b, f); w->bad[r] = 1; }
    }
    free(t.p);
    vu_build_done(&b, f, o, w->k);
}
static int form_names(const FormRows *w, const VuField *f, const WJDoc *d, int64_t form, W5In *o) {
    W5Map m; w5map_init(&m);
    conv_Buf names = {0}, ends = {0};
    uint8_t *valid = form_there(w);
    uint32_t *code = (uint32_t *)kalloc(w->k, (size_t)w->n * 4 + 4);
    const int fixed = !strcmp(f->type, "enum");
    const int64_t l = fixed ? vu_get(d, form, "names") : -1, v = fixed ? vu_get(d, form, "numbers") : -1, g = fixed ? vu_get(d, form, "withdrawn") : -1;
    const uint32_t n = l >= 0 ? d->node[l].n : 0;
    int64_t *num = v >= 0 ? (int64_t *)kalloc(w->k, (size_t)n * 8 + 8) : NULL;
    for (uint32_t q = 0; q < n; q++) {
        const WJNode *x = &d->node[(uint64_t)l + 1 + q];
        w5map_put(&m, d->text + x->v.s.a, x->v.s.b, NULL);
        conv_put(&names, d->text + x->v.s.a, x->v.s.b); conv_put(&ends, &names.n, 8);
        if (num) num[q] = d->node[(uint64_t)v + 1 + q].v.i;
    }
    if (g >= 0) {
        uint8_t *st = (uint8_t *)kalloc(w->k, (size_t)n + 1);
        memset(st, 0, (size_t)n + 1);
        for (uint32_t q = 0; q < d->node[g].n; q++) { const WJNode *x = &d->node[(uint64_t)g + 1 + q]; const int64_t e = w5map_get(&m, d->text + x->v.s.a, x->v.s.b); if (e >= 0) st[e] = 1; }
        o->states = st;
    }
    for (uint64_t r = 0; r < w->n; r++) {
        code[r] = 0;
        if (!valid[r]) continue;
        const WJNode *x = &w->d->node[w->node[r]];
        int64_t e = -1;
        int added = 0;
        if (x->t == WJ_STR) e = fixed ? w5map_get(&m, w->d->text + x->v.s.a, x->v.s.b) : (int64_t)w5map_put(&m, w->d->text + x->v.s.a, x->v.s.b, &added);
        else if (x->t == WJ_INT && num) for (uint32_t q = 0; q < n && e < 0; q++) if (num[q] == x->v.i) e = q;
        if (added) { conv_put(&names, w->d->text + x->v.s.a, x->v.s.b); conv_put(&ends, &names.n, 8); }
        if (e < 0) { valid[r] = 0; w->bad[r] = 1; } else code[r] = (uint32_t)e;
    }
    w5map_free(&m);
    if (!ends.n) conv_put(&ends, &names.n, 8);                       /* only nulls: one name, "" */
    o->kind = fixed ? W5I_ENUM : W5I_LABELS; o->ordered = f->type[0] == 'o'; o->codes = code; o->numbers = num;
    o->nlevels = (uint32_t)(ends.n / 8); o->lends = (const uint64_t *)(void *)edit_kept(w->k, ends.p); o->lbytes = (const uint8_t *)edit_kept(w->k, names.p ? names.p : (uint8_t *)edit_xcalloc(1));
    form_set(o, w, valid);
    return 0;
}
static int form_bytes(const FormRows *w, uint64_t size, W5In *o) {
    WJBuf b = {0};
    uint8_t *valid = form_there(w), *lit;
    uint64_t *ends = (uint64_t *)kalloc(w->k, (size_t)w->n * 8 + 8), ln;
    if (size > INT32_MAX) return edit_fail(w->err, w->errlen, "bytes: the size is not possible");
    for (uint64_t r = 0; r < w->n; r++) {
        const uint64_t from = b.n;
        int open;
        if (valid[r]) {
            const WJNode *x = &w->d->node[w->node[r]];
            const uint8_t *p = x->t == WJ_STR ? w->d->text + x->v.s.a : NULL;
            if (p && bytes_literal(p, x->v.s.b, &lit, &ln, &open)) { if (open) valid[r] = 0; else wjb_put(&b, lit, ln); free(lit); }      /* x'0a1b'; else base64 */
            else if (!p || cv_unb64(p, x->v.s.b, &b)) valid[r] = 0;
            if (!valid[r] || (size && b.n - from != size)) { valid[r] = 0; w->bad[r] = 1; b.n = from; }
        }
        for (uint8_t z = 0; size && !valid[r] && b.n - from < size; ) wjb_put(&b, &z, 1);
        ends[r] = b.n;
    }
    const uint8_t *data = (const uint8_t *)edit_kept(w->k, b.p ? b.p : (uint8_t *)edit_xcalloc(8));
    o->kind = W5I_BYTES; o->nw = (int)size;
    if (size) o->values = data; else { o->bytes = data; o->ends = ends; }
    form_set(o, w, valid);
    return 0;
}
/* the shape of a list of lists; -1: they are not of one size */
static int form_dims(const WJDoc *d, uint64_t x, uint32_t *shape, uint32_t at, uint32_t *dims) {
    if (d->node[x].t != WJ_ARR) { if (*dims == UINT32_MAX) *dims = at; return *dims == at ? 0 : -1; }
    if (at >= 8 || at >= *dims) return -1;
    if (shape[at] == UINT32_MAX) shape[at] = d->node[x].n; else if (shape[at] != d->node[x].n) return -1;
    if (!d->node[x].n && *dims == UINT32_MAX) *dims = at + 1;
    uint64_t y = x + 1;
    for (uint32_t k = 0; k < d->node[x].n; k++, y = wj_next(d, y)) if (form_dims(d, y, shape, at + 1, dims)) return -1;
    return 0;
}
static int form_list(const FormRows *w, const VuField *f, const WJDoc *d, int64_t form, W5In *o) {
    const int kind = form_array(f->type);
    const int64_t s = vu_get(d, form, "shape");
    char *of = vu_get_str(d, form, "of");
    uint32_t dims = s >= 0 ? d->node[s].n : kind == 1 || kind == 2 ? (uint32_t)kind : (uint32_t)vu_get_int(d, form, "dims", 0), *want = NULL, *shapes = NULL;
    uint8_t *valid = form_there(w), v[8];
    conv_Buf b = {0};
    char k = 'f'; int nw = 4;
    if (of) vu_num_type(of, &k, &nw);
    free(of);
    VuField e = {.name = f->name, .name_len = f->name_len, .nullable = 1};
    snprintf(e.type, sizeof e.type, "%c%d", k, nw);
    uint64_t one = 1;
    if (s >= 0) { want = (uint32_t *)kalloc(w->k, (dims + 1ull) * 4); for (uint32_t j = 0; j < dims; j++) { want[j] = (uint32_t)d->node[(uint64_t)s + 1 + j].v.i; if (__builtin_mul_overflow(one, want[j], &one) || one > UINT32_MAX) return edit_fail(w->err, w->errlen, "field '%s': the shape is too large", f->name); } }
    for (uint64_t r = 0; r < w->n && !dims && !want; r++) if (valid[r]) { uint32_t t[8], n = UINT32_MAX; memset(t, 0xFF, sizeof t); if (!form_dims(w->d, (uint64_t)w->node[r], t, 0, &n)) dims = n; }      /* the first row says how many */
    if (!want) { if (!dims) dims = 3; if (dims > 8) dims = 8; shapes = (uint32_t *)kalloc(w->k, (size_t)w->n * dims * 4 + 4); }
    for (uint64_t r = 0; r < w->n; r++) {
        uint32_t t[8], n = dims;
        const uint64_t from = b.n;
        memset(t, 0xFF, sizeof t);
        if (valid[r]) {
            int ok = !form_dims(w->d, (uint64_t)w->node[r], t, 0, &n);
            for (uint32_t j = 0; ok && j < dims; j++) { if (t[j] == UINT32_MAX) t[j] = 0; if (want && t[j] != want[j]) ok = 0; }
            const uint64_t end = wj_next(w->d, (uint64_t)w->node[r]);
            for (uint64_t x = (uint64_t)w->node[r]; ok && x < end; x++) {
                const WJNode *y = &w->d->node[x];
                if (y->t == WJ_ARR) continue;
                WJBuf q = {0};
                if (y->t != WJ_INT && y->t != WJ_BIG && y->t != WJ_FLOAT) { ok = 0; break; }
                wj_dump(w->d, x, 0, &q);
                if (vu_cast(&e, q.p, q.n, v) != nw) ok = 0; else conv_put(&b, v, (uint64_t)nw);
                free(q.p);
            }
            if (!ok) { valid[r] = 0; w->bad[r] = 1; b.n = from; }
        }
        if (shapes) for (uint32_t j = 0; j < dims; j++) shapes[r * dims + j] = valid[r] ? t[j] : 0;
        else if (!valid[r]) { static const uint8_t zero[256]; for (uint64_t m = one * (uint64_t)nw; m; ) { const uint64_t c = m < sizeof zero ? m : sizeof zero; conv_put(&b, zero, c); m -= c; } }
    }
    o->kind = W5I_ARRAY; o->arr.code = 0xE3 + (kind ? kind : dims == 1 ? 1 : dims == 2 ? 2 : 3); o->arr.ek = k; o->arr.ew = nw; o->arr.ndim = dims; o->arr.shape = want; o->arr.shapes = shapes;
    o->arr.data = edit_kept(w->k, b.p ? b.p : (uint8_t *)edit_xcalloc(8));
    form_set(o, w, valid);
    return 0;
}
/* re and im, or neg, num and den: each a text of its own */
static int form_parts(const FormRows *w, const VuField *f, const WJDoc *d, int64_t form, W5In *o) {
    const int frac = f->type[0] == 'f', np = frac ? 3 : 2;
    char *of = vu_get_str(d, form, "of");
    static const char *const name[2][3] = {{"re", "im", NULL}, {"neg", "num", "den"}};
    W5In *p = (W5In *)kalloc(w->k, 3 * sizeof *p);
    uint8_t *valid = form_there(w);
    int rc = 0;
    memset(p, 0, 3 * sizeof *p);
    o->kind = frac ? W5I_FRACTION : W5I_COMPLEX; o->field = p; o->nfield = (uint32_t)np;
    if (!frac && vu_get(d, form, "shape") + 1 + (vu_get_int(d, form, "dims", 0) > 0) > 0) {      /* two lists of numbers */
        const int64_t s = vu_get(d, form, "shape");
        const uint32_t dims = s >= 0 ? d->node[s].n : (uint32_t)vu_get_int(d, form, "dims", 0);
        int64_t *x[2] = {(int64_t *)edit_xmalloc((size_t)w->n * 8 + 8), (int64_t *)edit_xmalloc((size_t)w->n * 8 + 8)};
        for (uint64_t r = 0; r < w->n; r++) for (int q = 0; q < 2; q++) { x[q][r] = valid[r] ? vu_get(w->d, w->node[r], name[0][q]) : -1; if (valid[r] && x[q][r] < 0) w->bad[r] = 1; }
        for (uint64_t r = 0; r < w->n; r++) if (w->bad[r]) x[0][r] = x[1][r] = -1;
        VuField e = {.name = f->name, .name_len = f->name_len};
        snprintf(e.type, sizeof e.type, "%s", dims == 1 ? "vector" : dims == 2 ? "matrix" : "tensor");
        for (int q = 0; q < 2 && !rc; q++) { FormRows y = *w; y.node = x[q]; rc = form_list(&y, &e, d, form, &p[q]); p[q].name = (const uint8_t *)name[0][q]; p[q].name_len = 2; }
        for (uint64_t r = 0; r < w->n; r++) if (w->bad[r]) valid[r] = 0;
        for (uint64_t r = 0; r < w->n && !rc; r++) if (valid[r] && p[0].arr.shapes && memcmp(p[0].arr.shapes + r * p[0].arr.ndim, p[1].arr.shapes + r * p[0].arr.ndim, p[0].arr.ndim * 4ull)) rc = edit_fail(w->err, w->errlen, "'%s', row %llu: re and im have two shapes", f->name, VU_U(r));
        if (!rc) for (int q = 0; q < 2; q++) p[q].valid = NULL;
        free(x[0]); free(x[1]); free(of);
        if (!rc && p[0].arr.shapes) for (uint64_t r = 0; r < w->n && !rc; r++) if (w->bad[r]) rc = edit_fail(w->err, w->errlen, "'%s', row %llu: this is no complex value of this type", f->name, VU_U(r));      /* its two halves cannot be cut out again */
        form_set(o, w, valid);
        return rc;
    }
    VuField e[3];
    VuBuild b[3];
    memset(e, 0, sizeof e); memset(b, 0, sizeof b);
    for (int q = 0; q < np; q++) { e[q].name = (char *)(uintptr_t)name[frac][q]; e[q].name_len = (uint32_t)strlen(name[frac][q]); snprintf(e[q].type, sizeof e[q].type, "%s", frac && !q ? "bool" : of ? of : frac ? "u8" : "f8"); if (vu_width(&e[q]) < 0) rc = edit_fail(w->err, w->errlen, "'%s': numbers of type %s cannot be made from JSON", f->name, of); }
    WJBuf t = {0};
    for (uint64_t r = 0; r < w->n && !rc; r++) {
        char c[3][64] = {"0", "0", "1"};
        uint8_t v[8];
        if (valid[r]) {
            const int64_t x = w->node[r];
            const WJNode *m = &w->d->node[x];
            const uint8_t *s = NULL; uint64_t n = 0;
            int ok = 1;
            if (m->t == WJ_OBJ && !frac) for (int q = 0; q < 2 && ok; q++) {
                const int64_t y = vu_get(w->d, x, name[0][q]);
                t.n = 0;
                if (y < 0 || (w->d->node[y].t != WJ_INT && w->d->node[y].t != WJ_BIG && w->d->node[y].t != WJ_FLOAT && w->d->node[y].t != WJ_STR)) { ok = 0; break; }
                if (w->d->node[y].t == WJ_STR) wjb_put(&t, w->d->text + w->d->node[y].v.s.a, w->d->node[y].v.s.b); else wj_dump(w->d, (uint64_t)y, 0, &t);      /* "inf", "nan" */
                if (t.n >= sizeof c[q]) { ok = 0; break; }
                memcpy(c[q], t.p, (size_t)t.n); c[q][t.n] = 0;
            } else if (m->t == WJ_STR || m->t == WJ_INT || m->t == WJ_BIG || m->t == WJ_FLOAT) {
                if (m->t == WJ_STR) { s = w->d->text + m->v.s.a; n = m->v.s.b; } else { t.n = 0; wj_dump(w->d, (uint64_t)x, 0, &t); s = t.p; n = t.n; }
                SxFrac z; long double y[2];
                if (frac) { ok = fraction_literal(s, n, &z) && z.den; if (ok) { snprintf(c[0], 64, "%d", z.neg); snprintf(c[1], 64, "%llu", VU_U(z.num)); snprintf(c[2], 64, "%llu", VU_U(z.den)); } }
                else if (m->t != WJ_STR && n < sizeof c[0]) { memcpy(c[0], s, (size_t)n); c[0][n] = 0; }
                else if ((ok = complex_literal(s, n, y))) for (int q = 0; q < 2; q++) FORM_LONG(c[q], 64, "%.21Lg", y[q]);
            } else ok = 0;
            for (int q = 0; q < np && ok; q++) ok = vu_cast(&e[q], (const uint8_t *)c[q], strlen(c[q]), v) > 0;
            if (!ok) { valid[r] = 0; w->bad[r] = 1; snprintf(c[0], 64, "0"); snprintf(c[1], 64, "0"); snprintf(c[2], 64, "1"); }
        }
        for (int q = 0; q < np; q++) (void)vu_build_put(&b[q], &e[q], (const uint8_t *)c[q], strlen(c[q]));
    }
    for (int q = 0; q < np; q++) { if (rc) vu_build_free(&b[q]); else vu_build_done(&b[q], &e[q], &p[q], w->k); }
    free(t.p); free(of);
    form_set(o, w, valid);
    return rc;
}
static int form_struct(const FormRows *w, const VuField *f, const WJDoc *d, int64_t form, W5In *o) {
    const int64_t l = vu_get(d, form, "fields"), nm = vu_get(d, form, "called");
    const uint32_t nf = l >= 0 ? d->node[l].n : 0;
    if (w->deep > FORM_DEEP || !nf) return edit_fail(w->err, w->errlen, "'%s': the fields of the struct are not known", f->name);
    uint8_t *valid = form_there(w);
    W5In *in = (W5In *)kalloc(w->k, nf * sizeof *in);
    VuField *g = (VuField *)edit_xcalloc(nf * sizeof *g);
    int64_t *x = (int64_t *)edit_xmalloc(((size_t)nf * w->n + 1) * 8);
    W5Map names; w5map_init(&names);
    uint64_t at = (uint64_t)l + 1;
    int rc = 0;
    for (uint32_t k = 0; k < nf && !rc; k++, at = wj_next(d, at)) { rc = form_field(d, (int64_t)at, &g[k], w->deep + 1, w->err, w->errlen); if (!rc) w5map_put(&names, g[k].name, g[k].name_len, NULL); }
    for (uint64_t q = 0; q < nf * w->n; q++) x[q] = -1;
    for (uint64_t r = 0; r < w->n && !rc; r++) {
        if (!valid[r]) continue;
        const uint64_t me = (uint64_t)w->node[r];
        int ok = w->d->node[me].t == WJ_OBJ;
        uint64_t y = me + 1;
        for (uint32_t k = 0; ok && k + 1 < w->d->node[me].n; k += 2) {      /* name, value, name, value */
            const uint64_t v = wj_next(w->d, y);
            const int64_t e = w5map_get(&names, w->d->text + w->d->node[y].v.s.a, w->d->node[y].v.s.b);
            if (e < 0) ok = 0; else x[(uint64_t)e * w->n + r] = (int64_t)v;
            y = wj_next(w->d, v);
        }
        if (!ok) { valid[r] = 0; w->bad[r] = 1; for (uint32_t k = 0; k < nf; k++) x[(uint64_t)k * w->n + r] = -1; }
    }
    for (uint32_t k = 0; k < nf && !rc; k++) { FormRows y = *w; y.node = x + (uint64_t)k * w->n; y.deep++; rc = form_rows(&y, &g[k], &in[k]); }
    for (uint32_t k = 0; k < nf; k++) vu_field_free(&g[k]);
    free(g); free(x); w5map_free(&names);
    if (nm >= 0 && d->node[nm].t == WJ_STR) { o->sname_len = (uint32_t)d->node[nm].v.s.b; o->sname = (const uint8_t *)kdup(w->k, d->text + d->node[nm].v.s.a, o->sname_len); }
    o->kind = W5I_STRUCT; o->field = in; o->nfield = nf;
    form_set(o, w, valid);
    return rc;
}
static int form_rows(const FormRows *w, const VuField *f, W5In *o) {
    memset(o, 0, sizeof *o);
    o->rows = w->n;
    int rc = 0;
    const int nest = !strcmp(f->type, "tree") ? W5I_TREE : !strcmp(f->type, "graph") ? W5I_GRAPH : !strcmp(f->type, "machine") ? W5I_MACHINE : 0;
    if (vu_width(f) >= 0) form_plain(w, f, o);
    else if (nest) {
        const VuField text = {.name = f->name, .name_len = f->name_len, .type = "json", .nullable = 1};
        W5In t;
        form_plain(w, &text, &t);
        rc = w5_nested_json(&t, nest, NULL, 0, o, w->k, w->err, w->errlen);
    } else if (!form_is(f->type) && !form_array(f->type) && strcmp(f->type, "nominal") && strcmp(f->type, "ordinal")) rc = edit_fail(w->err, w->errlen, "'%s': values of type %s cannot be made from JSON", f->name, f->type);
    else {
        WJDoc d; wj_init(&d);
        const char *t = f->form ? f->form : "{}";
        const int64_t form = wj_parse(&d, (const uint8_t *)t, strlen(t));
        if (form < 0) rc = edit_fail(w->err, w->errlen, "'%s': the description of its type is damaged", f->name);
        else if (!strcmp(f->type, "struct")) rc = form_struct(w, f, &d, form, o);
        else if (!strcmp(f->type, "bytes")) rc = form_bytes(w, (uint64_t)vu_get_int(&d, form, "size", 0), o);
        else if (!strcmp(f->type, "complex") || !strcmp(f->type, "fraction")) rc = form_parts(w, f, &d, form, o);
        else if (form_array(f->type)) rc = form_list(w, f, &d, form, o);
        else rc = form_names(w, f, &d, form, o);
        wj_free(&d);
    }
    o->name = (const uint8_t *)kdup(w->k, f->name, f->name_len); o->name_len = f->name_len;
    return rc;
}

/* ---- for the callers: values one after the other in a JSON list, then the column */
/* one more value; p NULL: none. json: p is JSON, else a text that somebody gave for a value of this type */
static void form_add(WJBuf *all, const VuField *f, const uint8_t *p, uint64_t n, int json) {
    vu_s(all, all->n ? "," : "[");
    if (!p) { vu_s(all, "null"); return; }
    if (!json && strcmp(f->type, "struct") && strcmp(f->type, "complex")) { wj_quote(p, n, 0, all); return; }
    WJDoc d; wj_init(&d); d.loose = 1;                               /* '{"x": 1}' given as a text; and nothing that would end the list */
    const int64_t x = wj_parse(&d, p, n);
    if (x < 0 || (d.node[x].t == WJ_NULL && !json)) wj_quote(p, n, 0, all); else wj_dump(&d, (uint64_t)x, 0, all);
    wj_free(&d);
}
/* the list that form_add began -> a column of n rows; frees the list. bad[r]: row r does not fit; NULL: then it is an error */
static int form_done(WJBuf *all, const VuField *f, uint64_t n, uint8_t *bad, W5In *o, W5Keep *k, char *err, size_t errlen) {
    WJDoc d; wj_init(&d); d.loose = 1;
    if (!all->n) vu_s(all, "[");
    vu_s(all, "]");
    const int64_t root = wj_parse(&d, all->p, all->n);
    int rc = root < 0 || d.node[root].t != WJ_ARR || d.node[root].n != n ? edit_fail(err, errlen, "'%s': %s", f->name, root < 0 ? d.err : "not as many values as rows") : 0;
    free(all->p); memset(all, 0, sizeof *all);
    if (!rc) {
        int64_t *x = (int64_t *)edit_xmalloc((size_t)n * 8 + 8);
        uint8_t *no = bad ? bad : (uint8_t *)edit_xcalloc((size_t)n + 1);
        uint64_t at = (uint64_t)root + 1;
        for (uint64_t r = 0; r < n; r++, at = wj_next(&d, at)) x[r] = (int64_t)at;
        FormRows w = {.d = &d, .node = x, .n = n, .bad = no, .k = k, .err = err, .errlen = errlen};
        rc = form_rows(&w, f, o);
        for (uint64_t r = 0; r < n && !rc && !bad; r++) if (no[r]) rc = edit_fail(err, errlen, "'%s', value %llu: this is no value of type %s", f->name, VU_U(r + 1), f->type);
        if (!bad) free(no);
        free(x);
    }
    wj_free(&d);
    return rc;
}
/* another column -> this type, through JSON */
static int form_from(const W5In *c, const VuField *f, uint8_t *bad, W5In *o, W5Keep *k, char *err, size_t errlen) {
    WJBuf all = {0}, t = {0};
    for (uint64_t r = 0; r < c->rows; r++) {
        const uint8_t *p; uint64_t n;
        t.n = 0;
        if (vu_null(c, r)) form_add(&all, f, NULL, 0, 0);
        else if (vu_is_bytes(c) || c->kind == W5I_LABELS || c->kind == W5I_ENUM) { if (vu_cell_text(c, r, &t, &p, &n)) { form_add(&all, f, NULL, 0, 0); bad[r] = 1; } else form_add(&all, f, p ? p : (const uint8_t *)"", n, c->kind == W5I_DOCS && !c->yaml); }
        else if (vu_cell_json(c, r, &t)) { form_add(&all, f, NULL, 0, 0); bad[r] = 1; }
        else form_add(&all, f, t.p, t.n, 1);
    }
    free(t.p);
    return form_done(&all, f, c->rows, bad, o, k, err, errlen);
}

/* for the packages; see vcol.h */
int w5_form_in(const W5In *c, int how, const char *type, const char *form, W5In *o, W5Keep *k, char *err, size_t errlen) {
    if (!type || !form_is(type)) return edit_fail(err, errlen, "'%.*s': '%s' is not struct, enum, bytes, complex or fraction", (int)(c->name_len > 200 ? 200 : c->name_len), c->name, type ? type : "");
    VuField f = {0};
    WJDoc d; wj_init(&d);
    WJBuf b = {0}, all = {0};
    const char *t = form && *form ? form : "{}";
    const int64_t x = wj_parse(&d, (const uint8_t *)t, strlen(t));
    int rc = x < 0 || d.node[x].t != WJ_OBJ ? edit_fail(err, errlen, "'%.*s': what the type consists of is a JSON object", (int)(c->name_len > 200 ? 200 : c->name_len), c->name) : form_check(&d, x, type, &b, 0, err, errlen);
    f.name = vu_dup(c->name, c->name_len); f.name_len = c->name_len; f.nullable = 1;
    snprintf(f.type, sizeof f.type, "%s", type);
    if (!rc) f.form = vu_dup(b.p, (size_t)b.n);
    if (!rc && how == W5F_RAW) {                                      /* the bytes themselves: no JSON in between */
        const uint64_t size = strcmp(type, "bytes") ? UINT64_MAX : (uint64_t)vu_get_int(&d, x, "size", 0);
        if (size == UINT64_MAX) rc = edit_fail(err, errlen, "'%s': only bytes are given as they are", f.name);
        else {
            uint8_t *y = size ? (uint8_t *)kalloc(k, (size_t)(c->rows * size) + 1) : NULL;
            if (y) memset(y, 0, (size_t)(c->rows * size) + 1);
            for (uint64_t r = 0; size && r < c->rows && !rc; r++) {
                const uint64_t a = r ? c->ends[r - 1] : 0;
                if (c->valid && !c->valid[r]) continue;
                if (c->ends[r] - a != size) rc = edit_fail(err, errlen, "'%s', value %llu: %llu bytes, every row has %llu", f.name, VU_U(r + 1), VU_U(c->ends[r] - a), VU_U(size));
                else memcpy(y + r * size, c->bytes + a, (size_t)size);
            }
            *o = *c; o->kind = W5I_BYTES; o->nw = (int)size;
            if (size) { o->values = y; o->bytes = NULL; o->ends = NULL; }
        }
    } else if (!rc) {
        for (uint64_t r = 0; r < c->rows; r++) {
            const uint64_t a = r ? c->ends[r - 1] : 0;
            if (c->valid && !c->valid[r]) form_add(&all, &f, NULL, 0, 0); else form_add(&all, &f, c->ends[r] > a ? c->bytes + a : (const uint8_t *)"", c->ends[r] - a, how == W5F_JSON);
        }
        rc = form_done(&all, &f, c->rows, NULL, o, k, err, errlen);
    }
    vu_field_free(&f); wj_free(&d); free(b.p);
    return rc;
}
char *w5set_form(W5Many *s, uint32_t c) { return form_col(s, c); }
const char *w5_form_kind(uint32_t d) { return d == W5T_STRUCT ? "struct" : d == W5T_ENUM ? "enum" : d == W5T_BYTE || d == W5T_BYTES ? "bytes" : W5T_IS_COMPLEX(d) ? "complex" : W5T_IS_FRACTION(d) ? "fraction" : NULL; }
int w5_enum_in(const W5In *c, const char *form, W5In *o, W5Keep *k, char *err, size_t errlen) {
    uint64_t n = 0;
    for (uint64_t r = 0; r < c->rows; r++) {
        if (c->valid && !c->valid[r]) continue;
        const uint32_t x = c->codes[r];
        if (x >= c->nlevels) return edit_fail(err, errlen, "'%.*s', value %llu: this number has no name", (int)(c->name_len > 200 ? 200 : c->name_len), c->name, VU_U(r + 1));
        n += c->lends[x] - (x ? c->lends[x - 1] : 0);
    }
    if (!form || !*form) { const W5In same = *c; *o = same; o->kind = W5I_ENUM; return 0; }
    W5In t = {.kind = W5I_TEXT, .name = c->name, .name_len = c->name_len, .rows = c->rows, .valid = c->valid};
    uint8_t *p = (uint8_t *)kalloc(k, (size_t)n + 1);
    uint64_t *e = (uint64_t *)kalloc(k, (size_t)c->rows * 8 + 8), at = 0;
    for (uint64_t r = 0; r < c->rows; r++) {
        if (!c->valid || c->valid[r]) { const uint32_t x = c->codes[r]; const uint64_t a = x ? c->lends[x - 1] : 0, l = c->lends[x] - a; if (l) memcpy(p + at, c->lbytes + a, (size_t)l); at += l; }
        e[r] = at;
    }
    t.bytes = p; t.ends = e;
    return w5_form_in(&t, W5F_TEXT, "enum", form, o, k, err, errlen);
}
const char *w5_form_type(uint32_t d) {
    static const char *const forms[] = {"{\"of\":\"f2\"}", "{\"of\":\"f4\"}", "{\"of\":\"f8\"}", "{\"of\":\"i1\"}", "{\"of\":\"i2\"}", "{\"of\":\"i4\"}", "{\"of\":\"i8\"}", "{\"of\":\"u1\"}",
        "{\"of\":\"u2\"}", "{\"of\":\"u4\"}", "{\"of\":\"u8\"}"};
    return d >= 0xA1 && d <= 0xA3 ? forms[d - 0xA1] : d >= 0xA8 && d <= 0xAF ? forms[3 + d - 0xA8] : W5T_IS_FRACTION(d) ? forms[7 + d - 0xB0] : NULL;
}
void w5_complex_in(const W5In *c, const void *pairs, int w, W5In *o, W5Keep *k) {
    W5In *p = (W5In *)kalloc(k, 2 * sizeof *p);
    uint8_t *x = (uint8_t *)kalloc(k, (size_t)c->rows * 2 * (size_t)w + 8), *y = x + c->rows * (uint64_t)w;
    const uint8_t *a = (const uint8_t *)pairs;
    for (uint64_t r = 0; r < c->rows; r++, a += 2 * w) { memcpy(x + r * (uint64_t)w, a, (size_t)w); memcpy(y + r * (uint64_t)w, a + w, (size_t)w); }
    memset(p, 0, 2 * sizeof *p);
    for (int q = 0; q < 2; q++) { p[q].kind = W5I_NUMBERS; p[q].nk = 'f'; p[q].nw = w; p[q].rows = c->rows; p[q].name = (const uint8_t *)(q ? "im" : "re"); p[q].name_len = 2; p[q].values = q ? y : x; }
    const W5In in = {.kind = W5I_COMPLEX, .name = c->name, .name_len = c->name_len, .rows = c->rows, .valid = c->valid, .field = p, .nfield = 2};
    *o = in;
}

/* ---- parts by their names, for commands: place.x, z.re */
/* every part of f with a path from f on ("x", "inner.y"), and its type. each: 1 = enough */
static int form_walk(const VuField *f, const char *path, int (*each)(void *arg, const char *path, const VuField *part), void *arg, int deep) {
    if (!f->form || deep > FORM_DEEP || (strcmp(f->type, "struct") && strcmp(f->type, "complex") && strcmp(f->type, "fraction"))) return 0;
    WJDoc d; wj_init(&d);
    const int64_t form = wj_parse(&d, (const uint8_t *)f->form, strlen(f->form)), l = form < 0 ? -1 : vu_get(&d, form, "fields");
    static const char *const part[2][3] = {{"re", "im", NULL}, {"neg", "num", "den"}};
    const int whole = f->type[0] == 's', frac = f->type[0] == 'f';
    const uint32_t n = whole ? l < 0 ? 0 : d.node[l].n : form < 0 || vu_get(&d, form, "shape") >= 0 || vu_get(&d, form, "dims") >= 0 ? 0 : frac ? 3 : 2;
    uint64_t at = (uint64_t)l + 1;
    int stop = 0;
    for (uint32_t k = 0; k < n && !stop; k++) {
        VuField g = {0};
        char e[8];
        if (whole) { stop = form_field(&d, (int64_t)at, &g, deep, e, sizeof e) ? 1 : 0; at = wj_next(&d, at); }
        else {
            char *of = vu_get_str(&d, form, "of");
            g.name = vu_dup(part[frac][k], strlen(part[frac][k])); g.name_len = (uint32_t)strlen(g.name); g.nullable = 1;
            snprintf(g.type, sizeof g.type, "%s", frac && !k ? "bool" : of ? of : "f8");
            free(of);
        }
        if (!stop) {
            const size_t a = strlen(path);
            char *p = (char *)edit_xmalloc(a + g.name_len + 2);
            memcpy(p, path, a);
            if (a) p[a] = '.';
            memcpy(p + a + (a > 0), g.name, g.name_len + 1ull);
            stop = each(arg, p, &g) || form_walk(&g, p, each, arg, deep + 1);
            free(p);
        }
        vu_field_free(&g);
    }
    wj_free(&d);
    return stop;
}
#undef FORM_DEEP
