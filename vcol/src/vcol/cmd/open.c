/* open.c: from a name on the command line to an open table */

#define O_TABLE {'t', "table", CO_TEXT, "[DB.]TABLE", "which table of a database file"}, {0, "db", CO_TEXT, "NAME", "which database of the file"}
#define O_READ {0, "at", CO_NUM, "VERSION", "the table as it was before this change"}, {0, "untrusted", CO_FLAG, NULL, "a file from somebody else: every byte is checked first, by the reader in Rust"}, \
    {0, "key", CO_TEXT, "FILE", "a public key: the file must be signed with it (with --untrusted)"}, {0, "secret-file", CO_TEXT, "FILE", "the file is encrypted with the secret in FILE"}
#define O_WHERE {'w', "where", CO_TEXT, "CONDITION", "only these rows: \"price >= 10 and state = 'new'\""}
#define O_COLS {'c', "columns", CO_TEXT, "A,B", "only these columns"}
#define O_CHANGE {0, "keep", CO_FLAG, NULL, "keep the old values as a version (vcol log, vcol restore)"}, {0, "keep-days", CO_NUM, "N", "the same, but only for N days"}, {0, "label", CO_TEXT, "TEXT", "a text for the version"}
#define O_PASSWORD {0, "password", CO_FLAG, NULL, "ask for the password of the key"}, {0, "password-file", CO_TEXT, "FILE", "read the password from FILE, - is standard input"}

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
static Vdb *c_db(const char *file, int read_only, int *rc) {
    char err[512] = "";
    Vdb *d = NULL;
    VdbOpt o;
    memset(&o, 0, sizeof o);
    o.read_only = read_only; o.keep_days = c_days;
    const char *p = c_path(file);
    int e = vu_exists(p);
    if (e <= 0) { *rc = c_say(e ? e : VU_E_NOTFOUND, "%s: %s", file, e ? "it cannot be read" : "there is no such file"); return NULL; }
    if (!vdb_is(p)) {
        *rc = vu_is_vcol(p) == 1 ? c_say(VU_E_UNSUPPORTED, "%s holds one table and is no database file. vcol init %s makes one of it", file, file) : c_say(VU_E_UNSUPPORTED, "%s is no .vcol file: only those are read here", file);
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
static void c_tabs_free(CTabs *t) { for (uint32_t k = 0; k < t->n; k++) free(t->p[k]); free(t->p); memset(t, 0, sizeof *t); }
static void c_tabs_add(CTabs *t, char *p) { t->p = (char **)c_more(t->p, (t->n + 1) * sizeof *t->p); t->p[t->n++] = p; }

static int c_norows;                                                   /* the last table that c_which found has no rows: there is nothing to open */
/* the database and the table that are meant. parts: a list of its partitions, or NULL */
static int c_which(const CArgs *a, const char *file, char **out, CTabs *parts) {
    const char *t = c_opt(a, "table"), *db = c_opt(a, "db"), *p = c_path(file);
    char err[512] = "", *own = NULL;
    int rc = CX_OK, r;
    *out = NULL; c_norows = 0;
    if (vdb_is(p) != 1) {
        if (t || db) return c_say(VU_E_ARG, "%s holds one table and no databases: leave --table and --db out", file);
        *out = c_dup(p, strlen(p));
        return CX_OK;
    }
    Vdb *d = c_db(file, 1, &rc);
    if (!d) return rc;
    const char *dot = t && !db ? strchr(t, '.') : NULL;
    if (dot) { own = c_dup(t, (size_t)(dot - t)); db = own; t = dot + 1; }
    WJBuf j = {NULL, 0, 0};
    if (db && (r = vdb_use(d, db, err, sizeof err))) rc = c_say(r, "%s", err);
    else if ((r = vdb_tables(d, &j, err, sizeof err))) rc = c_say(r, "%s", err);
    if (!rc) {
        WJDoc w;
        wj_init(&w);
        int64_t x = wj_parse(&w, j.p, j.n), hit = -1;
        uint64_t c = (uint64_t)x + 1, n = x >= 0 ? w.node[x].n : 0;
        WJBuf names = {NULL, 0, 0};
        for (uint64_t k = 0; k < n; k++, c = wj_next(&w, c)) {
            char *m = c_member_text(&w, (int64_t)c, "name");
            c_putf(&names, "%s%s", k ? ", " : "", m ? m : "?");
            if (m && (t ? !strcmp(m, t) : n == 1)) hit = (int64_t)c;
            free(m);
        }
        const char *use = vdb_using(d);
        if (t && hit < 0 && !strchr(t, '#')) rc = c_say(VU_E_NOTFOUND, "%s: there is no table '%s' in database '%s'%s%.*s", file, t, use, n ? ", but: " : "", (int)names.n, n ? (const char *)names.p : "");
        else if (!n && !t) rc = c_say(VU_E_NOTFOUND, "%s: there is no table in database '%s'", file, use);
        else if (hit < 0 && !t) rc = c_say(VU_E_ARG, "%s: which table? --table with one of: %.*s", file, (int)names.n, (const char *)names.p);
        else {
            char *name = hit >= 0 ? c_member_text(&w, hit, "name") : c_dup(t, strlen(t));      /* one that is not in the list can be a partition, a#p1; else the library says it is not there */
            *out = vdb_address(p, use, name);
            c_norows = hit >= 0 && vdb_rows(d, name, err, sizeof err) == 0;
            if (parts && hit >= 0 && c_member_num(&w, hit, "partitions")) {
                WJBuf q = {NULL, 0, 0};
                WJDoc y;
                wj_init(&y);
                if ((r = vdb_parts(d, name, &q, err, sizeof err))) rc = c_say(r, "%s", err);
                else {
                    int64_t z = wj_parse(&y, q.p, q.n);
                    uint64_t e = (uint64_t)z + 1;
                    for (uint64_t k = 0; z >= 0 && k < y.node[z].n; k++, e = wj_next(&y, e)) { char *m = c_member_text(&y, (int64_t)e, "name"); if (m) c_tabs_add(parts, vdb_address(p, use, m)); free(m); }
                }
                wj_free(&y); free(q.p);
            }
            free(name);
        }
        free(names.p); wj_free(&w);
    }
    free(j.p); free(own);
    rc = c_db_close(d, rc);
    if (rc) { free(*out); *out = NULL; if (parts) c_tabs_free(parts); }
    return rc;
}
static int c_table(const CArgs *a, const char *file, char **out) { return c_which(a, file, out, NULL); }
static int c_tables(const CArgs *a, const char *file, CTabs *t) {
    char *one = NULL;
    memset(t, 0, sizeof *t);
    int rc = c_which(a, file, &one, t);
    if (!rc && !t->n) c_tabs_add(t, one); else free(one);
    return rc;
}

static const char *c_kind(const char *p) {
    int v;
    uint8_t m[8] = {0};
    if (vdb_is(p) == 1) return vac_is(p) ? "archive" : "database";
    if (w5box_is(p) == 1) return "table in several segments";
    if ((v = vu_is_vcol(p)) == 1) return "table";
    FILE *f = v9_fopen(p, "rb");
    if (f) { size_t n = fread(m, 1, 8, f); fclose(f); if (n == 8 && !memcmp(m, "VCOLSEAL", 8)) return "encrypted"; }
    return NULL;
}

/* 32 secret bytes: as they are, or as 64 hex digits */
static int c_secret(const char *file, uint8_t out[32]) {
    WJBuf b = {NULL, 0, 0};
    int rc = c_slurp(file, 4096, &b), bad = 1;
    if (!rc) {
        if (b.n == 32) { memcpy(out, b.p, 32); bad = 0; }
        else {
            while (b.n && (b.p[b.n - 1] == '\n' || b.p[b.n - 1] == '\r')) b.n--;
            bad = b.n != 64;
            for (int k = 0; !bad && k < 64; k++) {
                uint8_t c = b.p[k];
                int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (v < 0) bad = 1; else out[k / 2] = (uint8_t)(k & 1 ? out[k / 2] | v : v << 4);
            }
        }
        if (bad) rc = c_say(VU_E_ARG, "%s: a secret has 32 bytes, or 64 hex digits (vcol keygen --secret makes one)", file);
    }
    if (b.p) memset(b.p, 0, (size_t)b.n);
    free(b.p);
    return rc;
}
/* how the files of a call are opened, from --untrusted, --key and --secret-file: every command that reads rows asks here, so none can forget one of them */
typedef struct { int untrusted, sealed; uint8_t sec[32]; const char *keys[1]; char *key; W5SafeOpt o; } CSafe;
static int c_safe(const CArgs *a, CSafe *x) {
    const char *secret = c_opt(a, "secret-file"), *key = c_opt(a, "key");
    memset(x, 0, sizeof *x);
    x->untrusted = c_has(a, "untrusted"); x->sealed = secret != NULL;
    if (key && !x->untrusted) return c_usage("--key belongs to --untrusted. For a signature in a file of its own there is vcol check");
    if ((x->sealed || x->untrusted) && c_has(a, "at")) return c_usage("--at does not go with --untrusted or --secret-file");
    if (secret) { int rc = c_secret(secret, x->sec); if (rc) return rc; x->o.secret = x->sec; }
    if (key) { const char *p = c_path(key); x->key = c_dup(p, strlen(p)); x->keys[0] = x->key; x->o.keys = x->keys; x->o.nkeys = 1; }
    return CX_OK;
}
static void c_safe_done(CSafe *x) { free(x->key); memset(x, 0, sizeof *x); }
static void c_safe_read(CSafe *x, VuReadOpt *r) { r->safe = x->untrusted ? &x->o : NULL; r->secret = x->sealed && !x->untrusted ? x->sec : NULL; }
static W5Many *c_open(const CArgs *a, const char *address, int *rc) {
    char err[512] = "", fp[65] = "";
    CSafe x;
    W5Many *s;
    if ((*rc = c_safe(a, &x))) { c_safe_done(&x); return NULL; }
    const int secret = x.sealed;
    if (x.untrusted) {
        s = w5set_open_safe(address, &x.o, fp, err, sizeof err);
        if (s && *fp) c_note("signed by %s", fp);
    } else if (secret) s = w5set_open_sealed(address, x.sec, 2, err, sizeof err);
    else s = w5set_open_at(address, 2, c_num(a, "at", 0), err, sizeof err);
    c_safe_done(&x);
    if (!s) {
        *rc = c_w5(err);
        if (!secret && !c_has(a, "untrusted") && strstr(err, "bad footer")) { const char *k = c_kind(address); c_note(k && !strcmp(k, "encrypted") ? "the file is encrypted: --secret-file" : "if the file has a signature inside: --untrusted, with --key"); }
    }
    return s;
}
static int c_keeps(const CArgs *a) { return c_has(a, "keep") | (c_num(a, "keep-days", 0) != 0); }      /* |: both count as asked for */
static W5Write c_write(const CArgs *a, uint64_t *made) {
    W5Write w;
    w5_write_defaults(&w);
    w.versioned = c_keeps(a); w.keep_days = (uint32_t)c_num(a, "keep-days", 0); w.version_label = c_opt(a, "label");
    if (made) { *made = 0; w.version_made = made; }
    return w;
}
/* the conditions as the reader takes them. free(*out) */
static int c_preds(W5Many *s, const CWhere *w, W5Pred **out) {
    *out = (W5Pred *)c_get((w->n + 1) * sizeof **out);
    for (uint32_t k = 0; k < w->n; k++) {
        const VuTest *t = &w->t[k];
        int64_t c = w5set_find_name(s, (const uint8_t *)t->col, (uint32_t)strlen(t->col));
        if (c < 0) { free(*out); *out = NULL; return c_say(VU_E_SCHEMA, "there is no column '%s'", t->col); }
        (*out)[k] = (W5Pred){(uint32_t)c, (uint8_t)t->op, (const uint8_t *)t->val, t->val ? strlen(t->val) : 0, (const uint8_t *)t->val2, t->val2 ? strlen(t->val2) : 0};
    }
    return CX_OK;
}
static int c_cols_of(W5Many *s, const CNames *n, uint32_t **out, uint32_t *nc) {
    *nc = n->n ? n->n : w5set_ncols(s);
    *out = (uint32_t *)c_get((*nc + 1) * sizeof **out);
    for (uint32_t k = 0; k < *nc; k++) {
        int64_t c = n->n ? w5set_find_name(s, (const uint8_t *)n->p[k], (uint32_t)strlen(n->p[k])) : (int64_t)k;
        if (c < 0) { free(*out); *out = NULL; return c_say(VU_E_SCHEMA, "there is no column '%s'", n->p[k]); }
        (*out)[k] = (uint32_t)c;
    }
    return CX_OK;
}
