/* net.c: Vcol files on another machine (utils/socks/socks.h). Part of cmd.c */
#include "../utils/users/ucred.h"

static void c_net_say(void *ctx, const char *text) { (void)ctx; c_note("%s", text); }
static int c_net_key(const CArgs *a, VslKey **k) {
    char err[512] = "", *pw;
    const char *f = c_opt(a, "key");
    int rc = CX_OK;
    if (!f) return c_usage("--key FILE.key says who you are (vcol keygen NAME --pq makes a pair)");
    pw = c_password(a, 0, &rc);
    if (rc) return rc;
    if ((rc = vsl_key_read(k, c_path(f), pw, err, sizeof err))) rc = c_say(rc, "%s", err);
    c_forget(pw);
    return rc;
}
static int c_users_key(const CArgs *a, const char *key, const char *from, const char *ask, int again, VslKey **k);      /* users.c */
static int c_net_serve(CArgs *a) {
    char err[512] = "";
    VslKey *k = NULL, *uk = NULL;
    const int users = c_has(a, "users");
    VsoServe s;
    if (a->n != 2) return c_usage("vcol net serve FOLDER --key FILE.key --clients FILE");
    if (users && c_opt(a, "clients")) return c_usage("--clients or --users");
    if (!users && !c_opt(a, "clients")) return c_usage("--clients FILE says who is let in: a line for each, FINGERPRINT RIGHTS [FOLDER]; or --users: those of vcol users with a --net-key. RIGHTS: r read, w change, u send files, f follow a database as a copy, p change and run programs from the app (with w)");
    int rc = c_net_key(a, &k);
    if (rc) return rc;
    memset(&s, 0, sizeof s);
    s.address = c_opt(a, "listen"); s.folder = c_path(a->pos[1]); s.key = k; s.list = c_opt(a, "clients"); s.stop = &c_stop; s.say = c_net_say;
    s.most = (uint32_t)c_num(a, "connections", 0); s.file_most = c_num(a, "file-size", 0);
    char *folder = c_dup(s.folder, strlen(s.folder)), *list = s.list ? c_dup(c_path(s.list), strlen(c_path(s.list))) : NULL;      /* c_path may use one place for all */
    s.folder = folder; s.list = list;
    if (users && !(rc = c_users_key(a, "users-key", "users-master-file", "Password of the file of users: ", 0, &uk)) && (rc = vuc_open(&s.users, uk, VUC_OPEN, err, sizeof err))) rc = c_say(rc, "%s", err);
    if (!rc) {
        c_until_stopped();
        if ((rc = vso_serve(&s, err, sizeof err))) { c_stoppable = 0; rc = c_say(rc, "%s", err); }
        c_stoppable = 0;
    }
    const int r = s.users ? vuc_close(s.users, err, sizeof err) : 0;
    if (r && !rc) rc = c_say(r, "%s", err);
    vsl_key_free(uk);
    free(folder); free(list);
    vsl_key_free(k);
    return rc;
}
static void c_net_cell(COut *o, const WJDoc *d, const uint64_t *k, const uint64_t *v, uint32_t n, const char *name) {
    for (uint32_t j = 0; j < n; j++) {
        const WJNode *q = &d->node[k[j]], *x = &d->node[v[j]];
        if (q->v.s.b != strlen(name) || memcmp(d->text + q->v.s.a, name, strlen(name))) continue;
        if (x->t == WJ_STR) c_out(o, CT_TEXT, d->text + x->v.s.a, x->v.s.b); else if (x->t == WJ_INT) c_outf(o, CT_NUMBER, "%lld", (long long)x->v.i); else break;
        return;
    }
    c_out(o, CT_NULL, NULL, 0);
}
static int c_net_list(CArgs *a, const WJBuf *b) {
    static const char *const names[] = {"path", "kind", "size", "mtime_ms"};
    WJDoc d;
    COut o;
    wj_init(&d);
    const int64_t x = wj_parse(&d, b->p, b->n);
    if (x < 0 || d.node[x].t != WJ_ARR) { wj_free(&d); return c_say(VU_E_UNSUPPORTED, "an answer that makes no sense"); }
    const uint32_t n = d.node[x].n;
    uint64_t at = (uint64_t)x + 1;
    if (n) c_out_open(&o, c_form(a), 4, names);
    for (uint32_t k = 0; k < n; k++, at = wj_next(&d, at)) {
        uint64_t *key = NULL, *val = NULL;
        const uint32_t m = d.node[at].t == WJ_OBJ ? wj_items(&d, at, &key, &val) : 0;
        for (int z = 0; z < 4; z++) c_net_cell(&o, &d, key, val, m, names[z]);
        free(key); free(val);
    }
    if (n) c_out_close(&o);
    wj_free(&d);
    return n ? CX_OK : CX_NONE;
}
static int c_net_result(const WJBuf *b) {                              /* of a task */
    c_json_line(b);
    const char *ok = strstr((const char *)b->p, "\"ok\":");
    if (!ok || strncmp(ok, "\"ok\":false,\"code\":", 18)) return CX_OK;
    const int code = atoi(ok + 18);
    return c_say(code < VU_E_OTHER || code >= 0 ? VU_E_OTHER : code, "the task failed there");
}
static int c_net(CArgs *a) {
    static const struct { const char *name; uint32_t least, most; const char *use; } sub[] = {{"ping", 1, 1, "ADDRESS"}, {"ls", 1, 2, "ADDRESS [FOLDER]"}, {"stat", 2, 2, "ADDRESS PATH"}, {"get", 2, 3, "ADDRESS PATH [HERE]"},
        {"put", 2, 3, "ADDRESS HERE [PATH]"}, {"sql", 3, 3, "ADDRESS PATH COMMAND"}, {"work", 2, 2, "ADDRESS TASK"}, {"follow", 4, 4, "ADDRESS PATH COPY NODE"}, {"cat", 2, 2, "ADDRESS PATH"}};
    const char *what = a->pos[0], *at = a->n > 1 ? a->pos[1] : NULL, *p = a->n > 2 ? a->pos[2] : NULL, *q = a->n > 3 ? a->pos[3] : NULL;
    const int n = (int)(sizeof sub / sizeof *sub), mode = c_has(a, "force") ? VU_REPLACE : VU_CREATE;
    char err[512] = "", fp[65], size[24];
    VslKey *key = NULL;
    VsoClient *c = NULL;
    WJBuf b = {NULL, 0, 0}, t = {NULL, 0, 0};
    uint64_t bytes = 0;
    double ms = 0;
    int k = 0, r, rc;
    if (!strcmp(what, "serve")) return c_net_serve(a);
    while (k < n && strcmp(sub[k].name, what)) k++;
    if (k == n) return c_usage("'%s' is none of serve, ping, ls, stat, get, put, sql, work, follow, cat", what);
    if (a->n - 1 < sub[k].least || a->n - 1 > sub[k].most) return c_usage("vcol net %s %s", what, sub[k].use);
    if (!c_opt(a, "server")) return c_usage("--server says whom you expect there: its file NAME.pub, or its fingerprint (net serve shows it)");
    if ((r = vso_who(strlen(c_opt(a, "server")) == 64 ? c_opt(a, "server") : c_path(c_opt(a, "server")), fp, err, sizeof err))) return c_say(r, "%s", err);
    if ((rc = c_net_key(a, &key))) return rc;
    r = vso_open(at, key, fp, &c, err, sizeof err);
    if (k == 7) {                                                      /* again and again, until Ctrl+C */
        char *to = c_dup(c_path(q), strlen(c_path(q)));
        c_until_stopped();
        while (!c_stop) {
            if (!r) { c_note("connected"); err[0] = 0; r = vso_follow(c, p, to, a->pos[4], &c_stop, err, sizeof err); }
            vso_close(c);
            c = NULL;
            if (c_stop || (r && !vu_retryable(r))) break;
            c_note("not connected%s%s. It tries again every second", *err ? ": " : "", err);
            for (int z = 0; z < 10 && !c_stop; z++) v9_sleep_ms(100);
            if (!c_stop) r = vso_open(at, key, fp, &c, err, sizeof err);
        }
        c_stoppable = 0;
        rc = r && !c_stop ? c_say(r, "%s", err) : CX_OK;
        free(to);
        vso_close(c); vsl_key_free(key);
        return rc;
    }
    if (k == 8 && !r) {                                                /* the rows here, and only the parts of the file that hold them over the network */
        char *name = NULL;
        if (!(r = vso_mount(c, p, &name, err, sizeof err))) {
            char *real = c_dup(p, strlen(p)); CArgs one = *a; const char *pos[1] = {real}; one.pos = pos; one.n = 1;
            c_mounts[c_nmounts++] = (CMount){real, name};
            rc = c_rows_cmd(&one, SH_CAT);
            c_nmounts--; char size2[24]; c_note("%s over the network", c_size(vso_moved(c), size2)); vso_unmount(name); free(real);
        }
    } else if (!r) switch (k) {
    case 0: if (!(r = vso_ping(c, &ms, err, sizeof err))) { c_note("%.1f ms", ms); c_put(&b, vso_about(c)); c_json_line(&b); } break;
    case 1: if (!(r = vso_list(c, p ? p : "", &b, err, sizeof err))) rc = c_net_list(a, &b); break;
    case 2: if (!(r = vso_stat(c, p, &b, err, sizeof err))) c_json_line(&b); break;
    case 3: case 4: {
        const char *from = strrchr(p, '/'), *to = q ? q : from ? from + 1 : p;      /* the same name, without its folders */
        r = k == 3 ? vso_get(c, p, c_path(to), mode, &bytes, err, sizeof err) : vso_put(c, c_path(p), to, mode, &bytes, err, sizeof err);
        if (!r) { char over[24]; c_note("%s: %s, %s over the network", to, c_size(bytes, size), c_size(vso_moved(c), over)); }
        break;
    }
    case 5:
        c_put(&t, "{\"op\":\"sql\",\"path\":"); wj_quote((const uint8_t *)p, strlen(p), 0, &t); c_put(&t, ",\"sql\":"); wj_quote((const uint8_t *)q, strlen(q), 0, &t); c_put(&t, "}");
        /* fall through */
    default:
        if (k == 6) c_put(&t, p);
        if (!(r = vso_work(c, (const char *)t.p, t.n, &b, err, sizeof err))) { wjb_put(&b, "", 1); b.n--; rc = c_net_result(&b); }
    }
    if (r) rc = c_say(r, "%s%s", err, r == VU_E_EXISTS && (k == 3 || k == 4) && mode == VU_CREATE ? " (--force)" : "");
    free(b.p); free(t.p);
    vso_close(c); vsl_key_free(key);
    return rc;
}
