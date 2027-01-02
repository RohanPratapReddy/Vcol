/* version.c: part of vcol.c, which includes it behind porting/tools/archive/archive.c. See version.h */
#include "version.h"

enum { VP_INIT = 1, VP_IS, VP_REBUILD, VP_FIND, VP_TABLES, VP_ADDRESS, VP_FILE, VP_EXPORT, VP_WORK, VP_COMMIT, VP_DISCARD, VP_BRANCH, VP_LABEL, VP_UNLABEL, VP_KEEP, VP_LIMITS, VP_STATUS, VP_LOG, VP_SHOW,
    VP_BRANCHES, VP_LABELS, VP_DIFF, VP_WHO, VP_MERGE, VP_REBASE, VP_PICK, VP_REVERT, VP_SQUASH, VP_CONFLICTS, VP_RESOLVE, VP_FINISH, VP_STOP, VP_STASH, VP_CLEAN, VP_COMPLETE, VP_VERIFY, VP_PURGE, VP_BACK, VP_DROP, VP_FOLLOW };
/* names: what the call takes beside do and path; "!" before one that it cannot do without. of: VVR_B_ or VVR_S_ */
typedef struct { const char *name; int what, of; const char *names; } VpOp;
#define VP_JOIN "into note author prefer dry force"
static const VpOp vp_ops[] = {
    {"init", VP_INIT, 0, "branch author note most_diffs most_percent ecc"}, {"is", VP_IS, 0, ""}, {"rebuild", VP_REBUILD, 0, ""}, {"find", VP_FIND, 0, "version"}, {"tables", VP_TABLES, 0, "version"},
    {"address", VP_ADDRESS, 0, "version database table"}, {"file", VP_FILE, 0, "version"}, {"export", VP_EXPORT, 0, "!to version replace"}, {"work", VP_WORK, 0, "branch"},
    {"commit", VP_COMMIT, 0, "branch note author complete checkpoint"}, {"discard", VP_DISCARD, 0, "branch database table"},
    {"branch", VP_BRANCH, VVR_B_NEW, "!name from"}, {"rename", VP_BRANCH, VVR_B_RENAME, "!name !to"}, {"delete", VP_BRANCH, VVR_B_DELETE, "!name force"}, {"protect", VP_BRANCH, VVR_B_PROTECT, "!name"},
    {"unprotect", VP_BRANCH, VVR_B_UNPROTECT, "!name"}, {"close", VP_BRANCH, VVR_B_CLOSE, "!name"}, {"reopen", VP_BRANCH, VVR_B_REOPEN, "!name"}, {"switch", VP_BRANCH, VVR_B_SWITCH, "!name"},
    {"reset", VP_BRANCH, VVR_B_RESET, "!name !from force"}, {"label", VP_LABEL, 0, "!name version"}, {"unlabel", VP_UNLABEL, 0, "!name"}, {"keep", VP_KEEP, 0, "!version on"},
    {"limits", VP_LIMITS, 0, "most_diffs most_percent"}, {"status", VP_STATUS, 0, "branch"}, {"log", VP_LOG, 0, "version most all table"}, {"show", VP_SHOW, 0, "version"},
    {"branches", VP_BRANCHES, 0, ""}, {"labels", VP_LABELS, 0, ""}, {"diff", VP_DIFF, 0, "!from to work database table rows most"}, {"who", VP_WHO, 0, "!table !column !row version database"},
    {"merge", VP_MERGE, 0, "!version " VP_JOIN}, {"rebase", VP_REBASE, 0, "onto " VP_JOIN}, {"pick", VP_PICK, 0, "!version " VP_JOIN}, {"revert", VP_REVERT, 0, "!version " VP_JOIN},
    {"squash", VP_SQUASH, 0, "!version " VP_JOIN}, {"conflicts", VP_CONFLICTS, 0, "branch"}, {"resolve", VP_RESOLVE, 0, "branch all n database table column row take value"},
    {"finish", VP_FINISH, 0, "branch"}, {"stop", VP_STOP, 0, "branch"}, {"stash", VP_STASH, VVR_S_SAVE, "branch note"}, {"stashes", VP_STASH, VVR_S_LIST, ""},
    {"unstash", VP_STASH, VVR_S_TAKE, "branch name"}, {"unstash_drop", VP_STASH, VVR_S_DROP, "name"}, {"clean", VP_CLEAN, 0, "days dry deep"}, {"complete", VP_COMPLETE, 0, "!version"},
    {"verify", VP_VERIFY, 0, "version"}, {"purge", VP_PURGE, 0, "!where any database table"}, {"back", VP_BACK, 0, "!version"}, {"drop", VP_DROP, 0, "!version"}, {"follow", VP_FOLLOW, 0, "!was"}
};

/* only what this call takes (op, order, priority, first, next belong to a task of the workers), and all that it cannot do without */
static int vp_known(LpOpt *o, const char *names) {
    char all[400] = " do path op order priority first next ", need[8][32];
    size_t n = strlen(all);
    uint32_t m = 0;
    for (const char *p = names; *p;) {
        const int must = *p == '!';
        const size_t l = strcspn(p += must, " ");
        if (must && m < 8 && l < 32) { memcpy(need[m], p, l); need[m++][l] = 0; }
        if (n + l + 2 < sizeof all) { memcpy(all + n, p, l); n += l; all[n++] = ' '; all[n] = 0; }
        p += l; p += *p == ' ';
    }
    if (lp_known(o, o->x, all)) return o->rc;
    for (uint32_t k = 0; k < m && !o->rc; k++) if (!lp_get(o, o->x, need[k])) lp_bad(o, need[k], "given");
    return o->rc;
}
/* a version under this key: a number, or a name. none: what it is when nothing is said */
static int vp_version(LpOpt *o, Vvr *v, const char *key, uint64_t *version, char *err, size_t errlen) {
    const WJNode *b = lp_get(o, o->x, key);
    char t[24];
    if (b && b->t == WJ_INT) { snprintf(t, sizeof t, "%lld", (long long)b->v.i); return vvr_find(v, t, version, err, errlen); }
    const char *s = lp_text(o, key);
    return o->rc ? o->rc : vvr_find(v, s ? s : "", version, err, errlen);
}
static void vp_num(WJBuf *b, const char *key, uint64_t v) { char t[80]; const int n = v == VVR_NONE ? snprintf(t, sizeof t, "\"%s\":null", key) : snprintf(t, sizeof t, "\"%s\":%llu", key, VU_U(v)); wjb_put(b, t, (uint64_t)n); }
static void vp_text(WJBuf *b, const char *key, const char *v) { vu_s(b, "\""); vu_s(b, key); vu_s(b, "\":"); if (v) wj_quote((const uint8_t *)v, strlen(v), 0, b); else vu_s(b, "null"); }
/* rc: 1: something waits for decisions, which is an answer and no error */
static int vp_result(int rc, VvrResult *r, WJBuf *b) {
    if (rc == VU_OK || rc == 1) {
        vu_s(b, "{"); vp_num(b, "version", r->version); vu_s(b, ","); vp_num(b, "versions", r->versions); vu_s(b, ","); vp_num(b, "conflicts", r->conflicts);
        vu_s(b, rc ? ",\"waits\":true" : ",\"waits\":false"); vu_s(b, r->forward ? ",\"forward\":true" : ",\"forward\":false");
        if (r->json.n) { vu_s(b, ",\"details\":"); wjb_put(b, r->json.p, r->json.n); }
        vu_s(b, "}");
        rc = VU_OK;
    }
    free(r->json.p);
    return rc;
}
static int vp_prefer(LpOpt *o, const char *key, int none) {
    const char *t = lp_text(o, key);
    if (!t) return none;
    if (!strcmp(t, "ours")) return VVR_OURS;
    if (!strcmp(t, "theirs")) return VVR_THEIRS;
    if (strcmp(t, "ask")) lp_bad(o, key, "\"ours\", \"theirs\" or \"ask\"");
    return VVR_ASK;
}
/* [[column, op, value, value2], ..] -> malloc'ed */
static VuTest *vp_tests(LpOpt *o, uint32_t *n) {
    static const struct { const char *t; int op; } ops[] = {{"=", W5_OP_EQ}, {"==", W5_OP_EQ}, {"!=", W5_OP_NE}, {"<", W5_OP_LT}, {"<=", W5_OP_LE}, {">", W5_OP_GT}, {">=", W5_OP_GE}, {"^=", W5_OP_PREFIX},
        {"between", W5_OP_BETWEEN}, {"null", W5_OP_IS_NULL}, {"notnull", W5_OP_IS_NOT_NULL}};
    const int64_t l = ov_get(&o->d, o->x, "where");
    *n = 0;
    if (l < 0 || o->d.node[l].t != WJ_ARR || !o->d.node[l].n) { lp_bad(o, "where", "a list of tests"); return NULL; }
    const uint32_t m = o->d.node[l].n;
    VuTest *t = (VuTest *)edit_xcalloc(m * sizeof *t);
    uint64_t at = (uint64_t)l + 1;
    for (uint32_t k = 0; k < m && !o->rc; k++, at = wj_next(&o->d, at)) {
        const WJNode *a = &o->d.node[at];
        const char *s[4] = {NULL, NULL, NULL, NULL};
        if (a->t != WJ_ARR || a->n < 2 || a->n > 4) { lp_bad(o, "where", "a list of tests: [column, op, value]"); break; }
        for (uint32_t j = 0; j < a->n && !o->rc; j++) {                 /* texts and numbers have nothing inside them */
            const WJNode *b = &o->d.node[at + 1 + j];
            if (b->t == WJ_STR) s[j] = lp_node_text(o, b, "where");
            else if (b->t == WJ_ARR || b->t == WJ_OBJ) lp_bad(o, "where", "made of texts and numbers");
            else if (b->t != WJ_NULL) { WJBuf x = {0}; wj_dump(&o->d, at + 1 + j, 0, &x); s[j] = (const char *)edit_kept(&o->keep, vu_dup(x.p, (size_t)x.n)); free(x.p); }
        }
        t[k].op = -1;
        for (size_t q = 0; s[1] && q < sizeof ops / sizeof *ops; q++) if (!strcmp(ops[q].t, s[1])) t[k].op = ops[q].op;
        t[k].col = s[0]; t[k].val = s[2]; t[k].val2 = s[3];
        const int none = t[k].op == W5_OP_IS_NULL || t[k].op == W5_OP_IS_NOT_NULL;
        if (!o->rc && (!s[0] || t[k].op < 0 || (!none && !s[2]) || (t[k].op == W5_OP_BETWEEN && !s[3]))) lp_bad(o, "where", "a list of tests: [column, op, value]");
    }
    if (o->rc) { free(t); return NULL; }
    *n = m;
    return t;
}
static int vp_with(LpOpt *o, const VpOp *op, Vvr *v, WJBuf *b, char *err, size_t errlen) {
    const char *branch = lp_get(o, o->x, "branch") ? lp_text(o, "branch") : NULL, *db = lp_get(o, o->x, "database") ? lp_text(o, "database") : NULL, *table = lp_get(o, o->x, "table") ? lp_text(o, "table") : NULL;
    const char *name = lp_get(o, o->x, "name") ? lp_text(o, "name") : NULL, *note = lp_get(o, o->x, "note") ? lp_text(o, "note") : NULL, *author = lp_get(o, o->x, "author") ? lp_text(o, "author") : NULL;
    const uint64_t most = (uint64_t)lp_in(o, o->x, "most", 0, 0, INT64_MAX);
    uint64_t x = VVR_NONE;
    int rc = o->rc;
    VvrResult r;
    memset(&r, 0, sizeof r); r.version = VVR_NONE;
    if (rc) return rc;
    switch (op->what) {
    case VP_FIND: case VP_TABLES: case VP_ADDRESS: case VP_EXPORT: case VP_LABEL: case VP_KEEP: case VP_SHOW: case VP_WHO: case VP_MERGE: case VP_PICK: case VP_REVERT: case VP_SQUASH: case VP_COMPLETE: case VP_BACK: case VP_DROP:
        if ((rc = vp_version(o, v, "version", &x, err, errlen))) return rc;
        break;
    case VP_VERIFY: if (lp_get(o, o->x, "version") && (rc = vp_version(o, v, "version", &x, err, errlen))) return rc; break;
    default: break;
    }
    switch (op->what) {
    case VP_FIND: vu_s(b, "{"); vp_num(b, "version", x); vu_s(b, "}"); return VU_OK;
    case VP_TABLES: return vvr_tables(v, x, b, err, errlen);
    case VP_ADDRESS: {
        char e[512] = "";
        char *a = vvr_address(v, x, db, table, e, sizeof e);
        if (!a && e[0]) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s", e);
        vu_s(b, "{"); vp_text(b, "address", a); vu_s(b, "}");
        free(a);
        return VU_OK;
    }
    case VP_FILE: {
        char *p = NULL, t[24]; int temporary = 0;
        const WJNode *q = lp_get(o, o->x, "version");
        const char *s = NULL;
        if (q && q->t == WJ_INT) { snprintf(t, sizeof t, "%lld", (long long)q->v.i); s = t; } else s = lp_text(o, "version");
        if ((rc = o->rc) || (rc = vvr_path(v, s ? s : "", &p, &temporary, err, errlen))) return rc;
        vu_s(b, "{"); vp_text(b, "path", p); vu_s(b, temporary ? ",\"temporary\":true}" : ",\"temporary\":false}");
        free(p);
        return VU_OK;
    }
    case VP_EXPORT: { const char *to = lp_text(o, "to"); const int over = lp_flag(o, "replace"); return o->rc ? o->rc : vvr_export(v, x, to, over ? VU_REPLACE : VU_CREATE, err, errlen); }
    case VP_WORK: {
        char *p = NULL;
        if ((rc = vvr_work(v, branch, &p, err, errlen))) return rc;
        vu_s(b, "{"); vp_text(b, "path", p); vu_s(b, "}");
        free(p);
        return VU_OK;
    }
    case VP_COMMIT: {
        const VvrCommit c = {branch, note, author, (lp_flag(o, "complete") ? VVR_FULL : 0) | (lp_flag(o, "checkpoint") ? VVR_CHECKPOINT : 0)};
        if ((rc = o->rc) || (rc = vvr_commit(v, &c, &x, err, errlen)) < 0) return rc;
        const int same = rc == 1;
        if (same && (rc = vvr_find(v, branch ? branch : "", &x, err, errlen))) return rc;      /* nothing has changed: the version that is there */
        vu_s(b, "{"); vp_num(b, "version", x); vu_s(b, same ? ",\"changed\":false}" : ",\"changed\":true}");
        return VU_OK;
    }
    case VP_DISCARD: return vvr_discard(v, branch, db, table, err, errlen);
    case VP_BRANCH: {
        VvrBranch y = {op->of, name, NULL, NULL, 0};
        if (lp_get(o, o->x, "from")) y.from = lp_text(o, "from");
        if (lp_get(o, o->x, "to")) y.to = lp_text(o, "to");
        y.force = lp_flag(o, "force");
        return o->rc ? o->rc : vvr_branch(v, &y, err, errlen);
    }
    case VP_LABEL: return vvr_label(v, name, x, err, errlen);
    case VP_UNLABEL: return vvr_label(v, name, VVR_NONE, err, errlen);
    case VP_KEEP: { const int on = !lp_get(o, o->x, "on") || lp_flag(o, "on"); return o->rc ? o->rc : vvr_keep(v, x, on, err, errlen); }
    case VP_LIMITS: { const uint32_t d = (uint32_t)lp_in(o, o->x, "most_diffs", 0, 1, 1000000), p = (uint32_t)lp_in(o, o->x, "most_percent", 0, 1, 1000); return o->rc ? o->rc : vvr_limits(v, d, p, err, errlen); }
    case VP_STATUS: { int changed = 0; return vvr_status(v, branch, b, &changed, err, errlen); }
    case VP_LOG: {
        const WJNode *q = lp_get(o, o->x, "version");
        char t[24]; const char *s = NULL;
        if (q && q->t == WJ_INT) { snprintf(t, sizeof t, "%lld", (long long)q->v.i); s = t; } else s = lp_text(o, "version");
        const int all = lp_flag(o, "all");
        return o->rc ? o->rc : vvr_log(v, s ? s : "", most, all, table, b, err, errlen);
    }
    case VP_SHOW: return vvr_show(v, x, b, err, errlen);
    case VP_BRANCHES: return vvr_branches(v, b, err, errlen);
    case VP_LABELS: return vvr_labels(v, b, err, errlen);
    case VP_DIFF: {
        uint64_t to = VVR_NONE;
        const char *work = lp_text(o, "work");
        const int rows = lp_flag(o, "rows");
        WJBuf t = {0};
        if (!o->rc && work && lp_get(o, o->x, "to")) lp_bad(o, "work", "for a call with 'to'");
        if ((rc = o->rc) || (rc = vp_version(o, v, "from", &x, err, errlen)) || (!work && (rc = vp_version(o, v, "to", &to, err, errlen)))) return rc;
        rc = vvr_compare(v, x, to, work && *work ? work : NULL, db, table, rows, most ? most : 1000, &t, err, errlen);
        if (rc >= 0) { vu_s(b, rc ? "{\"same\":false,\"details\":" : "{\"same\":true,\"details\":"); if (t.n) wjb_put(b, t.p, t.n); else vu_s(b, "null"); vu_s(b, "}"); rc = VU_OK; }
        free(t.p);
        return rc;
    }
    case VP_WHO: { const char *c = lp_text(o, "column"); const uint64_t row = (uint64_t)lp_in(o, o->x, "row", 0, 0, INT64_MAX); return o->rc ? o->rc : vvr_who(v, x, db, table, c, row, b, err, errlen); }
    case VP_MERGE: case VP_REBASE: case VP_PICK: case VP_REVERT: case VP_SQUASH: {
        VvrMerge m;
        memset(&m, 0, sizeof m);
        m.into = lp_text(o, "into"); m.version = x; m.note = note; m.author = author; m.prefer = vp_prefer(o, "prefer", VVR_ASK); m.dry = lp_flag(o, "dry"); m.force = lp_flag(o, "force");
        if (op->what == VP_REBASE) m.onto = lp_text(o, "onto");
        if (o->rc) return o->rc;
        return vp_result((op->what == VP_MERGE ? vvr_merge : op->what == VP_REBASE ? vvr_rebase : op->what == VP_PICK ? vvr_pick : op->what == VP_REVERT ? vvr_revert : vvr_squash)(v, &m, &r, err, errlen), &r, b);
    }
    case VP_CONFLICTS: {
        WJBuf t = {0}; uint64_t open = 0;
        if (!(rc = vvr_conflicts(v, branch, &t, &open, err, errlen))) { vu_s(b, "{"); vp_num(b, "open", open); vu_s(b, ",\"conflicts\":"); if (t.n) wjb_put(b, t.p, t.n); else vu_s(b, "[]"); vu_s(b, "}"); }
        free(t.p);
        return rc;
    }
    case VP_RESOLVE: {
        VvrResolve y;
        uint64_t left = 0;
        memset(&y, 0, sizeof y);
        y.branch = branch; y.all = lp_flag(o, "all"); y.n = (uint64_t)lp_in(o, o->x, "n", 0, 1, INT64_MAX); y.database = db; y.table = table; y.column = lp_text(o, "column");
        y.row = lp_in(o, o->x, "row", -1, 0, INT64_MAX); y.take = vp_prefer(o, "take", VVR_ASK); y.value = lp_text(o, "value");
        if (!o->rc && !y.all && !y.n && !table) lp_bad(o, "all", "given, nor is n or a table: which conflicts?");
        if (!o->rc && (y.take == VVR_ASK) != (y.value != NULL)) lp_bad(o, "take", "given, or it is beside a value: one of both");
        if (o->rc) return o->rc;
        if (!(rc = vvr_resolve(v, &y, &left, err, errlen))) { vu_s(b, "{"); vp_num(b, "left", left); vu_s(b, "}"); }
        return rc;
    }
    case VP_FINISH: return vp_result(vvr_finish(v, branch, &r, err, errlen), &r, b);
    case VP_STOP: return vvr_stop(v, branch, err, errlen);
    case VP_STASH: return vp_result(vvr_stash(v, op->of, branch, name, note, &r, err, errlen), &r, b);
    case VP_CLEAN: {
        const VvrClean c = {(uint32_t)lp_in(o, o->x, "days", UINT32_MAX, 0, 36500), lp_flag(o, "dry"), lp_flag(o, "deep")};
        return o->rc ? o->rc : vp_result(vvr_clean(v, &c, &r, err, errlen), &r, b);
    }
    case VP_COMPLETE: return vvr_complete(v, x, err, errlen);
    case VP_BACK: return vvr_back(v, x, NULL, NULL, NULL, err, errlen);
    case VP_DROP: return vvr_drop(v, x, err, errlen);
    case VP_VERIFY: {
        WJBuf t = {0}; uint64_t bad = 0;
        rc = vvr_verify(v, x, &t, &bad, err, errlen);
        if (!rc) { vu_s(b, "{"); vp_num(b, "bad", bad); vu_s(b, ",\"details\":"); if (t.n) wjb_put(b, t.p, t.n); else vu_s(b, "null"); vu_s(b, "}"); }
        free(t.p);
        return rc;
    }
    case VP_PURGE: {
        uint32_t n = 0;
        const int any = lp_flag(o, "any");
        VuTest *t = o->rc ? NULL : vp_tests(o, &n);
        if (!t) return o->rc;
        rc = vp_result(vvr_purge(v, db, table, t, n, any, &r, err, errlen), &r, b);
        free(t);
        return rc;
    }
    default: return vu_fail(err, errlen, VU_E_ARG, "unknown call");
    }
}
#define VP_NAMES " do path version from to name branch database table column row note author into onto prefer dry force work rows most all n take value days deep where any on complete checkpoint " \
    "replace most_diffs most_percent ecc was "
/* the call that the options name; NULL: an error, which is in o */
static const VpOp *vp_check(LpOpt *o) {
    const char *what = lp_text(o, "do"), *path = lp_text(o, "path");
    const VpOp *op = NULL;
    for (size_t k = 0; what && k < sizeof vp_ops / sizeof *vp_ops; k++) if (!strcmp(vp_ops[k].name, what)) op = &vp_ops[k];
    if (!op) lp_bad(o, "do", "the name of a call");
    if (!o->rc && (!path || !*path)) lp_bad(o, "path", "given");
    if (!o->rc) vp_known(o, op->names);
    return o->rc ? NULL : op;
}
/* o was opened with VP_NAMES among its names */
static int vp_do(LpOpt *o, WJBuf *out, char *err, size_t errlen) {
    WJBuf none = {0}, *b = out ? out : &none;
    const uint64_t was = b->n;
    int rc = 0;
    o->err = err; o->errlen = errlen;
    const VpOp *op = vp_check(o);
    if (!op) return o->rc;
    const char *path = lp_text(o, "path");
    if (!(rc = o->rc)) {
        Vvr *v = NULL;
        if (op->what == VP_IS) vu_s(b, vvr_is(path) ? "true" : "false");
        else if (op->what == VP_REBUILD) rc = vvr_rebuild(path, b, err, errlen);
        else if (op->what == VP_FOLLOW) { const char *was = lp_text(o, "was"); rc = o->rc ? o->rc : vvr_follow(path, was, err, errlen); }
        else if (op->what == VP_INIT) {
            VvrInit i;
            memset(&i, 0, sizeof i);
            i.branch = lp_text(o, "branch"); i.author = lp_text(o, "author"); i.note = lp_text(o, "note");
            i.most_diffs = (uint32_t)lp_in(o, o->x, "most_diffs", 0, 1, 1000000); i.most_percent = (uint32_t)lp_in(o, o->x, "most_percent", 0, 1, 1000); i.ecc = (uint32_t)lp_in(o, o->x, "ecc", UINT32_MAX, 0, 80);
            if (!(rc = o->rc) && !(rc = vvr_init(path, &i, &v, err, errlen))) { vu_s(b, "{"); vp_num(b, "version", 1); vu_s(b, "}"); }
        } else if (!(rc = vvr_open(path, &v, err, errlen))) { rc = vp_with(o, op, v, b, err, errlen); if (!rc && op->what == VP_COMMIT) vvr_remember(path); }
        if (v) vvr_close(v);
    }
    if (rc) b->n = was;                                              /* no half of a result */
    free(none.p);
    return rc;
}
int vcol_port_versions(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    LpOpt o;
    int rc = lp_open(&o, options, n, VP_NAMES, err, errlen);
    if (!rc) rc = vp_do(&o, out, err, errlen);
    lp_close(&o);
    return rc;
}
int vcol_port_perms(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    LpOpt o;
    VcolPerms p;
    int rc = lp_open(&o, options, n, " do path to allow deny versions_inside drop_versions now unsign ", err, errlen);
    const char *what = rc ? NULL : lp_text(&o, "do"), *path = rc ? NULL : lp_text(&o, "path");
    const int set = what && !strcmp(what, "set");
    memset(&p, 0, sizeof p);
    if (!rc && !set && (!what || strcmp(what, "get"))) lp_bad(&o, "do", "\"get\" or \"set\"");
    if (!rc && !o.rc && (!path || !*path)) lp_bad(&o, "path", "given");
    if (!rc && !o.rc && !set) lp_known(&o, o.x, " do path ");
    if (!rc && !o.rc && set) {
        VcolPermsNew w;
        memset(&w, 0, sizeof w);
        const char *to = lp_text(&o, "to"), *allow = lp_text(&o, "allow"), *deny = lp_text(&o, "deny");
        if (lp_get(&o, o.x, "versions_inside")) w.inner = lp_flag(&o, "versions_inside") ? 1 : -1;
        w.flags = (to ? VCOL_PERMS_SET : 0) | (lp_flag(&o, "now") ? VCOL_PERMS_NOW : 0) | (lp_flag(&o, "unsign") ? VCOL_PERMS_UNSIGN : 0) | (lp_flag(&o, "drop_versions") ? VCOL_PERMS_DROP : 0);
        if (!o.rc && !to && !allow && !deny && !w.inner) lp_bad(&o, "to", "given, nor is allow, deny or versions_inside");
        if (!(rc = o.rc) && !(to && (rc = vcol_perms_parse(to, &w.set, err, errlen))) && !(allow && (rc = vcol_perms_parse(allow, &w.allow, err, errlen))) && !(deny && (rc = vcol_perms_parse(deny, &w.deny, err, errlen))))
            rc = vcol_perms_change(path, &w, &p, err, errlen);
    } else if (!rc && !(rc = o.rc)) rc = vcol_perms_get(path, &p, err, errlen);
    if (!rc && out) {
        char t[9];
        vcol_perms_text(p.bits, t);
        vu_s(out, "{"); vp_text(out, "permissions", t); vu_s(out, ","); vp_text(out, "name", vcol_perms_name(p.bits)); vu_s(out, ","); vp_num(out, "bits", p.bits);
        vu_s(out, p.inner == 1 ? ",\"versions_inside\":true" : ",\"versions_inside\":false"); vu_s(out, p.signed_ ? ",\"signed\":true" : ",\"signed\":false"); vu_s(out, p.sealed ? ",\"sealed\":true," : ",\"sealed\":false,");
        vp_num(out, "files", p.files); vu_s(out, ","); vp_num(out, "differ", p.differ); vu_s(out, "}");
    }
    lp_close(&o);
    return rc;
}
#undef VP_JOIN
