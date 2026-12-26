/* safety.c: verify repair keygen sign check seal unseal audit */

static int c_verify(CArgs *a) {
    int rc = CX_OK, bad = 0;
    const char *t = c_opt(a, "table"), *use = c_opt(a, "db"), *dot = t && !use ? strchr(t, '.') : NULL;
    char *own = dot ? c_dup(t, (size_t)(dot - t)) : NULL;
    if (own) { use = own; t = dot + 1; }
    if (c_has(a, "key") && !c_has(a, "untrusted")) { free(own); return c_usage("--key belongs to --untrusted. For a signature in a file of its own there is vcol check"); }
    for (uint32_t k = 0; !rc && k < a->n; k++) {
        const char *f = a->pos[k];
        char err[512] = "";
        int db = vdb_is(c_path(f)) == 1;
        if ((t || use) && !db) rc = c_say(VU_E_ARG, "%s holds one table and no databases: leave --table and --db out", f);
        else if ((t || use) && (c_has(a, "untrusted") || c_has(a, "secret-file"))) rc = c_usage("--untrusted and --secret-file are for files with one table: leave --table and --db out");
        else if (c_has(a, "untrusted") || c_has(a, "secret-file")) {
            W5Many *s = c_open(a, c_path(f), &rc);
            if (!s) continue;                                        /* rc ends it */
            if (!c_has(a, "untrusted") && w5set_verify(s, err, sizeof err)) rc = c_w5(err);
            w5set_close(s);
        } else if (db) {                           /* every rule on every row, so every value is read */
            static const char *const keys[] = {"database", "table", "rule", "row", "detail", NULL};
            WJBuf b = {NULL, 0, 0};
            Vdb *d = c_db(f, 1, &rc);
            if (!d) { free(b.p); continue; }
            int r = use ? vdb_use(d, use, err, sizeof err) : 0;
            WJBuf l = {NULL, 0, 0}; WJDoc j;
            wj_init(&j);
            if (!r && use && !t) r = vdb_tables(d, &l, err, sizeof err);      /* all tables of one database */
            int64_t n = 0, x = !r && l.n ? wj_parse(&j, l.p, l.n) : -1; uint64_t e = (uint64_t)x + 1;
            if (!r && (t || !use)) n = vdb_verify(d, t, &b, err, sizeof err);
            for (uint32_t q = 0; n >= 0 && x >= 0 && q < j.node[x].n; q++, e = wj_next(&j, e)) {
                char *m = c_member_text(&j, (int64_t)e, "name");
                WJBuf one = {NULL, 0, 0};
                int64_t y = vdb_verify(d, m, &one, err, sizeof err);
                if (y > 0) { if (b.n) { b.n--; c_put(&b, ","); wjb_put(&b, one.p + 1, one.n - 1); } else wjb_put(&b, one.p, one.n); }      /* [..] and [..] as one list */
                n = y < 0 ? y : n + y;
                free(one.p); free(m);
            }
            wj_free(&j); free(l.p);
            if (r) rc = c_say(r, "%s", err);
            else if (n < 0) rc = c_say((int)n, "%s", err);
            else if (n) { bad = 1; c_list(c_form(a), &b, NULL, keys); }
            free(b.p);
            rc = c_db_close(d, rc);
        } else {
            static const char *const keys[] = {"level", "what", "column", "detail", NULL};
            VuReport r;
            int e = vu_validate(c_path(f), NULL, NULL, &r, err, sizeof err);
            if (e) rc = c_say(e, "%s", err);
            else { if (!r.ok) { rc = CX_CORRUPT; c_list(c_form(a), &r.json, NULL, keys); } vu_report_free(&r); }
        }
        if (!rc && !bad && db && !t && !use && vac_is(c_path(f))) rc = c_arc_verify(f);      /* its tables are in order: now the files in it. It says "good" itself */
        else if (!rc && !bad) c_note("%s: good", f);
        if (!rc) c_waits(f);
    }
    free(own);
    return rc ? rc : bad ? CX_NONE : CX_OK;
}
/* the rescue files of f, one after the other; *n: 0 at the first call. NULL: no more. Some may have been deleted in between */
static char *c_rescue_next(const char *f, uint32_t *n) {
    const size_t l = strlen(f) + 40;
    char *p = (char *)c_get(l);
    for (uint32_t gap = 0; gap < 1000; gap++) {
        V9Stat st;
        snprintf(p, l, "%s.rescue-%u.vcol.part", f, ++*n);
        if (!v9_stat(p, &st)) return p;
    }
    free(p);
    return NULL;
}
static uint32_t c_rescue_count(const char *f) { uint32_t n = 0, k = 0; for (char *p; (p = c_rescue_next(f, &n)); k++) free(p); return k; }
static int c_rescue(CArgs *a, const char *f) {                        /* the list, or --add: the rows of one entry */
    static const char *const names[] = {"number", "part", "rows", "columns", "bytes", "what"};
    const int add = c_has(a, "add");
    const uint64_t want = c_num(a, "add", 0);
    char err[512] = "";
    uint64_t at = 0;
    uint32_t n = 0;
    int rc = CX_OK, done = 0, broken = 0;
    COut o;
    memset(&o, 0, sizeof o);
    if (add && !want) return c_usage("--add takes a number of the list that --rescue prints");
    if (!add) c_out_open(&o, c_form(a), 6, names);
    for (char *p; !rc && !done && (p = c_rescue_next(f, &n)); free(p)) {
        VrcImage *im = NULL;
        uint32_t k = 0;
        const int r = vrc_images(p, &im, &k, err, sizeof err);
        if (r) { c_say(r, "%s", err); broken = 1; continue; }      /* a damaged one does not hide the others */
        if (!k && !add) c_note("%s: nothing whole in it", p);
        for (uint32_t q = 0; q < k && !rc && !done; q++) {
            at++;
            if (!add) {
                const char *what = im[q].change ? "an update or a delete" : "rows";
                c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)at); c_out(&o, CT_TEXT, p, strlen(p)); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)im[q].rows);
                c_outf(&o, CT_NUMBER, "%u", im[q].cols); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)im[q].len); c_out(&o, CT_TEXT, what, strlen(what));
            } else if (at == want) {
                done = 1;
                const int w = vrc_add_rows(p, q, f, err, sizeof err);
                if (w) rc = c_say(w, "%s", err); else c_note("%s added", c_n(im[q].rows, "row"));
            }
        }
        free(im);
    }
    if (!add) { if (at) c_out_close(&o); else c_out_drop(&o); }
    if (!rc && add && !done) return c_say(VU_E_NOTFOUND, "there is no number %llu in the list of --rescue", (unsigned long long)want);
    return rc ? rc : broken && !add ? CX_CORRUPT : at ? CX_OK : CX_NONE;
}
static int c_repair(CArgs *a) {
    char err[512] = "", status[200] = "";
    const char *f = c_path(a->pos[0]), *backup = c_opt(a, "backup");
    int fix = c_has(a, "fix");
    if (c_has(a, "rescue")) return fix || backup || c_has(a, "protect") ? c_usage("--rescue goes with --add only") : c_rescue(a, f);
    if (c_has(a, "add")) return c_usage("--add belongs to --rescue");
    if (c_has(a, "protect")) {
        uint64_t p = c_num(a, "protect", 0);
        if (!p || p > 50) return c_usage("--protect takes 1 to 50 percent");
        return w5_fec_add(f, (uint8_t)p, err, sizeof err) ? c_w5(err) : CX_OK;
    }
    if (vdb_is(f) == 1) return c_say(VU_E_UNSUPPORTED, "%s: a database file mends an interrupted commit itself when it is opened. For more there are its backups", a->pos[0]);
    if (fix && !backup && !c_sure("%s is changed without a copy of it (--backup FILE makes one)", a->pos[0])) return CX_USAGE;
    uint32_t bad = 0;
    const uint32_t saved = c_rescue_count(f);
    if (w5_fec_pct(f)) {                                               /* with correction data: first what was overwritten */
        if (fix && backup) { int r = vu_copy(f, c_path(backup), VU_CREATE, err, sizeof err); if (r) return c_say(r, "%s", err); backup = NULL; }
        if (w5_fec_repair(f, fix, &bad, err, sizeof err)) return c_w5(err);
        if (bad) c_note("%s%s", c_n(bad, "damaged piece"), fix ? " put right" : ": --fix puts them right");
    }
    uint64_t cut = 0;
    if (w5box_repair(f, fix, backup ? c_path(backup) : NULL, status, sizeof status, &cut, err, sizeof err)) return c_w5(err);
    fprintf(c_file ? c_file : stdout, "%s\n", status);
    if (c_rescue_count(f) > saved) c_note("what was cut off is saved: vcol repair %s --rescue shows it", a->pos[0]);
    if (!strcmp(status, "repairable")) c_note("it ends in the middle of a change; whole up to byte %llu. --fix cuts the rest off", (unsigned long long)cut);
    return !strcmp(status, "ok") || !strncmp(status, "repaired", 8) ? bad && !fix ? CX_NONE : CX_OK : !strncmp(status, "repairable", 10) ? CX_NONE : CX_CORRUPT;
}
static int c_keygen(CArgs *a) {
    char err[512] = "", fp[65] = "";
    int rc;
    size_t n = strlen(a->pos[0]);
    char *p = (char *)c_get(n + 8), *q = (char *)c_get(n + 8);
    if (c_has(a, "secret")) {                                          /* for seal: nobody but the owner can read it, and none that exists is overwritten */
        uint8_t s[32];
        char hex[66];
        sprintf(p, "%s.secret", a->pos[0]);
        rc = v9_random_bytes(s, 32) ? c_say(VU_E_OTHER, "the system gives no random numbers") : CX_OK;
        int fd = rc ? -1 : v9_open(c_path(p), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600);
        if (!rc && fd < 0) rc = c_say(vu_classify(errno, NULL), "%s: %s", p, strerror(errno));
        for (int k = 0; k < 32; k++) sprintf(hex + 2 * k, "%02x", s[k]);
        hex[64] = '\n';
        if (fd >= 0) { int bad = v9_write(fd, hex, 65) != 65 || v9_fsync(fd); if ((v9_close_fd(fd) || bad) && !rc) rc = c_say(VU_E_IO, "%s: it cannot be written", p); }
        memset(s, 0, sizeof s); memset(hex, 0, sizeof hex);
        if (!rc) c_note("%s: whoever has this file can read what is sealed with it", p);
    } else {
        char *pw = c_password(a, 1, &rc);
        sprintf(p, "%s.key", a->pos[0]); sprintf(q, "%s.pub", a->pos[0]);
        if (!rc && w5_keygen(c_path(p), c_path(q), pw, fp, err, sizeof err)) rc = c_w5(err);
        c_forget(pw);
        if (!rc) { fprintf(c_file ? c_file : stdout, "%s\n", fp); c_note("%s stays with you%s, %s is for everybody", p, c_has(a, "password") || c_has(a, "password-file") ? "" : " (it has no password)", q); }
    }
    free(p); free(q);
    return rc;
}
static int c_sign(CArgs *a) {
    char err[512] = "", out[PATH_MAX] = "", fp[65] = "";
    int rc;
    const char *f = c_path(a->pos[0]), *key = c_opt(a, "key");
    if (c_has(a, "remove")) return w5_sign_remove(f, err, sizeof err) ? c_w5(err) : CX_OK;
    if (!key) return c_usage("with which private key? --key name.key");
    char *pw = c_password(a, 0, &rc);
    if (!rc) {
        if (c_has(a, "inside")) { if (w5_sign_inside(f, c_path(key), pw, c_opt(a, "name"), c_opt(a, "time"), c_has(a, "version") ? (int64_t)c_num(a, "version", 0) : -1, fp, err, sizeof err)) rc = c_w5(err); else fprintf(c_file ? c_file : stdout, "%s\n", fp); }
        else if (w5_sign(f, c_path(key), c_opt(a, "sig") ? c_path(c_opt(a, "sig")) : NULL, pw, out, sizeof out, err, sizeof err)) rc = c_w5(err);
        else fprintf(c_file ? c_file : stdout, "%s\n", out);
    }
    c_forget(pw);
    return rc;
}
/* 0 only when the signature is there and right */
static int c_check(CArgs *a) {
    char err[512] = "", fp[65] = "", attr[4097] = "";
    const char *f = c_path(a->pos[0]), *key = c_opt(a, "key"), *sig = c_opt(a, "sig");
    if (!key) return c_usage("signed with which public key? --key name.pub");
    if (c_has(a, "inside")) {
        const char *keys[1] = {c_path(key)};
        W5SafeOpt o;
        memset(&o, 0, sizeof o);
        o.keys = keys; o.nkeys = 1; o.file = c_opt(a, "name"); o.min_version = c_num(a, "version", 0); o.attributes = attr;
        W5Many *s = w5set_open_safe(f, &o, fp, err, sizeof err);
        if (!s) { c_say(VU_E_CORRUPT, "%s", err); return CX_CORRUPT; }
        w5set_close(s);
        if (*attr) { size_t n = strlen(attr); while (n && attr[n - 1] == '\n') attr[--n] = 0; c_note("%s", attr); }
    } else if (w5_check_sig(f, c_path(key), sig ? c_path(sig) : NULL, fp, err, sizeof err)) { c_say(VU_E_CORRUPT, "%s", err); return CX_CORRUPT; }
    fprintf(c_file ? c_file : stdout, "%s\n", fp);
    return CX_OK;
}
static int c_seal_cmd(CArgs *a, int open) {
    char err[512] = "";
    uint8_t s[32];
    const char *f = c_opt(a, "secret-file");
    if (!f) return c_usage("--secret-file FILE (vcol keygen --secret makes one)");
    int rc = c_secret(f, s);
    if (!rc && vu_exists(c_path(a->pos[1])) == 1 && !c_has(a, "force")) rc = c_say(VU_E_EXISTS, "%s: it exists already (--force replaces it)", a->pos[1]);
    if (!rc && (open ? w5_unseal : w5_seal)(c_path(a->pos[0]), c_path(a->pos[1]), s, err, sizeof err)) rc = c_w5(err);
    memset(s, 0, sizeof s);
    return rc;
}
static int c_seal(CArgs *a) { return c_seal_cmd(a, 0); }
static int c_unseal(CArgs *a) { return c_seal_cmd(a, 1); }
static int c_audit(CArgs *a) {
    static const char *const names[] = {"what", "value"};
    char err[512] = "";
    const char *keys[16];
    uint32_t nk = 0;
    vcol_audit_report r;
    COut o;
    if (strcmp(a->pos[0], "verify") || a->n != 2) return c_usage("vcol audit verify FILE [--key name.pub]...");
    for (uint32_t k = 0; k < a->nv; k++) if (!strcmp(a->v[k].o->name, "key")) { if (nk == 16) return c_usage("at most 16 keys"); a->v[k].seen = 1; keys[nk++] = a->v[k].val; }
    memset(&r, 0, sizeof r);
    int e = vcol_audit_verify(c_path(a->pos[1]), keys, nk, &r, err, sizeof err);
    if (e && e != VU_E_CORRUPT) return c_say(e, "%s", err);
    c_out_open(&o, c_form(a), 2, names);
#define C_FACT(name, v) do { c_out(&o, CT_TEXT, name, strlen(name)); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)(v)); } while (0)
    C_FACT("events that are whole", r.events); C_FACT("signed marks", r.marks); C_FACT("proven up to event", r.marked);
    if (r.unknown_marks) C_FACT("marks of other keys", r.unknown_marks);
    if (r.torn_bytes) C_FACT("bytes of a last line that is cut", r.torn_bytes);
    if (r.bad_line) { C_FACT("first wrong line", r.bad_line); c_out(&o, CT_TEXT, "why", 3); c_out(&o, CT_TEXT, r.why, strlen(r.why)); }
#undef C_FACT
    c_out_close(&o);
    return e ? CX_CORRUPT : CX_OK;
}
