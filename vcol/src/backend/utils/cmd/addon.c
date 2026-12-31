/* addon.c: the command vcol addon. cmd/cmd.c includes it behind net.c.
 *
 * It asks the owner and shows tables; what an add-on is, may do and answers is decided by the port in Rust (utils/addons/addons.h, _safe/addons). Nothing is found, loaded or recommended here: the
 * owner of the account names a program that is already on this computer. */
#include "../addons/addons.h"
#include "../addons/launch.c"

#define O_ADDON {0, "with", CO_TEXT, "PROGRAM", "add: the interpreter that runs the wrapper, like /usr/bin/python3"}, \
    {0, "set", CO_TEXT, "CONDITIONS", "add: when, where and how it may be used, like 'until=2027-06-30 use=video'; again for more"}, \
    {0, "off", CO_FLAG, NULL, "add: register it, but do not switch it on"}, {0, "show", CO_FLAG, NULL, "run: only the command that it would become"}, \
    {0, "from", CO_TEXT, "SECONDS", "run: from here"}, {0, "to", CO_TEXT, "SECONDS", "run: up to here"}, {0, "size", CO_TEXT, "WxH", "run --show: the size that is asked for"}

static const char c_addon_help[] =
    "An add-on is a program that you bring along: it reads films, pictures, sounds or tags that Vcol has no decoder for, or finds things in\n"
    "pictures. It can be written in any language and runs apart from Vcol, without network, without your files and with little memory.\n"
    "Vcol ships none. Whether you may use a decoder is between you and those who made it or have patents on it.\n\n"
    "  vcol addon add ./my-decoder --set 'use=video most-pixels=3840x2160'\n"
    "  vcol addon add ./finder --with /usr/bin/python3\n"
    "  vcol addon list                                     which there are, and what they may do\n"
    "  vcol addon table [NAME]                             each command of Vcol and what it becomes\n"
    "  vcol addon set NAME 'until=2027-06-30 threads=4'    other conditions, instead of those before\n"
    "  vcol addon on|off|remove|test NAME\n"
    "  vcol addon run NAME video.frames film.mp4 --to 2    one command by hand, as a query would use it\n"
    "  vcol addon unlink NAME                              out of addon.json and of Vcol\n"
    "  vcol addon sync [NAME]                              after you changed config/addon.json by hand: checks it and asks\n\n"
    "All of them stand in config/addon.json (vcol setup --where says which one), which you may also change by hand. What you delete\n"
    "there or switch off with \"on\": false does not start any more, at once. What you write there yourself starts only after vcol addon sync.\n"
    "Each entry has a hash of the file behind its link, made with a secret number of Vcol: when the file, the link or the hash is\n"
    "changed, it does not start until vcol addon sync has asked you again.\n\n"
    "Conditions. When: when=query|any until=DATE hours=08-18 days=mon-fri. Where: where=cli,program,server in=FOLDER for-users=NAME on=linux.\n"
    "What: use=video,picture,sound,tags,detection utilities=.. codecs=.. How much: most-pixels=WxH longest=SECONDS memory=MIB seconds=N\n"
    "processes=N threads=N per-hour=N. threads=1 for a decoder that can use only one: long films are then read by several processes.\n"
    "ask=yes: it asks each time. keep=yes: it stays ready for the next file.\n"
    "devices=gpu,npu: it may use the graphics card or a chip for networks, which makes decoding and detection faster but lets it reach the driver.\n"
    "locks=all-but-files,network,programs,memory: locks that may be missing. You are asked twice for the last two.";

static int c_addon_ask(const char *name, const char *operation) { return c_sure("The add-on %s wants to do %s. Its owner has set that it asks first.", name, operation); }
/* who asks the port, and where the launcher is. For every command of this program: a query can need an add-on too */
static void c_addon_start(void) {
#ifdef _WIN32
    wchar_t w[4096];
    const DWORD n = GetModuleFileNameW(NULL, w, 4096);
    char *p = n && n < 4096 ? sys_narrow(w) : NULL;
    vcol_addons_program(VCOL_ADDON_CLI, p, c_addon_ask);
    if (p) vcol_box_program(p);                                       /* for the launcher of compilers; nothing is unpacked apart here */
    free(p);
#else
    vcol_addons_program(VCOL_ADDON_CLI, NULL, c_addon_ask);          /* as vcol_box_program: c_self has set it */
#endif
}
static int c_addon_bad(int why, const char *err) { return c_say(vcol_addons_code(why), "%s", *err ? err : "it failed"); }
/* a list of the port as a table */
static uint64_t c_addon_list(const CArgs *a, const char *json, const char *inside, const char *const *keys) {
    WJBuf b = {NULL, 0, 0};
    c_put(&b, json);
    const uint64_t n = c_list(c_form(a), &b, inside, keys);
    free(b.p);
    return n;
}
static void c_addon_line(const WJDoc *d, int64_t o, const char *key, const char *shown) {      /* one line for the owner, when there is something to say */
    char *t = c_member_text(d, o, key);
    WJBuf b = {NULL, 0, 0};
    if (t && *t) { c_clean((const uint8_t *)t, strlen(t), 0, &b); fprintf(stderr, "  %-12s %.*s\n", shown, (int)b.n, b.p ? (const char *)b.p : ""); }
    free(b.p); free(t);
}
static const char *const c_addon_rows[] = {"operation", "codec", "add-on", "becomes", "conditions", "state", NULL};

/* path, with: whole paths or as the user typed them; conditions: the words of --set; off: registered, but switched off */
static int c_addon_add_as(const CArgs *a, const char *path, const char *with, const char *conditions, int off) {
    char err[512] = "", *out = NULL;
    int why = 0, second = 0, yes = 0, rc = CX_OK;
    WJDoc d;
    void *look = vcol_addon_look(path, with, conditions, (int64_t)time(NULL), &out, &why, err, sizeof err);
    if (!look) return c_addon_bad(why, err);
    wj_init(&d);
    const int64_t x = wj_parse(&d, (const uint8_t *)out, strlen(out)), e = x < 0 ? -1 : c_member(&d, x, "entry"), was = x < 0 ? -1 : c_member(&d, x, "before"), two = x < 0 ? -1 : c_member(&d, x, "second"), notes = x < 0 ? -1 : c_member(&d, x, "notes");
    if (e < 0 || two < 0 || (d.node[two].t != WJ_TRUE && d.node[two].t != WJ_FALSE)) { vcol_addon_accept(look, 0, 0, NULL, 0); wj_free(&d); vcol_addon_free(out); return c_say(VU_E_OTHER, "the port for add-ons said something that makes no sense"); }
    second = d.node[two].t == WJ_TRUE;
    char *name = c_member_text(&d, e, "name");
    /* everything that the owner says yes to. It goes to the error output, so that --json gives only the table */
    fprintf(stderr, "This add-on was copied and tried:\n");
    c_addon_line(&d, e, "name", "name"); c_addon_line(&d, e, "version", "version"); c_addon_line(&d, e, "licence", "licence"); c_addon_line(&d, e, "source", "from"); c_addon_line(&d, e, "sha256", "SHA-256");
    c_addon_line(&d, e, "utilities", "can"); c_addon_line(&d, e, "starts programs", "starts"); c_addon_line(&d, e, "conditions", "you set"); c_addon_line(&d, e, "says", "it sets"); c_addon_line(&d, e, "locks", "locks"); c_addon_line(&d, e, "hardware", "hardware");
    if (notes >= 0 && d.node[notes].t == WJ_ARR) {
        uint64_t c = (uint64_t)notes + 1;
        for (uint64_t k = 0, n = d.node[notes].n; k < n; k++, c = wj_next(&d, c)) {
            WJBuf b = {NULL, 0, 0};
            if (d.node[c].t == WJ_STR) { char *t = c_dup((const char *)d.text + d.node[c].v.s.a, (size_t)d.node[c].v.s.b); c_clean((const uint8_t *)t, strlen(t), 0, &b); fprintf(stderr, "  %-12s %.*s\n", k ? "" : "tests", (int)b.n, b.p ? (const char *)b.p : ""); free(t); }
            free(b.p);
        }
    }
    if (was >= 0 && d.node[was].t == WJ_OBJ) { fprintf(stderr, "It takes the place of this one, whose conditions are not taken over:\n"); c_addon_line(&d, was, "version", "version"); c_addon_line(&d, was, "conditions", "you set"); }
    fflush(stderr);
    c_addon_list(a, out, "table", c_addon_rows);
    yes = c_sure("Vcol will start this program for the commands above, whenever a query needs them.");
    if (yes && second) second = c_sure("It gets more than others: hardware, programs of its own, or fewer locks (see above). A mistake in it can then do more harm.");
    if (!yes || (d.node[two].t == WJ_TRUE && !second)) { vcol_addon_accept(look, 0, 0, NULL, 0); rc = CX_NONE; }
    else if ((why = vcol_addon_accept(look, 1, second, err, sizeof err))) rc = c_addon_bad(why, err);
    else if (off && (why = vcol_addon_change(2, name ? name : "", NULL, NULL, err, sizeof err))) rc = c_addon_bad(why, err);
    else c_note("%s is registered and switched %s", name ? name : "it", off ? "off" : "on");
    (void)a; free(name); wj_free(&d); vcol_addon_free(out);
    return rc;
}
static int c_addon_add(const CArgs *a, const char *path) {
    const char *with = c_opt(a, "with");
    WJBuf set = {NULL, 0, 0};
    for (uint32_t k = 0; k < a->nv; k++) if (!strcmp(a->v[k].o->name, "set")) { a->v[k].seen = 1; if (set.n) c_put(&set, " "); c_put(&set, a->v[k].val); }
    wjb_put(&set, "", 1);
    const int rc = c_addon_add_as(a, c_path(path), with ? c_path(with) : NULL, (const char *)set.p, c_has(a, "off"));
    free(set.p);
    return rc;
}
/* vcol addon sync: addon.json and the registry say the same afterwards. What was changed by hand is checked; what allows more is asked */
static int c_addon_sync(const CArgs *a) {
    const char *only = a->n > 1 ? a->pos[1] : NULL;                  /* vcol addon sync NAME: only this one */
    char err[512] = "", *out = NULL;
    int why, rc = CX_OK, done = 0, wrong = 0;
    for (int round = 0;; round++) {
        if ((why = vcol_addon_sync(1, NULL, &out, err, sizeof err))) return c_addon_bad(why, err);
        if (round < 2 && strstr(out, "\"take over\"")) {
            const int missing = strstr(out, "\"missing\":true") != NULL;
            vcol_addon_free(out); out = NULL;
            if (missing && !c_sure("addon.json is missing, so no add-on starts. Write all add-ons of the registry into a new one?")) return CX_NONE;
            if ((why = vcol_addon_sync(3, NULL, &out, err, sizeof err))) return c_addon_bad(why, err);
            if (strcmp(out, "0")) c_note("%s add-on(s) of the registry were written into addon.json", out);
            vcol_addon_free(out); out = NULL;
            continue;
        }
        break;
    }
    WJDoc d;
    wj_init(&d);
    const int64_t x = wj_parse(&d, (const uint8_t *)out, strlen(out));
    if (x < 0 || d.node[x].t != WJ_ARR) { wj_free(&d); vcol_addon_free(out); return c_say(VU_E_OTHER, "the port for add-ons said something that makes no sense"); }
    uint64_t c = (uint64_t)x + 1;
    for (uint64_t k = 0, n = d.node[x].n; k < n; k++, c = wj_next(&d, c)) {
        char *what = c_member_text(&d, (int64_t)c, "do"), *name = c_member_text(&d, (int64_t)c, "name"), *t = NULL;
        const int64_t on = c_member(&d, (int64_t)c, "on"), wide = c_member(&d, (int64_t)c, "wider"), at = c_member(&d, (int64_t)c, "line");
        const char *nm = name ? name : "";
        int r = CX_OK;
        if (!what || (only && strcmp(nm, only) && strcmp(what, "wrong"))) {}
        else if (!strcmp(what, "wrong")) { t = c_member_text(&d, (int64_t)c, "why"); fprintf(stderr, "vcol: addon.json line %lld: %s%s%s\n", at >= 0 && d.node[at].t == WJ_INT ? (long long)d.node[at].v.i : 0ll, nm, *nm ? ": " : "", t ? t : ""); wrong++; }
        else if (!strcmp(what, "later")) { t = c_member_text(&d, (int64_t)c, "why"); c_note("%s: %s", nm, t ? t : "not yet"); }
        else if (!strcmp(what, "add")) {
            char *path = c_member_text(&d, (int64_t)c, "path"), *with = c_member_text(&d, (int64_t)c, "with"), *cond = c_member_text(&d, (int64_t)c, "conditions");
            c_note("%s is new in addon.json, or its program changed: it is copied, tried and asked about", nm);
            r = c_addon_add_as(a, path ? path : "", with, cond ? cond : "", on >= 0 && d.node[on].t == WJ_FALSE);
            free(path); free(with); free(cond); done++;
        } else if (!strcmp(what, "set")) {
            t = c_member_text(&d, (int64_t)c, "conditions");
            if (wide >= 0 && d.node[wide].t == WJ_TRUE && !c_sure("addon.json lets %s do more than now: %s", nm, t && *t ? t : "no conditions")) r = CX_NONE;
            else if ((why = vcol_addon_change(4, nm, t ? t : "", NULL, err, sizeof err))) r = c_addon_bad(why, err);
            else { c_note("the conditions of %s are now those of addon.json", nm); done++; }
        } else if (!strcmp(what, "on") || !strcmp(what, "off")) {
            if ((why = vcol_addon_change(!strcmp(what, "on") ? 1 : 2, nm, NULL, NULL, err, sizeof err))) r = c_addon_bad(why, err); else { c_note("%s is switched %s, as addon.json says", nm, what); done++; }
        } else if (!strcmp(what, "forget")) {
            if ((why = vcol_addon_change(3, nm, NULL, NULL, err, sizeof err))) r = c_addon_bad(why, err); else { c_note("%s was taken out of addon.json: it is removed here as well", nm); done++; }
        } else if (!strcmp(what, "confirm")) {
            t = c_member_text(&d, (int64_t)c, "why");
            if (!c_sure("%s\nIs the file that is there now the one you want to use?", t ? t : nm)) r = CX_NONE;
            else if ((why = vcol_addon_sync(5, nm, NULL, err, sizeof err))) r = c_addon_bad(why, err);
            else { c_note("%s is confirmed again: a new number and hash were drawn", nm); done++; }
        } else if (!strcmp(what, "link")) {
            if ((why = vcol_addon_sync(2, nm, NULL, err, sizeof err))) r = c_addon_bad(why, err); else { c_note("the link of %s is made anew", nm); done++; }
        }
        if (r != CX_OK && rc == CX_OK) rc = r;
        free(what); free(name); free(t);
    }
    if (!done && !wrong && rc == CX_OK) c_note("addon.json and the registry say the same");
    wj_free(&d); vcol_addon_free(out);
    return rc != CX_OK ? rc : wrong ? CX_NONE : CX_OK;
}
static int c_addon_seconds(const CArgs *a, const char *option, double *out) {
    const char *s = c_opt(a, option);
    char *end;
    *out = 0;
    if (!s) return CX_OK;
    *out = strtod(s, &end);
    return end == s || *end || !(*out >= 0) || *out > 1e9 ? c_usage("--%s is a number of seconds", option) : CX_OK;
}
static int c_addon_run(const CArgs *a) {
    char err[512] = "", *out = NULL, *end;
    double from, to;
    uint32_t w = 0, h = 0;
    int rc;
    const char *size = c_opt(a, "size");
    if ((rc = c_addon_seconds(a, "from", &from)) || (rc = c_addon_seconds(a, "to", &to))) return rc;
    if (to > 0 && to <= from) return c_usage("--to has to be behind --from");
    if (size) {
        const unsigned long x = strtoul(size, &end, 10);
        const unsigned long y = *end == 'x' ? strtoul(end + 1, &end, 10) : 0;
        if (*end || x < 1 || y < 1 || x > 65535 || y > 65535) return c_usage("--size looks like 320x180");
        w = (uint32_t)x; h = (uint32_t)y;
    }
    rc = vcol_addons_run(a->pos[1], a->pos[2], c_path(a->pos[3]), from, to, w, h, c_has(a, "show"), &out, err, sizeof err);
    if (rc) return c_say(rc, "%s", err);
    WJBuf b = {NULL, 0, 0};
    c_put(&b, out); c_json_line(&b);
    free(b.p); free(out);
    return CX_OK;
}
static int c_addon(CArgs *a) {
    static const struct { const char *name; uint32_t least, most; const char *use; } sub[] = {{"add", 1, 1, "PATH [--with PROGRAM] [--set CONDITIONS]"}, {"list", 0, 0, ""}, {"table", 0, 1, "[NAME]"}, {"test", 1, 1, "NAME"},
        {"on", 1, 1, "NAME"}, {"off", 1, 1, "NAME"}, {"remove", 1, 1, "NAME"}, {"set", 2, 2, "NAME CONDITIONS"}, {"run", 3, 3, "NAME OPERATION FILE"},
        {"sync", 0, 1, "[NAME]"}, {"unlink", 1, 1, "NAME"}};
    static const char *const list[] = {"name", "version", "state", "utilities", "conditions", "locks", "hardware", "starts programs", "licence", "source", "sha256", "addon.json", NULL}, *const tests[] = {"result", NULL};
    const char *what = a->pos[0], *name = a->n > 1 ? a->pos[1] : NULL;
    const int n = (int)(sizeof sub / sizeof *sub);
    char err[512] = "", *out = NULL;
    int k = 0, why, wider = 0;
    while (k < n && strcmp(sub[k].name, what)) k++;
    if (k == n) return c_usage("'%s' is none of add, list, table, test, on, off, remove, set, run, sync, unlink", what);
    if (a->n - 1 < sub[k].least || a->n - 1 > sub[k].most) return c_usage("vcol addon %s %s", what, sub[k].use);
    if ((why = vcol_addons_ready(err, sizeof err))) return c_addon_bad(why, err);
    switch (k) {
    case 0: return c_addon_add(a, name);
    case 1: case 2: case 3: {
        if ((why = vcol_addon_tell(k, name, &out, err, sizeof err))) return c_addon_bad(why, err);
        const uint64_t rows = c_addon_list(a, out, NULL, k == 1 ? list : k == 2 ? c_addon_rows : tests);
        vcol_addon_free(out);
        if (!rows) c_note("there is no add-on (vcol addon add PATH)");
        return rows ? CX_OK : CX_NONE;
    }
    case 4: case 5:
        if ((why = vcol_addon_change(k - 3, name, NULL, NULL, err, sizeof err))) return c_addon_bad(why, err);
        c_note("%s is switched %s", name, what);
        return CX_OK;
    case 6:
        if (!c_sure("The add-on %s, its conditions and Vcol's copy of it go away. The program that it was copied from stays.", name)) return CX_NONE;
        if ((why = vcol_addon_change(3, name, NULL, NULL, err, sizeof err))) return c_addon_bad(why, err);
        c_note("%s is removed", name);
        return CX_OK;
    case 7:
        if ((why = vcol_addon_change(5, name, a->pos[2], &wider, err, sizeof err))) return c_addon_bad(why, err);
        if (wider && !c_sure("With these conditions %s may do more than now: %s", name, a->pos[2])) return CX_NONE;
        if ((why = vcol_addon_change(4, name, a->pos[2], NULL, err, sizeof err))) return c_addon_bad(why, err);
        c_note("the conditions of %s are changed", name);
        return CX_OK;
    case 8: return c_addon_run(a);
    case 9: return c_addon_sync(a);
    default:
        if ((why = vcol_addon_sync(4, name, NULL, err, sizeof err))) return c_addon_bad(why, err);
        c_note("%s is unlinked: out of addon.json, and Vcol's copy of it is gone. What it was copied from stays", name);
        return CX_OK;
    }
}
