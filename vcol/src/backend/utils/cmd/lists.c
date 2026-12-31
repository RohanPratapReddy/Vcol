/* lists.c: the command vcol lists: allowlist.json and denylist.json (utils/settings/settings.h, _safe/addons/src/lists.rs). cmd/cmd.c includes it behind setup.c. What lets more start asks first */
static const char c_lists_help[] =
    "Vcol starts no program, except what stands in allowlist.json; and what stands in denylist.json it never starts, also when the\n"
    "other list has it. Both lie in config/, beside addon.json (vcol setup --where).\n\n"
    "  vcol lists                          what may start now, and what not, and why\n"
    "  vcol lists allow addon:shop         into allowlist.json; asks first\n"
    "  vcol lists unallow browser          out of allowlist.json: blocked from now on\n"
    "  vcol lists deny dev:gcc --note \"not here\"      into denylist.json\n"
    "  vcol lists undeny dev:gcc           out of denylist.json; asks first\n"
    "  vcol lists defaultdeny              everything is blocked at once, and the lists are not even read any more\n"
    "  vcol lists defaultallow             the lists count again; asks first. What stands in neither stays blocked\n"
    "  vcol lists reset                    both lists as Vcol came with them; the old ones are kept as .old; asks first\n\n"
    "allow takes the names that vcol lists shows: box, browser, .. and addon:NAME or dev:NAME; addon:* and dev:* stand for all of a kind.\n"
    "deny takes these too, and also a program: its whole path (/usr/bin/gcc), or the name of its file (gcc).\n"
    "\"default\": \"deny\" written into one of the files by hand does the same as defaultdeny, from the next start on; defaultallow ends it.\n"
    "They decide what Vcol itself starts. What a compiler or an add-on starts then is held by its locks.";

static int c_lists_show(const CArgs *a) {
    static const char *const keys[] = {"name", "state", "about", "why", NULL};
    char err[600] = "", *out = NULL; const int rc = vcol_settings_lists(&out, err, sizeof err); if (rc) return c_say(rc, "%s", err);
    if (c_form(a) == CP_JSON) { printf("%s\n", out); vcol_addon_free(out); return CX_OK; }
    WJDoc d; WJBuf b = {NULL, 0, 0}; wj_init(&d); const int64_t x = wj_parse(&d, (const uint8_t *)out, strlen(out)), l = x < 0 ? -1 : c_member(&d, x, "known"), all = x < 0 ? -1 : c_member(&d, x, "blocked");
    c_put(&b, "[");
#define C_LROW(name_, state_, about_, why_) do { const char *const v_[] = {name_, state_, about_, why_}; c_put(&b, b.n > 1 ? ",{" : "{"); for (int z = 0; z < 4; z++) { c_put(&b, z ? ",\"" : "\""); c_put(&b, keys[z]); c_put(&b, "\":"); (void)wj_quote((const uint8_t *)v_[z], strlen(v_[z]), 0, &b); } c_put(&b, "}"); } while (0)
    if (l >= 0 && d.node[l].t == WJ_ARR) {
        uint64_t c = (uint64_t)l + 1;
        for (uint64_t k = 0, n = d.node[l].n; k < n; k++, c = wj_next(&d, c)) {
            char *name = c_member_text(&d, (int64_t)c, "name"), *about = c_member_text(&d, (int64_t)c, "about"), *why = c_member_text(&d, (int64_t)c, "why"); const int64_t s = c_member(&d, (int64_t)c, "starts");
            C_LROW(name ? name : "?", s >= 0 && d.node[s].t == WJ_TRUE ? "may start" : "blocked", about ? about : "", why ? why : ""); free(name); free(about); free(why);
        }
    }
    static const char *const list[] = {"allowlist", "denylist"};
    for (int q = 0; q < 2; q++) {                                     /* members of a family and programs, which `known` does not have; and what is wrong */
        const int64_t f = x < 0 ? -1 : c_member(&d, x, list[q]), p = f < 0 ? -1 : c_member(&d, f, "programs"), w = f < 0 ? -1 : c_member(&d, f, "wrong"); char *bad = f < 0 ? NULL : c_member_text(&d, f, "error");
        if (bad) c_note("%s", bad);
        free(bad);
        if (p >= 0) { uint64_t c = (uint64_t)p + 1; for (uint64_t k = 0, n = d.node[p].n; k < n; k++, c = wj_next(&d, c)) { char *name = c_member_text(&d, (int64_t)c, "name"), *note = c_member_text(&d, (int64_t)c, "note");
            if (name && (q || (strchr(name, ':') && !strchr(name, '*')))) C_LROW(name, q ? "never" : "may start", note ? note : "", q ? "denylist.json" : "allowlist.json");
            free(name); free(note); } }
        if (w >= 0) { uint64_t c = (uint64_t)w + 1; for (uint64_t k = 0, n = d.node[w].n; k < n; k++, c = wj_next(&d, c)) { char *why = c_member_text(&d, (int64_t)c, "why"); const int64_t at = c_member(&d, (int64_t)c, "line");
            c_note("allowlist.json line %lld does not count: %s", at >= 0 ? (long long)d.node[at].v.i : 0ll, why ? why : ""); free(why); } }
    }
#undef C_LROW
    c_put(&b, "]"); c_list(c_form(a), &b, NULL, keys);
    if (all >= 0 && d.node[all].t == WJ_TRUE) c_note("everything is blocked, and the lists are not read. vcol lists defaultallow lets them count again");
    free(b.p); wj_free(&d); vcol_addon_free(out); return CX_OK;
}
static int c_start_lists(CArgs *a) {
    static const struct { const char *word; int what, names; const char *ask, *did, *was; } w[] = {
        {"allow", 1, 1, "Vcol may then start '%s' when it is needed.", "'%s' stands in allowlist.json", "'%s' stands in allowlist.json already"},
        {"unallow", 2, 1, NULL, "'%s' is out of allowlist.json", "'%s' did not stand in allowlist.json by itself"},
        {"deny", 3, 1, NULL, "'%s' stands in denylist.json: Vcol never starts it", "'%s' stands in denylist.json already"},
        {"undeny", 4, 1, "'%s' then starts again when allowlist.json has it.", "'%s' is out of denylist.json", "'%s' did not stand in denylist.json"},
        {"defaultallow", 5, 0, "What stands in allowlist.json and not in denylist.json then starts again.%s", "the lists count again%s", "the lists count already%s"},
        {"defaultdeny", 6, 0, NULL, "everything is blocked: Vcol starts no program at all, also no process that unpacks files from others%s", "everything is blocked already%s"},
        {"reset", 7, 0, "Both lists are then as Vcol came with them; yours are kept as allowlist.json.old and denylist.json.old.%s", "both lists are as Vcol came with them%s", "%s"}};
    if (!a->n || !strcmp(a->pos[0], "show")) return a->n > 1 ? c_usage("vcol lists show takes nothing more") : c_lists_show(a);
    size_t k = 0; const size_t n = sizeof w / sizeof *w; while (k < n && strcmp(w[k].word, a->pos[0])) k++;
    if (k == n) return c_usage("'%s' is none of show, allow, unallow, deny, undeny, defaultallow, defaultdeny, reset", a->pos[0]);
    if ((a->n == 2) != (w[k].names == 1)) return c_usage("vcol lists %s%s", w[k].word, w[k].names ? " NAME" : " takes nothing more");
    const char *name = w[k].names ? a->pos[1] : "", *note = c_opt(a, "note"); char err[700] = "", line[5000]; int changed = 0;
    if (note && w[k].what != 1 && w[k].what != 3) return c_usage("--note goes with allow and deny");
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
    if (w[k].ask) { snprintf(line, sizeof line, w[k].ask, name); if (!c_sure_own("%s", line)) return CX_NONE; }
    const int rc = vcol_settings_list(w[k].what, name, note, &changed, err, sizeof err); if (rc) return c_say(rc, "%s", err);
    snprintf(line, sizeof line, changed ? w[k].did : w[k].was, name); c_note("%s", line);
#pragma GCC diagnostic pop
    if (w[k].what == 1 || w[k].what == 2 || w[k].what == 4) {         /* what that means now: another entry may say something else */
        const char *as = strchr(name, '*') || *name == '/' ? NULL : name; if (as && vcol_may_start(as, NULL, err, sizeof err)) { if (w[k].what != 2) c_note("%s", err); } else if (as && w[k].what == 2) c_note("it may still start: another entry of allowlist.json has it too");
    }
    return CX_OK;
}
