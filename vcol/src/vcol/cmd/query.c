/* query.c: query sql doc key. All of them work on .vcol database files only: the styles are ways to write a command, not connections to anything.
 * What a command means the library decides; the program has no list of them, so a new one works here from the day the library knows it. */

enum { QL_AUTO, QL_SQL, QL_DOC, QL_KEY };
typedef struct {
    const CArgs *a;
    Vdb *d; const char *file;
    int lang, style, form, types, pretty, timing, go_on;               /* go_on: behind an error with the next command */
    VdbRedis *r; VdbRedisConn *rc;                                     /* it has d for itself while it is open */
    char *use;                                                         /* the database that was in use before: the keys use db0, db1 .. */
    VdbCell *par; uint32_t npar;
} CQuery;

/* ---- the end of the SQL command that begins at s: its ';', or the end of the text. whole: 0 when a quote, a comment or the ';' is missing */
static const char *c_sql_end(const char *s, int style, int *whole, int *empty) {
    const char *from = s;
    int depth = 0;
    *whole = 0; *empty = 1;
    while (*s) {
        if (*s == '-' && s[1] == '-') { while (*s && *s != '\n') s++; continue; }
        if (*s == '#' && style == VDB_MYSQL) { while (*s && *s != '\n') s++; continue; }
        if (*s == '/' && s[1] == '*') {
            depth = 1; s += 2;
            while (*s && depth) { if (*s == '*' && s[1] == '/') { depth--; s += 2; } else if (style == VDB_POSTGRES && *s == '/' && s[1] == '*') { depth++; s += 2; } else s++; }
            if (depth) { *whole = -1; *empty = 0; return s; }                      /* the library says what is wrong with it */
            continue;
        }
        if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') { s++; continue; }
        if (*s == ';') { *whole = 1; return s; }
        *empty = 0;
        if (*s == '\'' || *s == '"' || (*s == '`' && style != VDB_POSTGRES) || (*s == '[' && style == VDB_SQLITE)) {
            char q = *s == '[' ? ']' : *s;
            int back = style == VDB_MYSQL && q != '`';
            if (q == '\'' && style == VDB_POSTGRES && s > from) back = (s[-1] == 'e' || s[-1] == 'E') && (s - 1 == from || !js_id(s[-2]));
            for (s++; *s; s++) { if (back && *s == '\\' && s[1]) { s++; continue; } if (*s == q) { if (s[1] == q && q != ']') s++; else break; } }
            if (!*s) { *whole = -1; return s; }
            s++;
            continue;
        }
        if (*s == '$' && style == VDB_POSTGRES) {                      /* $tag$ .. $tag$ */
            const char *t = s + 1;
            while ((*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') || *t == '_' || (t > s + 1 && *t >= '0' && *t <= '9')) t++;
            if (*t == '$') {
                size_t n = (size_t)(t - s) + 1;
                const char *z = t + 1;
                while (*z && strncmp(z, s, n)) z++;
                if (!*z) { *whole = -1; return z; }
                s = z + n;
                continue;
            }
        }
        s++;
    }
    return s;
}
static void c_q_result(CQuery *q, VdbResult *r) {
    uint32_t nc = vdb_result_cols(r);
    uint64_t rows = vdb_result_rows(r);
    const char *says = vdb_result_notice(r);
    if (nc) {
        const char **names = (const char **)c_get((nc + 1) * sizeof *names);
        COut o;
        WJBuf t = {NULL, 0, 0};
        for (uint32_t k = 0; k < nc; k++) names[k] = vdb_result_name(r, k);
        c_out_open(&o, q->form, nc, names);
        for (uint64_t k = 0; k < rows && !c_stop; k++) for (uint32_t c = 0; c < nc; c++) {
            const VdbCell *v = vdb_result_cell(r, k, c);
            switch (v ? v->type : VDB_T_NULL) {
            case VDB_T_NULL: c_out(&o, CT_NULL, NULL, 0); break;
            case VDB_T_BOOL: c_out(&o, CT_BOOL, v->i ? "true" : "false", v->i ? 4 : 5); break;
            case VDB_T_INT: c_outf(&o, CT_NUMBER, "%lld", (long long)v->i); break;
            case VDB_T_FLOAT: t.n = 0; wj_float(v->f, &t); c_out(&o, CT_NUMBER, t.p, t.n); break;
            case VDB_T_DECIMAL: c_out(&o, CT_NUMBER, v->p, v->n); break;
            case VDB_T_BYTES: c_out(&o, CT_BYTES, v->p, v->n); break;
            case VDB_T_JSON: c_out(&o, CT_JSON, v->p, v->n); break;
            default: c_out(&o, CT_TEXT, v->p, v->n);
            }
        }
        c_out_close(&o);
        if (c_tty(c_file ? c_file : stdout)) c_note("(%s)", c_n(rows, "row"));
        free((void *)names); free(t.p);
    } else if (vdb_result_changed(r)) c_note("%s", c_n(vdb_result_changed(r), "row"));
    if (says && *says) c_note("%s", says);
}
static void c_q_timed(const CQuery *q, const struct timespec *t) {
    struct timespec now;
    if (!q->timing) return;
    clock_gettime(CLOCK_MONOTONIC, &now);
    c_note("%.3f ms", (double)(now.tv_sec - t->tv_sec) * 1e3 + (double)(now.tv_nsec - t->tv_nsec) / 1e6);
}
static int c_q_sql(CQuery *q, const char *s) {
    int rc = CX_OK, whole, empty;
    char err[1024];
    while (*s && !c_stop) {
        struct timespec t;
        const char *e = c_sql_end(s, q->style, &whole, &empty);
        if (!empty) {
            char *one = c_dup(s, (size_t)(e - s));                     /* one at a time, so that an error does not hide where the next one begins */
            VdbResult *r = NULL;
            err[0] = 0;
            clock_gettime(CLOCK_MONOTONIC, &t);
            int x = vdb_exec(q->d, q->style, one, q->par, q->npar, NULL, &r, err, sizeof err);
            free(one);
            if (x) { rc = whole < 0 && x == VU_E_CORRUPT ? c_say(VU_E_ARG, "a quote or a comment has no end") : c_say(x, "%s", err); if (!q->go_on || c_stop) return rc; } else { c_q_result(q, r); vdb_result_free(r); c_q_timed(q, &t); }
        }
        s = *e ? e + 1 : e;
    }
    return c_stop && !rc ? c_say(VU_E_OTHER, "stopped") : rc;
}
static int c_q_doc(CQuery *q, const char *s, uint64_t n) {
    CJs j;
    WJBuf cmd = {NULL, 0, 0};
    int rc = CX_OK, k;
    char err[1024];
    memset(&j, 0, sizeof j);
    j.p = s; j.e = s + n;
    while (!c_stop && (k = c_doc_next(&j, vdb_using(q->d) ? vdb_using(q->d) : "main", &cmd))) {
        struct timespec t;
        err[0] = 0;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (k < 0) { rc = c_say(VU_E_ARG, "%s", j.err); break; }       /* where the next one would begin nobody knows */
        if (k == 2) { char *db = c_dup((const char *)cmd.p, (size_t)cmd.n); int r = vdb_use(q->d, db, err, sizeof err); free(db); if (r) rc = c_say(r, "%s", err); }
        else {
            WJBuf b = {NULL, 0, 0};
            int r = vdb_mongo(q->d, (const char *)cmd.p, cmd.n, &b, err, sizeof err);
            if (r < 0) rc = c_say(r, "%s", err);
            else if (c_doc_answer(&b, q->types, q->pretty)) rc = CX_DATA;
            free(b.p);
            c_q_timed(q, &t);
        }
        if (rc && !q->go_on) break;
    }
    free(cmd.p);
    return c_stop && !rc ? c_say(VU_E_OTHER, "stopped") : rc;
}
static int c_q_keys_open(CQuery *q) {
    char err[512] = "";
    if (q->r) return CX_OK;
    VdbRedisOpt o = {VDB_R_EACH, 0};                                   /* every command is a commit: other programs may work on the same keys */
    const char *use = vdb_using(q->d);
    if (use && !q->use) q->use = c_dup(use, strlen(use));
    int r = vdb_redis_open(q->d, &o, &q->r, err, sizeof err);
    if (r) return c_say(r, "%s", err);
    q->rc = vdb_redis_connect(q->r);
    return CX_OK;
}
static int c_q_keys_close(CQuery *q) {
    char err[512] = "";
    if (!q->r) return CX_OK;
    if (q->rc) vdb_redis_leave(q->rc);
    int r = vdb_redis_close(q->r, err, sizeof err);
    if (r) vdb_redis_abandon(q->r);
    q->r = NULL; q->rc = NULL;
    if (q->use) { char e[256]; vdb_use(q->d, q->use, e, sizeof e); free(q->use); q->use = NULL; }      /* not there any more: the next command says so */
    return r ? c_say(r, "%s", err) : CX_OK;
}
static void c_q_mail(CQuery *q) { WJBuf b = {NULL, 0, 0}; if (q->rc && vdb_redis_mail(q->rc, &b)) c_key_answer(&b, q->form); free(b.p); }
static int c_q_key(CQuery *q, uint32_t n, const char *const *w, const uint64_t *len) {
    char err[1024] = "";
    WJBuf b = {NULL, 0, 0};
    struct timespec t;
    int rc = c_q_keys_open(q);
    if (rc) return rc;
    clock_gettime(CLOCK_MONOTONIC, &t);
    int r = vdb_redis(q->rc, n, w, len, &b, err, sizeof err);
    if (r < 0 && !b.n) rc = c_say(r, "%s", err); else if (c_key_answer(&b, q->form)) rc = r < 0 ? c_exit(r) : CX_FAIL;
    free(b.p);
    c_q_mail(q);
    c_q_timed(q, &t);
    return rc;
}
static int c_q_key_line(CQuery *q, const char *line) {
    char **w; uint64_t *l; uint32_t n;
    int rc = CX_OK;
    if (c_key_words(line, &w, &l, &n)) rc = c_say(VU_E_ARG, "a quote has no end"); else if (n && w[0][0] != '#') rc = c_q_key(q, n, (const char *const *)w, l);
    for (uint32_t k = 0; k < n; k++) free(w[k]);
    free(w); free(l);
    return rc;
}
static int c_q_text(CQuery *q, const char *s, uint64_t n) {            /* commands of the language of q */
    if (strlen(s) != n) return c_say(VU_E_ARG, "commands cannot hold a zero byte");
    if (q->lang != QL_KEY) { int rc = c_q_keys_close(q); return rc ? rc : q->lang == QL_DOC ? c_q_doc(q, s, n) : c_q_sql(q, s); }
    int rc = CX_OK;
    while (*s && !c_stop) {                                            /* one in a line */
        size_t l = strcspn(s, "\n");
        char *one = c_dup(s, l);
        int r = c_q_key_line(q, one);
        free(one);
        if (r) { rc = r; if (!q->go_on) break; }
        s += l + (s[l] != 0);
    }
    return rc;
}
/* SQL, or documents? Keys have to be asked for: SET and GET could be anything */
static int c_q_guess(const char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    return *s == '{' || !strncmp(s, "db.", 3) || !strncmp(s, "db[", 3) || !strncmp(s, "show dbs", 8) || !strncmp(s, "show collections", 16) ? QL_DOC : QL_SQL;
}
/* -p 42  -p 1.5  -p Ann  -p text:42  -p null:  -p true  -p json:{..}  -p date:2026-12-24  -p decimal:9.99  -p int:, float: */
static int c_q_params(const CArgs *a, CQuery *q) {
    static const struct { const char *name; int type; } kinds[] = {{"text:", VDB_T_TEXT}, {"json:", VDB_T_JSON}, {"date:", VDB_T_DATE}, {"decimal:", VDB_T_DECIMAL}, {"int:", VDB_T_INT}, {"float:", VDB_T_FLOAT}, {"null:", VDB_T_NULL}};
    for (uint32_t k = 0; k < a->nv; k++) {
        if (strcmp(a->v[k].o->name, "param")) continue;
        const char *s = a->v[k].val;
        char *end = NULL;
        int type = -1;
        VdbCell c;
        memset(&c, 0, sizeof c);
        for (size_t z = 0; z < sizeof kinds / sizeof *kinds; z++) if (!strncmp(s, kinds[z].name, strlen(kinds[z].name))) { type = kinds[z].type; s += strlen(kinds[z].name); break; }
        if (type < 0 && (!strcmp(s, "true") || !strcmp(s, "false"))) { type = VDB_T_BOOL; c.i = *s == 't'; }
        const char *digit = *s == '-' ? s + 1 : s;
        if (type == VDB_T_INT || (type < 0 && *digit >= '0' && *digit <= '9')) {
            errno = 0;
            c.i = strtoll(s, &end, 10);
            if (!errno && end != s && !*end) type = VDB_T_INT; else if (type == VDB_T_INT) return c_usage("--param: '%s' is no whole number", s);
        }
        if (type == VDB_T_FLOAT || (type < 0 && *digit >= '0' && *digit <= '9')) {
            c.i = 0; c.f = strtod(s, &end);
            if (end != s && !*end) type = VDB_T_FLOAT; else if (type == VDB_T_FLOAT) return c_usage("--param: '%s' is no number", s);
        }
        if (type < 0) type = VDB_T_TEXT;
        c.type = type;
        if (type != VDB_T_INT && type != VDB_T_FLOAT && type != VDB_T_BOOL && type != VDB_T_NULL) { c.p = s; c.n = strlen(s); }
        q->par = (VdbCell *)c_more(q->par, (q->npar + 1) * sizeof *q->par); q->par[q->npar++] = c;
    }
    return CX_OK;
}
static int c_q_style(const char *s, int *out) {
    int k = !s ? VDB_POSTGRES : c_dump_kind(s);
    if (k < VDB_POSTGRES || k > VDB_SQLITE) return c_usage("--style %s: postgres, mysql or sqlite. It is only the way the SQL is written", s);
    *out = k;
    return CX_OK;
}
static int c_q_open(CQuery *q, const CArgs *a, const char *file, int lang) {
    char err[512] = "";
    int rc, r;
    memset(q, 0, sizeof *q);
    q->a = a; q->file = file; q->lang = lang; q->form = c_form(a); q->go_on = c_has(a, "keep-going"); q->types = c_has(a, "types"); q->pretty = c_has(a, "pretty"); q->timing = c_has(a, "time");
    if ((rc = c_q_style(c_opt(a, "style"), &q->style)) || (rc = c_q_params(a, q))) { free(q->par); return rc; }
    if (!(q->d = c_db(file, c_has(a, "read-only"), &rc))) { free(q->par); return rc; }
    vdb_limits(q->d, c_num(a, "memory", 0), &c_stop);
    if (c_opt(a, "db") && (r = vdb_use(q->d, c_opt(a, "db"), err, sizeof err))) { rc = c_say(r, "%s", err); free(q->par); return c_db_close(q->d, rc); }
    c_stoppable = 1;
    return CX_OK;
}
static int c_q_close(CQuery *q, int rc) {
    int r = c_q_keys_close(q);
    c_stoppable = 0;
    free(q->par);
    return c_db_close(q->d, rc ? rc : r);
}
static int c_q_run(CArgs *a, int lang) {
    CQuery q;
    WJBuf text = {NULL, 0, 0};
    char err[512] = "";
    const char *file = c_opt(a, "file");
    int rc, r, words = lang == QL_KEY && a->n > 1;
    if (file && a->n > 1) return c_usage("a command, or --file: not both");
    if (!words) {
        if (a->n > 2) return c_usage("the command has to be one argument: put it into quotes, or use --file (- is standard input)");
        if (a->n == 2 && strcmp(a->pos[1], "-")) c_put(&text, a->pos[1]);
        else {
            if (!file && a->n < 2 && c_tty(stdin)) return c_usage("a command, --file FILE, or vcol shell %s", a->pos[0]);
            if ((rc = c_slurp(file ? file : "-", 1ull << 30, &text))) { free(text.p); return rc; }
        }
        wjb_put(&text, "", 1); text.n--;                               /* ends with a zero */
        if (text.n >= 3 && !memcmp(text.p, "\xEF\xBB\xBF", 3)) memset(text.p, ' ', 3);      /* PowerShell writes a mark before UTF-8 */
        if (text.n >= 2 && ((text.p[0] == 0xFF && text.p[1] == 0xFE) || (text.p[0] == 0xFE && text.p[1] == 0xFF))) { free(text.p); return c_usage("the text is UTF-16, as older PowerShell writes it: save it as UTF-8 (Out-File -Encoding utf8)"); }
        if (lang == QL_AUTO) lang = c_q_guess((const char *)text.p);
    }
    if ((rc = c_q_open(&q, a, a->pos[0], lang))) { free(text.p); return rc; }
    int tx = c_has(a, "tx");
    if (q.npar && lang != QL_SQL) rc = c_usage("--param is for SQL");
    else if (tx && lang == QL_KEY) rc = c_usage("--tx is for SQL and documents; keys have MULTI and EXEC");
    else if (tx && q.go_on) rc = c_usage("--tx means all or nothing, so it does not go with --keep-going");
    else if (tx && (r = vdb_begin(q.d, 1, err, sizeof err))) rc = c_say(r, "%s", err);
    else {
        if (words) {
            uint32_t n = a->n - 1;
            const char **w = (const char **)c_get((n + 1) * sizeof *w);
            uint64_t *l = (uint64_t *)c_get((n + 1) * sizeof *l);
            for (uint32_t k = 0; k < n; k++) { w[k] = a->pos[k + 1]; l[k] = strlen(w[k]); }
            if (c_has(a, "stdin")) { if (!(rc = c_slurp("-", 512ull << 20, &text))) { w[n] = (const char *)text.p; l[n] = text.n; if (!w[n]) w[n] = ""; n++; } }
            if (!rc) rc = c_q_key(&q, n, w, l);
            free((void *)w); free(l);
        } else rc = c_q_text(&q, (const char *)text.p, text.n);
        if (tx && !rc && (r = vdb_commit(q.d, err, sizeof err))) rc = c_say(r, "%s", err);
        if (tx && rc) c_note("nothing was changed: --tx");             /* closing rolls back */
    }
    free(text.p);
    return c_q_close(&q, rc);
}
static int c_query(CArgs *a) { return c_q_run(a, QL_AUTO); }
static int c_sql(CArgs *a) { return c_q_run(a, QL_SQL); }
static int c_doc(CArgs *a) { return c_q_run(a, QL_DOC); }
static int c_key(CArgs *a) { return c_q_run(a, QL_KEY); }
