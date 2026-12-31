/* cli.c: part of the program vcol (cmd/cmd.c includes it): "vcol dev": compilers and languages of this computer, for code in a file system. Every command becomes one question to vcol_code (code/code.h), which checks everything */

static char *c_dev_dup(const WJDoc *j, int64_t x) {                   /* a text of a list. free() */
    return x >= 0 && j->node[x].t == WJ_STR ? c_dup((const char *)j->text + j->node[x].v.s.a, (size_t)j->node[x].v.s.b) : NULL;
}
/* what a program has said, for a terminal: lines stay, all else that could change it is shown as text */
static void c_dev_text(const char *t, uint64_t n) {
    FILE *f = c_file ? c_file : stdout; if (!n) return;
    if (!c_tty(f)) { fwrite(t, 1, n, f); if (t[n - 1] != '\n') fputc('\n', f); return; }
    WJBuf b = {0}; for (uint64_t k = 0; k < n;) { uint64_t e = k; while (e < n && t[e] != '\n') e++; for (uint64_t s = k; s < e;) { uint64_t z = s; while (z < e && t[z] != '\t') z++; c_clean((const uint8_t *)t + s, z - s, 0, &b); if (z < e) c_put(&b, "\t"); s = z + 1; } c_put(&b, "\n"); k = e + 1; }
    fwrite(b.p, 1, b.n, f); free(b.p);
}
static void c_dev_names(const WJDoc *j, int64_t x, const char *key, const char *before) {      /* a list of texts, one a line, for people */
    const int64_t l = c_member(j, x, key); if (l < 0 || j->node[l].t != WJ_ARR) return;
    uint64_t c = (uint64_t)l + 1; for (uint32_t k = 0; k < j->node[l].n; k++, c = wj_next(j, c)) { char *s = c_dev_dup(j, (int64_t)c); if (s) c_note("%s%s", before, s); free(s); }
}
static int c_dev_ask(Vfs *v, const WJBuf *q, WJBuf *o) {
    char err[1200] = ""; CExtFar f = {0, 0}; o->n = 0; c_stoppable = 1; vcol_external_watch(&c_stop, c_ext_far, &f); const int r = vcol_code(v, (const char *)q->p, q->n, o, err, sizeof err); vcol_external_watch(NULL, NULL, NULL); c_stoppable = 0;
    if (f.shown) fputs("\r    \r", stderr);
    return c_stop ? CX_STOPPED : r ? c_say(r, "%s", err) : CX_OK;
}
static void c_dev_start(WJBuf *q, const char *what, const char *folder) { q->n = 0; c_put(q, "{\"do\":"); wj_quote((const uint8_t *)what, strlen(what), 0, q); if (folder) c_set_text(q, "folder", folder); }
static int c_dev_ran(const CArgs *a, const WJBuf *o) {               /* the answer of a run */
    if (c_form(a) == CP_JSON) c_json_line(o);
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o->p, o->n), ok = c_member(&j, x, "ok"), s = c_member(&j, x, "steps"), m = c_member(&j, x, "messages"), t = c_member(&j, x, "tests"), u = c_member(&j, x, "out"); const int good = ok >= 0 && j.node[ok].t == WJ_TRUE;
    if (c_form(a) != CP_JSON) {
        uint64_t c = (uint64_t)s + 1; for (uint32_t k = 0; s >= 0 && k < j.node[s].n; k++, c = wj_next(&j, c)) {
            WJBuf line = {0}; const int64_t w = c_member(&j, (int64_t)c, "words"); uint64_t e = (uint64_t)w + 1; for (uint32_t i = 0; w >= 0 && i < j.node[w].n; i++, e = wj_next(&j, e)) { char *one = c_dev_dup(&j, (int64_t)e); c_put(&line, i ? " " : ""); if (one) c_put(&line, one); free(one); }
            char *text = c_member_text(&j, (int64_t)c, "text"), *ended = c_member_text(&j, (int64_t)c, "ended"); c_put(&line, ""); wjb_put(&line, "", 1); c_note("> %s", (const char *)line.p); fflush(stderr); if (text) c_dev_text(text, strlen(text)); fflush(c_file ? c_file : stdout);
            const int64_t more = c_member(&j, (int64_t)c, "more"); if (more >= 0 && j.node[more].t == WJ_TRUE) c_note("(it said more than is kept)"); if (ended && *ended) c_note("%s", ended); free(line.p); free(text); free(ended);
        }
        uint32_t bad = 0, warn = 0; c = (uint64_t)m + 1; for (uint32_t k = 0; m >= 0 && k < j.node[m].n; k++, c = wj_next(&j, c)) { char *kind = c_member_text(&j, (int64_t)c, "kind"); if (kind) { bad += !strcmp(kind, "error"); warn += !strcmp(kind, "warning"); } free(kind); }
        if (bad || warn) c_note("%u errors, %u warnings", bad, warn);
        if (t >= 0 && j.node[t].t == WJ_OBJ) c_note("tests: %llu passed, %llu failed", (unsigned long long)c_member_num(&j, t, "passed"), (unsigned long long)c_member_num(&j, t, "failed"));
        c = (uint64_t)u + 1; for (uint32_t k = 0; u >= 0 && k < j.node[u].n; k++, c = wj_next(&j, c)) { char *p = c_member_text(&j, (int64_t)c, "path"); if (p) c_note("made: %s (vcol dev FILE keep FOLDER %s puts it into the file)", p, p); free(p); }
        c_dev_names(&j, x, "changed", "changed in the copy only: "); c_dev_names(&j, x, "left", "left out: ");
    }
    wj_free(&j); return good ? CX_OK : CX_NONE;
}
static int c_dev_self(CArgs *a, const char *what) {                  /* what needs no file */
    static const char *const keys[] = {"name", "on", "version", "path", "site", "why", NULL}; WJBuf q = {0}, o = {0}; int rc; const int on = !strcmp(what, "on"), off = !strcmp(what, "off"), tools = on || off || !strcmp(what, "tools"), list = !strcmp(what, "tools") || !strcmp(what, "builders"), clean = !strcmp(what, "clean");
    if (a->n && a->n != (list || clean ? 1u : 2u) && !(on && a->n == 3)) return c_usage("vcol dev %s%s", what, on ? " NAME [PATH], or on all" : off ? " NAME, or off all" : list || clean ? " stands alone" : " USER");
    if (!strcmp(what, "allow") && !c_sure_own("%s will be able to build and run trusted code on this computer, as this account and locked in, over the network.", a->pos[1])) return CX_NONE;
    if (clean && !c_sure("All copies of code and everything that was installed for it go, for all files. The files themselves stay as they are.")) return CX_NONE;
    c_dev_start(&q, what, NULL); if (clean) c_put(&q, ",\"all\":true"); else if (a->n > 1) c_set_text(&q, tools ? "name" : "user", a->pos[1]); if (a->n > 2) c_set_text(&q, "path", a->pos[2]);
    c_put(&q, "}"); if (!(rc = c_dev_ask(NULL, &q, &o)) && !clean) {
        if (tools) { c_list(c_form(a), &o, NULL, keys); c_note("on: Vcol may use it. vcol dev on NAME, or on all, switches on what is installed; Vcol does not come with them"); }
        else if (c_form(a) == CP_JSON) c_json_line(&o);
        else { WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n); uint64_t c = (uint64_t)x + 1; if (x >= 0 && !j.node[x].n) c_note("nobody may build here over the network"); for (uint32_t k = 0; x >= 0 && k < j.node[x].n; k++, c = wj_next(&j, c)) { char *s = c_dev_dup(&j, (int64_t)c); if (s) { c_dev_text(s, strlen(s)); } free(s); } wj_free(&j); }
    }
    free(q.p); free(o.p); return rc;
}
static int c_dev(CArgs *a) {
    static const char *const self[] = {"tools", "on", "off", "builders", "allow", "forbid", "clean"}, *const steps[] = {"what", "name", "done", "version", "path", "url", "sha256", "text", NULL}, *const langs[] = {"name", "files", "tool", "on", "site", NULL}, *const wrong[] = {"line", "text", NULL}, *const tasks[] = {"name", "run", "needs", "out", "network", NULL};
    static const struct { const char *name, *use; uint32_t least, most; int change; } what[] = {{"languages", "FOLDER", 0, 0, 0}, {"config", "FOLDER", 0, 0, 0}, {"plan", "FOLDER", 0, 0, 0}, {"install", "FOLDER", 0, 0, 0}, {"lock", "FOLDER LANGUAGE", 1, 1, 1}, {"trust", "FOLDER", 0, 0, 0}, {"distrust", "FOLDER", 0, 0, 0},
        {"check", "FOLDER", 0, 0, 0}, {"build", "FOLDER", 0, 0, 0}, {"test", "FOLDER [-- WORDS..]", 0, UINT32_MAX, 0}, {"run", "FOLDER [-- WORDS..]", 0, UINT32_MAX, 0}, {"task", "FOLDER NAME [-- WORDS..]", 1, UINT32_MAX, 0}, {"look", "FOLDER PATH", 1, 1, 0}, {"keep", "FOLDER PATH [TO]", 1, 2, 1}, {"clean", "FOLDER", 0, 0, 0}};
    enum { WHATS = sizeof what / sizeof *what }; if (!a->n) return c_dev_self(a, "tools");
    for (size_t k = 0; k < sizeof self / sizeof *self; k++) if (!strcmp(a->pos[0], self[k])) return c_dev_self(a, self[k]);
    size_t k = 0; while (k < WHATS && (a->n < 2 || strcmp(a->pos[1], what[k].name))) k++;
    if (k == WHATS) return a->n < 2 ? c_usage("what is to be done with %s? vcol dev FILE build /code", a->pos[0]) : c_usage("%s: one of languages, config, plan, install, lock, trust, distrust, check, build, test, run, task, look, keep, clean", a->pos[1]);
    if (a->n < 3 || a->n - 3 < what[k].least || a->n - 3 > what[k].most) return c_usage("vcol dev FILE %s %s", what[k].name, what[k].use);
    const char *w = what[k].name, *folder = a->pos[2], *user = c_opt(a, "user"), *one = c_opt(a, "file"), *input = c_opt(a, "input"); const uint64_t limit = c_num(a, "limit", 0); const int runs = k >= 7 && k <= 11, json = c_form(a) == CP_JSON; WJBuf q = {0}, o = {0}, in = {0}; CFs f; VfsOpt opt; memset(&f, 0, sizeof f); memset(&opt, 0, sizeof opt); f.a = a; opt.read_only = !what[k].change; int r, rc = CX_OK;
    if (input) {
        FILE *i = strcmp(input, "-") ? fopen(c_path(input), "rb") : stdin; if (!i) return c_say(VU_E_IO, "%s: %s", input, strerror(errno));
        char b[65536]; size_t n; while ((n = fread(b, 1, sizeof b, i)) && in.n <= 16u << 20) wjb_put(&in, b, n);
        if (i != stdin) fclose(i);
        if (in.n > 16u << 20) { free(in.p); return c_say(VU_E_LIMIT, "--input: at most 16 MiB"); }
    }
    if ((r = vfs_open(c_path(a->pos[0]), &opt, &f.v, f.err, sizeof f.err))) { free(in.p); return c_fs_bad(&f, r); }
    if (user) { uint64_t id; if (!(rc = c_fs_who(&f, user, 0, &id))) rc = c_fs_bad(&f, vfs_as(f.v, id, f.err, sizeof f.err)); }
    if (!rc && !strcmp(w, "install")) {                               /* what it will do is shown first */
        c_dev_start(&q, "plan", folder); c_put(&q, "}"); if (!(rc = c_dev_ask(f.v, &q, &o))) {
            WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n), ready = c_member(&j, x, "ready"); char *number = c_member_text(&j, x, "plan"); const int done = ready >= 0 && j.node[ready].t == WJ_TRUE;
            c_list(CP_AUTO, &o, "steps", steps); fflush(stdout);
            if (done) c_note("everything is there"); else if (!c_sure_own("What is not done yet will be fetched from the network, and kept for this account. Nothing of the code runs.")) rc = CX_NONE; else { c_dev_start(&q, w, folder); c_set_text(&q, "plan", number ? number : ""); c_put(&q, "}"); if (!(rc = c_dev_ask(f.v, &q, &o))) { c_note("done:"); c_list(c_form(a), &o, "steps", steps); } }
            free(number); wj_free(&j); }
    } else if (!rc && !strcmp(w, "trust")) {
        WJBuf more = {0}; if (c_has(a, "strict")) c_put(&more, ",\"strict\":true"); if (c_has(a, "less")) c_put(&more, ",\"less\":true"); c_put(&more, "}"); c_dev_start(&q, w, folder); wjb_put(&q, more.p, more.n);
        if (!(rc = c_dev_ask(f.v, &q, &o))) {
            WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n); char *state = c_member_text(&j, x, "state"); c_note("These files decide what a build does. Look at them (vcol fs FILE cat PATH):"); c_dev_names(&j, x, "files", "  "); c_dev_names(&j, x, "changed", "  changed since the last time: ");
            if (c_has(a, "less") && !c_sure_own("--less: where this system has no locks, the code can do everything that you can.")) rc = CX_NONE;
            else if (!c_sure_own("The code in %s will be able to run on this computer, locked into a copy of its own without the network.", folder)) rc = CX_NONE; else { c_dev_start(&q, w, folder); c_set_text(&q, "state", state ? state : ""); wjb_put(&q, more.p, more.n); rc = c_dev_ask(f.v, &q, &o); }
            free(state); wj_free(&j); }
        free(more.p);
    } else if (!rc) {
        c_dev_start(&q, w, folder); const char *const *p = a->pos + 3; uint32_t n = a->n - 3;
        if (!strcmp(w, "lock")) c_set_text(&q, "language", *p); else if (!strcmp(w, "look") || !strcmp(w, "keep")) { c_set_text(&q, "path", p[0]); if (n > 1) c_set_text(&q, "to", p[1]); if (!strcmp(w, "keep") && c_has(a, "force")) c_put(&q, ",\"replace\":true"); }
        else if (runs) {
            if (!strcmp(w, "task")) { c_set_text(&q, "name", *p++); n--; } else if (one) c_set_text(&q, "file", one);
            if (n) { c_put(&q, ",\"args\":["); for (uint32_t i = 0; i < n; i++) { if (i) c_put(&q, ","); wj_quote((const uint8_t *)p[i], strlen(p[i]), 0, &q); } c_put(&q, "]"); }
            if (input) { c_put(&q, ",\"input\":"); wj_quote(in.p, in.n, 0, &q); }
            if (limit) c_putf(&q, ",\"limit_s\":%llu", (unsigned long long)limit);
        }
        c_put(&q, "}"); if (!(rc = c_dev_ask(f.v, &q, &o))) {
            WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n);
            if (runs) rc = c_dev_ran(a, &o); else if (json) c_json_line(&o);
            else if (!strcmp(w, "languages")) { char *t = c_member_text(&j, x, "text"); c_list(CP_AUTO, &o, "languages", langs); c_note("a code.yaml for it could be:\n"); if (t) c_dev_text(t, strlen(t)); free(t); }
            else if (!strcmp(w, "config")) { const int64_t ok = c_member(&j, x, "ok"); if (ok >= 0 && j.node[ok].t != WJ_TRUE) { c_list(CP_AUTO, &o, "mistakes", wrong); rc = CX_NONE; } else c_list(CP_AUTO, &o, "tasks", tasks); }
            else if (!strcmp(w, "plan")) { c_list(CP_AUTO, &o, "steps", steps); const int64_t ready = c_member(&j, x, "ready"); c_note(ready >= 0 && j.node[ready].t == WJ_TRUE ? "everything is there" : "vcol dev FILE install FOLDER does what is not done yet"); }
            else if (!strcmp(w, "look")) { char *t = c_member_text(&j, x, "now"); if (t) c_dev_text(t, strlen(t)); else c_note("it is not in the copy, or no text"); free(t); }
            else c_dev_names(&j, x, "files", "");
            wj_free(&j);
        }
    }
    r = vfs_close(f.v, f.err, sizeof f.err); free(q.p); free(o.p); free(in.p); return !rc && r ? c_fs_bad(&f, r) : rc;
}
