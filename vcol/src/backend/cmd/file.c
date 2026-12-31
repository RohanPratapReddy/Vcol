/* file.c: the JSON that the library gives, opening a database file, and the columns of a table */

/* ---- JSON that the library gives */
static int64_t c_member(const WJDoc *d, int64_t o, const char *key) {
    if (o < 0 || d->node[o].t != WJ_OBJ) return -1;
    uint64_t *k = NULL, *v = NULL;
    int64_t r = -1;
    uint32_t n = wj_items(d, (uint64_t)o, &k, &v);
    size_t l = strlen(key);
    for (uint32_t q = 0; q < n; q++) { const WJNode *a = &d->node[k[q]]; if (a->v.s.b == l && !memcmp(d->text + a->v.s.a, key, l)) r = (int64_t)v[q]; }
    free(k); free(v);
    return r;
}
static char *c_member_text(const WJDoc *d, int64_t o, const char *key) { int64_t x = c_member(d, o, key); return x >= 0 && d->node[x].t == WJ_STR ? c_dup((const char *)d->text + d->node[x].v.s.a, (size_t)d->node[x].v.s.b) : NULL; }
static char *c_node_text(const WJDoc *d, int64_t x) { return x >= 0 && d->node[x].t == WJ_STR ? c_dup((const char *)d->text + d->node[x].v.s.a, (size_t)d->node[x].v.s.b) : c_dup("", 0); }
static uint64_t c_member_num(const WJDoc *d, int64_t o, const char *key) { int64_t x = c_member(d, o, key); return x >= 0 && d->node[x].t == WJ_INT && d->node[x].v.i > 0 ? (uint64_t)d->node[x].v.i : 0; }
static void c_out_node(COut *o, const WJDoc *d, int64_t x) {
    if (x < 0 || d->node[x].t == WJ_NULL) { c_out(o, CT_NULL, NULL, 0); return; }
    if (d->node[x].t == WJ_STR) { c_out(o, CT_TEXT, d->text + d->node[x].v.s.a, d->node[x].v.s.b); return; }
    WJBuf b = {NULL, 0, 0};
    wj_dump(d, (uint64_t)x, 0, &b);
    c_out_json(o, (const char *)b.p, b.n);
    free(b.p);
}
/* an array of objects, their members `keys` as columns. inside: the member that holds the array, NULL: it is the whole text -> how many */
static uint64_t c_list(int form, const WJBuf *j, const char *inside, const char *const *keys) {
    WJDoc d;
    COut o;
    uint32_t nc = 0;
    wj_init(&d);
    int64_t x = j->n ? wj_parse(&d, j->p, j->n) : -1;
    uint64_t n = 0;
    if (x >= 0 && inside) x = c_member(&d, x, inside);
    while (keys[nc]) nc++;
    if (x >= 0 && d.node[x].t == WJ_ARR) {
        c_out_open(&o, form, nc, keys);
        uint64_t c = (uint64_t)x + 1;
        n = d.node[x].n;
        for (uint64_t k = 0; k < n; k++, c = wj_next(&d, c)) for (uint32_t q = 0; q < nc; q++) c_out_node(&o, &d, c_member(&d, (int64_t)c, keys[q]));
        c_out_close(&o);
    }
    wj_free(&d);
    return n;
}
static void c_json_line(const WJBuf *b) {                              /* one JSON text of the library, as it is */
    FILE *f = c_file ? c_file : stdout;
    if (c_tty(f)) { WJBuf t = {NULL, 0, 0}; c_clean(b->p, b->n, 0, &t); fwrite(t.p, 1, (size_t)t.n, f); free(t.p); } else fwrite(b->p, 1, (size_t)b->n, f);
    fputc('\n', f);
}

/* ---- database files */
static uint32_t c_days;                                               /* --keep-days of a command with SQL or documents: for the handle */
static const char *c_beside(const char *file) {                       /* shop.qvcol: its data is in shop.vcol */
    const size_t n = strlen(file); if (n < 7 || (strcmp(file + n - 6, ".qvcol") && strcmp(file + n - 6, ".dvcol") && strcmp(file + n - 6, ".avcol") && strcmp(file + n - 6, ".vvcol") && strcmp(file + n - 6, ".fvcol"))) return file;
    char *p = c_dup(file, n); strcpy(p + n - 6, ".vcol"); return p;  /* until the program ends */
}
static Vdb *c_db(const char *file, int read_only, int *rc) {
    file = c_beside(file);
    char err[512] = "";
    Vdb *d = NULL;
    VdbOpt o;
    memset(&o, 0, sizeof o);
    o.read_only = read_only; o.keep_days = c_days;
    const char *p = c_path(file);
    int e = vu_exists(p);
    if (e <= 0) { *rc = c_say(e ? e : VU_E_NOTFOUND, "%s: %s", file, e ? "it cannot be read" : "there is no such file"); return NULL; }
    if (!vdb_is(p) && vu_is_vcol(p) != 1) {                          /* in this order: the first one waits for a change that is being written */
        *rc = c_say(VU_E_UNSUPPORTED, "%s is no .vcol file: only those are read here", file);
        return NULL;
    }
    int r = vdb_open(p, &o, &d, err, sizeof err);
    if (r) { *rc = c_say(r, "%s", err); return NULL; }
    vdb_limits(d, 0, &c_stop);
    *rc = CX_OK;
    return d;
}
static int c_db_close(Vdb *d, int rc) {
    char err[512] = "";
    int r = d ? vdb_close(d, err, sizeof err) : 0;
    return rc || !r ? rc : c_say(r, "%s", err);
}

/* ---- the columns of a table */
/* a type that has a form: struct(x f8, y f8), enum(open, paid), complex(f4), fraction(u8), bytes(16) */
static void c_type_text(const char *type, const char *form, size_t n, int deep, WJBuf *o) {
    WJDoc d;
    wj_init(&d);
    const int64_t m = wj_parse(&d, (const uint8_t *)form, n);
#define NODE_TEXT(at) (const char *)d.text + d.node[at].v.s.a, (size_t)d.node[at].v.s.b
    c_put(o, type);
    const int64_t l = m < 0 || d.node[m].t != WJ_OBJ ? -1 : !strcmp(type, "struct") ? c_member(&d, m, "fields") : !strcmp(type, "enum") ? c_member(&d, m, "names") : -1;
    if (l >= 0 && d.node[l].t == WJ_ARR && deep < 64) {
        uint64_t at = (uint64_t)l + 1;
        c_put(o, "(");
        for (uint32_t k = 0; k < d.node[l].n; k++, at = wj_next(&d, at)) {
            if (k) c_put(o, ", ");
            if (k == 12 && d.node[l].n > 15) { c_putf(o, "and %u more", d.node[l].n - 12); break; }
            if (d.node[at].t == WJ_STR) { wjb_put(o, NODE_TEXT(at)); continue; }
            const int64_t a = c_member(&d, (int64_t)at, "name"), t = c_member(&d, (int64_t)at, "type");
            if (a < 0 || t < 0 || d.node[a].t != WJ_STR || d.node[t].t != WJ_STR) continue;
            wjb_put(o, NODE_TEXT(a)); c_put(o, " ");
            WJBuf in = {NULL, 0, 0};
            char *name = c_dup(NODE_TEXT(t));
            wj_dump(&d, at, 1, &in);
            c_type_text(name, (const char *)in.p, (size_t)in.n, deep + 1, o);
            free(name); free(in.p);
        }
        c_put(o, ")");
    } else if (m >= 0 && d.node[m].t == WJ_OBJ) {
        const int64_t of = c_member(&d, m, "of"), size = c_member(&d, m, "size"), shape = c_member(&d, m, "shape");
        if (of >= 0 && d.node[of].t == WJ_STR) {
            c_put(o, "("); wjb_put(o, NODE_TEXT(of));
            for (uint32_t k = 0; shape >= 0 && d.node[shape].t == WJ_ARR && k < d.node[shape].n; k++) c_putf(o, "%s%lld", k ? "x" : ", ", (long long)d.node[(uint64_t)shape + 1 + k].v.i);
            c_put(o, ")");
        } else if (size >= 0 && d.node[size].t == WJ_INT) c_putf(o, "(%lld)", (long long)d.node[size].v.i);
    }
#undef NODE_TEXT
    wj_free(&d);
}
static int c_schema_show(int form, const char *address, int personal) {
    static const char *const names[] = {"column", "type", "nulls", "personal"}, *const unit[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
    char err[512] = "";
    VuSchema s;
    COut o;
    memset(&s, 0, sizeof s);
    int r = vu_schema_read(address, &s, err, sizeof err);
    if (r) return c_say(r, "%s", err);
    if (personal) {                                                    /* guessed from the name and some values */
        VuBatch b;
        VuReadOpt ro;
        memset(&ro, 0, sizeof ro);
        if ((r = vu_peek(address, VU_SAMPLE, 200, 1, &ro, &b, err, sizeof err))) { vu_schema_free(&s); return c_say(r, "%s", err); }
        vu_schema_tag(&s, &b);
        vu_batch_free(&b);
    }
    c_out_open(&o, form, personal ? 4 : 3, names);
    for (uint32_t k = 0; k < s.n; k++) {
        const VuField *f = &s.f[k];
        c_out(&o, CT_TEXT, f->name, f->name_len);
        if (!strcmp(f->type, "datetime")) c_outf(&o, CT_TEXT, "datetime(%s)", f->unit >= 0 && f->unit < 10 ? unit[f->unit] : "?");
        else if (!strcmp(f->type, "decimal")) c_outf(&o, CT_TEXT, "decimal(%d)", f->places);
        else if (f->form) { WJBuf t = {NULL, 0, 0}; c_type_text(f->type, f->form, strlen(f->form), 0, &t); c_out(&o, CT_TEXT, t.p, t.n); free(t.p); }
        else c_out(&o, CT_TEXT, f->type, strlen(f->type));
        c_out(&o, CT_BOOL, f->nullable ? "true" : "false", f->nullable ? 4 : 5);
        if (personal && f->pii) { const char *p = vu_pii_name(f->pii); c_out(&o, CT_TEXT, p, strlen(p)); } else if (personal) c_out(&o, CT_NULL, NULL, 0);
    }
    c_out_close(&o);
    vu_schema_free(&s);
    return CX_OK;
}
