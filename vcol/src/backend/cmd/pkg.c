/* pkg.c: "vcol pkg": data and all that belongs to them as one file. utils/package does the work */

static const char *c_pkg_to;                                           /* -o NAME, taken off by c_run: this command writes the package there, and not its messages */
typedef struct { char *real, *folder, *one; int no; } CPkg;
static CPkg c_pkgs[16]; static uint32_t c_npkgs;
static int c_pkg_is(const char *s) { const size_t n = strlen(s); return n > 9 && !strcmp(s + n - 9, ".pkg.vcol") && vcol_package_is(c_path(s)) != 0; }
/* a package with one file of data stands for that file, for commands that only read tables. NULL: not here */
static const char *c_pkg_path(const char *s) {
    static const char *const whole[] = {"pkg", "ls", "file", "sum", "du", "stat", "verify", "check", "archive", "net", "history", "config", "work"};
    const size_t n = strlen(s); const int changes = c_cmd_changes();
    if (n < 10 || strcmp(s + n - 9, ".pkg.vcol") || !c_name || changes || c_host_only) return NULL;
    for (size_t k = 0; k < sizeof whole / sizeof *whole; k++) if (!strcmp(whole[k], c_name)) return NULL;
    if (!strcmp(c_name, "cp") || !strcmp(c_name, "mv") || !strcmp(c_name, "rm") || !strcmp(c_name, "repair") || !strcmp(c_name, "backup")) return NULL;
    for (uint32_t k = 0; k < c_npkgs; k++) if (!strcmp(c_pkgs[k].real, s)) return c_pkgs[k].one;
    if (c_npkgs == sizeof c_pkgs / sizeof *c_pkgs || !vcol_package_is(s)) return NULL;
    CPkg *p = &c_pkgs[c_npkgs++]; char err[600] = ""; memset(p, 0, sizeof *p); p->real = c_dup(s, n);
    const int r = vcol_package_mount(s, &p->folder, &p->one, err, sizeof err);
    if (r) c_say(r, "%s", err); else if (!p->one) c_note("%s holds several files: vcol pkg list %s, then name one with %s::NAME", s, s, s);
    return p->one;
}
static void c_pkg_done(void) { while (c_npkgs) { CPkg *p = &c_pkgs[--c_npkgs]; if (p->folder) vcol_package_unmount(p->folder); free(p->real); free(p->folder); free(p->one); memset(p, 0, sizeof *p); } c_pkg_to = NULL; }

static int c_pkg_ask(const char *what, const char *path, const char *more, WJDoc *j, WJBuf *out, int *rc) {      /* -> the answer in j, or -1 */
    WJBuf q = {0}; char err[2048] = ""; c_put(&q, "{\"do\":\""); c_put(&q, what); c_put(&q, "\""); c_set_text(&q, "path", path); if (more) c_put(&q, more); c_put(&q, "}"); wj_init(j);
    const int r = vcol_package((const char *)q.p, q.n, out, err, sizeof err); free(q.p); *rc = CX_OK;
    if (r) { *rc = c_say(r, "%s", err); return -1; }
    return wj_parse(j, out->p, out->n) < 0 ? -1 : 0;
}
static void c_pkg_rows(COut *o, const WJDoc *j, int64_t l, const char *before) {      /* the files; those in a Config.vcol behind it */
    uint64_t i = (uint64_t)l + 1; char s[24];
    for (uint64_t z = 0, n = l < 0 ? 0 : j->node[l].n; z < n; z++, i = wj_next(j, i)) {
        char *name = c_member_text(j, (int64_t)i, "name"), *kind = c_member_text(j, (int64_t)i, "kind"); const int64_t b = c_member(j, (int64_t)i, "bytes"), in = c_member(j, (int64_t)i, "files"); WJBuf t = {0};
        c_put(&t, before); c_put(&t, name); c_out(o, CT_TEXT, (const char *)t.p, t.n); c_out(o, CT_TEXT, kind, strlen(kind)); const uint64_t v = b >= 0 ? (uint64_t)j->node[b].v.i : 0;
        if (o->form == CP_TABLE) { c_size(v, s); c_out(o, CT_TEXT, s, strlen(s)); } else c_outf(o, CT_NUMBER, "%llu", (unsigned long long)v);
        if (in >= 0) { wjb_put(&t, "/", 2); c_pkg_rows(o, j, in, (const char *)t.p); }
        free(t.p); free(name); free(kind);
    }
}
static int c_pkg_list(const CArgs *a, const char *file) {
    static const char *const cols[] = {"name", "kind", "size"}; WJDoc j; WJBuf out = {0}; int rc; COut o;
    if (!c_pkg_ask("list", c_path(file), NULL, &j, &out, &rc)) {
        c_out_open(&o, c_form(a), 3, cols); c_pkg_rows(&o, &j, c_member(&j, 0, "files"), ""); c_out_close(&o);
        const int64_t s = c_member(&j, 0, "state"), at = s >= 0 && j.node[s].t == WJ_OBJ ? c_member(&j, s, "packed") : -1, n = c_member(&j, 0, "parts");
        if (at >= 0 && j.node[at].t == WJ_INT) { char when[40] = ""; const time_t t = (time_t)(j.node[at].v.i / 1000); const struct tm *m = gmtime(&t); if (m) strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S UTC", m); c_note("packed %s%s", when, n >= 0 && j.node[n].v.i > 1 ? ", in parts" : ""); }
    }
    wj_free(&j); free(out.p); return rc;
}
static int c_pkg_check(const CArgs *a, const char *file) {
    static const char *const cols[] = {"name", "right", "why"}; WJDoc j; WJBuf out = {0}; int rc, wrong = 0; COut o;
    if (!c_pkg_ask("check", c_path(file), c_has(a, "untrusted") ? ",\"untrusted\":true" : NULL, &j, &out, &rc)) {
        const int64_t l = c_member(&j, 0, "files"); uint64_t i = (uint64_t)l + 1; c_out_open(&o, c_form(a), 3, cols);
        for (uint64_t z = 0, n = l < 0 ? 0 : j.node[l].n; z < n; z++, i = wj_next(&j, i)) { char *name = c_member_text(&j, (int64_t)i, "name"), *why = c_member_text(&j, (int64_t)i, "why"); const int64_t ok = c_member(&j, (int64_t)i, "ok"); const int yes = ok >= 0 && j.node[ok].t == WJ_TRUE; wrong |= !yes; c_out(&o, CT_TEXT, name, strlen(name)); c_out(&o, CT_TEXT, yes ? "yes" : "no", yes ? 3 : 2); c_out(&o, CT_TEXT, why ? why : "", why ? strlen(why) : 0); free(name); free(why); }
        c_out_close(&o);
    }
    wj_free(&j); free(out.p); return rc ? rc : wrong ? CX_NONE : CX_OK;
}
static int c_bytes_of(const char *s, uint64_t *n) {                    /* 100M, 4G, 65536 */
    char *e; errno = 0; const unsigned long long v = strtoull(s, &e, 10); int up = 0; if (e == s || errno || *s == '-') return -1;
    if (*e) { const char *u = strchr("KMGT", *e & ~32); if (!u || !*u || (e[1] && strcmp(e + 1, "B") && strcmp(e + 1, "iB"))) return -1; up = 10 * (int)(u - "KMGT" + 1); }
    if (v > (UINT64_MAX >> 1) >> up) return -1;
    *n = (uint64_t)v << up; return 0;
}
static int c_pkg(CArgs *a) {
    static const char *const word[] = {"list", "check", "unpack", "join"}; int k = 0, rc; while (k < 4 && strcmp(word[k], a->pos[0])) k++;
    if (k < 4 && a->n < 2 && vu_exists(c_path(a->pos[0])) == 1) k = 4;      /* a file that is called so */
    WJDoc j; WJBuf out = {0}, q = {0}; char err[2048] = "";
    if (k < 4) {
        if (a->n < 2 || (k < 2 && a->n > 2) || a->n > 3 || (k == 3 && a->n < 3)) return c_usage(k == 3 ? "pkg join PART NEW.pkg.vcol" : k == 2 ? "pkg unpack FILE [FOLDER]" : "pkg %s FILE", word[k]);
        if (!k) return c_pkg_list(a, a->pos[1]);
        if (k == 1) return c_pkg_check(a, a->pos[1]);
        if (a->n > 2) c_set_text(&q, "to", c_path(a->pos[2]));
        if (k == 2) { c_set_text(&q, "as", c_opt(a, "as")); if (c_has(a, "untrusted")) c_put(&q, ",\"untrusted\":true"); }
        c_put(&q, ""); wjb_put(&q, "", 1);
        if (!c_pkg_ask(word[k], c_path(a->pos[1]), (const char *)q.p, &j, &out, &rc)) { const int64_t l = c_member(&j, 0, k == 2 ? "files" : "written"); uint64_t i = (uint64_t)l + 1; for (uint64_t z = 0, n = l < 0 ? 0 : j.node[l].n; z < n; z++, i = wj_next(&j, i)) c_note("%.*s", (int)j.node[i].v.s.b, (const char *)j.text + j.node[i].v.s.a); if (k == 2 && c_member(&j, 0, "programs") >= 0) c_note("its programs run only when you have approved them (vcol db FILE code)"); }
        wj_free(&j); free(out.p); free(q.p); return rc;
    }
    uint64_t part = 0; const char *p = c_opt(a, "part"); if (c_has(a, "untrusted") || c_opt(a, "as")) return c_usage("--untrusted and --as are for packages that are there: vcol pkg unpack FILE");
    if (p && (c_bytes_of(p, &part) || part < 65536)) return c_usage("--part %s: a size from 64K on, like 100M or 4G", p);
    c_put(&q, "{\"do\":\"pack\",\"what\":["); for (uint32_t z = 0; z < a->n; z++) { const char *f = c_path(a->pos[z]); if (z) c_put(&q, ","); wj_quote((const uint8_t *)f, strlen(f), 0, &q); } c_put(&q, "]");
    if (c_pkg_to) c_set_text(&q, "to", c_path(c_pkg_to));
    if (part) c_putf(&q, ",\"part\":%llu", (unsigned long long)part);
    if (c_has(a, "no-history")) c_put(&q, ",\"history\":false");
    if (c_has(a, "no-versions")) c_put(&q, ",\"versions\":false");
    c_set_num(a, &q, "repair", "repair");
    const int all = c_has(a, "all-logs"), some = c_has(a, "logs"); if (all || some) c_put(&q, all ? ",\"logs\":\"all\"" : ",\"logs\":true"); else if (c_opt(a, "log")) { int n = 0; c_put(&q, ",\"logs\":["); for (uint32_t z = 0; z < a->nv; z++) if (!strcmp(a->v[z].o->name, "log")) { const char *f = c_path(a->v[z].val); if (n++) c_put(&q, ","); wj_quote((const uint8_t *)f, strlen(f), 0, &q); } c_put(&q, "]"); }
    c_put(&q, "}"); const int r = vcol_package((const char *)q.p, q.n, &out, err, sizeof err); free(q.p); wj_init(&j);
    if (r) { free(out.p); return c_say(r, "%s", err); }
    if (wj_parse(&j, out.p, out.n) >= 0) {
        static const char *const what[] = {"history", "who changed what, and when", "programs", "its triggers, procedures and rights", "pages", "summaries and pages, with the words written there", "notes", "notes", "versions", "older states of the data", "logs", "logs: who did what on this computer"};
        const int64_t w = c_member(&j, 0, "written"), l = c_member(&j, 0, "left_out"), t = c_member(&j, 0, "tells"), b = c_member(&j, 0, "bytes"), e = c_member(&j, 0, "other_events"); uint64_t i = (uint64_t)w + 1; char s[24];
        for (uint64_t z = 0, n = w < 0 ? 0 : j.node[w].n; z < n; z++, i = wj_next(&j, i)) c_note("%.*s", (int)j.node[i].v.s.b, (const char *)j.text + j.node[i].v.s.a);
        if (b >= 0) c_note("%s", c_size((uint64_t)j.node[b].v.i, s));
        if (l >= 0 && j.node[l].n) { WJBuf m = {0}; i = (uint64_t)l + 1; for (uint64_t z = 0; z < j.node[l].n && z < 20; z++, i = wj_next(&j, i)) { if (z) c_put(&m, ", "); wjb_put(&m, j.text + j.node[i].v.s.a, j.node[i].v.s.b); } c_note("not in it, because they are no Vcol files: %.*s%s", (int)m.n, (const char *)m.p, j.node[l].n > 20 ? ", .." : ""); free(m.p); }
        if (t >= 0 && j.node[t].n) { c_note("besides the data, whoever gets it can read:"); i = (uint64_t)t + 1; for (uint64_t z = 0; z < j.node[t].n; z++, i = wj_next(&j, i)) for (int k2 = 0; k2 < 12; k2 += 2) if (strlen(what[k2]) == j.node[i].v.s.b && !memcmp(what[k2], j.text + j.node[i].v.s.a, (size_t)j.node[i].v.s.b)) c_note("  %s", what[k2 + 1]); }
        if (e >= 0 && j.node[e].v.i) c_note("%llu lines of the logs are not about these data", (unsigned long long)j.node[e].v.i);
    }
    wj_free(&j); free(out.p); return CX_OK;
}
