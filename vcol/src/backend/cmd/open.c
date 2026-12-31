/* open.c: from a name on the command line to an open table */

#define O_TABLE {'t', "table", CO_TEXT, "[DB.]TABLE", "which table of a file with several"}, {0, "db", CO_TEXT, "NAME", "which database of the file"}
#define O_READ {0, "at", CO_NUM, "VERSION", "the table as it was before this change"}, {0, "untrusted", CO_FLAG, NULL, "a file from somebody else: every byte is checked first, by the reader in Rust"}, \
    {0, "key", CO_TEXT, "FILE", "a public key: the file must be signed with it (with --untrusted)"}, {0, "secret-file", CO_TEXT, "FILE", "the file is encrypted with the secret in FILE"}
#define O_WHERE {'w', "where", CO_TEXT, "CONDITION", "only these rows: \"price >= 10 and state = 'new'\""}
#define O_SORT {0, "sort", CO_TEXT, "A,B", "in the order of these columns: \"name, price desc\""}
#define O_COLS {'c', "columns", CO_TEXT, "A,B", "only these columns"}
#define O_PASSWORD {0, "password", CO_FLAG, NULL, "ask for the password of the key"}, {0, "password-file", CO_TEXT, "FILE", "read the password from FILE, - is standard input"}

static void c_tabs_free(CTabs *t) { for (uint32_t k = 0; k < t->n; k++) free(t->p[k]); free(t->p); memset(t, 0, sizeof *t); }
static void c_tabs_add(CTabs *t, char *p) { t->p = (char **)c_more(t->p, (t->n + 1) * sizeof *t->p); t->p[t->n++] = p; }

static int c_safe_list(const CArgs *a, const char *file, const char *db, W5SafeTable **t, uint32_t *n);
static int c_hides(const char *path) { VslInfo i; char err[256]; return !vsl_info(path, &i, err, sizeof err) && i.level > 1; }      /* its structure is hidden: only its seal says what it is */
/* a plain file with a list of tables */
static int c_lists(const char *p) {
    W5FileTables t; char e[300];
    if (vdb_is(p) == 1 || vu_is_vcol(p) != 1 || w5file_tables(p, &t, e, sizeof e)) return 0;
    const int named = t.named;
    w5file_tables_free(&t);
    return named;
}
static int c_norows;                                                   /* the last table that c_which found has no rows: there is nothing to open */
/* the database and the table that are meant. parts: a list of its partitions, or NULL */
static int c_which(const CArgs *a, const char *file, char **out, CTabs *parts) {
    if (c_in_table(file, out)) return c_opt(a, "table") || c_opt(a, "db") ? c_usage("%s names a table already: leave --table and --db out", file) : CX_OK;
    char err[512] = "", *own = NULL;
    int rc = CX_OK, r;
    *out = NULL; c_norows = 0;
    if (c_ver_which(a, file, out, parts, &rc)) return rc;              /* sales.vcol@dev */
    const char *t = c_opt(a, "table"), *db = c_opt(a, "db"), *p = c_path(file);
    if (c_has(a, "untrusted")) {                                       /* nothing of the file is read before it was judged, or its seal proven, not even the list of its tables */
        if (!t && (db || vdb_is(p) == 1 || c_hides(p))) {
            W5SafeTable *l = NULL;
            uint32_t n = 0;
            WJBuf names = {NULL, 0, 0};
            if ((rc = c_safe_list(a, file, db, &l, &n))) return rc;
            for (uint32_t k = 0; k < n; k++) c_putf(&names, "%s%s.%s", k ? ", " : "", l[k].database, l[k].name);
            if (n == 1) *out = *l[0].name ? vdb_address(p, l[0].database, l[0].name) : c_dup(p, strlen(p));
            else rc = n ? c_say(VU_E_ARG, "%s: which table? --table with one of: %.*s", file, (int)names.n, (const char *)names.p) : c_say(VU_E_NOTFOUND, "%s: there is no table in it", file);
            free(names.p); w5_safe_tables_free(l, n);
            return rc;
        }
        if (!t) { *out = c_dup(p, strlen(p)); return CX_OK; }
        const char *point = db ? NULL : strchr(t, '.');
        if (point) { own = c_dup(t, (size_t)(point - t)); db = own; t = point + 1; }
        *out = vdb_address(p, db ? db : "main", t);
        free(own);
        return CX_OK;
    }
    if (vdb_is(p) != 1) {
        if (c_lists(p)) {
            W5FileTables l;
            if (db && strcmp(db, "main")) return c_say(VU_E_ARG, "%s is no database file: leave --db out", file);
            if (w5file_tables(p, &l, err, sizeof err)) return c_w5(err);
            int64_t hit = !t && l.n == 1 ? 0 : -1;
            WJBuf names = {NULL, 0, 0};
            for (int most = 0; t && most < 2 && hit < 0; most++) {   /* main.sales is the table sales, unless one is called that */
                const char *w = !most ? t : !db && !strncmp(t, "main.", 5) ? t + 5 : NULL;
                for (uint32_t k = 0; w && k < l.n; k++) if (!strcmp(l.t[k].name, w)) hit = k;
            }
            for (uint32_t k = 0; k < l.n; k++) c_putf(&names, "%s%s", k ? ", " : "", l.t[k].name);
            if (hit >= 0) { *out = vdb_address(p, "main", l.t[hit].name); c_norows = !l.t[hit].rows; }
            else rc = t ? c_say(VU_E_NOTFOUND, "%s: there is no table '%s', but: %.*s", file, t, (int)names.n, (const char *)names.p) : c_say(VU_E_ARG, "%s: which table? --table with one of: %.*s", file, (int)names.n, (const char *)names.p);
            free(names.p); w5file_tables_free(&l);
            return rc;
        }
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
    uint8_t m[VCOL_HDR_PREFIX_LEN + 8] = {0};
    FILE *g = v9_fopen(p, "rb"); const size_t gn = g ? fread(m, 1, sizeof m, g) : 0; if (g) fclose(g);
    if (gn >= VCOL_HDR_PREFIX_LEN && vcol_hdr_prefix_ok(m) && m[VCOL_OFF_FLAGS] & VCOL_F_FS) return "file system";
    if (vdb_is(p) == 1) {
        if (vac_is(p)) return "archive";
        char e[300]; Vfs *v = NULL; VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1;      /* one made before 2026-12-30 does not say it in its header */
        if (vfs_open(p, &o, &v, e, sizeof e)) return "database";
        vfs_close(v, e, sizeof e); return "file system";
    }
    if (w5box_is(p) == 1) return "table in several segments";
    if ((v = vu_is_vcol(p)) == 1) return "table";
    FILE *f = v9_fopen(p, "rb");
    if (f) { size_t n = fread(m, 1, sizeof m, f); fclose(f); if (n == sizeof m && !memcmp(m + VCOL_HDR_PREFIX_LEN, "VCOLSEAL", 8)) return "encrypted"; }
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
typedef struct { int untrusted, sealed; uint8_t sec[32]; const char *keys[1]; char *key; const char *seal[8]; uint32_t nseal; char *pw, *set, by[65]; W5SafeOpt o; } CSafe;
static char *c_pw_once;                                               /* one command opens a file several times: its password is asked for once. c_run wipes it */
static int c_safe(const CArgs *a, CSafe *x) {
    const char *secret = c_opt(a, "secret-file"), *key = c_opt(a, "key");
    memset(x, 0, sizeof *x);
    x->untrusted = c_has(a, "untrusted"); x->sealed = secret != NULL;
    if (!x->untrusted && (c_has(a, "seal-trust") || c_has(a, "seal-set"))) return c_usage("--seal-trust and --seal-set belong to --untrusted");
    if (key && !x->untrusted && strcmp(a->cmd->name, "net")) return c_usage("--key belongs to --untrusted. For a signature in a file of its own there is vcol check");
    if ((x->sealed || x->untrusted) && c_has(a, "at")) return c_usage("--at does not go with --untrusted or --secret-file");
    if (secret) { int rc = c_secret(secret, x->sec); if (rc) return rc; x->o.secret = x->sec; }
    if (key) { const char *p = c_path(key); x->key = c_dup(p, strlen(p)); x->keys[0] = x->key; x->o.keys = x->keys; x->o.nkeys = 1; }
    if (c_seal_args && x->untrusted) {                                 /* the reader in Rust checks the seal */
        int rc;
        for (uint32_t k = 0; k < a->nv; k++) {
            if (strcmp(a->v[k].o->name, "seal-key")) continue;
            a->v[k].seen = 1;
            if (x->nseal == 8) return c_usage("at most 8 times --seal-key");
            const char *p = c_path(a->v[k].val);
            x->seal[x->nseal++] = c_dup(p, strlen(p));
        }
        if (!c_pw_once) { c_pw_once = c_password_as(a, "seal-password", "seal-password-file", 0, &rc); if (rc) return rc; }
        x->pw = c_pw_once ? c_dup(c_pw_once, strlen(c_pw_once)) : NULL;
        x->o.seal_keys = x->nseal ? x->seal : NULL; x->o.nseal_keys = x->nseal; x->o.seal_password = x->pw; x->o.sealed_by = x->by;
        x->o.trust_sealed = c_has(a, "seal-trust");
        if (c_opt(a, "seal-set")) { const char *p = c_path(c_opt(a, "seal-set")); x->set = c_dup(p, strlen(p)); x->o.seal_set = x->set; }
    }
    return CX_OK;
}
static void c_safe_done(CSafe *x) { free(x->key); for (uint32_t k = 0; k < x->nseal; k++) free((void *)(uintptr_t)x->seal[k]); c_forget(x->pw); free(x->set); memset(x, 0, sizeof *x); }
static void c_safe_read(CSafe *x, VuReadOpt *r) { r->safe = x->untrusted ? &x->o : NULL; r->secret = x->sealed && !x->untrusted ? x->sec : NULL; }
/* the tables of a file from somebody else, all or those of one database */
static int c_safe_list(const CArgs *a, const char *file, const char *db, W5SafeTable **t, uint32_t *n) {
    char err[512] = "";
    CSafe x;
    int rc = c_safe(a, &x), r = 0;
    *t = NULL; *n = 0;
    if (!rc && (r = w5_safe_tables(c_path(file), &x.o, t, n, err, sizeof err))) rc = c_say(r, "%s", err);
    c_safe_done(&x);
    if (rc || !db) return rc;
    uint32_t m = 0;
    for (uint32_t k = 0; k < *n; k++) {
        const W5SafeTable q = (*t)[k];
        (*t)[k] = (*t)[m];                                            /* so each one is in the list once, whatever stays */
        (*t)[m] = q;
        m += !strcmp(q.database, db);
    }
    for (uint32_t k = m; k < *n; k++) { free((*t)[k].database); free((*t)[k].name); }
    *n = m;
    return m ? CX_OK : c_say(VU_E_NOTFOUND, "%s: there is no database '%s' with tables in it", file, db);
}
static W5Many *c_open(const CArgs *a, const char *address, int *rc) {
    char err[512] = "", fp[65] = "";
    CSafe x;
    W5Many *s;
    if ((*rc = c_safe(a, &x))) { c_safe_done(&x); return NULL; }
    const int secret = x.sealed;
    if (x.untrusted) {
        s = w5set_open_safe(address, &x.o, fp, err, sizeof err);
        if (s && *fp) c_note("signed by %s", fp);
        if (s && *x.by) c_note("sealed by %s", x.by);
    } else if (secret) s = w5set_open_sealed(address, x.sec, 2, err, sizeof err);
    else s = w5set_open_at(address, 2, c_num(a, "at", 0), err, sizeof err);
    c_safe_done(&x);
    if (!s) {
        *rc = c_w5(err);
        if (!secret && !c_has(a, "untrusted") && strstr(err, "bad footer")) { const char *k = c_kind(address); VslInfo q; char e[256]; if (!vsl_info(address, &q, e, sizeof e) && q.level > 1) c_note("%s: --seal-key or --seal-password opens it", q.level == 2 ? "its structure is hidden" : "it is encrypted with a seal inside"); else c_note(k && !strcmp(k, "encrypted") ? "the file is encrypted: --secret-file" : "if the file has a signature inside: --untrusted, with --key"); }
    }
    return s;
}
static int c_keeps(const CArgs *a) { return c_has(a, "keep") | (c_num(a, "keep-days", 0) != 0); }      /* |: both count as asked for */
static W5Write c_write(const CArgs *a, uint64_t *made) {
    W5Write w;
    w5_write_defaults(&w);
    w.versioned = c_keeps(a); w.keep_days = (uint32_t)c_num(a, "keep-days", 0); w.version_label = c_opt(a, "label"); w.lepton = c_has(a, "lepton");
    if (made) { *made = 0; w.version_made = made; }
    return w;
}
/* the conditions as the reader takes them. free(*out) */
static int c_preds(W5Many *s, const CWhere *w, W5Pred **out) {
    *out = (W5Pred *)c_get((w->n + 1) * sizeof **out);
    for (uint32_t k = 0; k < w->n; k++) {
        const VuTest *t = &w->t[k];
        int64_t c = w5set_find_col(s, (const uint8_t *)t->col, (uint32_t)strlen(t->col));
        if (c < 0) { free(*out); *out = NULL; return c_say(VU_E_SCHEMA, "there is no column '%s'", t->col); }
        (*out)[k] = (W5Pred){(uint32_t)c, (uint8_t)t->op, (const uint8_t *)t->val, t->val ? strlen(t->val) : 0, (const uint8_t *)t->val2, t->val2 ? strlen(t->val2) : 0};
    }
    return CX_OK;
}
static int c_cols_of(W5Many *s, const CNames *n, uint32_t **out, uint32_t *nc) {
    *nc = n->n ? n->n : w5set_ncols(s);
    *out = (uint32_t *)c_get((*nc + 1) * sizeof **out);
    for (uint32_t k = 0; k < *nc; k++) {
        int64_t c = n->n ? w5set_find_col(s, (const uint8_t *)n->p[k], (uint32_t)strlen(n->p[k])) : (int64_t)k;
        if (c < 0) { free(*out); *out = NULL; return c_say(VU_E_SCHEMA, "there is no column '%s'", n->p[k]); }
        (*out)[k] = (uint32_t)c;
    }
    return CX_OK;
}
