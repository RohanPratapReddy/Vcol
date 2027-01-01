/* tool.c: part of use.c. What the languages reach as tasks (porting/tools/connect, utils/partitions/sets.h), for pages: seals, keys and signatures, sets of files, folders as one table, trees, graphs and state machines,
 * live copies, files by age, many files at once, add-ons, the uid of a file, descriptions beside a file, its log.
 *
 * Nothing here has a logic of its own. The words are those of the engine; every file in them is {"folder","path"}, and folder and path of the question are the file it is about. A key or a password goes in and never
 * comes back: a new pair is written into files, a .key file is never shown (wap_viewable), and only the public part has a fingerprint in the answer. {"do":"can"} says what there is and what of it changes something. */
enum { WT_CHANGE = 1, WT_LONG = 2, WT_BOSS = 4 /* with users only for who may manage them */, WT_BESIDE = 8 /* what counts is the folder that it stands in */, WT_NONE = 16 /* about no file */ };
enum { WT_NO, WT_NEW, WT_IN, WT_DIR_NEW, WT_PARTS };                  /* what to_folder, to_path is: nothing, a new file, one that is read, a folder that may be new, the beginning of names */
typedef struct { const char *of, *what; uint32_t need; uint8_t how, flags, other; const char *as; int must; } WuTool;
static const WuTool wt_tools[] = {
#define WT_READ_(of_, what_) {of_, what_, RG_SELECT, WU_THERE, 0, WT_NO, NULL, 0}
    {"seal", "keygen", RG_CREATE, WU_KEY_NEW, WT_CHANGE, WT_NEW, "pub", 1}, {"seal", "seal", RG_ALL, WU_THERE, WT_CHANGE | WT_LONG, WT_NEW, "out", 0}, WT_READ_("seal", "info"), {"seal", "check", RG_SELECT, WU_THERE, WT_LONG, WT_NO, NULL, 0},
    {"seal", "unseal", RG_ALL, WU_THERE, WT_CHANGE | WT_LONG, WT_NEW, "out", 0}, {"seal", "forget", RG_SELECT, WU_THERE, WT_CHANGE | WT_BOSS, WT_NO, NULL, 0},
    {"sign", "keygen", RG_CREATE, WU_KEY_NEW, WT_CHANGE, WT_NEW, "pub", 1}, {"sign", "sign", RG_SELECT, WU_THERE, WT_CHANGE | WT_LONG, WT_NEW, "to", 1}, {"sign", "check", RG_SELECT, WU_THERE, WT_LONG, WT_IN, "to", 1},
#define WT_SET_(what_, need_, flags_, other_, as_, must_) {"set", what_, need_, WU_ANY, (flags_) | WT_BESIDE, other_, as_, must_}
    WT_SET_("list", RG_SELECT, 0, WT_NO, NULL, 0), WT_SET_("read", RG_SELECT, 0, WT_NO, NULL, 0), WT_SET_("where", RG_SELECT, 0, WT_NO, NULL, 0), WT_SET_("export", RG_SELECT, WT_CHANGE | WT_LONG, WT_NEW, "to", 1),
    WT_SET_("create", RG_CREATE, WT_CHANGE, WT_NO, NULL, 0), WT_SET_("write", RG_ALL, WT_CHANGE | WT_LONG, WT_IN, "from", 0), WT_SET_("pack", RG_ALL, WT_CHANGE | WT_LONG, WT_NO, NULL, 0), WT_SET_("append", WU_CHANGE, WT_CHANGE | WT_LONG, WT_IN, "from", 0),
    WT_SET_("update", WU_CHANGE, WT_CHANGE | WT_LONG, WT_IN, "from", 0), WT_SET_("delete", WU_CHANGE, WT_CHANGE | WT_LONG, WT_NO, NULL, 0), WT_SET_("limits", RG_ALL, WT_CHANGE, WT_NO, NULL, 0), WT_SET_("clean", RG_ALL, WT_CHANGE | WT_LONG, WT_NO, NULL, 0),
    WT_SET_("rebuild", RG_ALL, WT_CHANGE | WT_LONG, WT_NO, NULL, 0),
#define WT_DIR_(of_, what_, need_, flags_) {of_, what_, need_, WU_DIR, flags_, WT_NO, NULL, 0}
    WT_DIR_("folder", "list", RG_SELECT, 0), WT_DIR_("folder", "read", RG_SELECT, WT_LONG), WT_DIR_("folder", "add", RG_ALL, WT_CHANGE | WT_LONG), WT_DIR_("folder", "remove", RG_ALL, WT_CHANGE), WT_DIR_("folder", "compact", RG_ALL, WT_CHANGE | WT_LONG),
    WT_DIR_("folder", "vacuum", RG_ALL, WT_CHANGE | WT_LONG), WT_DIR_("folder", "files", RG_SELECT, WT_LONG), WT_DIR_("age", "tidy", RG_ALL, WT_CHANGE | WT_LONG),
    WT_DIR_("many", "check", RG_SELECT, WT_LONG), WT_DIR_("many", "verify", RG_SELECT, WT_LONG), WT_DIR_("many", "digest", RG_SELECT, WT_LONG), WT_DIR_("many", "count", RG_SELECT, WT_LONG),
    WT_READ_("about", "schema"), {"about", "personal", RG_SELECT, WU_THERE, WT_LONG, WT_NO, NULL, 0}, {"about", "compare", RG_SELECT, WU_THERE, 0, WT_IN, "with", 1}, {"about", "check", RG_SELECT, WU_THERE, WT_LONG, WT_NO, NULL, 0}, WT_READ_("about", "advice"),
    WT_READ_("about", "note"), {"about", "set_note", WU_CHANGE, WU_THERE, WT_CHANGE, WT_NO, NULL, 0}, {"about", "undo", RG_ALL, WU_THERE, WT_CHANGE, WT_NO, NULL, 0}, {"about", "split", RG_SELECT, WU_THERE, WT_CHANGE | WT_LONG, WT_PARTS, "to", 1},
    WT_READ_("about", "domain"), WT_READ_("about", "phone"), WT_READ_("about", "yaml"),
    WT_READ_("tree", "tree"), WT_READ_("tree", "children"), WT_READ_("tree", "subtree"), WT_READ_("tree", "values"), WT_READ_("tree", "graph"), WT_READ_("tree", "near"), WT_READ_("tree", "touching"),
    WT_READ_("machine", "next"), WT_READ_("machine", "doubts"),
    {"graphs", "in", RG_SELECT, WU_THERE, WT_CHANGE | WT_LONG, WT_NEW, "path", 1}, {"graphs", "out", RG_SELECT, WU_THERE, WT_CHANGE | WT_LONG, WT_NEW, "to", 1}, {"graphs", "of", RG_SELECT, WU_THERE, WT_CHANGE | WT_LONG, WT_NEW, "path", 1},
    {"graphs", "tree", RG_SELECT, WU_THERE, WT_CHANGE | WT_LONG, WT_NEW, "path", 1},
    WT_READ_("identity", "show"), {"identity", "new", RG_ALL, WU_THERE, WT_CHANGE, WT_NO, NULL, 0},
    WT_READ_("descriptions", "list"), WT_READ_("descriptions", "get"), {"descriptions", "save", WU_CHANGE, WU_THERE, WT_CHANGE, WT_NO, NULL, 0}, {"descriptions", "drop", WU_CHANGE, WU_THERE, WT_CHANGE, WT_NO, NULL, 0},
    WT_READ_("filelog", "state"), {"filelog", "list", RG_ALL, WU_THERE, 0, WT_NO, NULL, 0}, {"filelog", "on", RG_ALL, WU_THERE, WT_CHANGE, WT_NO, NULL, 0}, {"filelog", "off", RG_ALL, WU_THERE, WT_CHANGE, WT_NO, NULL, 0},
    {"filelog", "discard", RG_ALL, WU_THERE, WT_CHANGE, WT_NO, NULL, 0},      /* the list says what others did: for who may do everything */
    WT_READ_("copies", "status"), {"copies", "init", RG_ALL, WU_THERE, WT_CHANGE | WT_BOSS, WT_NO, NULL, 0}, {"copies", "promote", RG_ALL, WU_THERE, WT_CHANGE | WT_BOSS, WT_NO, NULL, 0}, {"copies", "leave", RG_ALL, WU_THERE, WT_CHANGE | WT_BOSS, WT_NO, NULL, 0},
    {"addons", "list", 0, 0, WT_NONE | WT_BOSS, WT_NO, NULL, 0}, {"addons", "table", 0, 0, WT_NONE | WT_BOSS, WT_NO, NULL, 0}, {"addons", "test", 0, 0, WT_NONE | WT_BOSS | WT_LONG, WT_NO, NULL, 0}, {"addons", "off", 0, 0, WT_NONE | WT_BOSS | WT_CHANGE, WT_NO, NULL, 0}};
#undef WT_READ_
#undef WT_SET_
#undef WT_DIR_
static const WuTool *wt_of(const char *of, const char *what) {        /* what NULL: whether there is such a use at all */
    for (size_t k = 0; k < sizeof wt_tools / sizeof *wt_tools; k++) if (!strcmp(wt_tools[k].of, of) && (!what || !strcmp(wt_tools[k].what, what))) return &wt_tools[k];
    return NULL;
}
static void wt_can(const char *of, WJBuf *out) {
    int n = 0; vu_s(out, "[");
    for (size_t k = 0; k < sizeof wt_tools / sizeof *wt_tools; k++) if (!strcmp(wt_tools[k].of, of)) { vu_s(out, n++ ? ",{" : "{"); wu_q(out, "do", wt_tools[k].what); wu_b(out, "changes", wt_tools[k].flags & WT_CHANGE); wu_b(out, "long", wt_tools[k].flags & WT_LONG); vu_s(out, "}"); }
    vu_s(out, "]");
}
/* one {"folder","path",..} of the words, as the engine wants it: with the whole path called `as`, or only the path when as is NULL */
static int wt_file(const WuAsk *q, int64_t x, const char *key, const char *as, uint32_t need, int how, WJBuf *w) {
    char *rel, *path = NULL; int rc; const int obj = q->d.node[x].t == WJ_OBJ; const int64_t folder = obj ? vj_int(&q->d, x, "folder", (int64_t)q->folder) : -1;
    if (!obj) return vu_fail(WU_ERR(q), VU_E_PERM, "'%s': files are named with folder and path", key);
    rel = vj_dup(&q->d, ov_get(&q->d, x, "path"));
    if (!rel && !(as && !strcmp(as, "file") && ov_get(&q->d, x, "password") >= 0)) return vu_fail(WU_ERR(q), VU_E_ARG, "'%s': which file?", key);
    if (rel && (rc = folder < 0 ? vu_fail(WU_ERR(q), VU_E_ARG, "which file?") : wu_file(q, (uint64_t)folder, rel, need, how, &path))) { free(rel); return rc; }
    if (!as) wj_quote((const uint8_t *)path, strlen(path), 0, w);
    else {
        vu_s(w, "{"); if (path) wu_q(w, as, path);
        uint64_t at = (uint64_t)x + 1;
        for (const uint64_t e = wj_next(&q->d, (uint64_t)x); at < e;) { const uint64_t v = wj_next(&q->d, at); char *name = vj_dup(&q->d, (int64_t)at); if (name && strcmp(name, "folder") && strcmp(name, "path") && strcmp(name, as)) { if (w->p[w->n - 1] != '{') vu_s(w, ","); wj_dump(&q->d, at, 0, w); vu_s(w, ":"); wj_dump(&q->d, v, 0, w); } free(name); at = wj_next(&q->d, v); }
        vu_s(w, "}");
    }
    free(rel); free(path); return VU_OK;
}
static int wt_files(const WuAsk *q, const char *key, const char *as, uint32_t need, int how, WJBuf *w) {      /* one or a list; nothing when it is not there */
    const int64_t x = ov_get(&q->d, q->x, key); int rc = VU_OK; if (x < 0 || q->d.node[x].t == WJ_NULL) return VU_OK;
    vu_f(w, ",\"%s\":", key); if (q->d.node[x].t != WJ_ARR) return wt_file(q, x, key, as, need, how, w);
    vu_s(w, "["); uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; k < q->d.node[x].n && !rc; k++, at = wj_next(&q->d, at)) { if (k) vu_s(w, ","); rc = wt_file(q, (int64_t)at, key, as, need, how, w); }
    vu_s(w, "]"); return rc;
}
/* names of files below the folder of the question: none of them may be a way out of it */
static int wt_below(const WuAsk *q, const char *key) {
    const int64_t x = ov_get(&q->d, q->x, key); int rc = VU_OK; if (x < 0) return VU_OK;
    if (q->d.node[x].t != WJ_ARR) return vu_fail(WU_ERR(q), VU_E_ARG, "'%s' has to be a list of names", key);
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; k < q->d.node[x].n && !rc; k++, at = wj_next(&q->d, at)) {
        char *n = vj_dup(&q->d, (int64_t)at), *p = NULL, *r = n ? *q->rel ? vu_path(q->rel, n) : vu_dup(n, strlen(n)) : NULL;
        rc = r ? wu_file(q, q->folder, r, RG_SELECT, WU_ANY, &p) : vu_fail(WU_ERR(q), VU_E_ARG, "'%s' has to be a list of names", key); free(n); free(r); free(p);
    }
    return rc;
}
static int wt_rules(const WuAsk *q, WJBuf *w) {                       /* age: a rule that moves names the other folder with "to": {"folder","path"} */
    const int64_t x = ov_get(&q->d, q->x, "rules"); int rc = VU_OK; if (x < 0 || q->d.node[x].t != WJ_ARR) return vu_fail(WU_ERR(q), VU_E_ARG, "'rules' has to be a list");
    vu_s(w, ",\"rules\":["); uint64_t r = (uint64_t)x + 1;
    for (uint32_t k = 0; k < q->d.node[x].n && !rc; k++, r = wj_next(&q->d, r)) {
        if (q->d.node[r].t != WJ_OBJ) return vu_fail(WU_ERR(q), VU_E_ARG, "a rule is an object");
        vu_s(w, k ? ",{" : "{"); uint64_t at = r + 1;
        for (const uint64_t e = wj_next(&q->d, r); at < e && !rc;) {
            const uint64_t v = wj_next(&q->d, at); char *name = vj_dup(&q->d, (int64_t)at); if (w->p[w->n - 1] != '{') vu_s(w, ","); wj_dump(&q->d, at, 0, w); vu_s(w, ":");
            if (name && !strcmp(name, "to")) rc = wt_file(q, (int64_t)v, "to", NULL, RG_CREATE, WU_DIR_NEW, w); else wj_dump(&q->d, v, 0, w);
            free(name); at = wj_next(&q->d, v);
        }
        vu_s(w, "}");
    }
    vu_s(w, "]"); return rc;
}
static int wt_sign(const WuAsk *q, const char *path, const char *other, WJBuf *out) {
    const int64_t x = ov_get(&q->d, q->x, "key"); char *rel = x >= 0 && q->d.node[x].t == WJ_OBJ ? vj_dup(&q->d, ov_get(&q->d, x, "path")) : NULL, *pw = rel ? vj_dup(&q->d, ov_get(&q->d, x, "password")) : NULL, *key = NULL; const int64_t folder = rel ? vj_int(&q->d, x, "folder", (int64_t)q->folder) : -1;
    int rc = !rel || folder < 0 ? vu_fail(WU_ERR(q), VU_E_ARG, "'key': which file?") : wu_file(q, (uint64_t)folder, rel, RG_SELECT, WU_KEY, &key);
    if (!rc && wu_is(q, "sign")) { char at[PATH_MAX + 8]; if (w5_sign(path, key, other, pw, at, sizeof at, WU_ERR(q))) rc = vu_classify(0, q->err); else { vu_s(out, "{"); wu_q(out, "signature", q->to); vu_s(out, "}"); } }
    else if (!rc) { char fp[65] = ""; if (w5_check_sig(path, key, other, fp, WU_ERR(q))) rc = vu_classify(0, q->err); else { vu_s(out, "{\"ok\":true"); wu_q(out, "fingerprint", fp); vu_s(out, "}"); } }
    free(rel); if (pw) { OPENSSL_cleanse(pw, strlen(pw)); free(pw); }
    free(key); return rc;
}
/* settings.json: {"do":"show"[,"only"]} -> {"settings":[..],"wrong":[..]} as vcol_settings_show says; {"do":"set","set":{"appearance.theme":"dark", "terminal.mouse":null}}: null is the default -> {"changed"}.
 * A page changes only how things look; what is allowed, kept or logged is changed with vcol settings or in the file. With users the file belongs to the account of the service: only who may manage them changes it */
static int wu_settings(WuAsk *q, WJBuf *out) {
    (void)vcol_settings_fresh();
    static const char *const mine[] = {"appearance.", "terminal."}; const int boss = !q->a->o->users || q->manage; int rc = VU_OK;
    if (wu_is(q, "show")) {
        char *only = wu_text(q, "only"), *j = NULL;
        if (!boss && (!only || strncmp(only, "appearance", 10))) { free(only); only = vu_dup("appearance", 10); }
        if (!(rc = vcol_settings_json(only, &j, WU_ERR(q)))) vu_s(out, j);
        vcol_addon_free(j); free(only); return rc;
    }
    if (!wu_is(q, "set")) return wu_unknown(q);
    if (!boss) return vu_fail(WU_ERR(q), VU_E_PERM, "the settings belong to the account of this service: only who may manage the users changes them");
    const int64_t x = ov_get(&q->d, q->x, "set"); if (x < 0 || q->d.node[x].t != WJ_OBJ || !q->d.node[x].n || q->d.node[x].n > 64) return vu_fail(WU_ERR(q), VU_E_ARG, "'set' has to be an object with names of settings");
    char *w[128] = {0}, *back[64] = {0}; uint32_t n = 0, nb = 0; int one = 0, two = 0; uint64_t at = (uint64_t)x + 1; const uint64_t end = wj_next(&q->d, (uint64_t)x);
    while (at < end && !rc && n < 128 && nb < 64) {
        const uint64_t v = wj_next(&q->d, at); char *k = vj_dup(&q->d, (int64_t)at); int ok = 0;
        for (int z = 0; k && z < 2; z++) ok |= !strncmp(k, mine[z], strlen(mine[z]));
        if (!ok) { rc = vu_fail(WU_ERR(q), VU_E_PERM, "'%.60s' is not changed from a page: vcol settings set does it", k ? k : ""); free(k); }
        else if (q->d.node[v].t == WJ_NULL) back[nb++] = k;
        else { WJBuf t = {NULL, 0, 0}; w[n++] = k; if (!(w[n] = vj_dup(&q->d, (int64_t)v))) { wj_dump(&q->d, v, 0, &t); wjb_put(&t, "", 1); w[n] = (char *)t.p; } n++; }
        at = wj_next(&q->d, v);
    }
    if (!rc && n) rc = vcol_settings_put(1, n, (const char *const *)w, &one, WU_ERR(q));
    if (!rc && nb) rc = vcol_settings_put(2, nb, (const char *const *)back, &two, WU_ERR(q));
    for (uint32_t k = 0; k < n; k++) free(w[k]);
    for (uint32_t k = 0; k < nb; k++) free(back[k]);
    if (!rc) vu_f(out, "{\"changed\":%d}", one + two);
    return rc;
}
static int wu_vfs_who(const WuAsk *q, const char *path, int change, Vfs **v, uint64_t *own, uint64_t *user, int *both);
/* what is said about a file system: only about what the one who asks sees in there */
static int wt_notes(const WuAsk *q, const char *path, const WJBuf *w, WJBuf *out) {
    VHead h; char e[300]; if (hdr_head(path, &h) <= 0 || !(h.flags & VCOL_F_FS)) return vcol_notes((const char *)w->p, w->n, out, WU_ERR(q));
    Vfs *v; uint64_t own, user; int both, rc = wu_vfs_who(q, path, 0, &v, &own, &user, &both); if (rc) return rc;
    rc = nt_ask((const char *)w->p, w->n, !own && (both || !user) ? NULL : v, out, WU_ERR(q)); (void)vfs_close(v, e, sizeof e); return rc;
}
static int wu_tool(WuAsk *q, WJBuf *out) {
    const WuTool *t = wt_of(q->of, q->what); char *path = NULL, *other = NULL; int rc = VU_OK; if (wu_is(q, "can")) { wt_can(q->of, out); return VU_OK; }
    if (!t) return wu_unknown(q);
    if ((t->flags & WT_BOSS) && q->a->o->users && !q->manage) return vu_fail(WU_ERR(q), VU_E_PERM, "only who may manage the users does that");
    const int seal = !strcmp(t->of, "seal"), sign = !strcmp(t->of, "sign"), pair = wu_is(q, "keygen"), set = !strcmp(t->of, "set");
    if (wu_yes(q, "remember") && q->a->o->users && !q->manage) return vu_fail(WU_ERR(q), VU_E_PERM, "what is remembered counts for this whole computer: only who may manage the users does that");
    if (pair && !wap_ends(q->rel, ".key")) return vu_fail(WU_ERR(q), VU_E_ARG, "the file with the secret part is called NAME.key: only such files are never shown");
    if (pair && (!q->to || !wap_ends(q->to, ".pub"))) return vu_fail(WU_ERR(q), VU_E_ARG, "the file with the public part is called NAME.pub");
    if (set && !wap_ends(q->rel, PLK_EXT)) return vu_fail(WU_ERR(q), VU_E_ARG, "a set is named by its lookup file, NAME" PLK_EXT);
    if (t->flags & WT_BESIDE) { char *up = vu_dup(q->rel, strlen(q->rel)), *cut = strrchr(up, '/'), *dir = NULL; if (cut) *cut = 0; else *up = 0; rc = wu_file(q, q->folder, up, t->need, WU_DIR, &dir); free(up); free(dir); }
    if (!rc && !(t->flags & WT_NONE)) rc = wu_own(q, t->need, t->how, &path);
    if (!rc && t->other && (q->to || t->must)) {
        if (t->other == WT_NEW) rc = wu_target(q, &other);
        else if (t->other == WT_IN) rc = wu_other(q, RG_SELECT, WU_THERE, &other);
        else if (t->other == WT_PARTS && !q->to) rc = vu_fail(WU_ERR(q), VU_E_ARG, "what are the parts called?");
        else if (t->other == WT_PARTS) { char *one = vu_join(q->to, "-00000.vcol"); rc = wu_file(q, q->to_folder, one, RG_CREATE, WU_NEW, &other); free(one); if (!rc) other[strlen(other) - 11] = 0; }
    }
    if (rc) { free(path); free(other); return rc; }
    if (sign && !pair) { rc = wt_sign(q, path, other, out); free(path); free(other); return rc; }
    WJBuf w = {NULL, 0, 0}; const int graph = !strcmp(t->of, "graphs"), copies = !strcmp(t->of, "copies"), age = !strcmp(t->of, "age"), many = !strcmp(t->of, "many"), flog = !strcmp(t->of, "filelog");
    const int replaces = (seal && !pair) || graph || (set && wu_is(q, "export"));      /* the others know no such word */
    rc = wu_words(q, &w, seal ? replaces ? " key own to " : " replace key own to " : set ? replaces ? " files " : " files replace " : age ? " do rules " : graph ? " nodes " : " replace ", flog ? " path " : " path pub out from with edges parents socket paths ");      /* from and to of a log are times */
    if (!rc && !seal && t->other && wu_has(q, "to")) rc = vu_fail(WU_ERR(q), VU_E_PERM, "'to' is not said by a page: files are named with folder and path");
    const char *as = pair ? "key" : graph && !wu_is(q, "out") ? wu_is(q, "in") ? "from" : wu_is(q, "of") ? "edges" : "parents" : "path";
    if (!rc && path) wu_q(&w, as, path);
    if (!rc && other) wu_q(&w, t->as, other);
    if (!rc && seal && !pair) { if (!(rc = wt_files(q, "key", "file", RG_SELECT, WU_KEY, &w)) && !(rc = wt_files(q, "own", "file", RG_SELECT, WU_KEY, &w))) rc = wt_files(q, "to", "file", RG_SELECT, WU_KEY, &w); }
    if (!rc && set) rc = wt_files(q, "files", "path", RG_SELECT, WU_THERE, &w);
    if (!rc && graph && wu_is(q, "of")) rc = wt_files(q, "nodes", NULL, RG_SELECT, WU_THERE, &w);
    if (!rc && !strcmp(t->of, "folder")) rc = wt_below(q, "files");
    if (!rc && age) { rc = wt_rules(q, &w); if (w.p[1] == ',') w.p[1] = ' '; }
    vu_s(&w, "}");
    if (!rc) {
        int (*const go)(const char *, uint64_t, WJBuf *, char *, size_t) = seal ? vcol_seal : set ? vcol_partitions : age ? vcol_tidy : many ? vcol_files : graph ? vcol_graphs : copies ? vcol_replica :
            !strcmp(t->of, "folder") ? vcol_folder : !strcmp(t->of, "tree") ? vcol_nodes : !strcmp(t->of, "machine") ? vcol_machine : !strcmp(t->of, "addons") ? vcol_addon_do :
            !strcmp(t->of, "identity") ? vcol_identity : !strcmp(t->of, "descriptions") ? NULL : flog ? vcol_filelog : vcol_about;      /* about, and the pair of sign */
        if ((t->flags & WT_CHANGE) && path && t->how == WU_THERE) whb_lend(q, path);
        if (!(rc = go ? go((const char *)w.p, w.n, out, WU_ERR(q)) : wt_notes(q, path, &w, out))) wu_mute(q->a, out);
    }
    if (w.p) OPENSSL_cleanse(w.p, (size_t)w.n);                        /* a password may be in it */
    free(w.p); free(path); free(other); return rc;
}
