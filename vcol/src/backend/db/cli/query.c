/* query.c: query sql doc key, on .vcol database files. What a command means the library decides; the program has no list of them, so a new one works here from the day the library knows it. */

enum { QL_AUTO, QL_SQL, QL_DOC, QL_KEY };
typedef struct {
    const CArgs *a;
    Vdb *d; const char *file;
    int lang, form, types, pretty, timing, go_on, own /* a step of somebody's own command runs */;               /* go_on: behind an error with the next command */
    VdbKeys *r; VdbKeyConn *rc;                                     /* it has d for itself while it is open */
    char *use;                                                         /* the database that was in use before: the keys use db0, db1 .. */
    VdbCell *par; uint32_t npar;
    long at, begun, from, good;                                        /* the number of the command that runs; the one that opened the transaction, 0: none is open; --from; --for-good */
    int opts; uint32_t days;                                           /* opts: a whole text runs (c_q_run), so these count; days: --keep-days */
    int failed;
    long first;                                                        /* keys: the database to begin with (--db 3 or db3) */
} CQuery;

/* ---- the end of the SQL command that begins at s: its ';', or the end of the text. whole: 0 when the ';' is missing, -1 a quote or a comment has no end. The rules are those of
 * sq_next in db/sql/sql.c: -- and comments inside comments, '..', E'..' with \\, ".." and `..`, $tag$ .. $tag$. A function, a procedure and a trigger go on to the END of their BEGIN */
typedef struct { int n, prog, deep, start; char last[12]; } CBlock;     /* words read, is it a program, blocks open, may a statement begin here */
static void c_block_word(CBlock *b, const char *s, size_t n) {
    char w[12] = ""; if (n < sizeof w) for (size_t k = 0; k < n; k++) w[k] = (char)(s[k] >= 'A' && s[k] <= 'Z' ? s[k] | 32 : s[k]);
    const int at = b->n++, start = b->start, end = !strcmp(b->last, "end"); b->start = 0;
    if (!at && strcmp(w, "create")) b->prog = -1;
    else if (at && !b->prog && strcmp(w, "or") && strcmp(w, "replace")) b->prog = !strcmp(w, "function") || !strcmp(w, "procedure") || !strcmp(w, "trigger") ? 1 : -1;
    if (b->prog > 0) {
        if (!strcmp(w, "begin") || (!end && (!strcmp(w, "case") || !strcmp(w, "loop") || (start && !strcmp(w, "if"))))) b->deep++; else if (!strcmp(w, "end")) b->deep--;
        b->start = !strcmp(w, "begin") || !strcmp(w, "then") || !strcmp(w, "else") || !strcmp(w, "loop");
    }
    strcpy(b->last, w);
}
/* does a document command begin here: {..}, db.x.find(..)? */
static int c_q_isdoc(const char *s) {
    for (;;) {
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        if (*s == '-' && s[1] == '-') while (*s && *s != '\n') s++; else break;
    }
    return *s == '{' || !strncmp(s, "db.", 3) || !strncmp(s, "db[", 3) || !strncmp(s, "show dbs", 8) || !strncmp(s, "show collections", 16);
}
static const char *c_sql_end(const char *s, int *whole, int *empty) {
    const char *from = s; CBlock b; memset(&b, 0, sizeof b);
    const int doc = c_q_isdoc(s);                                     /* their texts have \\ */
    *whole = 0; *empty = 1;
    while (*s) {
        if (*s == '-' && s[1] == '-') { while (*s && *s != '\n') s++; continue; }
        if (*s == '/' && s[1] == '*') {
            int depth = 1;
            s += 2;
            while (*s && depth) if (*s == '*' && s[1] == '/') { depth--; s += 2; } else if (*s == '/' && s[1] == '*') { depth++; s += 2; } else s++;
            if (depth) { *whole = -1; *empty = 0; return s; }                      /* the library says what is wrong with it */
            continue;
        }
        if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') { s++; continue; }
        if (*s == ';') { if (b.deep > 0) { s++; b.start = 1; b.last[0] = 0; continue; } *whole = 1; return s; }
        *empty = 0;
        if (*s == '\'' || *s == '"' || *s == '`') {
            const char q = *s;
            const int back = doc || (q == '\'' && s > from && (s[-1] | 32) == 'e' && (s - 1 == from || !js_id(s[-2])));
            for (s++; *s; s++) { if (back && *s == '\\' && s[1]) { s++; continue; } if (*s == q) { if (s[1] == q) s++; else break; } }
            if (!*s) { *whole = -1; return s; }
            s++;
            continue;
        }
        if (js_id(*s) && *s != '$') { const char *w = s; if (from == s || !js_id(s[-1])) { while (js_id(s[1]) && s[1] != '\'') s++; if (w == from || w[-1] != '.') c_block_word(&b, w, (size_t)(s - w) + 1); } s++; continue; }      /* a$b$c is one name */
        if (*s == '$') {
            const char *t = s + 1;
            if (*t < '0' || *t > '9') while (js_id(*t) && *t != '$') t++;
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
/* a text of several commands: may the next one run? one: its first word tells whether it only says where the others work */
static int c_q_turn(CQuery *q, int always) {
    if (q->own) return 1;                                              /* a command of somebody's own counts as one */
    q->at++;
    if (!vdb_open_change(q->d)) q->begun = 0;
    if (q->opts && q->good) vdb_keep_days(q->d, q->at == q->good ? 0 : q->days, 1);
    return q->at >= q->from || always;
}
static void c_q_ran(CQuery *q) { if (!q->begun && vdb_open_change(q->d)) q->begun = q->at; }
/* the first command that failed, and where to go on. more: others stand behind it */
static void c_q_failed(CQuery *q, int more) {
    if (!q->opts || q->go_on || q->failed) return;
    q->failed = 1;
    if (q->at < 2 && !more) return;
    const long on = q->begun ? q->begun : q->at, first = q->from > 1 ? q->from : 1;
    if (c_has(q->a, "tx") || on <= first) c_note("command %ld failed, nothing of the others was done%s", q->at, first > 1 ? " now" : "");
    else c_note("command %ld failed. %s %ld %s done: --from %ld goes on there", q->at, on - 1 > first ? "Those up to number" : "Number", on - 1, on - 1 > first ? "are" : "is", on);
}
static int c_q_is_use(const char *s) {                               /* USE name: it runs also when the commands around it are left out */
    for (;;) {
        s += strspn(s, " \t\r\n");
        if (*s == '-' && s[1] == '-') s += strcspn(s, "\n");
        else if (*s == '/' && s[1] == '*') { const char *e = strstr(s, "*/"); if (!e) return 0; s = e + 2; }
        else break;
    }
    return (s[0] | 32) == 'u' && (s[1] | 32) == 's' && (s[2] | 32) == 'e' && (s[3] == ' ' || s[3] == '\t' || s[3] == '\n' || s[3] == '\r');
}
static int c_q_doc(CQuery *q, const char *s, uint64_t n);
static int c_q_typed(CQuery *q, int lang, const char *s, int *rc);
static int c_q_sql(CQuery *q, const char *s) {                       /* SQL, and between it documents, keys and commands for the cluster */
    int rc = CX_OK, whole, empty;
    char err[1024];
    const char *const text = s; const double all = (double)strlen(s) + 1;
    while (*s && !c_stop) {
        struct timespec t;
        const char *e = c_sql_end(s, &whole, &empty);
        c_slice((double)(s - text) / all, (double)(e + 1 - text) / all);
        if (!empty) {
            char *one = c_dup(s, (size_t)(e - s));                     /* one at a time, so that an error does not hide where the next one begins */
            VdbResult *r = NULL;
            int x;
            if (c_q_typed(q, QL_SQL, one, &x) || c_q_typed(q, QL_DOC, one, &x)) {
                free(one);
                if (x) { rc = x; if (!q->go_on || c_stop) { c_q_failed(q, *e && e[1 + strspn(e + 1, " \t\r\n;")]); return rc; } }
                s = *e ? e + 1 : e; continue;
            }
            if (c_q_isdoc(one)) {
                const char *w = one; while (*w != '{' && strncmp(w, "db", 2) && strncmp(w, "show", 4)) w += *w == '-' ? strcspn(w, "\n") : 1;      /* behind the comments */
                x = c_q_doc(q, w, strlen(w)); free(one);
                if (x) { rc = x; if (!q->go_on || c_stop) { c_q_failed(q, *e && e[1 + strspn(e + 1, " \t\r\n;")]); return rc; } }
                s = *e ? e + 1 : e; continue;
            }
            if (!c_q_turn(q, c_q_is_use(one))) { free(one); s = *e ? e + 1 : e; continue; }
            err[0] = 0;
            clock_gettime(CLOCK_MONOTONIC, &t);
            x = vdb_exec(q->d, one, q->par, q->npar, NULL, &r, err, sizeof err);
            free(one);
            if (!x) c_q_ran(q);
            if (x) { rc = whole < 0 && x == VU_E_CORRUPT ? c_say(VU_E_ARG, "a quote or a comment has no end") : c_say(x, "%s", err); if (!q->go_on || c_stop) { c_q_failed(q, *e && e[1 + strspn(e + 1, " \t\r\n;")]); return rc; } } else { c_q_result(q, r); vdb_result_free(r); c_q_timed(q, &t); }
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
    if (c_q_typed(q, QL_DOC, s, &rc)) return rc;
    memset(&j, 0, sizeof j);
    j.p = s; j.e = s + n;
    while (!c_stop && (k = c_doc_next(&j, vdb_using(q->d) ? vdb_using(q->d) : "main", &cmd))) {
        struct timespec t;
        err[0] = 0;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (k > 0 && !c_q_turn(q, k == 2)) continue;
        if (k < 0) { q->at++; rc = c_say(VU_E_ARG, "%s", j.err); break; }       /* where the next one would begin nobody knows */
        if (k == 2) { char *db = c_dup((const char *)cmd.p, (size_t)cmd.n); int r = vdb_use(q->d, db, err, sizeof err); free(db); if (r) rc = c_say(r, "%s", err); }
        else {
            WJBuf b = {NULL, 0, 0};
            int r = vdb_doc(q->d, (const char *)cmd.p, cmd.n, &b, err, sizeof err);
            if (r >= 0) c_q_ran(q);
            if (r < 0) rc = c_say(r, "%s", err);
            else if (c_doc_answer(&b, q->types, q->pretty, q->form)) rc = CX_DATA;
            free(b.p);
            c_q_timed(q, &t);
        }
        if (rc && !q->go_on && !(j.loose && k == 1)) break;
        if (rc && !q->go_on && j.at >= j.nmore) break;                 /* the end of a bulkWrite with ordered: false */
    }
    if (rc && q->lang == QL_DOC) { while (j.p < j.e && (*j.p == ' ' || *j.p == '\n' || *j.p == '\r' || *j.p == '\t' || *j.p == ';')) j.p++; c_q_failed(q, j.p < j.e); }
    js_done(&j);
    free(cmd.p);
    return c_stop && !rc ? c_say(VU_E_OTHER, "stopped") : rc;
}
static int c_q_keys_open(CQuery *q) {
    char err[512] = "";
    if (q->r) return CX_OK;
    VdbKeyOpt o = {VDB_R_EACH, 0};                                   /* every command is a commit: other programs may work on the same keys */
    const char *use = vdb_using(q->d);
    if (use && !q->use) q->use = c_dup(use, strlen(use));
    int r = vdb_key_open(q->d, &o, &q->r, err, sizeof err);
    if (r) return c_say(r, "%s", err);
    q->rc = vdb_key_connect(q->r);
    if (q->first) {
        char no[24];
        uint64_t l[2] = {6, (uint64_t)snprintf(no, sizeof no, "%ld", q->first)};
        const char *w[2] = {"SELECT", no};
        WJBuf b = {NULL, 0, 0};
        r = vdb_key(q->rc, 2, w, l, &b, err, sizeof err);
        if (r < 0 || (b.n && b.p[0] == '-')) r = c_say(r < 0 ? r : VU_E_ARG, "%s", *err ? err : "there is no such database");
        free(b.p);
        return r > 0 ? r : CX_OK;
    }
    return CX_OK;
}
static int c_q_keys_close(CQuery *q) {
    char err[512] = "";
    if (!q->r) return CX_OK;
    if (q->rc) vdb_key_leave(q->rc);
    int r = vdb_key_close(q->r, err, sizeof err);
    if (r) vdb_key_abandon(q->r);
    q->r = NULL; q->rc = NULL;
    if (q->use) { char e[256]; vdb_use(q->d, q->use, e, sizeof e); free(q->use); q->use = NULL; }      /* not there any more: the next command says so */
    return r ? c_say(r, "%s", err) : CX_OK;
}
static void c_q_mail(CQuery *q) { WJBuf b = {NULL, 0, 0}; if (q->rc && vdb_key_mail(q->rc, &b)) c_key_answer(&b, q->form); free(b.p); }
static int c_q_own(CQuery *q, int lang, uint32_t argc, const char *const *argv);
static int c_q_key(CQuery *q, uint32_t n, const char *const *w, const uint64_t *len) {
    char err[1024] = "";
    WJBuf b = {NULL, 0, 0};
    struct timespec t;
    if (!q->own && n && vcol_command_is(VCMD_KEY, w[0], strlen(w[0]))) return c_q_own(q, QL_KEY, n, w);
    int rc = c_q_keys_open(q);
    if (rc) return rc;
    clock_gettime(CLOCK_MONOTONIC, &t);
    int r = vdb_key(q->rc, n, w, len, &b, err, sizeof err);
    if (r < 0 && !b.n) rc = c_say(r, "%s", err); else if (c_key_answer(&b, q->form)) rc = r < 0 ? c_exit(r) : CX_FAIL;
    free(b.p);
    c_q_mail(q);
    c_q_timed(q, &t);
    return rc;
}
static int c_q_key_line(CQuery *q, const char *line) {
    char **w; uint64_t *l; uint32_t n;
    int rc = CX_OK;
    if (c_key_words(line, &w, &l, &n)) rc = c_say(VU_E_ARG, "a quote has no end"); else if (n && w[0][0] != '#' && c_q_turn(q, !strcasecmp(w[0], "select"))) rc = c_q_key(q, n, (const char *const *)w, l);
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
        s += l + (s[l] != 0);
        if (r) { rc = r; if (!q->go_on) { c_q_failed(q, s[strspn(s, " \t\r\n")] != 0); break; } }
    }
    return rc;
}
/* -p 42  -p 1.5  -p Ann  -p text:42  -p null:  -p true  -p json:{..}  -p date:2026-12-24  -p decimal:9.99  -p int:, float: */
static int c_q_param(CQuery *q, const char *s) {
    static const struct { const char *name; int type; } kinds[] = {{"text:", VDB_T_TEXT}, {"json:", VDB_T_JSON}, {"date:", VDB_T_DATE}, {"decimal:", VDB_T_DECIMAL}, {"int:", VDB_T_INT}, {"float:", VDB_T_FLOAT}, {"null:", VDB_T_NULL}};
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
    return CX_OK;
}
static int c_q_params(const CArgs *a, CQuery *q) {
    int rc = CX_OK;
    for (uint32_t k = 0; !rc && k < a->nv; k++) if (!strcmp(a->v[k].o->name, "param")) { a->v[k].seen = 1; rc = c_q_param(q, a->v[k].val); }
    return rc;
}
/* commands of somebody's own (commands.json): argv[0] is one. Values of SQL go in as $1, $2: they never become a part of the command */
static int c_q_own(CQuery *q, int lang, uint32_t argc, const char *const *argv) {
    const int use = lang == QL_SQL ? VCMD_SQL : lang == QL_DOC ? VCMD_DOC : VCMD_KEY, was = q->own;
    char err[1200] = "", *plan = NULL;
    int rc = vcol_command_plan(use, argc, argv, &plan, err, sizeof err);
    if (rc || !plan) return c_say(rc ? rc : VU_E_NOTFOUND, "%s", rc ? err : argv[0]);
    WJDoc j; wj_init(&j);
    const int64_t x = wj_parse(&j, (const uint8_t *)plan, strlen(plan)), l = x < 0 ? -1 : c_member(&j, x, "steps"), ask = x < 0 ? -1 : c_member(&j, x, "ask"), go = x < 0 ? -1 : c_member(&j, x, "keep_going");
    char *note = x < 0 ? NULL : c_member_text(&j, x, "note");
    VdbCell *par = q->par; const uint32_t npar = q->npar;
    if (ask >= 0 && j.node[ask].t == WJ_TRUE && !c_sure_own("%s%s%s", argv[0], note && *note ? ": " : "", note ? note : "")) rc = CX_NONE;
    else {
        if (lang == QL_SQL) { q->par = NULL; q->npar = 0; for (uint32_t k = 1; !rc && k < argc; k++) rc = c_q_param(q, argv[k]); }
        q->own = 1; const int step = vcol_command_step(1); int first = rc;
        uint64_t s = (uint64_t)l + 1; const uint64_t n = l < 0 ? 0 : j.node[l].n;
        for (uint64_t k = 0; k < n && !c_stop && (!first || (go >= 0 && j.node[go].t == WJ_TRUE)); k++, s = wj_next(&j, s)) {
            const uint32_t m = (uint32_t)j.node[s].n; char **w = (char **)c_get((m + 1) * sizeof *w); uint64_t *z = (uint64_t *)c_get((m + 1) * sizeof *z), c = s + 1;
            for (uint32_t i = 0; i < m; i++, c = wj_next(&j, c)) { w[i] = c_node_text(&j, (int64_t)c); z[i] = strlen(w[i]); }
            const int r = lang == QL_SQL ? c_q_sql(q, w[0]) : lang == QL_DOC ? c_q_doc(q, w[0], z[0]) : c_q_key(q, m, (const char *const *)w, z);
            if (r && !first) { first = r; if (n > 1) c_note("%s: step %llu of %llu failed", argv[0], (unsigned long long)k + 1, (unsigned long long)n); }
            for (uint32_t i = 0; i < m; i++) free(w[i]);
            free(w); free(z);
        }
        rc = first; vcol_command_step(step); q->own = was;
        if (lang == QL_SQL) { free(q->par); q->par = par; q->npar = npar; }
    }
    free(note); wj_free(&j); vcol_addon_free(plan);
    return rc;
}
/* one command as it was typed. 1: it is one of somebody's own and has run, *rc says how */
static int c_q_typed(CQuery *q, int lang, const char *s, int *rc) {
    s += strspn(s, " \t\r\n"); const size_t n = strcspn(s, " \t\r\n;");
    *rc = CX_OK; if (q->own || !vcol_command_is(lang == QL_SQL ? VCMD_SQL : VCMD_DOC, s, n)) return 0;
    char **w; uint64_t *l; uint32_t m;
    if (!c_q_turn(q, 0)) return 1;
    size_t all = strlen(s); while (all && strchr(" \t\r\n;", s[all - 1])) all--;
    char *one = c_dup(s, all);
    *rc = c_key_words(one, &w, &l, &m) ? c_say(VU_E_ARG, "a quote has no end") : c_q_own(q, lang, m, (const char *const *)w);
    for (uint32_t k = 0; k < m; k++) free(w[k]);
    free(w); free(l); free(one);
    return 1;
}
static int c_q_open(CQuery *q, const CArgs *a, const char *file, int lang) {
    char err[512] = "";
    int rc, r;
    memset(q, 0, sizeof *q);
    q->a = a; q->file = file; q->lang = lang; q->form = c_form(a); q->go_on = c_has(a, "keep-going"); q->types = c_has(a, "types"); q->pretty = c_has(a, "pretty"); q->timing = c_has(a, "time");
    if ((rc = c_q_params(a, q))) { free(q->par); return rc; }
    if (lang == QL_KEY && c_has(a, "keep-days") && c_has(a, "keep")) { free(q->par); return c_usage("--keep is for good, --keep-days N for N days: one of them"); }
    q->days = c_has(a, "keep") ? 0 : c_keep_days(a); if (!q->days && c_old_kept(a)) q->days = 36500;      /* for ever, as far as a file can say it */
    if (!(q->d = c_db(file, c_has(a, "read-only"), &rc))) { free(q->par); return rc; }
    vdb_keep_days(q->d, q->days, 1);
    vdb_limits(q->d, c_num(a, "memory", 0), &c_stop);
    if (c_opt(a, "user")) {
        char *pw = c_password_as(a, "user", "password-file", 0, &rc);
        if (!rc && (r = vdb_login(q->d, c_opt(a, "user"), pw, err, sizeof err))) rc = c_say(r, "%s", err);
        c_forget(pw);
        if (rc) { free(q->par); return c_db_close(q->d, rc); }
    } else if (c_opt(a, "password-file")) { free(q->par); return c_db_close(q->d, c_usage("--password-file goes with --user NAME")); }
    if (c_opt(a, "db") && lang == QL_KEY) {
        const char *s = c_opt(a, "db"), *n = strncmp(s, "db", 2) ? s : s + 2;
        char *end = NULL;
        q->first = *n >= '0' && *n <= '9' ? strtol(n, &end, 10) : -1;
        if (q->first < 0 || q->first > 1000000 || *end) { free(q->par); return c_db_close(q->d, c_usage("--db %s: keys are kept in databases with numbers, --db 3 or --db db3", s)); }
    } else if (c_opt(a, "db") && (r = vdb_use(q->d, c_opt(a, "db"), err, sizeof err))) { rc = c_say(r, "%s", err); free(q->par); return c_db_close(q->d, rc); }
    c_stoppable = 1;
    return CX_OK;
}
static int c_q_close(CQuery *q, int rc) {
    int r = c_q_keys_close(q);
    c_stoppable = 0;
    free(q->par);
    return c_db_close(q->d, rc ? rc : r);
}
/* commands whose effect ends with the program: alone they would say OK and do nothing */
static int c_q_alone(const char *w) {
    static const char *const none[][2] = {{"vcol.keep", "it counts for the changes behind it: give --keep to the change itself"}, {"subscribe", "messages go from one connection to another inside this program, and a command alone has no other"},
        {"psubscribe", "messages go from one connection to another inside this program, and a command alone has no other"}, {"ssubscribe", "messages go from one connection to another inside this program, and a command alone has no other"},
        {"multi", "it counts for the commands behind it"}, {"watch", "it counts for the commands behind it"}, {"select", "it counts for the commands behind it: --db 3 is the same for one command"}};
    char l[16] = "";
    for (size_t k = 0; w[k] && k + 1 < sizeof l; k++) l[k] = w[k] >= 'A' && w[k] <= 'Z' ? (char)(w[k] + 32) : w[k];
    for (size_t k = 0; k < sizeof none / sizeof *none; k++) if (!strcmp(none[k][0], l)) return c_usage("%s alone does nothing: %s. Several commands: --file, or %s shell", w, none[k][1], c_st->program);
    return CX_OK;
}
static int c_q_run(CArgs *a, int lang) {
    CQuery q;
    WJBuf text = {NULL, 0, 0};
    char err[512] = "";
    const char *file = c_opt(a, "file");
    int rc, r, words = lang == QL_KEY && a->n > 1 && !strpbrk(a->pos[1], " \t\r\n");
    if (file && a->n > 1) return c_usage("a command, or --file: not both");
    if (words && (rc = c_q_alone(a->pos[1]))) return rc;
    if (c_has(a, "label") && !c_has(a, "keep")) return c_usage("--label is a text for the version that --keep makes");
    if (words && (c_has(a, "from") || c_has(a, "for-good"))) return c_usage("--from and --for-good count the commands of a text: --file, or one argument");
    if (c_has(a, "from") && c_num(a, "from", 0) < 1) return c_usage("--from N: the first command is number 1");
    if (c_has(a, "for-good") && (!c_has(a, "keep-days") || c_num(a, "for-good", 0) < 1)) return c_usage("--for-good N goes with --keep-days: command number N keeps nothing");
    if (c_has(a, "stdin") && !words) return c_usage("--stdin is the last argument of a command: %s key FILE -x SET name", c_st->program);
    const int own = file || a->n < 2 || lang == QL_KEY ? 0 : lang != QL_DOC && vcol_command_is(VCMD_SQL, a->pos[1], strlen(a->pos[1])) ? QL_SQL : vcol_command_is(VCMD_DOC, a->pos[1], strlen(a->pos[1])) ? QL_DOC : 0;
    if (own) lang = own;
    else if (!words) {
        if (a->n > 2) return c_usage("the command has to be one argument: put it into quotes, or use --file (- is standard input)");
        if (a->n == 2 && strcmp(a->pos[1], "-")) c_put(&text, a->pos[1]);
        else {
            if (!file && a->n < 2 && c_tty(stdin)) return c_usage("a command, --file FILE, or %s shell %s", c_st->program, a->pos[0]);
            if ((rc = c_slurp(file ? file : "-", 1ull << 30, &text))) { free(text.p); return rc; }
        }
        wjb_put(&text, "", 1); text.n--;                               /* ends with a zero */
        if (text.n >= 3 && !memcmp(text.p, "\xEF\xBB\xBF", 3)) memset(text.p, ' ', 3);      /* PowerShell writes a mark before UTF-8 */
        if (text.n >= 2 && ((text.p[0] == 0xFF && text.p[1] == 0xFE) || (text.p[0] == 0xFE && text.p[1] == 0xFF))) { free(text.p); return c_usage("the text is UTF-16, as older PowerShell writes it: save it as UTF-8 (Out-File -Encoding utf8)"); }
        if (text.n >= 54 && vcol_hdr_programs(text.p)) { free(text.p); return c_usage("%s is a .qvcol file, no text of commands: %s run %s runs what is written in it", file ? file : "this", c_st->program, file ? file : "FILE"); }
        if (lang == QL_AUTO) lang = QL_SQL;                           /* one text can hold all of them */
    }
    if ((rc = c_q_open(&q, a, a->pos[0], lang))) { free(text.p); return rc; }
    int tx = c_has(a, "tx");
    q.opts = 1; q.from = (long)c_num(a, "from", 1); q.good = (long)c_num(a, "for-good", 0);
    if (q.npar && lang != QL_SQL) rc = c_usage("--param is for SQL");
    else if (tx && lang == QL_KEY) rc = c_usage("--tx is for SQL and documents; keys have MULTI and EXEC");
    else if (tx && q.go_on) rc = c_usage("--tx means all or nothing, so it does not go with --keep-going");
    else if (tx && (r = vdb_begin(q.d, 1, err, sizeof err))) rc = c_say(r, "%s", err);
    else {
        if (c_has(a, "keep")) {
            const char *l = c_opt(a, "label"), *k[2] = {"VCOL.KEEP", l};
            uint64_t kl[2] = {9, l ? strlen(l) : 0};
            WJBuf b = {NULL, 0, 0};
            if (!(rc = c_q_keys_open(&q)) && ((r = vdb_key(q.rc, l ? 2 : 1, k, kl, &b, err, sizeof err)) < 0 || (b.n && b.p[0] == '-'))) rc = c_say(r < 0 ? r : VU_E_ARG, "%s", *err ? err : "--label: that text cannot be a label");
            free(b.p);
        }
        if (rc) {}
        else if (own) rc = c_q_own(&q, own, a->n - 1, a->pos + 1);
        else if (words) {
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
/* programs FILE: what is in it. --approve: they may run on this computer */
static int c_program_changes(CArgs *a) {
    int rc, r; char err[512] = ""; WJBuf b = {NULL, 0, 0}; WJDoc j; COut o; uint32_t n = 0; static const char *col[] = {"state", "kind", "name", "database", "table", "was", "text"};
    if (c_has(a, "approve") || c_has(a, "text")) return c_say(VU_E_ARG, "--changes stands alone");
    Vdb *d = c_db(a->pos[0], 1, &rc); if (!d) return rc;
    if ((r = vdb_code_changes(d, &b, err, sizeof err))) { free(b.p); return c_db_close(d, c_say(r, "%s", err)); }
    wj_init(&j); const int64_t top = wj_parse(&j, b.p, b.n), list = top < 0 ? -1 : c_member(&j, top, "objects"), known = top < 0 ? -1 : c_member(&j, top, "known");
    c_out_open(&o, c_form(a), 7, col);
    for (int64_t x = list + 1; list >= 0 && n < j.node[list].n; x = (int64_t)j.node[x].end, n++) for (int k = 0; k < 7; k++) {
        const int64_t v = c_member(&j, x, col[k]); if (v < 0 || j.node[v].t != WJ_STR) c_out(&o, CT_NULL, NULL, 0); else c_out(&o, CT_TEXT, j.text + j.node[v].v.s.a, j.node[v].v.s.b);
    }
    c_out_close(&o); if (n && known >= 0 && j.node[known].t == WJ_FALSE) c_note("nothing was approved on this computer before: all of it is new here");
    wj_free(&j); free(b.p);
    return c_db_close(d, top < 0 ? c_say(VU_E_CORRUPT, "the list of the programs is not readable") : CX_OK);
}
static int c_programs(CArgs *a) {
    if (c_has(a, "changes")) return c_program_changes(a);
    int rc, r; char err[512] = ""; WJBuf b = {NULL, 0, 0}; const int ok = c_has(a, "approve"), text = c_has(a, "text") || ok; WJDoc j;
    Vdb *d = c_db(a->pos[0], 1, &rc); if (!d) return rc;
    if ((r = vdb_code_list(d, text, &b, err, sizeof err))) { free(b.p); return c_db_close(d, c_say(r, "%s", err)); }
    wj_init(&j); const int64_t top = wj_parse(&j, b.p, b.n);
    if (top < 0) { wj_free(&j); free(b.p); return c_db_close(d, c_say(VU_E_CORRUPT, "the list of the programs is not readable")); }
    const int64_t list = c_member(&j, top, "objects"), yes = c_member(&j, top, "approved"), hash = c_member(&j, top, "hash"); const int fine = yes >= 0 && j.node[yes].t == WJ_TRUE;
    static const char *col[] = {"kind", "name", "database", "table", "state", "text"}; COut o; uint32_t n = 0;
    c_out_open(&o, c_form(a), text ? 6 : 5, col);
    for (int64_t x = list + 1; list >= 0 && n < j.node[list].n; x = (int64_t)j.node[x].end, n++) {
        for (int k = 0; k < (text ? 6 : 5); k++) {
            if (k == 4) { const int64_t f = c_member(&j, x, "off"); const char *w = !fine ? "not approved" : f >= 0 && j.node[f].t == WJ_TRUE ? "off" : "on"; c_out(&o, CT_TEXT, w, strlen(w)); continue; }
            const int64_t v = c_member(&j, x, col[k]);
            if (v < 0 || j.node[v].t != WJ_STR) { c_out(&o, CT_NULL, NULL, 0); continue; }
            c_out(&o, CT_TEXT, j.text + j.node[v].v.s.a, j.node[v].v.s.b);
        }
    }
    c_out_close(&o); rc = CX_OK;
    if (ok && !n) c_note("nothing to approve");
    else if (ok && fine) c_note("they are approved already");
    else if (ok) {
        char *h = hash >= 0 ? c_dup((const char *)j.text + j.node[hash].v.s.a, (size_t)j.node[hash].v.s.b) : c_dup("", 0);
        if (!c_sure_own("These %s may read and change %s whenever it is used on this computer", c_n(n, "program"), a->pos[0])) rc = CX_FAIL; else if ((r = vdb_code_approve(d, h, err, sizeof err))) rc = c_say(r, "%s", err); else c_note("approved");
        free(h);
    } else if (n && !fine) c_note("they do not run here before they are approved: --approve");
    wj_free(&j); free(b.p);
    return c_db_close(d, rc);
}
static int c_blocks(CArgs *a) {                                      /* formulas, filters, charts: see utils/blocks/blocks.h */
    WJBuf q = {NULL, 0, 0}, out = {NULL, 0, 0}; char err[512] = "", x[200]; int rc = CX_OK, r = 0; Vdb *d = NULL; const char *file = c_opt(a, "file"), *ask = a->n > 1 ? a->pos[1] : a->n ? "{\"do\":\"columns\"}" : "{\"do\":\"catalog\"}";
    if (file && a->n > 1) return c_usage("a command, or --file: not both");
    if (file) { if ((rc = c_slurp(file, 64ull << 20, &q))) { free(q.p); return rc; } } else wjb_put(&q, ask, strlen(ask));
    if (a->n) { VdbOpt o; memset(&o, 0, sizeof o); o.read_only = 1; r = vdb_open(c_path(a->pos[0]), &o, &d, err, sizeof err); }
    if (!r) r = vcol_blocks_at(d, 0, (const char *)q.p, q.n, &out, err, sizeof err);
    if (d) (void)vdb_close(d, x, sizeof x);
    if (r) rc = c_say(r, "%s", err);
    else if (a->n || file) { fwrite(out.p, 1, (size_t)out.n, stdout); fputc('\n', stdout); }
    else {                                                           /* what a formula may use, as a table */
        static const char *col[] = {"group", "name", "returns", "text"}; WJDoc j; COut o; uint32_t n = 0; wj_init(&j); const int64_t top = wj_parse(&j, out.p, out.n), l = top < 0 ? -1 : c_member(&j, top, "functions"); c_out_open(&o, c_form(a), 4, col);
        for (int64_t f = l + 1; l >= 0 && n < j.node[l].n; f = (int64_t)j.node[f].end, n++) for (int k = 0; k < 4; k++) { const int64_t v = c_member(&j, f, col[k]); if (v < 0) c_out(&o, CT_NULL, NULL, 0); else c_out(&o, CT_TEXT, j.text + j.node[v].v.s.a, j.node[v].v.s.b); }
        c_out_close(&o); wj_free(&j);
    }
    free(q.p); free(out.p); return rc;
}
/* commands that are kept in FILE.qvcol and run there: write, run, text */
static Vdb *c_text_db(const CArgs *a, int makes, int *rc) {
    const char *file = a->pos[0], *data = c_beside(file); char err[512] = ""; Vdb *d = NULL; VdbOpt o; memset(&o, 0, sizeof o); o.create = 1;
    if (!makes || vu_exists(c_path(data)) > 0) return c_db(file, !makes && !c_has(a, "drop") && !c_has(a, "clear"), rc);
    if (data == file && (strlen(file) < 6 || strcmp(file + strlen(file) - 5, ".vcol"))) { *rc = c_usage("FILE is shop.qvcol, or shop.vcol beside it"); return NULL; }
    const int r = vdb_open(c_path(file), &o, &d, err, sizeof err); if (r) { *rc = c_say(r, "%s", err); return NULL; }
    vdb_limits(d, 0, &c_stop); c_note("%s was made", data); *rc = CX_OK;
    return d;
}
static int c_text_ask(Vdb *d, const CArgs *a, const char *what, const WJBuf *text, WJBuf *out) {
    WJBuf q = {NULL, 0, 0}; char err[1024] = ""; const char *name = c_opt(a, "name"); c_put(&q, "{\"do\":\""); c_put(&q, what); c_put(&q, "\"");
    if (name) { c_put(&q, ",\"name\":"); wj_quote((const uint8_t *)name, strlen(name), 0, &q); }
    if (text) { c_put(&q, ",\"text\":"); wj_quote(text->p, text->n, 0, &q); }
    if (!strcmp(what, "again")) { char n[40]; snprintf(n, sizeof n, ",\"command\":%ld", (long)c_num(a, "again", 0)); c_put(&q, n); }
    if (!strcmp(what, "run") || !strcmp(what, "again")) { char n[40]; snprintf(n, sizeof n, ",\"rows\":%ld", c_num(a, "rows", 1000) > 100000 ? 100000 : (long)c_num(a, "rows", 1000)); c_put(&q, n); }
    c_put(&q, "}"); wjb_put(&q, "", 1);
    c_stoppable = 1; const int r = vdb_code_text(d, (const char *)q.p, out, err, sizeof err); c_stoppable = 0; free(q.p);
    return r ? c_say(r, "%s", err) : CX_OK;
}
static int c_text_run(Vdb *d, const CArgs *a) {
    WJBuf b = {NULL, 0, 0}, t = {NULL, 0, 0}; WJDoc j; int rc = c_text_ask(d, a, c_has(a, "again") ? "again" : "run", NULL, &b); if (rc) { free(b.p); return rc; }
    wj_init(&j); const int64_t top = wj_parse(&j, b.p, b.n), l = c_member(&j, top, "commands"), e = c_member(&j, top, "error"); uint32_t n = 0; uint64_t data = 0, code = 0;
    for (int64_t x = l + 1; l >= 0 && n < j.node[l].n; x = (int64_t)j.node[x].end, n++) {
        const int64_t col = c_member(&j, x, "columns"), rows = c_member(&j, x, "rows"), says = c_member(&j, x, "notice"), st = c_member(&j, x, "state"), to = c_member(&j, x, "goes"), stays = c_member(&j, x, "stays");
        if (st < 0 || j.node[st].v.s.b != 2) continue;               /* "ok" */
        if (stays >= 0 && j.node[stays].t == WJ_FALSE) { if (j.node[to].v.s.b == 5) code++; else data++; }
        if (col >= 0 && j.node[col].n) {
            const uint32_t nc = (uint32_t)j.node[col].n; const char **names = (const char **)c_get((nc + 1) * sizeof *names); COut o; uint32_t k = 0;
            for (int64_t y = col + 1; k < nc; y = (int64_t)j.node[y].end) names[k++] = c_dup((const char *)j.text + j.node[y].v.s.a, (size_t)j.node[y].v.s.b);
            c_out_open(&o, c_form(a), nc, names);
            int64_t y = rows + 1;
            for (uint64_t r = 0; r < j.node[rows].n; r++, y = (int64_t)j.node[y].end) { int64_t z = y + 1; for (uint32_t c = 0; c < nc; c++, z = (int64_t)j.node[z].end) {
                const WJNode *v = &j.node[z]; t.n = 0;
                if (v->t == WJ_NULL) c_out(&o, CT_NULL, NULL, 0); else if (v->t == WJ_STR) c_out(&o, CT_TEXT, j.text + v->v.s.a, v->v.s.b);
                else { wj_dump(&j, (uint64_t)z, 0, &t); c_out(&o, v->t == WJ_TRUE || v->t == WJ_FALSE ? CT_BOOL : v->t == WJ_OBJ || v->t == WJ_ARR ? CT_JSON : CT_NUMBER, t.p, t.n); }
            } }
            c_out_close(&o); for (k = 0; k < nc; k++) free((void *)(uintptr_t)names[k]);
            free((void *)names);
            const uint64_t all = c_member_num(&j, x, "count"); if (all > j.node[rows].n) c_note("(%s of %s: --rows N shows more)", c_n(j.node[rows].n, "row"), c_n(all, "row"));
        }
        if (says >= 0 && j.node[says].t == WJ_STR && j.node[says].v.s.b) c_note("%.*s", (int)j.node[says].v.s.b, (const char *)j.text + j.node[says].v.s.a);
    }
    const uint64_t waits = c_member_num(&j, top, "waiting"), was = c_member_num(&j, top, "before");
    if (was && !c_has(a, "again")) c_note("%s done before, not run again", c_n(was, "command"));
    if (data || code) c_note("%s carried out into the data, %s into the .qvcol", c_n(data, "command"), c_n(code, "command"));
    if (e >= 0 && j.node[e].t == WJ_OBJ) {
        char *m = c_member_text(&j, e, "message"); const uint64_t line = c_member_num(&j, e, "line"); const int64_t no = c_member(&j, e, "code"); const int r = no >= 0 && j.node[no].t == WJ_INT ? (int)j.node[no].v.i : VU_E_OTHER;
        rc = line ? c_say(r, "line %llu: %s", (unsigned long long)line, m ? m : "") : c_say(r, "%s", m ? m : ""); if (!c_has(a, "again")) c_note("%s waiting, this one first", c_n(waits, "command")); free(m);
    }
    wj_free(&j); free(b.p); free(t.p);
    return rc;
}
static int c_text_in(const CArgs *a, WJBuf *text) {                  /* the commands of the command line, of --file or of the standard input */
    const char *file = c_opt(a, "file"); int rc = CX_OK;
    if (file && a->n > 1) return c_usage("commands, or --file: not both");
    if (a->n > 2) return c_usage("the commands have to be one argument: put them into quotes, or use --file (- is standard input)");
    if (a->n == 2 && strcmp(a->pos[1], "-")) c_put(text, a->pos[1]);
    else { if (!file && a->n < 2 && c_tty(stdin)) return c_usage("commands, or --file FILE (- is standard input)"); if ((rc = c_slurp(file ? file : "-", 64ull << 20, text))) return rc; }
    if (text->n >= 3 && !memcmp(text->p, "\xEF\xBB\xBF", 3)) memset(text->p, ' ', 3);
    if (text->n && memchr(text->p, 0, (size_t)text->n)) return c_usage("commands are a text in UTF-8, without zero bytes");
    if (!wj_utf8(text->p, text->n)) return c_usage("commands are a text in UTF-8");
    return CX_OK;
}
static int c_write(CArgs *a) {
    WJBuf t = {NULL, 0, 0}, b = {NULL, 0, 0}; int rc = c_text_in(a, &t); Vdb *d = rc ? NULL : c_text_db(a, 1, &rc); const char *what = c_has(a, "add") ? "add" : "save";
    if (d) { rc = c_text_ask(d, a, what, &t, &b); if (!rc && c_has(a, "run")) rc = c_text_run(d, a); rc = c_db_close(d, rc); }
    free(t.p); free(b.p); return rc;
}
static int c_run(CArgs *a) {
    int rc; Vdb *d = c_text_db(a, 1, &rc); if (!d) return rc;
    return c_db_close(d, c_text_run(d, a));
}
static int c_text(CArgs *a) {
    int rc; WJBuf b = {NULL, 0, 0}; WJDoc j; Vdb *d = c_text_db(a, 0, &rc); if (!d) return rc;
    const int list = c_has(a, "list"), state = c_has(a, "state"), clear = c_has(a, "clear"), drop = c_has(a, "drop") || clear; if (list + state + clear + c_has(a, "drop") > 1) return c_db_close(d, c_usage("one of --list, --state, --clear and --drop"));
    if (!(rc = c_text_ask(d, a, list ? "list" : clear ? "clear" : drop ? "drop" : "get", NULL, &b)) && !drop) {
        wj_init(&j); const int64_t top = wj_parse(&j, b.p, b.n), l = c_member(&j, top, "texts"), t = c_member(&j, top, "text"); uint32_t n = 0; static const char *const col[] = {"name", "bytes", "done", "waiting"}, *const col2[] = {"number", "line", "state", "kind"}; COut o;
        if (list) { c_out_open(&o, c_form(a), 4, (const char **)(uintptr_t)col); for (int64_t x = l + 1; l >= 0 && n < j.node[l].n; x = (int64_t)j.node[x].end, n++) { const int64_t w = c_member(&j, x, "name"); c_out(&o, CT_TEXT, j.text + j.node[w].v.s.a, j.node[w].v.s.b); for (int z = 1; z < 4; z++) c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)c_member_num(&j, x, col[z])); } c_out_close(&o); }
        else if (state) {
            const int64_t v = c_member(&j, top, "commands"); char *no = c_member_text(&j, top, "error"); if (no) rc = c_say(VU_E_OTHER, "%s", no);
            free(no); c_out_open(&o, c_form(a), 4, (const char **)(uintptr_t)col2);
            for (int64_t x = v + 1; v >= 0 && n < j.node[v].n; x = (int64_t)j.node[x].end, n++) { for (int z = 0; z < 2; z++) c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)c_member_num(&j, x, col2[z])); for (int z = 2; z < 4; z++) { const int64_t w = c_member(&j, x, col2[z]); c_out(&o, CT_TEXT, j.text + j.node[w].v.s.a, j.node[w].v.s.b); } }
            c_out_close(&o);
        }
        else if (t >= 0) { const WJBuf s = {(uint8_t *)(uintptr_t)(j.text + j.node[t].v.s.a), j.node[t].v.s.b, j.node[t].v.s.b}; c_json_line(&s); }
        wj_free(&j);
    }
    free(b.p); return c_db_close(d, rc);
}
static int c_query(CArgs *a) { return c_q_run(a, QL_AUTO); }
static int c_sql(CArgs *a) { return c_q_run(a, QL_SQL); }
static int c_doc(CArgs *a) { return c_q_run(a, QL_DOC); }
static int c_key(CArgs *a) { return c_q_run(a, QL_KEY); }
