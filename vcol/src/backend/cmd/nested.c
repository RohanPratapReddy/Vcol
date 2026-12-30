/* nested.c: files that lie in others: big.vcol::files.data[7], backup.vcol::2026/sales.vcol::orders. "vcol edit" and "verify --deep". utils/nested does the work */

static struct { char *real, *name; } c_ins[16]; static uint32_t c_nins;
static int c_in_strange;                                               /* --untrusted: it counts for every file on the way */
/* the name of the window for such a place, NULL: it is none */
static const char *c_in_path(const char *s) {
    const char *in = strstr(s, "::") ? vcol_in_place(s) : NULL; if (!in || !c_name) return NULL;
    for (uint32_t k = 0; k < c_nins; k++) if (!strcmp(c_ins[k].real, s)) return c_ins[k].name;
    if (c_nins == sizeof c_ins / sizeof *c_ins) { c_say(VU_E_LIMIT, "too many places in files for one command"); return NULL; }
    char err[1200] = "", *host = c_dup(s, (size_t)(in - s)), *name = NULL; int r = 0;
    if (!strcmp(c_name, "edit")) { free(host); return NULL; }
    c_ins[c_nins].real = c_dup(s, strlen(s));
    if (c_cmd_changes()) r = c_say(VU_E_PERM, "%s: a file in another one is only read. To change it: vcol edit '%s' %s ..", s, s, c_name);
    else if ((c_host_only = 1, r = vcol_open_in(c_path(host), in + 2, c_in_strange ? VCOL_IN_UNTRUSTED : 0, &name, err, sizeof err))) r = c_say(r, "%s", err);
    c_host_only = 0; if (r) c_in_refused = r;
    c_ins[c_nins++].name = name; free(host); (void)r;
    return name;
}
static void c_in_done(void) { while (c_nins) { c_nins--; if (c_ins[c_nins].name) vcol_close_in(c_ins[c_nins].name); free(c_ins[c_nins].name); free(c_ins[c_nins].real); c_ins[c_nins].name = c_ins[c_nins].real = NULL; } }
/* 1: the place names a table, *at is its address */
static int c_in_table(const char *file, char **at) { const char *p = strstr(file, "::") ? c_in_path(file) : NULL; if (!p || !strchr(p, '\x1f')) return 0; *at = c_dup(p, strlen(p)); return 1; }

typedef struct { const CCmd *cmd; const char *const *arg; uint32_t n; int rc; } CEdit;
static int c_edit_go(void *who, const char *file, char *err, size_t errlen) {      /* the command, with the copy as its file */
    CEdit *e = (CEdit *)who; char **v = (char **)c_get((e->n + 2) * sizeof *v); int n = 0, said = 0; const char *was = c_name;
    for (uint32_t k = 0; k < e->n; k++) said |= !strcmp(e->arg[k], "{}");
    if (!said) v[n++] = c_dup(file, strlen(file));
    for (uint32_t k = 0; k < e->n; k++) { const char *x = strcmp(e->arg[k], "{}") ? e->arg[k] : file; v[n++] = c_dup(x, strlen(x)); }
    CArgs a; memset(&a, 0, sizeof a); c_name = e->cmd->name;
    if (!(e->rc = c_parse(&a, e->cmd, n, v))) e->rc = c_run(&a);
    c_name = was; free(a.v); free((void *)a.pos); while (n) free(v[--n]);
    free(v);
    if (e->rc <= CX_NONE) return VU_OK;
    snprintf(err, errlen, "the command failed: nothing was put back"); return VU_E_OTHER;
}
static int c_edit(CArgs *a) {
    const char *in = vcol_in_place(a->pos[0]); CEdit e; char err[1200] = "";
    if (!in) return c_usage("which file in which? vcol edit 'big.vcol::files.data[7]' COMMAND ..");
    e.cmd = c_cmd(a->pos[1]); e.arg = a->pos + 2; e.n = a->n - 2; e.rc = 0;
    if (!e.cmd) return c_unknown(a->pos[1]);
    if (!(e.cmd->flags & CF_CHANGES) || !strcmp(e.cmd->name, "edit")) return c_usage("%s changes nothing: vcol %s ... '%s' reads the file where it is", e.cmd->name, e.cmd->name, a->pos[0]);
    char *host = c_dup(a->pos[0], (size_t)(in - a->pos[0])); const int r = vcol_change_in(c_path(host), in + 2, c_edit_go, &e, err, sizeof err);
    if (!r) c_note("%s: put back", a->pos[0]);
    free(host); return e.rc > CX_NONE ? e.rc : r ? c_say(r, "%s", err) : e.rc;
}
static int c_deep(const CArgs *a, const char *file, int *bad) {        /* verify --deep: the file, all files in it, and so on */
    static const char *const cols[] = {"place", "why"}; char err[1200] = ""; WJBuf q = {0}, out = {0}; WJDoc j; wj_init(&j); int rc = CX_OK;
    c_put(&q, "{\"do\":\"verify\""); c_set_text(&q, "path", c_path(file)); if (c_has(a, "untrusted")) c_put(&q, ",\"untrusted\":true"); c_put(&q, "}");
    const int r = vcol_nested((const char *)q.p, q.n, &out, err, sizeof err);
    if (r) rc = c_say(r, "%s", err);
    else if (wj_parse(&j, out.p, out.n) >= 0) {
        const int64_t w = c_member(&j, 0, "wrong"), n = c_member(&j, 0, "files"); const uint64_t m = w < 0 ? 0 : j.node[w].n; uint64_t i = (uint64_t)w + 1;
        if (m) {
            COut o; *bad = 1; c_out_open(&o, c_form(a), 2, cols);
            for (uint64_t k = 0; k < m; k++, i = wj_next(&j, i)) { char *p = c_member_text(&j, (int64_t)i, "place"), *y = c_member_text(&j, (int64_t)i, "why"); WJBuf t = {0}; c_put(&t, file); if (p && *p) { c_put(&t, "::"); c_put(&t, p); } c_out(&o, CT_TEXT, (const char *)t.p, t.n); c_out(&o, CT_TEXT, y ? y : "", y ? strlen(y) : 0); free(t.p); free(p); free(y); }
            c_out_close(&o);
        } else if (n >= 0) c_note("%s: good, with all that lies in it (%s)", file, c_n((uint64_t)j.node[n].v.i, "file"));
    }
    wj_free(&j); free(q.p); free(out.p); return rc;
}
