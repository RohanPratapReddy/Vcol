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
        c_slice_file(a, 0, k);
        if (c_has(a, "deep")) { rc = c_deep(a, f, &bad); continue; }
        if (c_pkg_is(f)) { const int no = c_pkg_check(a, f); if (no == CX_NONE) bad = 1; else rc = no; continue; }
        int db = vdb_is(c_path(f)) == 1;
        const int trust = t && c_has(a, "untrusted");                  /* it is judged, or its seal is checked, before anything of it is read */
        if (!t && c_has(a, "untrusted") && (db || use || c_hides(c_path(f)))) {      /* every table of it */
            W5SafeTable *l = NULL;
            uint32_t n = 0;
            if ((rc = c_safe_list(a, f, use, &l, &n))) break;
            if (n && !strcmp(l[0].database, "archive")) rc = c_arc_stranger(a, f, VAC_DO_TEST);      /* its files; that reads its tables too */
            else for (uint32_t q = 0; q < n && !rc; q++) {
                char *at = *l[q].name ? vdb_address(c_path(f), l[q].database, l[q].name) : c_dup(c_path(f), strlen(c_path(f)));
                W5Many *s = l[q].rows || !*l[q].name ? c_open(a, at, &rc) : NULL;      /* one without rows has no segment that could be opened */
                free(at);
                if (rc) c_note("%s.%s: this table", l[q].database, l[q].name);
                w5set_close(s);
            }
            w5_safe_tables_free(l, n);
            if (!rc) c_note("%s: good", f);
            continue;
        }
        if ((t || use) && !db && !trust && !(!use && c_lists(c_path(f)))) rc = c_say(VU_E_ARG, "%s holds one table and no databases: leave --table and --db out", f);
        else if ((t || use) && (c_has(a, "untrusted") || c_has(a, "secret-file")) && !trust) rc = c_usage("--secret-file is for files with one table: leave --table and --db out");
        else if (c_has(a, "untrusted") || c_has(a, "secret-file")) {
            char *at = t ? vdb_address(c_path(f), use ? use : "main", t) : c_dup(c_path(f), strlen(c_path(f)));
            W5Many *s = c_open(a, at, &rc);
            free(at);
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
            W5FileTables l;
            const int several = c_lists(c_path(f)) && !w5file_tables(c_path(f), &l, err, sizeof err);
            uint32_t hit = 0;
            for (uint32_t q = 0; q < (several ? l.n : 1) && !rc; q++) {
                if (several && t && strcmp(l.t[q].name, t)) continue;
                char *at = several ? vdb_address(c_path(f), "main", l.t[q].name) : c_dup(c_path(f), strlen(c_path(f)));
                const int e = vu_validate(at, NULL, NULL, &r, err, sizeof err);
                hit++;
                if (e) rc = c_say(e, "%s", err);
                else { if (!r.ok) { rc = CX_CORRUPT; if (several) c_note("%s: this table", l.t[q].name); c_list(c_form(a), &r.json, NULL, keys); } vu_report_free(&r); }
                free(at);
            }
            if (!rc && !hit) rc = c_say(VU_E_NOTFOUND, "%s: there is no table '%s'", f, t);
            if (several) w5file_tables_free(&l);
        }
        if (!rc && !bad && db && !t && !use && vac_is(c_path(f))) rc = c_arc_verify(f);      /* its tables are in order: now the files in it. It says "good" itself */
        else if (!rc && !bad) c_note("%s: good", f);
        if (!rc) { c_waits(f); c_sealed(f); }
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
    const int pq = c_has(a, "pq"), strong = c_has(a, "strong");
    if (strong && !pq) return c_usage("--strong belongs to --pq");
    if (pq && c_has(a, "secret")) return c_usage("--pq makes a pair of keys, --secret something else: one of the two");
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
        if (!rc && pq) { const int r = vsl_keygen(c_path(p), c_path(q), pw, strong, fp, err, sizeof err); if (r) rc = c_say(r, "%s", err); }
        else if (!rc && w5_keygen(c_path(p), c_path(q), pw, fp, err, sizeof err)) rc = c_w5(err);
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
/* ---- seals (utils/seal/seal.h) */
typedef struct { VslKey *k[8]; uint32_t n; } CKeys;
static void c_keys_free(CKeys *l) { while (l->n) vsl_key_free(l->k[--l->n]); }
static int c_keys_read(const CArgs *a, const char *opt, const char *pw, CKeys *l) {      /* every --opt FILE */
    char err[512] = "";
    for (uint32_t k = 0; k < a->nv; k++) {
        if (strcmp(a->v[k].o->name, opt)) continue;
        a->v[k].seen = 1;
        if (l->n == 8) return c_usage("at most 8 times --%s", opt);
        const int r = vsl_key_read(&l->k[l->n], c_path(a->v[k].val), pw, err, sizeof err);
        if (r) return c_say(r, "%s%s", err, r == VU_E_PERM && !pw ? " (--password)" : "");
        l->n++;
    }
    return CX_OK;
}
/* --key, or without it a password. again: it is a new one */
static int c_keys_get(const CArgs *a, int again, CKeys *l) {
    char err[512] = "";
    const int file = c_has(a, "key");
    int rc;
    char *pw = c_password(a, again && !file, &rc);
    if (!rc && !file && !pw) pw = c_ask_password(again, &rc);
    if (!rc && file) rc = c_keys_read(a, "key", pw, l);
    else if (!rc) {
        const int r = vsl_key_password(&l->k[l->n], pw, err, sizeof err);
        if (r) rc = c_say(r, "%s", err); else l->n++;
        if (!rc && again && strlen(pw) >= 8 && strlen(pw) < 14) c_note("a password this short can be found by trying: 14 characters or more, or a pair of keys (vcol keygen NAME --pq)");
    }
    c_forget(pw);
    return rc;
}
static void c_seal_say(const VslInfo *i) {
    char when[40] = "";
    const time_t t = (time_t)(i->time / 1000);
    struct tm g;
#ifdef _WIN32
    const int ok = !gmtime_s(&g, &t);
#else
    const int ok = gmtime_r(&t, &g) != NULL;
#endif
    if (ok) strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S UTC", &g);
    c_note("seal %llu, made %s as the computer of the sealer says", (unsigned long long)i->number, when);
    if (*i->attributes) { char s[4097]; size_t n = strlen(i->attributes); memcpy(s, i->attributes, n + 1); while (n && s[n - 1] == '\n') s[--n] = 0; c_note("%s", s); }
    for (uint32_t k = 0; k < i->nproofs; k++) if (strcmp(i->fp[k], i->who)) c_note("it also has a proof by %s", i->fp[k]);
}
static int c_seal_fail(int r, const char *err) { const int rc = c_say(r, "%s", err); return r == VU_E_PERM ? CX_FAIL : rc; }      /* the key does not fit: neither right nor wrong */
static int c_check_seal(CArgs *a, const char *f) {
    char err[512] = "";
    CKeys own = {{0}, 0}, from = {{0}, 0};
    VslInfo i;
    int rc = c_keys_get(a, 0, &own);
    if (!rc) rc = c_keys_read(a, "from", NULL, &from);
    if (!rc) {
        VslOpen o = {.quick = c_has(a, "quick"), .remember = c_has(a, "remember"), .min_number = c_num(a, "min-seal", 0), .argon_max_kib = c_num(a, "argon-max", 0) >> 10, .file = c_opt(a, "name")};
        const VslKey *const *k = (const VslKey *const *)own.k;
        if (from.n) { o.keys = (const VslKey *const *)from.k; o.nkeys = from.n; o.own = k; o.nown = own.n; } else { o.keys = k; o.nkeys = own.n; }
        const int r = vsl_check(f, &o, &i, err, sizeof err);
        if (r) rc = c_seal_fail(r, err);
        else {
            fprintf(c_file ? c_file : stdout, "%s\n", i.who);
            c_seal_say(&i);
            if (!i.whole) c_note("--quick: the data itself was not compared");
        }
    }
    c_keys_free(&own); c_keys_free(&from);
    return rc;
}
/* 0 only when the signature or the seal is there and right */
static int c_check(CArgs *a) {
    char err[512] = "", fp[65] = "", attr[4097] = "";
    const char *f = c_path(a->pos[0]), *key = c_opt(a, "key"), *sig = c_opt(a, "sig");
    if (c_has(a, "forget")) { const int r = vsl_forget(f, err, sizeof err); return r ? c_say(r, "%s", err) : CX_OK; }
    if (!sig && !c_has(a, "inside")) {                                /* what is there: a seal, or a signature in a file of its own */
        VslInfo i;
        const int r = vsl_info(f, &i, err, sizeof err);
        if (key ? vsl_key_is(c_path(key)) : r == VU_E_CORRUPT || (!r && i.sealed) || c_has(a, "password") || c_has(a, "password-file")) return c_check_seal(a, f);
    }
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
static int c_seal_new(CArgs *a) {
    char err[512] = "";
    const int hide = c_has(a, "hide");
    const char *argon = c_opt(a, "argon"), *cipher = c_opt(a, "cipher");
    if (a->n == 2 && !hide) return c_usage("a seal stands in the file itself and hides nothing: one name. A new file that nobody can read: --hide (password or keys) or --secret-file");
    if (a->n == 1 && hide) return c_usage("--hide needs the name of the new file, like %s x", a->pos[0]);
    const int shape = c_has(a, "hide-structure");
    if (hide && shape) return c_usage("--hide encrypts everything, --hide-structure only names, types and statistics: one of them");
    if (cipher && !hide) return c_usage("--cipher belongs to --hide");
    if (!hide && !shape && c_has(a, "to")) return c_usage("--to belongs to --hide and --hide-structure: a seal alone hides nothing");

    if (argon && strcmp(argon, "id") && strcmp(argon, "d")) return c_usage("--argon takes id or d");
    if (cipher && strcmp(cipher, "auto") && strcmp(cipher, "aes") && strcmp(cipher, "chacha")) return c_usage("--cipher takes auto, aes or chacha");
    CKeys own = {{0}, 0}, to = {{0}, 0};
    VslInfo was, now;
    memset(&was, 0, sizeof was); memset(&now, 0, sizeof now);
    int rc = c_keys_get(a, 1, &own);
    if (!rc) rc = c_keys_read(a, "to", NULL, &to);
    if (!rc) {
        const VslSeal o = {.keys = (const VslKey *const *)own.k, .nkeys = own.n, .to = (const VslKey *const *)to.k, .nto = to.n, .level = hide ? 3 : shape ? 2 : 1, .each = c_has(a, "each"), .argon_d = argon && !strcmp(argon, "d"),
                           .cipher = !cipher || !strcmp(cipher, "auto") ? VSL_AUTO : !strcmp(cipher, "aes") ? VSL_AES : VSL_CHACHA, .replace = c_has(a, "force"), .file = c_opt(a, "name"), .note = c_opt(a, "note"),
                           .out = hide ? c_path(a->pos[1]) : NULL, .was = &was, .now = &now};
        const int r = vsl_seal(c_path(a->pos[0]), &o, err, sizeof err);
        if (r) rc = c_say(r, "%s", err);
        else {
            fprintf(c_file ? c_file : stdout, "%s\n", now.who);
            if (shape) c_note("without the key it does not open any more. Its values stand in it as before, packed but not encrypted");
            c_note("%s: seal %llu", a->pos[hide], (unsigned long long)now.number);
            if (now.argon_kib && now.argon_kib < 256u << 10) c_note("there was memory for %u MiB only, so the password is easier to try than usual", now.argon_kib >> 10);
            for (uint32_t k = 0; k < was.nproofs && !hide; k++) {
                int kept = 0;
                for (uint32_t q = 0; q < now.nproofs; q++) kept |= !strcmp(was.fp[k], now.fp[q]);
                if (!kept) c_note("the proof of %s went with the old seal", was.fp[k]);
            }
        }
    }
    c_keys_free(&own); c_keys_free(&to);
    return rc;
}
/* ---- --seal-key and its like, for every other command */
static int c_seal_keys(const CArgs *a, CKeys *l) {
    char err[512] = "";
    int rc;
    char *pw = c_password_as(a, "seal-password", "seal-password-file", 0, &rc);
    int file = 0;
    for (uint32_t k = 0; k < a->nv; k++) file |= !strcmp(a->v[k].o->name, "seal-key");
    if (!rc && file) rc = c_keys_read(a, "seal-key", pw, l);          /* then the password is the one of the key */
    else if (!rc && !pw) rc = c_usage("--seal-to goes with --seal-key");
    else if (!rc) { const int r = vsl_key_password(&l->k[0], pw, err, sizeof err); if (r) rc = c_say(r, "%s", err); else l->n = 1; }
    c_forget(pw);
    return rc;
}
static CKeys c_sealers;                                               /* asked for once, also when a command opens many files */
static int c_seal_load(const CArgs *a) { return c_sealers.n ? CX_OK : c_seal_keys(a, &c_sealers); }
static VslOpen c_seal_how(void) { const VslKey *const *k = (const VslKey *const *)c_sealers.k; return (VslOpen){.keys = k, .nkeys = c_sealers.n, .own = k, .nown = c_sealers.n}; }
/* a command that reads: every sealed file among its arguments is opened through its seal, and the command gets the name of that view from c_path. So each MiB is compared before it is used, and what
 * is hidden or encrypted is decrypted in memory. A .vcol file without a seal is an error then: who gives a key wants it checked */
static void c_seal_done(void) { while (c_nmounts) { CMount *m = &c_mounts[--c_nmounts]; vsl_unmount(m->name); free(m->real); m->real = m->name = NULL; } }
static int c_seal_mounts(const CArgs *a) {
    char err[512] = "";
    const char *cmd = a->cmd->name;
    const uint32_t made = !strcmp(cmd, "merge") ? 0 : !strcmp(cmd, "cp") || !strcmp(cmd, "export") || !strcmp(cmd, "backup") || !strcmp(cmd, "import") ? 1 : UINT32_MAX;      /* what it writes */
    for (uint32_t k = 0; k < a->n; k++) {
        const char *f = a->pos[k], *p = c_path(f);
        VslInfo i;
        if (c_mounted(f) || vu_exists(p) != 1 || k == made) continue;
        int r = vsl_info(p, &i, err, sizeof err), rc;
        if (!r && !i.sealed && vu_is_vcol(p) != 1 && vdb_is(p) != 1) continue;      /* a CSV file, a pattern that is also the name of a file */
        if ((rc = c_seal_load(a))) return rc;
        const VslOpen o = c_seal_how();
        if (!r && !i.sealed) return c_say(VU_E_CORRUPT, "%s: it has no seal", f);
        if (!r && i.kind == VSL_LOOKUP && i.level < 2) { if ((r = vsl_check(p, &o, NULL, err, sizeof err))) return c_seal_fail(r, err); continue; }
        if (c_nmounts == sizeof c_mounts / sizeof *c_mounts) return c_usage("at most %u sealed files in one command", c_nmounts);
        char *name = NULL;
        if ((r = vsl_mount(p, &o, &name, NULL, err, sizeof err))) return c_seal_fail(r, err);
        c_mounts[c_nmounts++] = (CMount){c_dup(f, strlen(f)), name};
    }
    return CX_OK;
}
/* a command that may change a file that is sealed: its first argument, of import the second. With a private key or the password its seal goes off, the command runs, and it is sealed again; when the
 * command fails, or the program dies, everything is as before. With a public key a change is refused as always, and the command only reads */
static int c_seal_run(CArgs *a) {
    char err[512] = "";
    CKeys to = {{0}, 0};
    const VslKey *own[8];
    uint32_t n = 0;
    VslInfo i;
    const uint32_t at = !strcmp(a->cmd->name, "import");
    if (a->n <= at) return c_usage("which file is to be changed?");
    int rc = c_seal_load(a);
    if (!rc) rc = c_keys_read(a, "seal-to", NULL, &to);
    if (rc) { c_keys_free(&to); return rc; }
    const char *was = a->pos[at], *f = c_path(was);
    int r = vsl_info(f, &i, err, sizeof err);
    if (r) rc = c_say(r, "%s", err);
    else if (!i.sealed) rc = c_say(VU_E_CORRUPT, "%s: it has no seal", was);
    else if (i.level == 3) rc = c_say(VU_E_UNSUPPORTED, "%s: an encrypted file is read as it is, but not changed: vcol unseal makes a file of it", was);
    for (uint32_t k = 0; k < c_sealers.n; k++) if (vsl_key_private(c_sealers.k[k])) own[n++] = c_sealers.k[k];
    if (!rc && !n) { if (!(rc = c_seal_mounts(a))) rc = a->cmd->run(a); c_seal_done(); }
    else if (!rc) {
        VslChange *c = NULL;
        VslInfo now;
        memset(&now, 0, sizeof now);
        const VslSeal o = {.keys = own, .nkeys = n, .to = (const VslKey *const *)to.k, .nto = to.n, .now = &now};
        if ((r = vsl_change_begin(f, &o, &c, err, sizeof err))) rc = c_seal_fail(r, err);
        else {
            rc = a->cmd->run(a);
            if (rc > CX_NONE) c_note("%s: nothing of this was kept", was);
            if ((r = vsl_change_end(c, rc <= CX_NONE, err, sizeof err))) rc = c_say(r, "%s", err);
            else if (now.sealed) c_note("%s: seal %llu", was, (unsigned long long)now.number);
        }
    }
    c_keys_free(&to);
    return rc;
}
static int c_unseal_new(CArgs *a) {
    char err[512] = "";
    const char *out = a->n == 2 ? c_path(a->pos[1]) : NULL;
    const int force = c_has(a, "force"), blind = force && !out && !c_has(a, "key") && !c_has(a, "password") && !c_has(a, "password-file");
    CKeys own = {{0}, 0}, from = {{0}, 0};
    VslInfo i;
    int rc = blind ? CX_OK : c_keys_get(a, 0, &own);
    if (!rc) rc = c_keys_read(a, "from", NULL, &from);
    if (!rc) {
        VslInfo have;
        const int hidden = !vsl_info(c_path(a->pos[0]), &have, err, sizeof err) && have.level >= 2, all = hidden && have.level == 3, pw = !c_has(a, "key");
        VslOpen o = {.argon_max_kib = c_num(a, "argon-max", 0) >> 10};
        const VslKey *const *k = (const VslKey *const *)own.k;
        if (from.n) { o.keys = (const VslKey *const *)from.k; o.nkeys = from.n; } else if (!all || pw) { o.keys = k; o.nkeys = own.n; }
        if (hidden) { o.own = k; o.nown = own.n; }
        const int r = vsl_unseal(c_path(a->pos[0]), out, &o, blind, force && out, &i, err, sizeof err);
        if (r) rc = c_seal_fail(r, err);
        else if (i.proven) c_note("it was sealed by %s", i.who);
        else c_note("the seal is off; nothing was proven");
    }
    c_keys_free(&own); c_keys_free(&from);
    return rc;
}
static int c_seal_cmd(CArgs *a, int open) {
    char err[512] = "";
    uint8_t s[32];
    const char *f = c_opt(a, "secret-file");
    if (!f) return open ? c_unseal_new(a) : c_seal_new(a);
    if (a->n != 2) return c_usage("--secret-file needs the name of the new file");
    if (c_has(a, "key") || c_has(a, "to") || c_has(a, "from") || c_has(a, "hide") || c_has(a, "password") || c_has(a, "password-file")) return c_usage("--secret-file goes alone: it is the older way, with no seal inside");
    int rc = vcol_name_free(c_path(a->pos[1]), err, sizeof err);
    if (rc) return c_say(rc, "%s", err);
    rc = c_secret(f, s);
    if (!rc && vu_exists(c_path(a->pos[1])) == 1 && !c_has(a, "force")) rc = c_say(VU_E_EXISTS, "%s: it exists already (--force replaces it)", a->pos[1]);
    if (!rc && (open ? w5_unseal : w5_seal)(c_path(a->pos[0]), c_path(a->pos[1]), s, err, sizeof err)) rc = c_w5(err);
    memset(s, 0, sizeof s);
    return rc;
}
static int c_seal(CArgs *a) { return c_seal_cmd(a, 0); }
static int c_unseal(CArgs *a) { return c_seal_cmd(a, 1); }
static int c_perms(CArgs *a) {
    static const char *const names[] = {"permissions", "name", "internal versions", "file"};
    const char *allow = c_opt(a, "allow"), *deny = c_opt(a, "deny"), *set = c_opt(a, "set"), *inner = c_opt(a, "internal");
    const int change = allow || deny || set || inner;
    char err[512] = "";
    VcolPermsNew o;
    memset(&o, 0, sizeof o);
    if (inner && strcmp(inner, "on") && strcmp(inner, "off")) return c_usage("--internal takes on or off");
    if (!change && (c_has(a, "drop-versions") || c_has(a, "unsign") || c_has(a, "now"))) return c_usage("what is to change? --allow, --deny, --set or --internal");
    if (c_has(a, "drop-versions") && (!inner || strcmp(inner, "off"))) return c_usage("--drop-versions belongs to --internal off");
    if ((set && vcol_perms_parse(set, &o.set, err, sizeof err)) || (allow && vcol_perms_parse(allow, &o.allow, err, sizeof err)) || (deny && vcol_perms_parse(deny, &o.deny, err, sizeof err))) return c_usage("%s", err);
    o.flags = (set ? VCOL_PERMS_SET : 0) | (c_has(a, "now") ? VCOL_PERMS_NOW : 0) | (c_has(a, "unsign") ? VCOL_PERMS_UNSIGN : 0) | (c_has(a, "drop-versions") ? VCOL_PERMS_DROP : 0);
    o.inner = inner ? !strcmp(inner, "on") ? 1 : -1 : 0;
    if (c_has(a, "drop-versions") && !c_sure("The versions kept inside %s are deleted for good.", a->n == 1 ? a->pos[0] : "these files")) return CX_NONE;
    int rc = CX_OK;
    COut t;
    c_out_open(&t, c_form(a), 4, names);
    for (uint32_t k = 0; !rc && k < a->n; k++) {
        VcolPerms p;
        char s[9];
        const int r = change ? vcol_perms_change(c_path(a->pos[k]), &o, &p, err, sizeof err) : vcol_perms_get(c_path(a->pos[k]), &p, err, sizeof err);
        if (r) { rc = c_say(r, "%s", err); break; }
        vcol_perms_text(p.bits, s);
        const char *name = vcol_perms_name(p.bits), *in = p.inner ? "on" : "off";
        c_out(&t, CT_TEXT, s, 8);
        if (name) c_out(&t, CT_TEXT, name, strlen(name)); else c_out(&t, CT_NULL, NULL, 0);
        c_out(&t, CT_TEXT, in, strlen(in)); c_out(&t, CT_TEXT, a->pos[k], strlen(a->pos[k]));
        if (p.differ) c_note("%s: %llu of its %llu files allow something else than the first one. Shown is what all allow; --set makes them equal", a->pos[k], (unsigned long long)p.differ, (unsigned long long)p.files);
    }
    c_out_close(&t);
    return rc;
}
/* a command that only says what a file is does not ask if it may be read */
static int c_go(CArgs *a) {
    static int (*const look[])(CArgs *) = {c_ls, c_stat, c_du, c_file_cmd, c_verify, c_perms};
    int only = 0;
    for (size_t k = 0; k < sizeof look / sizeof *look; k++) only |= a->cmd->run == look[k];
    if (only) vcol_perms_look(1);
    const int rc = a->cmd->run(a);
    if (only) vcol_perms_look(-1);
    return rc;
}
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
