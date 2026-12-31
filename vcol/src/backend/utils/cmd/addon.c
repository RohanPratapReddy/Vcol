/* addon.c: the command vcol addon. cmd/cmd.c includes it behind net.c.
 *
 * It asks the owner and shows tables; what an add-on is, may do and answers is decided by the port in Rust (utils/addons/addons.h, _safe/addons). Nothing is found, loaded or recommended here: the
 * owner of the account names a program that is already on this computer. */
#include "../addons/addons.h"
#include "../addons/launch.c"

#define O_ADDON {0, "with", CO_TEXT, "PROGRAM", "add: the interpreter that runs the wrapper, like /usr/bin/python3"}, \
    {0, "set", CO_TEXT, "CONDITIONS", "add: when, where and how it may be used, like 'until=2027-06-30 use=video'; again for more"}, \
    {0, "off", CO_FLAG, NULL, "add: register it, but do not switch it on"}, {0, "show", CO_FLAG, NULL, "run: only the command that it would become"}, \
    {0, "from", CO_TEXT, "SECONDS", "run: from here"}, {0, "to", CO_TEXT, "SECONDS", "run: up to here"}, {0, "size", CO_TEXT, "WxH", "run --show: the size that is asked for"}, \
    {0, "words", CO_TEXT, "FILE", "attach: what the functions of a library take and give (JSON), for C, C++, Rust, or where types are missing"}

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
    "  vcol addon functions [NAME]                         functions for formulas and SQL, such as SHOP.PRICE\n"
    "  vcol addon try SHOP.PRICE 100 0.2                   calls one by hand, with values read as its inputs say (-- before -1)\n"
    "  vcol addon sync [NAME]                              after you changed config/addon.json by hand: checks it and asks\n"
    "  vcol addon attach shop python ./pricing java ./tax.jar   libraries as add-ons shop-python, shop-java: SHOP.NET(..) in formulas\n"
    "  vcol addon allow shop.vcol shop             what is stored in this file (views, pages) may call SHOP..; --off takes it back\n"
    "  vcol addon attach shop cpp ./libpricing --words pricing.json   C, C++ and Rust always need words; built with your compiler (vcol dev)\n"
    "  vcol addon look shop-python                         what its host found: ready, needs a word, not possible, and why\n\n"
    "Languages: python, javascript, typescript, java, kotlin, ruby, c, cpp, rust. Vcol brings a small host for each, not the language, and\n"
    "installs nothing: pip, npm, gem or cargo are yours to run, before. Finding the functions loads the library behind the locks.\n\n"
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

static int c_addon_ask(const char *name, const char *operation) { return c_sure_own("The add-on %s wants to do %s. Its owner has set that it asks first.", name, operation); }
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
    yes = c_sure_own("Vcol will start this program for the commands above, whenever a query needs them.");
    if (yes && second) second = c_sure_own("It gets more than others: hardware, programs of its own, or fewer locks (see above). A mistake in it can then do more harm.");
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
/* vcol addon attach NAME LANG PATH [LANG PATH ..]: each library becomes the add-on NAME-LANG, through the same add as any other */
static int c_addon_attach(const CArgs *a) {
    const char *words = c_opt(a, "words");
    if (a->n < 4 || (a->n - 2) % 2) return c_usage("vcol addon attach NAME LANGUAGE PATH [LANGUAGE PATH ..] [--words FILE]");
    if (words && a->n != 4) return c_usage("--words belongs to one library: attach them one by one");
    WJBuf set = {NULL, 0, 0};
    for (uint32_t k = 0; k < a->nv; k++) if (!strcmp(a->v[k].o->name, "set")) { a->v[k].seen = 1; if (set.n) c_put(&set, " "); c_put(&set, a->v[k].val); }
    wjb_put(&set, "", 1);
    int rc = CX_OK;
    for (uint32_t k = 2; k + 1 < a->n && rc == CX_OK; k += 2) {
        char err[512] = "", *stage = NULL, *with = NULL, *full = NULL;
        const int why = vcol_addon_attach(a->pos[k], a->pos[1], c_path(a->pos[k + 1]), words ? c_path(words) : NULL, &stage, &with, &full, err, sizeof err);
        if (why) { rc = c_say(why, "%s: %s", a->pos[k + 1], err); break; }
        c_note("%s becomes the add-on %s", a->pos[k + 1], full);
        rc = c_addon_add_as(a, stage, with, (const char *)set.p, c_has(a, "off"));
        vcol_addon_attach_done(stage);
        if (rc == CX_OK) c_note("what its host found, and what needs a word: vcol addon look %s", full);
        free(stage); free(with); free(full);
    }
    free(set.p);
    return rc;
}
/* vcol addon look NAME: the three groups of the host as one table */
static int c_addon_look(const CArgs *a, const char *name) {
    static const char *const keys[] = {"group", "call", "name", "why", NULL}, *const groups[] = {"ready", "word", "not"}, *const shown[] = {"ready", "needs a word", "not possible"};
    char err[512] = "", *out = NULL;
    int why;
    if ((why = vcol_addon_tell(6, name, &out, err, sizeof err))) return c_addon_bad(why, err);
    WJDoc d; wj_init(&d);
    const int64_t x = wj_parse(&d, (const uint8_t *)out, strlen(out));
    WJBuf rows = {NULL, 0, 0};
    c_put(&rows, "[");
    int any = 0;
    for (int g = 0; g < 3 && x >= 0; g++) {
        const int64_t l = c_member(&d, x, groups[g]);
        if (l < 0 || d.node[l].t != WJ_ARR) continue;
        uint64_t i = (uint64_t)l + 1;
        for (uint32_t k = 0; k < d.node[l].n; k++, i = wj_next(&d, i)) {
            c_put(&rows, any++ ? ",{\"group\":" : "{\"group\":"); wj_quote((const uint8_t *)shown[g], strlen(shown[g]), 0, &rows);
            for (int f = 1; f < 4; f++) { const int64_t v = c_member(&d, (int64_t)i, keys[f]); if (v < 0) continue; c_put(&rows, ","); wj_quote((const uint8_t *)keys[f], strlen(keys[f]), 0, &rows); c_put(&rows, ":"); wj_dump(&d, (uint64_t)v, 0, &rows); }
            c_put(&rows, "}");
        }
    }
    c_put(&rows, "]"); wjb_put(&rows, "", 1);
    wj_free(&d); vcol_addon_free(out);
    const uint64_t n = c_addon_list(a, (const char *)rows.p, NULL, keys);
    free(rows.p);
    if (!n) c_note("its host found no function");
    return n ? CX_OK : CX_NONE;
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
            if (missing && !c_sure_own("addon.json is missing, so no add-on starts. Write all add-ons of the registry into a new one?")) return CX_NONE;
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
            if (wide >= 0 && d.node[wide].t == WJ_TRUE && !c_sure_own("addon.json lets %s do more than now: %s", nm, t && *t ? t : "no conditions")) r = CX_NONE;
            else if ((why = vcol_addon_change(4, nm, t ? t : "", NULL, err, sizeof err))) r = c_addon_bad(why, err);
            else { c_note("the conditions of %s are now those of addon.json", nm); done++; }
        } else if (!strcmp(what, "on") || !strcmp(what, "off")) {
            if ((why = vcol_addon_change(!strcmp(what, "on") ? 1 : 2, nm, NULL, NULL, err, sizeof err))) r = c_addon_bad(why, err); else { c_note("%s is switched %s, as addon.json says", nm, what); done++; }
        } else if (!strcmp(what, "forget")) {
            if ((why = vcol_addon_change(3, nm, NULL, NULL, err, sizeof err))) r = c_addon_bad(why, err); else { c_note("%s was taken out of addon.json: it is removed here as well", nm); done++; }
        } else if (!strcmp(what, "confirm")) {
            t = c_member_text(&d, (int64_t)c, "why");
            if (!c_sure_own("%s\nIs the file that is there now the one you want to use?", t ? t : nm)) r = CX_NONE;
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
/* vcol addon allow FILE NAME: views, pages and sheets stored in this file may call the functions of NAME, for this account */
static int c_addon_allow(const CArgs *a) {
    char err[512] = "", x[200]; const char *name = a->pos[2]; Vdb *d = NULL; const int off = c_has(a, "off"); VdbOpt o; memset(&o, 0, sizeof o); o.read_only = 1;
    int rc = vdb_open(c_path(a->pos[1]), &o, &d, err, sizeof err); if (rc) return c_say(rc, "%s", err);
    rc = vdb_addon_yes(d, name, 0, err, sizeof err);
    if (rc >= 0 && rc == !off) { c_note(off ? "it may not do that anyway" : "it may do that already"); rc = 1; }
    else if (rc >= 0) {
        if (!off && !c_sure_own("Views, pages and sheets stored in %s may then call the functions of your add-on %s whenever they are read, with the values that they choose.", a->pos[1], name)) { (void)vdb_close(d, x, sizeof x); return CX_NONE; }
        if ((rc = vdb_addon_yes(d, name, off ? 3 : 1, err, sizeof err)) >= 0) c_note(off ? "what is stored in %s may not call %s any more" : "what is stored in %s may call %s", a->pos[1], name);
    }
    (void)vdb_close(d, x, sizeof x);
    return rc < 0 ? c_say(rc, "%s", err) : CX_OK;
}
static int c_addon(CArgs *a) {
    static const struct { const char *name; uint32_t least, most; const char *use; } sub[] = {{"add", 1, 1, "PATH [--with PROGRAM] [--set CONDITIONS]"}, {"list", 0, 0, ""}, {"table", 0, 1, "[NAME]"}, {"test", 1, 1, "NAME"},
        {"on", 1, 1, "NAME"}, {"off", 1, 1, "NAME"}, {"remove", 1, 1, "NAME"}, {"set", 2, 2, "NAME CONDITIONS"}, {"run", 3, 3, "NAME OPERATION FILE"},
        {"sync", 0, 1, "[NAME]"}, {"unlink", 1, 1, "NAME"}, {"functions", 0, 1, "[NAME]"}, {"try", 1, 65, "ADDON.FUNCTION [VALUE ..]"},
        {"attach", 3, 19, "NAME LANGUAGE PATH [LANGUAGE PATH ..] [--words FILE]"}, {"look", 1, 1, "NAME"}, {"allow", 2, 2, "FILE NAME [--off]"}};
    static const char *const fns[] = {"name", "kind", "inputs", "result", "state", "about", NULL};
    static const char *const list[] = {"name", "version", "state", "utilities", "conditions", "locks", "hardware", "starts programs", "licence", "source", "sha256", "addon.json", NULL}, *const tests[] = {"result", NULL};
    const char *what = a->pos[0], *name = a->n > 1 ? a->pos[1] : NULL;
    const int n = (int)(sizeof sub / sizeof *sub);
    char err[512] = "", *out = NULL;
    int k = 0, why, wider = 0;
    while (k < n && strcmp(sub[k].name, what)) k++;
    if (k == n) return c_usage("'%s' is none of add, list, table, test, on, off, remove, set, run, sync, unlink, functions, try, attach, look, allow", what);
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
        if (!c_sure_own("The add-on %s, its conditions and Vcol's copy of it go away. The program that it was copied from stays.", name)) return CX_NONE;
        if ((why = vcol_addon_change(3, name, NULL, NULL, err, sizeof err))) return c_addon_bad(why, err);
        c_note("%s is removed", name);
        return CX_OK;
    case 7:
        if ((why = vcol_addon_change(5, name, a->pos[2], &wider, err, sizeof err))) return c_addon_bad(why, err);
        if (wider && !c_sure_own("With these conditions %s may do more than now: %s", name, a->pos[2])) return CX_NONE;
        if ((why = vcol_addon_change(4, name, a->pos[2], NULL, err, sizeof err))) return c_addon_bad(why, err);
        c_note("the conditions of %s are changed", name);
        return CX_OK;
    case 8: return c_addon_run(a);
    case 9: return c_addon_sync(a);
    case 11: {
        if ((why = vcol_addon_tell(5, name, &out, err, sizeof err))) return c_addon_bad(why, err);
        const uint64_t rows = c_addon_list(a, out, NULL, fns);
        vcol_addon_free(out);
        if (!rows) c_note(name ? "%s has no functions, or is not added" : "no add-on has functions (vcol addon add PATH)", name);
        return rows ? CX_OK : CX_NONE;
    }
    case 12: {
        int rc = vcol_addon_try(name, (const char *const *)&a->pos[2], a->n - 2, &out, err, sizeof err);
        if (rc) return c_say(rc, "%s", err);
        WJBuf b = {NULL, 0, 0}; c_put(&b, out); c_json_line(&b); free(b.p); free(out);
        return CX_OK;
    }
    case 13: return c_addon_attach(a);
    case 14: return c_addon_look(a, name);
    case 15: return c_addon_allow(a);
    default:
        if ((why = vcol_addon_sync(4, name, NULL, err, sizeof err))) return c_addon_bad(why, err);
        c_note("%s is unlinked: out of addon.json, and Vcol's copy of it is gone. What it was copied from stays", name);
        return CX_OK;
    }
}
