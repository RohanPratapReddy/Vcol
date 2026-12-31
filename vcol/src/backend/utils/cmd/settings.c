/* settings.c: the command vcol settings: settings.json (utils/settings/settings.h; _safe/addons/src/settings.rs has the table of all settings). cmd/cmd.c includes it behind lists.c */
static char c_set_bad[1400];                                          /* why settings.json could not be read */
static const char c_settings_help[] =
    "They lie in settings.json, in config/ (vcol setup --where): one file that you can also change with an editor. Comments in it stay.\n\n"
    "  vcol settings                       all of them, with what they are for\n"
    "  vcol settings log                   those that begin with log\n"
    "  vcol settings --changed             only what is not as Vcol came with it\n"
    "  vcol settings get log.level         only the value, for scripts\n"
    "  vcol settings set appearance.theme dark\n"
    "  vcol settings set log.level info log.keepDays 90 log.parts.wal trace      several at once: all of them or none\n"
    "  vcol settings unset log.level       as Vcol came with it\n"
    "  vcol settings fill                  writes those into the file that it does not have yet, after an update\n"
    "  vcol settings reset                 the file as Vcol came with it; yours is kept as settings.json.old; asks first\n\n"
    "An option of a command goes before a variable (VCOL_LOG ..), and that before the file. What stands in none of them has its default.\n"
    "Never in it: passwords, keys, tokens, and which programs may start (vcol lists).";

static int c_settings_open(WJDoc *j, const char *only, int64_t *l, char **out) {      /* out: for vcol_addon_free, after j */
    char err[1200] = ""; wj_init(j); *out = NULL;
    if (*c_set_bad) return c_say(VU_E_ARG, "%s. vcol settings reset puts a new one in its place", c_set_bad);
    const int rc = vcol_settings_json(only, out, err, sizeof err); if (rc) return c_say(rc, "%s", err);
    const int64_t x = wj_parse(j, (const uint8_t *)*out, strlen(*out)); *l = x < 0 ? -1 : c_member(j, x, "settings"); return *l < 0 ? c_say(VU_E_OTHER, "settings.json cannot be shown") : CX_OK;
}
static char *c_settings_value(const WJDoc *j, int64_t e, const char *key) {      /* a text without its quotation marks */
    char *t = c_member_text(j, e, key); if (t) return t;
    WJBuf b = {NULL, 0, 0}; const int64_t v = c_member(j, e, key); if (v >= 0) wj_dump(j, (uint64_t)v, 0, &b); wjb_put(&b, "", 1); return (char *)b.p;
}
static int c_settings_show(const CArgs *a, const char *only) {
    static const char *const keys[] = {"name", "value", "from", "about"};
    WJDoc j; int64_t l; char *out; int rc = c_settings_open(&j, only, &l, &out); COut o; const int some = c_has(a, "changed"), names = c_has(a, "names"); FILE *f = c_file ? c_file : stdout;
    if (rc) { wj_free(&j); vcol_addon_free(out); return rc; }
    if (c_form(a) == CP_JSON && !some && !names) { fprintf(f, "%s\n", out); wj_free(&j); vcol_addon_free(out); return CX_OK; }
    if (!names) c_out_open(&o, c_form(a), 4, keys);
    uint64_t e = (uint64_t)l + 1, shown = 0;
    for (uint64_t k = 0; k < j.node[l].n; k++, e = wj_next(&j, e)) {
        char *n = c_member_text(&j, (int64_t)e, "key"), *from = c_member_text(&j, (int64_t)e, "from"), *var = c_member_text(&j, (int64_t)e, "variable"), *about = c_member_text(&j, (int64_t)e, "about"), *v = var ? NULL : c_settings_value(&j, (int64_t)e, "value");
        if (!some || strcmp(from, "built in")) {
            const char *now = var ? var : v; shown++;
            if (names) fprintf(f, "%s\n", n); else { c_out(&o, CT_TEXT, n, strlen(n)); c_out(&o, CT_TEXT, now, strlen(now)); c_out(&o, CT_TEXT, from, strlen(from)); c_out(&o, CT_TEXT, about, strlen(about)); }
        }
        free(n); free(from); free(var); free(about); free(v);
    }
    if (!names) c_out_close(&o);
    if (!shown) c_note("all settings are as Vcol came with them");
    wj_free(&j); vcol_addon_free(out); return CX_OK;
}
static int c_settings_get(const char *name) {
    WJDoc j; int64_t l; char *out; int rc = c_settings_open(&j, name, &l, &out);
    if (!rc) {
        char *n = c_member_text(&j, l + 1, "key");
        if (j.node[l].n != 1 || !n || strcmp(n, name)) rc = c_usage("'%s' is no setting, but the beginning of several (vcol settings %s)", name, name);
        else { char *var = c_member_text(&j, l + 1, "variable"), *v = var ? var : c_settings_value(&j, l + 1, "value"); fprintf(c_file ? c_file : stdout, "%s\n", v); free(v); }
        free(n);
    }
    wj_free(&j); vcol_addon_free(out); return rc;
}
/* what the file says wrong, once when the program starts and a person looks at it */
static void c_settings_wrong(void) {
    static int said; if (said++) return;
    WJDoc j; int64_t l; char *out; if (*c_set_bad || c_quiet || c_settings_open(&j, "", &l, &out)) return;
    const int64_t w = c_member(&j, 0, "wrong"); uint64_t e = (uint64_t)w + 1;
    for (uint64_t k = 0; w >= 0 && k < j.node[w].n; k++, e = wj_next(&j, e)) { char *y = c_member_text(&j, (int64_t)e, "why"); const int64_t at = c_member(&j, (int64_t)e, "line"); c_note("settings.json line %lld: %s", at >= 0 ? (long long)j.node[at].v.i : 0ll, y ? y : ""); free(y); }
    wj_free(&j); vcol_addon_free(out);
}
static int c_settings(CArgs *a) {
    static const char *const w[] = {"set", "unset", "fill", "reset"}; char err[1400] = ""; int k = 0, changed = 0;
    c_settings_wrong();
    if (!a->n) return c_settings_show(a, "");
    if (!strcmp(a->pos[0], "show")) return a->n > 2 ? c_usage("vcol settings show [NAME]") : c_settings_show(a, a->n > 1 ? a->pos[1] : "");
    if (!strcmp(a->pos[0], "get")) return a->n != 2 ? c_usage("vcol settings get NAME") : c_settings_get(a->pos[1]);
    while (k < 4 && strcmp(w[k], a->pos[0])) k++;
    if (k == 4) return a->n == 1 ? c_settings_show(a, a->pos[0]) : c_usage("'%s' is none of show, get, set, unset, fill, reset", a->pos[0]);
    if (k == 0 && (a->n < 3 || !(a->n & 1))) return c_usage("vcol settings set NAME VALUE [NAME VALUE ...]");
    if (k == 1 && a->n < 2) return c_usage("vcol settings unset NAME ...");
    if (k > 1 && a->n > 1) return c_usage("vcol settings %s takes nothing more", w[k]);
    if (k == 0 || k == 1) for (uint32_t z = 1; z < a->n; z += k ? 1 : 2) {      /* what takes a protection away */
        const char *n = a->pos[z], *v = k ? NULL : a->pos[z + 1], *is = vcol_setting(n);
        const int part = !strncmp(n, "utilities.", 10), only = !strcmp(n, "permissions.readOnly"), strange = !strcmp(n, "permissions.trustFiles"), sure = !strcmp(n, "permissions.confirm");
        const int off = v && (!strcmp(v, "false") || !strcmp(v, "off") || !strcmp(v, "no"));
        if ((part || strange) && is && !off && !c_sure_own(part ? "%s is switched on again." : "%s: files from others are then read like your own again.", n)) return CX_NONE;
        if (only && is && (off || !v) && !c_sure_own("Vcol may then change files again.")) return CX_NONE;
        if (sure && v && !strcmp(v, "never") && !is && !c_sure_own("Data are then deleted and replaced without a question, also when you mistype a name.")) return CX_NONE;
    }
    if (k == 3 && !c_sure_own("settings.json is then as Vcol came with it, with nothing switched off; yours is kept as settings.json.old.")) return CX_NONE;
    const int rc = vcol_settings_put(k == 0 ? 1 : k == 1 ? 2 : k == 2 ? 3 : 4, k < 2 ? a->n - 1 : 0, a->pos + 1, &changed, err, sizeof err); if (rc) return c_say(rc, "%s", err);
    if (k == 3) c_note(changed ? "settings.json is as Vcol came with it" : "it is so already");
    else if (k == 2) { if (changed) c_note("%d settings were added, with what they had until now", changed); else c_note("the file has all of them already"); }
    else if (!changed) c_note("it is so already");
    else for (uint32_t z = 1; z < a->n; z += k ? 1 : 2) if (k) c_note("%s is as Vcol came with it", a->pos[z]); else c_note("%s is %s", a->pos[z], a->pos[z + 1]);
    return CX_OK;
}
