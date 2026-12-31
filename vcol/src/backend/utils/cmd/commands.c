/* commands.c: the command vcol commands, and what commands.json changes about all the others (utils/settings/settings.h, _safe/addons/src/commands.rs). cmd/cmd.c includes it behind ver.c.
 *
 * c_command_line runs one command line. A command of somebody's own is a list of such lines, which run one after the other in this process; no shell and no other program is started.
 * c_held stands before every command, also behind vcol edit and in each step: what is frozen does not run. */
static const char *const c_uses[] = {"vcol", "sql", "doc", "key", "fs", "dataset", "ver", "archive"};
static char c_book_bad[1400];                                         /* why commands.json could not be read */
static int c_command_line(int argc, char **argv);

static void c_known(WJBuf *b) {                                       /* a line for each use, as the translator wants it */
    const CCmd *c;
    c_put(b, "vcol"); for (size_t k = 0; (c = c_nth(k)); k++) { c_put(b, " "); c_put(b, c->name); }
    c_put(b, "\nfs"); for (int k = 0; k < FS_WHATS; k++) { c_put(b, " "); c_put(b, c_fs_what[k].name); }
    c_put(b, "\ndataset list read add remove compact vacuum files\nver"); for (size_t k = 0; k < VV_NCMD; k++) { c_put(b, " "); c_put(b, vv_cmds[k].name); }
    c_put(b, "\narchive list pack unpack find grep cat put rm mv info test clean repack\n"); wjb_put(b, "", 1); b->n--;
}
static int c_always(const char *s) { static const char *const w[] = {"commands", "help", "version", "completion", "setup", "lists", "settings"}; for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (!strcmp(w[k], s)) return 1; return 0; }
static void c_commands_start(void) { if (vcol_settings_start(c_set_bad, sizeof c_set_bad) && !*c_set_bad) snprintf(c_set_bad, sizeof c_set_bad, "settings.json cannot be read"); if (c_tty(stderr)) c_settings_wrong(); if (vcol_commands_start(c_book_bad, sizeof c_book_bad) && !*c_book_bad) snprintf(c_book_bad, sizeof c_book_bad, "commands.json cannot be read"); }
static int c_use_of(const char *cmd) { for (int k = VCMD_FS; k < VCMD_USES; k++) if (!strcmp(c_uses[k], cmd)) return k; return 0; }

/* may it run? In rm FILE and db FILE drop the word behind the file says what is done, in users add the first one does */
static int c_held(const CArgs *a) {
    char err[1200] = ""; int ask = 0, more = 0, rc;
    const uint32_t at = !strncmp(a->cmd->use, "FILE", 4) || !strncmp(a->cmd->use, "FOLDER", 6);
    const char *w[2] = {a->cmd->name, a->n > at ? a->pos[at] : NULL}; const int use = c_use_of(a->cmd->name);
    if (c_always(w[0])) return CX_OK;
    static const char *const part[][2] = {{"app", "app"}, {"icon", "app"}, {"tui", "terminal"}, {"net", "network"}, {"dev", "code"}, {"mount", "mount"}};
    if (*c_set_bad) return c_say(VU_E_PERM, "%s. Until that is repaired nobody knows what is switched off, so only vcol settings, commands, help, lists, setup and version work", c_set_bad);
    for (size_t k = 0; k < sizeof part / sizeof *part; k++) if (!strcmp(part[k][0], w[0]) && (rc = vcol_utility(part[k][1], err, sizeof err))) return c_say(rc, "%s", err);
    if (*c_book_bad) return c_say(VU_E_PERM, "%s. Until that is repaired nobody knows what is frozen, so only vcol commands, help, lists, setup and version work", c_book_bad);
    if ((rc = vcol_command_may(VCMD_VCOL, w[1] ? 2 : 1, w, &ask, err, sizeof err))) return c_say(rc, "%s", err);
    if (use) { const char *const v[1] = {w[1] ? w[1] : "list"}; if ((w[1] || use != VCMD_VER) && (rc = vcol_command_may(use, 1, v, &more, err, sizeof err))) return c_say(rc, "%s", err); }
    return (ask || more) && !c_sure_own("vcol %s%s%s", w[0], use && w[1] ? " " : "", use && w[1] ? w[1] : "") ? CX_NONE : CX_OK;
}
static char *c_steps_text(const WJDoc *j, int64_t l, int lang) {      /* for people: the steps in one line */
    WJBuf b = {NULL, 0, 0}; uint64_t s = (uint64_t)l + 1;
    for (uint64_t k = 0; l >= 0 && k < j->node[l].n; k++, s = wj_next(j, s)) { uint64_t c = s + 1; if (k) c_put(&b, lang ? "; " : ", then "); for (uint64_t i = 0; i < j->node[s].n; i++, c = wj_next(j, c)) { char *t = c_node_text(j, (int64_t)c); const int q = !lang && (!*t || strpbrk(t, " \t\"'")); if (i) c_put(&b, " "); if (q) c_put(&b, "'"); c_put(&b, t); if (q) c_put(&b, "'"); free(t); } }
    wjb_put(&b, "", 1); return (char *)b.p;
}
/* the steps, one after the other. use: they belong to vcol fs, dataset, ver or archive, and to this file */
static int c_steps(const char *name, char *plan, int use, const char *file) {
    WJDoc j; wj_init(&j); int rc = CX_OK; const char *was = c_name;
    const int64_t x = wj_parse(&j, (const uint8_t *)plan, strlen(plan)), l = x < 0 ? -1 : c_member(&j, x, "steps"), ask = c_member(&j, x, "ask"), go = c_member(&j, x, "keep_going"), yes = c_member(&j, x, "yes");
    char *note = c_member_text(&j, x, "note"); const int all = c_st->yes_all, step = vcol_command_step(0); const uint64_t n = l < 0 ? 0 : j.node[l].n;
    c_name = name; c_yes = c_st->yes_all = all || (yes >= 0 && j.node[yes].t == WJ_TRUE);
    if (ask >= 0 && j.node[ask].t == WJ_TRUE) { char *t = c_steps_text(&j, l, 0); if (!c_sure_own("vcol %s%s%s: %s", name, note && *note ? ", " : "", note ? note : "", t)) rc = CX_NONE; free(t); }
    if (!rc) {
        uint64_t s = (uint64_t)l + 1; (void)vcol_command_step(1);
        for (uint64_t k = 0; k < n && !c_stop && (!rc || (go >= 0 && j.node[go].t == WJ_TRUE)); k++, s = wj_next(&j, s)) {
            const uint32_t m = (uint32_t)j.node[s].n; char **w = (char **)c_get((m + 3) * sizeof *w); int c = 0; uint64_t i = s + 1;
            if (use) { w[c++] = c_dup(c_uses[use], strlen(c_uses[use])); w[c++] = c_dup(file, strlen(file)); }
            for (uint32_t z = 0; z < m; z++, i = wj_next(&j, i)) w[c++] = c_node_text(&j, (int64_t)i);
            const int r = c_command_line(c, w); fflush(stdout);
            if (r && !rc) { rc = r; if (n > 1) fprintf(stderr, "vcol %s: step %llu of %llu (%s) ended with %d%s\n", name, (unsigned long long)k + 1, (unsigned long long)n, w[use ? 2 : 0], r, k + 1 < n && !(go >= 0 && j.node[go].t == WJ_TRUE) ? "; the others were not run" : ""); }
            while (c) free(w[--c]);
            free(w);
        }
    }
    (void)vcol_command_step(step); c_st->yes_all = all; c_name = was; free(note); wj_free(&j); return rc;
}
static int c_own_help(const char *name) {                             /* 1: there was something to say */
    WJBuf known = {NULL, 0, 0}; char err[600] = "", *out = NULL; int said = 0; WJDoc j; wj_init(&j); c_known(&known);
    if (!vcol_command_list((const char *)known.p, &out, err, sizeof err)) {
        const int64_t x = wj_parse(&j, (const uint8_t *)out, strlen(out)), l = x < 0 ? -1 : c_member(&j, x, "commands"); uint64_t e = (uint64_t)l + 1;
        for (uint64_t k = 0; l >= 0 && k < j.node[l].n; k++, e = wj_next(&j, e)) {
            char *n = c_member_text(&j, (int64_t)e, "name"), *u = c_member_text(&j, (int64_t)e, "use"); const int64_t own = c_member(&j, (int64_t)e, "own");
            if (n && u && !strcmp(u, "vcol") && !strcmp(n, name) && j.node[own].t == WJ_TRUE) {
                char *g = c_member_text(&j, (int64_t)e, "usage"), *note = c_member_text(&j, (int64_t)e, "note"), *t = c_steps_text(&j, c_member(&j, (int64_t)e, "steps"), 0); FILE *f = c_file ? c_file : stdout;
                fprintf(f, "%s\n", g ? g : n); if (note && *note) fprintf(f, "  %s\n", note);
                fprintf(f, "  runs: %s\n  a command of your own, from commands.json (vcol commands)\n", t); said = 1; free(g); free(note); free(t);
            }
            free(n); free(u);
        }
    }
    vcol_addon_free(out); wj_free(&j); free(known.p); return said;
}
/* own commands and what is frozen, for vcol help and for Tab. f NULL: only the names, as c_offer wants them */
static void c_own_list(FILE *f, const char *cur) {
    WJBuf known = {NULL, 0, 0}; char err[600] = "", *out = NULL; WJDoc j; wj_init(&j); c_known(&known); int head = 0; WJBuf cold = {NULL, 0, 0};
    if (!vcol_command_list((const char *)known.p, &out, err, sizeof err)) {
        const int64_t x = wj_parse(&j, (const uint8_t *)out, strlen(out)), l = x < 0 ? -1 : c_member(&j, x, "commands"); uint64_t e = (uint64_t)l + 1;
        for (uint64_t k = 0; l >= 0 && k < j.node[l].n; k++, e = wj_next(&j, e)) {
            char *n = c_member_text(&j, (int64_t)e, "name"), *u = c_member_text(&j, (int64_t)e, "use"), *note = c_member_text(&j, (int64_t)e, "note"); const int ice = j.node[c_member(&j, (int64_t)e, "frozen")].t == WJ_TRUE;
            if (n && u && !strcmp(u, "vcol")) {
                if (ice) { c_put(&cold, cold.n ? ", " : ""); c_put(&cold, n); }
                else if (j.node[c_member(&j, (int64_t)e, "own")].t == WJ_TRUE) {
                    if (!f) c_offer("", n, cur);
                    else { char *t = c_steps_text(&j, c_member(&j, (int64_t)e, "steps"), 0); if (!head++) fputs("\nYours (vcol commands)\n", f); fprintf(f, "  %-12s%s\n", n, note && *note ? note : t); free(t); }
                }
            }
            free(n); free(u); free(note);
        }
    }
    if (f && cold.n) fprintf(f, "\nFrozen: %.*s\n", (int)cold.n, (const char *)cold.p);
    free(cold.p); vcol_addon_free(out); wj_free(&j); free(known.p);
}
static int c_command_line(int argc, char **argv) {                            /* argv[0]: the name of the command */
    CArgs a; int rc, use; char err[1200] = "", *plan = NULL; const char *plain = getenv("VCOL_COMMANDS");      /* "plain": a name of Vcol keeps its meaning, for programs that read what vcol writes */
    memset(&a, 0, sizeof a);
    const CCmd *c = c_cmd(argv[0]);
    if (!*c_book_bad && !c_always(argv[0])) {
        const int keep = plain && !strcmp(plain, "plain");
        if (vcol_command_is(VCMD_VCOL, argv[0], strlen(argv[0])) && !(keep && c)) {
            if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) && c_own_help(argv[0])) return CX_OK;
            c_name = argv[0];
            if ((rc = vcol_command_plan(VCMD_VCOL, (uint32_t)argc, (const char *const *)argv, &plan, err, sizeof err))) return c_say(rc, "%s", err);
            if (plan) { rc = c_steps(argv[0], plan, 0, NULL); vcol_addon_free(plan); return rc; }
        }
        if (argc > 2 && argv[1][0] != '-' && (use = c_use_of(argv[0])) && vcol_command_is(use, argv[2], strlen(argv[2]))) {      /* vcol fs FILE NAME .. */
            WJBuf k = {NULL, 0, 0}; c_known(&k); char line[2000]; snprintf(line, sizeof line, " %s ", argv[2]);
            int has = 0; if (keep) for (char *p = (char *)k.p, *e; p && *p; p = e + 1) { e = strchr(p, '\n'); *e = ' '; if (!strncmp(p, c_uses[use], strlen(c_uses[use])) && p[strlen(c_uses[use])] == ' ') { e[1] = 0; has = strstr(p, line) != NULL; break; } }
            free(k.p);
            if (!has) {
                c_name = argv[0];
                if ((rc = vcol_command_plan(use, (uint32_t)argc - 2, (const char *const *)argv + 2, &plan, err, sizeof err))) return c_say(rc, "%s", err);
                if (plan) { rc = c_steps(argv[2], plan, use, argv[1]); vcol_addon_free(plan); return rc; }
            }
        }
    }
    if (!c) return argv[0][0] == '-' ? c_usage("the command comes first: vcol cat %s ..", argv[0]) : c_unknown(argv[0]);
    c_name = c->name;
    char **v = argv + 1; int n = argc - 1; char **with = NULL, end[] = "--";
    if (!strcmp(c->name, "commands") && n > 1 && !strcmp(v[0], "add")) {      /* behind the name everything belongs to the new command: -- is put there */
        int k = 1; while (k < n && v[k][0] == '-') k += (!strcmp(v[k], "--use") || !strcmp(v[k], "--note")) ? 2 : 1;
        if (k + 1 < n) { with = (char **)c_get(((size_t)n + 2) * sizeof *with); memcpy(with, v, ((size_t)k + 1) * sizeof *v); with[k + 1] = end; memcpy(with + k + 2, v + k + 1, (size_t)(n - k - 1) * sizeof *v); v = with; n++; }
    }
    if (!(rc = c_parse(&a, c, n, v))) rc = c_run(&a);
    free(a.v); free((void *)a.pos); free(with); return rc;
}

static int c_commands_show(const CArgs *a) {
    static const char *const keys[] = {"use", "name", "what", "note"};
    WJBuf known = {NULL, 0, 0}; char err[1400] = "", *out = NULL; c_known(&known);
    if (*c_book_bad) { free(known.p); return c_say(VU_E_ARG, "%s. vcol commands reset puts a new one in its place", c_book_bad); }
    const int rc = vcol_command_list((const char *)known.p, &out, err, sizeof err); free(known.p); if (rc) return c_say(rc, "%s", err);
    if (c_form(a) == CP_JSON) { fprintf(c_file ? c_file : stdout, "%s\n", out); vcol_addon_free(out); return CX_OK; }
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)out, strlen(out)), l = c_member(&j, x, "commands"), w = c_member(&j, x, "wrong"), d = c_member(&j, x, "default"); COut o; uint64_t e = (uint64_t)l + 1;
    c_out_open(&o, c_form(a), 4, keys);
    for (uint64_t k = 0; l >= 0 && k < j.node[l].n; k++, e = wj_next(&j, e)) {
        char *u = c_member_text(&j, (int64_t)e, "use"), *g = c_member_text(&j, (int64_t)e, "usage"), *n = c_member_text(&j, (int64_t)e, "name"), *note = c_member_text(&j, (int64_t)e, "note"); WJBuf t = {NULL, 0, 0};
#define C_IS(key) (j.node[c_member(&j, (int64_t)e, key)].t == WJ_TRUE)
        const int own = C_IS("own"), lang = u && (!strcmp(u, "sql") || !strcmp(u, "doc"));
        if (C_IS("frozen")) c_put(&t, "frozen"); else if (C_IS("ask")) c_put(&t, "asks first"); else if (!own) c_put(&t, "allowed");
        if (own) { char *s = c_steps_text(&j, c_member(&j, (int64_t)e, "steps"), lang); if (t.n) c_put(&t, ": "); c_put(&t, s); free(s); }
        if (!C_IS("known")) c_put(&t, own ? " (a step is no command of Vcol: it will fail)" : " (Vcol has no such command)");
#undef C_IS
        const char *name = own && g ? g : n ? n : "?"; c_out(&o, CT_TEXT, u, strlen(u)); c_out(&o, CT_TEXT, name, strlen(name)); c_out(&o, CT_TEXT, t.p, t.n); c_out(&o, CT_TEXT, note ? note : "", note ? strlen(note) : 0);
        free(u); free(g); free(n); free(note); free(t.p);
    }
    c_out_close(&o);
    for (int k = 0; d >= 0 && k < VCMD_USES; k++) { char *s = c_member_text(&j, d, c_uses[k]); if (s && !strcmp(s, "deny")) c_note("%s: only what stands here is allowed", c_uses[k]); free(s); }
    e = (uint64_t)w + 1; for (uint64_t k = 0; w >= 0 && k < j.node[w].n; k++, e = wj_next(&j, e)) { char *y = c_member_text(&j, (int64_t)e, "why"); const int64_t at = c_member(&j, (int64_t)e, "line"); c_note("commands.json line %lld does not count: %s", at >= 0 ? (long long)j.node[at].v.i : 0ll, y ? y : ""); free(y); }
    wj_free(&j); vcol_addon_free(out); return CX_OK;
}
static int c_commands(CArgs *a) {
    static const struct { const char *word; int what, names; const char *ask, *did, *was; } w[] = {
        {"freeze", 1, 1, NULL, "'%s' is frozen", "'%s' is frozen already"}, {"unfreeze", 2, 1, "'%s' then works again.", "'%s' is not frozen any more", "'%s' was not frozen"},
        {"add", 3, 2, NULL, "'%s' is a command now", "%s"}, {"remove", 4, 1, NULL, "'%s' is gone", "'%s' is no command of your own"},
        {"ask", 5, 1, NULL, "a question comes before '%s'", "a question comes before '%s' already"}, {"unask", 6, 1, "'%s' then runs without a question.", "'%s' runs without a question", "no question came before '%s'"},
        {"allow", 7, 1, NULL, "'%s' has an entry, so it works also where the rest does not", "'%s' has an entry already"}, {"unallow", 8, 1, NULL, "the entry of '%s' is gone", "'%s' has no entry that only allows it"},
        {"defaultallow", 9, 0, "All commands that are not frozen then work again%s.", "all commands that are not frozen work%s", "it is so already%s"}, {"defaultdeny", 10, 0, NULL, "only what stands in commands.json works%s", "it is so already%s"},
        {"reset", 11, 0, "commands.json is then as Vcol came with it, with nothing frozen; yours is kept as commands.json.old%s.", "commands.json is as Vcol came with it%s", "%s"}};
    WJBuf known = {NULL, 0, 0}, run = {NULL, 0, 0}; const char *use = c_opt(a, "use"), *note = c_opt(a, "note"); char err[1400] = "", line[1200], in[40] = ""; int changed = 0, rc, u = 0;
    if (!a->n || !strcmp(a->pos[0], "show")) return a->n > 1 ? c_usage("vcol commands show takes nothing more") : c_commands_show(a);
    if (use) { while (u < VCMD_USES && strcmp(c_uses[u], use)) u++; if (u == VCMD_USES) return c_usage("--use is vcol, sql, doc, key, fs, dataset, ver or archive"); }
    if (!strcmp(a->pos[0], "known")) {
        if (a->n > 2) return c_usage("vcol commands known [USE]");
        c_known(&known); FILE *f = c_file ? c_file : stdout; const char *of = a->n > 1 ? a->pos[1] : use; int any = 0;
        for (const char *p = (const char *)known.p; *p; p = strchr(p, '\n') + 1) { const size_t n = strcspn(p, " "); if (!of || (strlen(of) == n && !strncmp(of, p, n))) { any = 1; fprintf(f, "%.*s\n", (int)strcspn(p, "\n"), p); } }
        free(known.p); if (!any) return c_usage("known is for vcol, fs, dataset, ver and archive; SQL, documents and keys have the names of their languages"); return CX_OK;
    }
    size_t k = 0; const size_t nw = sizeof w / sizeof *w; while (k < nw && strcmp(w[k].word, a->pos[0])) k++;
    if (k == nw) return c_usage("'%s' is none of show, known, add, remove, freeze, unfreeze, ask, unask, allow, unallow, defaultallow, defaultdeny, reset", a->pos[0]);
    if (w[k].names == 2 ? a->n < 3 : a->n != 1u + (uint32_t)w[k].names) return c_usage("vcol commands %s%s", w[k].word, w[k].names == 2 ? " NAME COMMAND [WORD...] [--then COMMAND [WORD...]]" : w[k].names ? " NAME" : " takes no name");
    if (note && w[k].what != 1 && w[k].what != 3 && w[k].what != 5 && w[k].what != 7) return c_usage("--note goes with freeze, add, ask and allow");
    if (c_has(a, "keep-going") && w[k].what != 3) return c_usage("--keep-going goes with add");
    const char *name = w[k].names ? a->pos[1] : in; if (!w[k].names && use) snprintf(in, sizeof in, " (%s)", use);
    if (w[k].what == 3) {
        const int text = u == VCMD_SQL || u == VCMD_DOC; c_put(&run, text ? "[" : "[["); int first = 1;
        for (uint32_t z = 2; z < a->n; z++) {
            if (!strcmp(a->pos[z], "--then")) { if (!text) { c_put(&run, "],["); first = 1; } continue; }
            if (!first) c_put(&run, ",");
            first = 0; if (wj_quote((const uint8_t *)a->pos[z], strlen(a->pos[z]), 0, &run)) { free(run.p); return c_say(VU_E_ARG, "a word is no UTF-8"); }
        }
        c_put(&run, text ? "]" : "]]"); wjb_put(&run, "", 1);
        const CCmd *over = u ? NULL : c_cmd(name); if (over) snprintf(line, sizeof line, "vcol %s then no longer means what Vcol means by it, but the new command; also in your scripts.", over->name);
        if (over && !c_always(name) && !c_sure_own("%s", line)) { free(run.p); return CX_NONE; }
    }
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
    if (w[k].ask) { snprintf(line, sizeof line, w[k].ask, name); if (!c_sure_own("%s", line)) return CX_NONE; }
    c_known(&known);
    rc = vcol_command_set(w[k].what, w[k].names ? u ? use : "vcol" : use ? use : "", name, note, (const char *)run.p, c_has(a, "keep-going"), (const char *)known.p, &changed, err, sizeof err);
    free(known.p); free(run.p); if (rc) return c_say(rc, "%s", err);
    snprintf(line, sizeof line, changed ? w[k].did : w[k].was, name); c_note("%s", line);
#pragma GCC diagnostic pop
    return CX_OK;
}
