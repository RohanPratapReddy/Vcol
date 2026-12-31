/* setup.c: the command vcol setup. cmd/cmd.c includes it behind addon.c.
 *
 * It makes config/ of an installation with settings.json, addon.json, commands.json, allowlist.json and denylist.json, where they are missing, and never writes over one that is there (utils/settings/settings.h). The installers
 * call it; it can be run again at any time. */
#include "../settings/settings.h"

static const char c_setup_help[] =
    "Makes the folder config/ beside this program, or in FOLDER/config, with these files:\n"
    "  settings.json    settings of the program\n"
    "  addon.json       libraries and programs that are linked: vcol addon add and vcol external link write into it, and you may change it\n"
    "                   by hand; vcol addon sync then checks what you changed and asks\n"
    "  commands.json    commands under your own names, made of several, or frozen (vcol commands)\n"
    "  allowlist.json   what Vcol may start; everything else is blocked (vcol lists)\n"
    "  denylist.json    what Vcol never starts, also when allowlist.json has it (vcol lists)\n"
    "A file that is there is never written over, so it can run again after every update.\n\n"
    "  vcol setup                  beside this program\n"
    "  vcol setup ~/Vcol           in ~/Vcol/config\n"
    "  vcol setup --where          which config/ counts, and why\n\n"
    "Which one counts: VCOL_CONFIG_DIR; else config/ beside the program; else the folder that vcol setup named last; else the folder\n"
    "for settings of your account. A folder counts only when it is yours and no other account can write into it.\n"
    "Vcol's copies of add-ons, keys and approvals stay in the folder for settings of your account, closed to all others.";

static void c_setup_row(WJBuf *b, const char *what, const char *value) {
    if (b->n > 1) c_put(b, ",");
    c_put(b, "{\"what\":"); (void)wj_quote((const uint8_t *)what, strlen(what), 0, b); c_put(b, ",\"value\":"); (void)wj_quote((const uint8_t *)value, strlen(value), 0, b); c_put(b, "}");
}
static int c_setup_where(const CArgs *a) {
    static const char *const keys[] = {"what", "value", NULL}, *const files[] = {"settings.json", "addon.json", "commands.json", "allowlist.json", "denylist.json"};
    char err[512] = "", *out = NULL;
    int rc = vcol_settings_where(&out, err, sizeof err);
    if (rc) return c_say(rc, "%s", err);
    WJDoc d; WJBuf b = {NULL, 0, 0};
    wj_init(&d);
    const int64_t x = wj_parse(&d, (const uint8_t *)out, strlen(out));
    char *folder = x < 0 ? NULL : c_member_text(&d, x, "folder"), *how = x < 0 ? NULL : c_member_text(&d, x, "how"), *own = x < 0 ? NULL : c_member_text(&d, x, "private");
    c_put(&b, "[");
    c_setup_row(&b, "folder", folder ? folder : "?"); c_setup_row(&b, "because", how ? how : "?");
    const int64_t f = x < 0 ? -1 : c_member(&d, x, "files");
    for (size_t k = 0; k < sizeof files / sizeof *files; k++) { const int64_t v = f < 0 ? -1 : c_member(&d, f, files[k]); c_setup_row(&b, files[k], v >= 0 && d.node[v].t == WJ_TRUE ? "there" : "missing (vcol setup makes it)"); }
    const int64_t p = x < 0 ? -1 : c_member(&d, x, "passed over");
    if (p >= 0 && d.node[p].t == WJ_ARR) {
        uint64_t c = (uint64_t)p + 1;
        for (uint64_t k = 0, n = d.node[p].n; k < n; k++, c = wj_next(&d, c)) {
            char *pf = c_member_text(&d, (int64_t)c, "folder"), *pw = c_member_text(&d, (int64_t)c, "why"), line[1200];
            snprintf(line, sizeof line, "%s: %s", pf ? pf : "?", pw ? pw : "?");
            c_setup_row(&b, "passed over", line);
            free(pf); free(pw);
        }
    }
    c_setup_row(&b, "private", own ? own : "?");
    char *key = NULL, e2[300];
    if (!vcol_addons_ready(e2, sizeof e2) && !vcol_addon_sync(7, NULL, &key, e2, sizeof e2) && key) c_setup_row(&b, "key of addon.dat", key);
    else c_setup_row(&b, "key of addon.dat", "unknown: the port for add-ons is not set up in this program");
    vcol_addon_free(key);
    c_put(&b, "]");
    c_list(c_form(a), &b, NULL, keys);
    free(folder); free(how); free(own); free(b.p); wj_free(&d); free(out);
    return CX_OK;
}
static int c_setup(CArgs *a) {
    if (c_has(a, "where")) return a->n ? c_usage("vcol setup --where takes no folder") : c_setup_where(a);
    char err[512] = "", *out = NULL, *more = NULL;
    const char *folder = a->n ? c_path(a->pos[0]) : NULL;
    int rc = vcol_settings_setup(folder, &out, err, sizeof err), why;
    if (rc) return c_say(rc, "%s", err);
    WJDoc d;
    wj_init(&d);
    const int64_t x = wj_parse(&d, (const uint8_t *)out, strlen(out)), m = x < 0 ? -1 : c_member(&d, x, "made"), n = x < 0 ? -1 : c_member(&d, x, "named");
    char *dir = x < 0 ? NULL : c_member_text(&d, x, "folder");
    int made_addons = 0;
    if (m >= 0 && d.node[m].t == WJ_ARR) {
        uint64_t c = (uint64_t)m + 1;
        for (uint64_t k = 0, all = d.node[m].n; k < all; k++, c = wj_next(&d, c)) {
            char *t = d.node[c].t == WJ_STR ? c_dup((const char *)d.text + d.node[c].v.s.a, (size_t)d.node[c].v.s.b) : NULL;
            if (t) { c_note("made %s", t); if (!strcmp(t, "addon.json")) made_addons = 1; }
            free(t);
        }
    }
    /* a new addon.json: what the registry has is written into it, and the links are made anew */
    if (made_addons && !(why = vcol_addons_ready(err, sizeof err))) {
        if ((why = vcol_addon_sync(3, NULL, &more, err, sizeof err))) rc = c_addon_bad(why, err);
        else if (more && strcmp(more, "0")) c_note("%s add-on(s) of the registry stand in addon.json now", more);
        vcol_addon_free(more); more = NULL;
        if (!rc && !vcol_addon_sync(1, NULL, &more, err, sizeof err) && more) {
            WJDoc q; wj_init(&q);
            const int64_t y = wj_parse(&q, (const uint8_t *)more, strlen(more));
            if (y >= 0 && q.node[y].t == WJ_ARR) {
                uint64_t c = (uint64_t)y + 1;
                for (uint64_t k = 0, all = q.node[y].n; k < all; k++, c = wj_next(&q, c)) {
                    char *what = c_member_text(&q, (int64_t)c, "do"), *name = c_member_text(&q, (int64_t)c, "name");
                    if (what && name && !strcmp(what, "link") && vcol_addon_sync(2, name, NULL, err, sizeof err)) c_note("the link of %s could not be made: %s", name, err);
                    free(what); free(name);
                }
            }
            wj_free(&q);
        }
        vcol_addon_free(more);
    }
    if (!rc) c_note("config/ is ready: %s%s", dir ? dir : "", n >= 0 && d.node[n].t == WJ_TRUE ? " (named for the other programs of this account)" : "");
    free(dir); wj_free(&d); free(out);
    return rc ? rc : CX_OK;
}
