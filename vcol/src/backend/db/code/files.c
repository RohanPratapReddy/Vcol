/* files.c: commands about other files: archives (utils/archive), versions and branches outside the file (utils/versioning), and database files that a query reads.
 * The words of a command become the options of vcol_port_archive, vcol_port_versions and vcol_partitions; what these answer becomes rows. Nothing is done here a second time.
 * All of it is refused where files are not allowed (Vdb.no_files: programs, connections) and in test runs. sql/query.c includes this. */
#include "../../porting/tools/archive/archive.h"
#include "../../porting/tools/version/version.h"
#include "../../utils/archive/archive.h"
#include "../../utils/versioning/versioning.h"
#include "../../utils/partitions/sets.h"

enum { FL_ARC = 1, FL_VER, FL_SET, FL_SPLIT, FL_ASK, FL_PURGE, FL_ALTER, FL_FILL, FL_BRANCH, FL_ATTACH, FL_DETACH, FL_FILES };
/* need: what follows the words of the command: $key a text, =key a name, a text or a number, #key a whole number, @ a table (database.table), % a column (table.column), else a word that has
 * to stand there. cols: the columns of a list, NULL: whatever the answer has. reads: 1: changes nothing */
typedef struct { const char *w; int port; const char *op, *need, *cols; int reads; } FlCmd;
static const FlCmd fl_cmds[] = {
    {"create archive", FL_FILL, "pack", "$path", NULL, 0}, {"extract archive", FL_ARC, "unpack", "$path", NULL, 0}, {"alter archive", FL_ALTER, "put", "$path", NULL, 0},
    {"show archive", FL_ARC, "info", "$path", NULL, 1}, {"check archive", FL_ARC, "test", "$path", NULL, 1}, {"optimize archive", FL_ARC, "clean", "$path", NULL, 0}, {"repack archive", FL_ARC, "repack", "$path", NULL, 0},
    {"create versions", FL_VER, "init", "", NULL, 0}, {"commit version", FL_VER, "commit", "", NULL, 0}, {"discard changes", FL_VER, "discard", "", NULL, 0}, {"limit versions", FL_VER, "limits", "", NULL, 0},
    {"create branch", FL_VER, "branch", "=name", NULL, 0}, {"drop branch", FL_VER, "delete", "=name", NULL, 0}, {"switch branch", FL_VER, "switch", "=name", NULL, 0}, {"alter branch", FL_BRANCH, "", "=name", NULL, 0},
    {"create label", FL_VER, "label", "=name", NULL, 0}, {"drop label", FL_VER, "unlabel", "=name", NULL, 0}, {"keep version", FL_VER, "keep", "=version", NULL, 0},
    {"show branches", FL_VER, "branches", "", NULL, 1}, {"show labels", FL_VER, "labels", "", "name version", 1}, {"show history", FL_VER, "log", "", NULL, 1}, {"show changes", FL_VER, "status", "", NULL, 1},
    {"show work", FL_VER, "work", "", NULL, 0}, {"show version", FL_VER, "show", "=version", NULL, 1}, {"show conflicts", FL_VER, "conflicts", "", "n kind database table row column before ours theirs take", 1}, {"show stashes", FL_VER, "stashes", "", NULL, 1},
    {"show origin", FL_VER, "who", "of % row #row", NULL, 1}, {"compare version", FL_VER, "diff", "=from", NULL, 1}, {"export version", FL_VER, "export", "=version to $to", NULL, 0},
    {"merge branch", FL_VER, "merge", "=version", NULL, 0}, {"rebase branch", FL_VER, "rebase", "=into", NULL, 0}, {"pick version", FL_VER, "pick", "=version", NULL, 0},
    {"revert version", FL_VER, "revert", "=version", NULL, 0}, {"squash version", FL_VER, "squash", "=version", NULL, 0}, {"resolve conflict", FL_VER, "resolve", "#n", NULL, 0}, {"resolve conflicts", FL_VER, "resolve", "", NULL, 0},
    {"finish merge", FL_VER, "finish", "", NULL, 0}, {"stop merge", FL_VER, "stop", "", NULL, 0}, {"stash changes", FL_VER, "stash", "", NULL, 0}, {"unstash changes", FL_VER, "unstash", "", NULL, 0}, {"drop stash", FL_VER, "unstash_drop", "=name", NULL, 0},
    {"clean versions", FL_VER, "clean", "", NULL, 0}, {"check versions", FL_VER, "verify", "", NULL, 1}, {"complete version", FL_VER, "complete", "=version", NULL, 0}, {"rebuild versions", FL_VER, "rebuild", "", NULL, 0},
    {"purge versions", FL_PURGE, "purge", "from @", NULL, 0},
    {"create partition", FL_SET, "create", "set $path", NULL, 0}, {"show partition", FL_SET, "list", "set $path", NULL, 1}, {"clean partition", FL_SET, "clean", "set $path", NULL, 0}, {"rotate partition", FL_SET, "rotate", "set $path", NULL, 0},
    {"rebuild partition", FL_SET, "rebuild", "set $path", NULL, 0}, {"export partition", FL_SET, "export", "set $path table =table to $to", NULL, 0}, {"delete partition", FL_SET, "delete", "rows #start of =table in set $path", NULL, 0},
    {"write table", FL_SPLIT, "write", "", NULL, 0}, {"append table", FL_SPLIT, "append", "", NULL, 0}, {"partition set", FL_ASK, "", "$path", NULL, 0},
    {"attach", FL_ATTACH, "", "", NULL, 1}, {"detach", FL_DETACH, "", "", NULL, 1}, {"show files", FL_FILES, "", "", NULL, 1}};
/* words behind that, in any order. how: = as above, $ a text, # a number, + true, - false, @ a table, L texts with commas between them */
static const struct { const char *w, *key; char how; int port; } fl_opts[] = {
    {"of", "path", '$', FL_VER}, {"branch", "branch", '=', FL_VER}, {"into", "into", '=', FL_VER}, {"onto", "onto", '=', FL_VER}, {"from", "from", '=', 0}, {"to", "to", '=', 0}, {"for", "version", '=', FL_VER}, {"at", "version", '=', FL_VER},
    {"note", "note", '$', FL_VER}, {"author", "author", '$', FL_VER}, {"name", "name", '=', FL_VER}, {"force", "force", '+', FL_VER}, {"dry", "dry", '+', FL_VER}, {"prefer", "prefer", '=', FL_VER}, {"take", "take", '=', FL_VER}, {"set", "value", '$', FL_VER},
    {"rows", "rows", '+', FL_VER}, {"limit", "most", '#', FL_VER}, {"all", "all", '+', FL_VER}, {"days", "days", '#', FL_VER}, {"deep", "deep", '+', FL_VER}, {"off", "on", '-', FL_VER}, {"complete", "complete", '+', FL_VER}, {"checkpoint", "checkpoint", '+', FL_VER},
    {"table", "", '@', FL_VER}, {"column", "column", '=', FL_VER}, {"row", "row", '#', FL_VER}, {"work", "work", '=', FL_VER}, {"diffs", "most_diffs", '#', FL_VER}, {"percent", "most_percent", '#', FL_VER},
    {"replace", "replace", '+', 0}, {"files", "names", 'L', FL_ARC}, {"flat", "flat", '+', FL_ARC}, {"restore", "restore", '+', FL_ARC}, {"owners", "owners", '+', FL_ARC}, {"attributes", "xattr", '+', FL_ARC}, {"sha256", "sha256", '+', FL_ARC},
    {"keep_packed", "keep_packed", '+', FL_ARC}, {"lepton", "lepton", '+', FL_ARC}, {"threads", "threads", '#', FL_ARC},
    {"count", "count", '#', FL_SET}, {"limit_rows", "limit_rows", '#', FL_SET}, {"limit_bytes", "limit_bytes", '#', FL_SET}, {"ecc", "ecc", '#', FL_SET}, {"file", "file", '$', FL_SET}, {"columns", "columns", 'L', FL_SET}, {"folders", "folders", '#', FL_SET}, {"level", "level", '#', FL_SET}};

static int cv_rmdir(const char *p);
static const FlCmd *fl_find(Sq *q) {                                  /* q stands at the first word, and at the last word of the command afterwards. Others: NULL, q is somewhere */
    char w[64]; if (q->t != SQ_WORD || q->s.n > 24) return NULL;
    snprintf(w, sizeof w, "%.*s", (int)q->s.n, (const char *)q->s.p); for (char *c = w; *c; c++) *c = (char)tolower((uint8_t)*c);
    int hit = 0; const size_t n = strlen(w);
    for (size_t k = 0; k < sizeof fl_cmds / sizeof *fl_cmds; k++) { if (!strcmp(fl_cmds[k].w, w)) return &fl_cmds[k]; hit |= !strncmp(fl_cmds[k].w, w, n) && fl_cmds[k].w[n] == ' '; }
    if (!hit) return NULL;
    sq_next(q);
    for (size_t k = 0; k < sizeof fl_cmds / sizeof *fl_cmds; k++) if (!strncmp(fl_cmds[k].w, w, n) && fl_cmds[k].w[n] == ' ' && sq_is(q, fl_cmds[k].w + n + 1)) return &fl_cmds[k];
    return NULL;
}
static int fl_about(Sq *q) {
    const int merge = sq_is(q, "merge"); if (!fl_find(q)) return 0;
    if (merge) { sq_next(q); return !sq_is(q, "using") && !sq_is(q, "as"); }      /* a table called branch */
    return 1;
}
static void fl_key(WJBuf *b, const char *k) { vu_s(b, b->n > 1 ? "," : ""); vu_q(b, k); vu_s(b, ":"); }
static int fl_has(const WJBuf *b, const char *key) { WJDoc j; WJBuf t = {0}; wjb_put(&t, b->p, b->n); vu_s(&t, "}"); wj_init(&j); const int64_t x = wj_parse(&j, t.p, t.n); const int is = x >= 0 && ov_get(&j, x, key) >= 0; wj_free(&j); free(t.p); return is; }
static const char *fl_word(Qp *p) {                                   /* a name, a text or a number, as text */
    sq_next(&p->q);
    if (p->q.t != SQ_STR && p->q.t != SQ_NUM && p->q.t != SQ_WORD && p->q.t != SQ_NAME) { QP_NO("a name or a text was expected, not '%.60s'", qp_here(p)); return NULL; }
    return qp_dup(p, p->q.s.p, p->q.s.n);
}
static int fl_arg(Qp *p, char how, const char *key, WJBuf *b) {
    const char *t; char *z;
    if (how == '+' || how == '-') { if (!strcmp(key, "dry")) sq_take(&p->q, "run"); fl_key(b, key); vu_s(b, how == '+' ? "true" : "false"); return p->q.bad; }
    if (how == '#') { int64_t v; sq_next(&p->q); if (p->q.t != SQ_NUM || !as_int(p->q.s.p, p->q.s.n, &v) || v < 0) return QP_NO("a whole number was expected, not '%.60s'", qp_here(p)); fl_key(b, key); vu_f(b, "%lld", (long long)v); return 0; }
    if (how == 'L') { fl_key(b, key); vu_s(b, "["); int n = 0; do { if (!(t = qp_text(p))) return -1; if (n++) vu_s(b, ","); vu_q(b, t); } while (sq_take(&p->q, ",")); vu_s(b, "]"); return 0; }
    if (how == '@' || how == '%') {                                   /* the last part, the one before it, .. */
        if (!(t = qp_tab(p)) || !(z = (char *)qp_dup(p, (const uint8_t *)t, strlen(t)))) return -1;
        static const char *const nm[] = {"column", "table", "database"}; int k = how == '@';
        for (char *dot; k < 3; k++) { dot = strrchr(z, '.'); fl_key(b, nm[k]); vu_q(b, dot ? dot + 1 : z); if (!dot) return how == '%' && !k ? QP_NO("table.column was expected") : 0; *dot = 0; }
        return QP_NO("'%.60s' has too many parts", t);
    }
    if (!(t = how == '$' ? qp_text(p) : fl_word(p))) return -1;
    if (!strcmp(key, "prefer") || !strcmp(key, "take")) for (z = (char *)(uintptr_t)t; *z; z++) *z = (char)tolower((uint8_t)*z);
    fl_key(b, key); vu_q(b, t);
    return 0;
}
static int fl_needs(Qp *p, const char *s, WJBuf *b) {
    while (*s && !p->q.bad) {
        const size_t n = strcspn(s, " "); char w[32]; snprintf(w, sizeof w, "%.*s", (int)n, s);
        if (strchr("$=#@%", *w) ? fl_arg(p, *w, w + 1, b) : qp_want(p, w)) return -1;
        s += n; s += *s == ' ';
    }
    return p->q.bad;
}
static int fl_options(Qp *p, int port, WJBuf *b) {
    for (;;) {
        sq_next(&p->q); if (p->q.t == SQ_END || sq_is(&p->q, ";")) { p->q.back = 1; return p->q.bad; }
        size_t k = 0; const size_t n = sizeof fl_opts / sizeof *fl_opts;
        while (k < n && ((fl_opts[k].port && fl_opts[k].port != port) || !sq_is(&p->q, fl_opts[k].w))) k++;
        if (k == n) return QP_NO("'%.60s' cannot stand here", qp_here(p));
        if (fl_arg(p, fl_opts[k].how, fl_opts[k].key, b)) return -1;
    }
}

/* ---- answers as rows */

static XVal fl_cell(QRun *r, const WJDoc *d, int64_t y, const char *key) {
    XVal v; if (y < 0 || d->node[y].t == WJ_NULL) return xv_null();
    if (d->node[y].t == WJ_INT && !strcmp(key, "mtime_ms")) return xt_when(d->node[y].v.i * 1000);
    if (d->node[y].t == WJ_INT && !strcmp(key, "time")) return xt_when(d->node[y].v.i * 1000);
    if (d->node[y].t == WJ_STR || d->node[y].t >= WJ_ARR) { v = qs_node(r, d, y); if (d->node[y].t >= WJ_ARR && v.t == XV_TEXT) v.t = XV_JSON; return v; }
    xj_val(d, y, &v); return v;
}
static const char *fl_head(const char *key) { return !strcmp(key, "mtime_ms") ? "modified" : key; }
static int fl_give(QRun *r, const WJBuf *b, const char *cols, VdbResult *s) {
    WJDoc d; VNames h = {0}; int rc = VU_OK; if (!b->n) return VU_OK;
    wj_init(&d); const int64_t root = wj_parse(&d, b->p, b->n); if (root < 0) { wj_free(&d); return QR_NO(VU_E_OTHER, "the answer cannot be read"); }
    int64_t x = root; if (d.node[x].t == WJ_OBJ) { const int64_t l = ov_get(&d, x, "conflicts"); if (l >= 0 && d.node[l].t == WJ_ARR) x = l; }
    const int list = d.node[x].t == WJ_ARR; const uint64_t n = list ? d.node[x].n : 1; uint64_t at = (uint64_t)x + (list ? 1u : 0u);
    if (d.node[x].t < WJ_ARR) vn_add(&h, "result");
    for (const char *c = cols; c && *c;) { const size_t l = strcspn(c, " "); char w[40]; snprintf(w, sizeof w, "%.*s", (int)l, c); vn_add(&h, w); c += l; c += *c == ' '; }
    for (uint64_t k = 0, a = at; k < n && !cols; k++, a = wj_next(&d, a)) if (d.node[a].t == WJ_OBJ) for (uint64_t z = 0, i = a + 1; z + 1 < d.node[a].n; z += 2, i = wj_next(&d, i + 1)) { char *w = vj_dup(&d, (int64_t)i); if (!vn_has(&h, w)) vn_add(&h, w); free(w); }
    if (h.n) {
        const char **nm = (const char **)qr_get(r, h.n * sizeof *nm); if (!nm) rc = QR_BIG();
        for (uint32_t k = 0; k < h.n && !rc; k++) { const char *w = fl_head(h.c[k]); char *z = (char *)qr_get(r, strlen(w) + 1); if (!z) rc = QR_BIG(); else nm[k] = strcpy(z, w); }
        if (!rc) rc = qs_head(r, s, h.n, nm);
        for (uint64_t k = 0; k < n && !rc; k++, at = wj_next(&d, at)) {
            XVal *v = qs_row(r, s); if (!v) { rc = VU_E_LIMIT; break; }
            if (d.node[at].t != WJ_OBJ) { v[0] = fl_cell(r, &d, (int64_t)at, ""); continue; }
            for (uint32_t z = 0; z < h.n; z++) v[z] = fl_cell(r, &d, ov_get(&d, (int64_t)at, h.c[z]), h.c[z]);
        }
    }
    vnames_free(&h); wj_free(&d);
    return rc;
}
static int fl_port(QRun *r, int port, WJBuf *o, WJBuf *out) { return port == FL_SET ? vcol_partitions((const char *)o->p, o->n, out, r->err, r->errlen) : port == FL_ARC ? vcol_port_archive((const char *)o->p, o->n, NULL, 0, out, r->err, r->errlen) : vcol_port_versions((const char *)o->p, o->n, out, r->err, r->errlen); }

/* ---- other files in a query. A name in FROM is then "\x1e" path "\x1e" table, or "\x1d" version "\x1d" table for an old state of this file */

static int fl_may(QRun *r) {
    if (r->d->no_files) return QR_NO(VU_E_PERM, "commands that name files are not allowed here");
    return r->d->trial ? QR_NO(VU_E_UNSUPPORTED, "a test run writes and reads no other files") : VU_OK;
}
static void fl_unlink(Vdb *d, uint32_t k) {                           /* takes one out */
    char e[8]; char *tmp = d->link[k].tmp; vdb_close(d->link[k].d, e, sizeof e); free(d->link[k].name); free(d->link[k].path);
    if (tmp) { cv_sweep(tmp); v9_unlink(tmp); free(tmp); }
    memmove(d->link + k, d->link + k + 1, (d->nlink - k - 1) * sizeof *d->link); d->nlink--;
}
/* after a command: archives are closed, and files that were only named in a FROM, when there are many of them */
static void fl_done(Vdb *d) {
    char e[8]; uint32_t n = 0;
    if (d->arc) { vac_close((Vac *)d->arc, e, sizeof e); d->arc = NULL; free(d->arcf); d->arcf = NULL; }
    if (d->in) return;
    for (uint32_t k = d->nlink; k-- > 0;) if (d->link[k].name[0] < ' ' && vu_exists(d->link[k].path) != 1) fl_unlink(d, k); else n += d->link[k].name[0] < ' ';
    if (n > 16) for (uint32_t k = d->nlink; k-- > 0;) if (d->link[k].name[0] < ' ') fl_unlink(d, k);
}
static int fl_link(QRun *r, const char *name, const char *path, char *tmp, uint32_t *at) {      /* takes tmp */
    Vdb *d = r->d, *x = NULL; VdbOpt o = d->o; o.read_only = 1; o.create = 0; int rc = VU_OK; char e[8];
    if (d->nlink >= 200) rc = QR_NO(VU_E_LIMIT, "at most 200 other files");
    if (!rc && !(rc = vdb_open(path, &o, &x, r->err, r->errlen))) {
        x->no_files = d->no_files; x->ident = d->ident ? v9_strdup(d->ident) : NULL; x->user = d->user ? v9_strdup(d->user) : NULL; x->cap = rg_cap_hold(d->cap); x->capu = d->capu;
        if (d->in && (rc = vdb_begin(x, 0, r->err, r->errlen))) vdb_close(x, e, sizeof e);
    }
    if (rc) { if (tmp) { cv_sweep(tmp); v9_unlink(tmp); free(tmp); } return rc; }
    d->link = conv_xrealloc(d->link, ((size_t)d->nlink + 1) * sizeof *d->link); memset(&d->link[d->nlink], 0, sizeof *d->link);
    d->link[d->nlink].name = v9_strdup(name); d->link[d->nlink].path = v9_strdup(path); d->link[d->nlink].tmp = tmp; d->link[d->nlink].d = x; *at = d->nlink++;
    return VU_OK;
}
static int fl_where(QRun *r, const char *name, const char **db, const char **tab) {
    Vdb *d = r->d; const char mark = *name, *end = strchr(name + 1, mark), *rest = end + 1, *dot; char *key, *z; uint32_t k; int rc;
    if ((rc = fl_may(r))) return rc;
    if (!(key = (char *)qr_get(r, (uint64_t)(end - name) + 1))) return QR_BIG();
    memcpy(key, name, (size_t)(end - name));
    char *path = key + 1, *own = NULL, *of = NULL; const char *version = path; int temporary = 0;
    if (mark == '\x1d') {                                             /* an old state of this file: with the rights of today */
        dot = strrchr(rest, '.'); char *in = (char *)qr_get(r, strlen(rest) + 1); if (!in) return QR_BIG();
        if (dot) memcpy(in, rest, (size_t)(dot - rest));
        if ((rc = rg_need(d, dot ? in : d->use, dot ? dot + 1 : rest, RG_SELECT, r->err, r->errlen))) return rc;
    } else if (vvr_named(path, &of, &version) && (rc = rg_need(d, NULL, NULL, RG_ALL | RG_GRANT, r->err, r->errlen))) { free(of); return rc; }
    if (mark == '\x1d' || of) {                                       /* a version never changes, so its number is its name here. dev:work does change */
        uint64_t v = 0; Vvr *f = NULL; const char *file = of ? of : d->file; const int work = strstr(version, ":work") != NULL; char num[24];
        if (!(rc = vvr_open(file, &f, r->err, r->errlen)) && (work || !(rc = vvr_find(f, version, &v, r->err, r->errlen)))) {
            snprintf(num, sizeof num, "%llu", VU_U(v)); const char *what = work ? version : num;
            if (!(key = (char *)qr_get(r, strlen(what) + strlen(file) + 3))) rc = QR_BIG(); else sprintf(key, "\x1d%s@%s", file, what);
            for (k = 0; k < d->nlink && !rc; k++) if (!strcmp(d->link[k].name, key)) break;
            if (!rc && k == d->nlink) rc = vvr_path(f, what, &own, &temporary, r->err, r->errlen);
        }
        vvr_close(f); free(of); if (rc) return rc;
        path = own;
    }
    for (k = 0; k < d->nlink; k++) if (!strcmp(d->link[k].name, key)) break;
    if (k == d->nlink) rc = fl_link(r, key, path, temporary ? v9_strdup(path) : NULL, &k);
    free(own); if (rc) return rc;
    Vdb *x = d->link[k].d; const char *in = x->use ? x->use : "main"; uint64_t nin = strlen(in);
    if (mark == '\x1d' && !strchr(rest, '.') && d->use) { in = d->use; nin = strlen(in); }
    if ((dot = strchr(rest, '.'))) { in = rest; nin = (uint64_t)(dot - rest); rest = dot + 1; }
    if (!(z = (char *)qr_get(r, nin + 3))) return QR_BIG();
    z[0] = '\x1f'; z[1] = (char)(k + 1); memcpy(z + 2, in, (size_t)nin); *db = z;
    if (!*rest) {                                                     /* the only table there is */
        WJBuf b = {0}; WJDoc j; char *was = x->use; x->use = z + 2; rc = vdb_tables(x, &b, r->err, r->errlen); x->use = was; if (rc) { free(b.p); return rc; }
        wj_init(&j); const int64_t l = wj_parse(&j, b.p, b.n), t = l >= 0 && j.node[l].n == 1 ? ov_get(&j, l + 1, "name") : -1; char *one = t >= 0 ? vj_dup(&j, t) : NULL; char *keep = one ? (char *)qr_get(r, strlen(one) + 1) : NULL;
        if (!one) rc = QR_NO(VU_E_ARG, "'%s' has %u tables: write 'file'.table", path ? path : key + 1, l >= 0 ? (unsigned)j.node[l].n : 0u); else if (!keep) rc = QR_BIG(); else rest = strcpy(keep, one);
        free(one); wj_free(&j); free(b.p); if (rc) return rc;
    }
    *tab = rest;
    return VU_OK;
}
static const char *fl_stem(Qp *p, const char *path) {                 /* sales of dir/sales.vcol */
    const char *a = path; for (const char *c = path; *c; c++) if (*c == '/' || *c == '\\') a = c + 1;
    const size_t n = strcspn(a, "."); return n ? qp_dup(p, (const uint8_t *)a, n) : "file";
}
/* 'file.vcol' [.table | .database.table] was begun: p->q is at the text */
static int fl_from(Qp *p, QFrom *f) {
    const char *path = qp_dup(p, p->q.s.p, p->q.s.n), *t = ""; char *z; if (!path || !*path) return QP_NO("the path of a file was expected");
    if (sq_take(&p->q, ".") && !(t = qp_tab(p))) return -1;
    if (!(z = (char *)qp_get(p, strlen(path) + strlen(t) + 3))) return -1;
    sprintf(z, "\x1e%s\x1e%s", path, t); f->name = z; f->label = *t ? strrchr(t, '.') ? strrchr(t, '.') + 1 : t : fl_stem(p, path);
    return 0;
}
static int fl_version(Qp *p, QFrom *f) {                              /* t FOR VERSION AS OF name */
    const char *v; char *z; const char *t = f->name; if (qp_want(p, "as") || qp_want(p, "of") || !(v = fl_word(p))) return -1;
    if (*t < ' ') return QP_NO("a version of another file is written as 'file.vcol@version'");
    if (!(z = (char *)qp_get(p, strlen(v) + strlen(t) + 3))) return -1;
    sprintf(z, "\x1d%s\x1d%s", v, t); f->name = z; f->label = strrchr(t, '.') ? strrchr(t, '.') + 1 : t;
    return 0;
}

/* ---- archives and versions as tables in FROM, and files of an archive as values */

static const struct { const char *w; int port; const char *op, *arg[4]; uint32_t least; const char *cols[9], *key[9]; uint32_t n; const char *in; } fl_tabs[] = {
    {"archive_files", FL_ARC, "list", {"path", "name", "depth"}, 1, {"path", "kind", "size", "modified", "mode", "content", "target"}, {"path", "kind", "size", "mtime_ms", "mode", "content", "target"}, 7, NULL},
    {"archive_find", FL_ARC, "find", {"path", "pattern", NULL}, 2, {"path", "kind", "size", "modified", "mode", "content", "target"}, {"path", "kind", "size", "mtime_ms", "mode", "content", "target"}, 7, NULL},
    {"archive_grep", FL_ARC, "grep", {"path", "text", "name"}, 2, {"path", "line", "at", "text"}, {"path", "line", "at", "text"}, 4, NULL},
    {"version_history", FL_VER, "log", {"path", "version", NULL}, 0, {"version", "parent", "branch", "note", "author", "time"}, {"version", "parent", "branch", "note", "author", "time"}, 6, NULL},
    {"version_branches", FL_VER, "branches", {"path", NULL, NULL}, 0, {"name", "version", "prime"}, {"name", "version", "prime"}, 3, NULL},
    {"version_labels", FL_VER, "labels", {"path", NULL, NULL}, 0, {"name", "version"}, {"name", "version"}, 2, NULL},
    {"version_tables", FL_VER, "tables", {"path", "version", NULL}, 0, {"database", "table", "rows", "columns"}, {"database", "table", "rows", "columns"}, 4, NULL},
    {"version_conflicts", FL_VER, "conflicts", {"path", "branch", NULL}, 0, {"n", "kind", "table", "row", "column", "before", "ours", "theirs"}, {"n", "kind", "table", "row", "column", "before", "ours", "theirs"}, 8, "conflicts"},
    {"set_rows", FL_SET, "read", {"path", "table", "start", "count"}, 2, {"id", "data"}, {"id", "data"}, 2, "data"}, {"set_tables", FL_SET, "list", {"path"}, 1, {"name", "rows", "columns", "files"}, {"name", "rows", "columns", "files"}, 4, "tables"}};
static int fl_tab(const char *w) { for (size_t k = 0; k < sizeof fl_tabs / sizeof *fl_tabs; k++) if (!strcmp(w, fl_tabs[k].w)) return (int)k; return -1; }
static uint32_t fl_least(int k) { return fl_tabs[k].least; }
static void fl_heads(int k, QSel *g) { g->shape = k; g->nhead = fl_tabs[k].n; g->head = (const char **)(uintptr_t)fl_tabs[k].cols; }
static uint32_t fl_most(int k) { uint32_t n = 0; while (n < 4 && fl_tabs[k].arg[n]) n++; return n; }
static int fl_shape(QRun *r, const QPlan *p, XCtx *c, const XVal *v, XMem *m, QRows *o) {
    const QSel *q = p->q; WJBuf b = {0}, out = {0}; WJDoc d; int rc = fl_may(r); if (rc) return rc;
    const int k = q->shape; vu_s(&b, "{"); fl_key(&b, "do"); vu_q(&b, fl_tabs[k].op);
    int path = 0;
    for (uint32_t z = 0; z < q->width && !rc; z++) {
        XVal t; if (x_text(c, &v[z], &t)) { rc = c->code; break; }
        if (!z && !t.n) continue;                                     /* '': this file */
        path |= !z; fl_key(&b, fl_tabs[k].arg[z]); int64_t i;
        if ((!strcmp(fl_tabs[k].arg[z], "depth") || !strcmp(fl_tabs[k].arg[z], "start") || !strcmp(fl_tabs[k].arg[z], "count")) && as_int(t.v.p, t.n, &i)) vu_f(&b, "%lld", (long long)i); else wj_quote(t.v.p, t.n, 0, &b);
    }
    if (!rc && !path) { if (fl_tabs[k].port != FL_VER) rc = QR_NO(VU_E_ARG, "%s() needs the path of a file", fl_tabs[k].w); else { rc = rg_need(r->d, NULL, NULL, RG_ALL | RG_GRANT, r->err, r->errlen); fl_key(&b, "path"); vu_q(&b, r->d->file); } }
    vu_s(&b, "}"); if (!rc) rc = fl_port(r, fl_tabs[k].port, &b, &out); free(b.p);
    if (rc) { free(out.p); return rc; }
    wj_init(&d); int64_t x = wj_parse(&d, out.p, out.n); const int64_t ids = x >= 0 && fl_tabs[k].port == FL_SET ? ov_get(&d, x, "ids") : -1; if (x >= 0 && fl_tabs[k].in) x = ov_get(&d, x, fl_tabs[k].in);
    const uint64_t n = x >= 0 && d.node[x].t == WJ_ARR ? d.node[x].n : 0; uint64_t at = (uint64_t)x + 1;
    for (uint64_t y = 0; y < n && !rc; y++, at = wj_next(&d, at)) {
        if ((rc = qr_room(r, m, o))) break;
        XVal *to = o->v + o->n * o->w; for (uint32_t z = 0; z < q->nhead; z++) to[z] = fl_cell(r, &d, ov_get(&d, (int64_t)at, fl_tabs[k].key[z]), fl_tabs[k].key[z]);
        if (ids >= 0) { to[0] = fl_cell(r, &d, ids + 1 + (int64_t)y, ""); to[1] = fl_cell(r, &d, (int64_t)at, ""); }
        if (q->count) to[q->nhead] = xv_int((int64_t)y + 1);
        o->n++; if (!(o->n & 1023)) rc = qr_stop(r);
    }
    wj_free(&d); free(out.p);
    return rc;
}
static char *fl_dup(const XVal *t) { char *z = (char *)edit_xmalloc((size_t)t->n + 1); memcpy(z, t->v.p, (size_t)t->n); z[t->n] = 0; return z; }
static int fl_read(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* archive_read(archive, name): bytes, archive_text: text. The archive stays open until the command ends */
    QRun *r = (QRun *)c->run; XVal t[2]; Vdb *d; (void)n;
    if (!r) return x_no(c, VU_E_UNSUPPORTED, "files are read in commands only");
    if (fl_may(r)) { c->code = r->d->no_files ? VU_E_PERM : VU_E_UNSUPPORTED; return -1; }
    if (xs_texts(c, a, 2, t)) return -1;
    d = r->d; char *path = fl_dup(&t[0]), *name = fl_dup(&t[1]); int rc = VU_OK; VacEntry e; uint8_t *p = NULL; uint64_t got = 0; char x[8];
    if (d->arc && strcmp(d->arcf, path)) { vac_close((Vac *)d->arc, x, sizeof x); d->arc = NULL; free(d->arcf); d->arcf = NULL; }
    if (!d->arc) { Vac *v = NULL; if (!(rc = vac_open(path, NULL, &v, c->err, c->errlen))) { d->arc = v; d->arcf = v9_strdup(path); } }
    if (!rc) rc = vac_stat((Vac *)d->arc, name, &e, c->err, c->errlen);
    if (!rc && e.kind == VAC_FOLDER) rc = vu_fail(c->err, c->errlen, VU_E_ARG, "'%s' is a folder", name);
    if (!rc) { const uint64_t size = e.kind == VAC_SYMLINK ? 0 : e.size; uint64_t room = size;
        if (e.kind == VAC_SYMLINK) { rc = vac_read((Vac *)d->arc, name, 0, NULL, 0, &got, c->err, c->errlen); room = 1 << 16; }
        if (!rc && !(p = (uint8_t *)xm_get(c->mem, room + 1))) rc = vu_fail(c->err, c->errlen, VU_E_LIMIT, "'%s' does not fit into the memory of this command", name);
        while (!rc) {
            rc = vac_read((Vac *)d->arc, name, 0, p, room, &got, c->err, c->errlen); if (rc || e.kind != VAC_SYMLINK || got < room) break;
            room *= 4; if (!(p = (uint8_t *)xm_get(c->mem, room + 1))) rc = vu_fail(c->err, c->errlen, VU_E_LIMIT, "'%s' does not fit into the memory of this command", name);
        }
    }
    if (!rc && how && !wj_utf8(p, got)) rc = vu_fail(c->err, c->errlen, VU_E_DATA, "'%s' is no text in UTF-8: archive_read gives its bytes", name);
    free(path); free(name);
    if (rc) { c->code = rc; return -1; }
    *o = xv_bytes(how ? XV_TEXT : XV_BYTES, p, got);
    return 0;
}

/* ---- the commands */

static int fl_rows_in(QRun *r, Qp *p, QSel *q, WJBuf *o) {            /* SELECT name, content .. as "items" of a put */
    Vdb *d = r->d; QRows rows; int rc, mine = 0; char e[8]; (void)p;
    if (!d->in) { if ((rc = vdb_begin(d, 0, r->err, r->errlen))) return rc; mine = 1; }
    if (!(rc = qn_plan(r, q, NULL, NULL)) && ((const QPlan *)q->plan)->nout != 2) rc = QR_NO(VU_E_ARG, "a query with two columns was expected: the name in the archive, and the content");
    if (!rc && !(rc = qx_run(r, q, NULL, r->mem, &rows))) {
        fl_key(o, "items"); vu_s(o, "["); XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen;
        for (uint64_t k = 0; k < rows.n && !rc; k++) {
            const XVal *v = rows.v + k * rows.w; XVal t, b; if (v[0].t == XV_NULL || v[1].t == XV_NULL) { rc = QR_NO(VU_E_DATA, "row %llu: neither the name nor the content can be null", VU_U(k + 1)); break; }
            if (x_text(&c, &v[0], &t) || (v[1].t != XV_BYTES && x_text(&c, &v[1], &b))) { rc = c.code; break; }
            vu_s(o, k ? ",{\"name\":" : "{\"name\":"); wj_quote(t.v.p, t.n, 0, o);
            if (v[1].t == XV_BYTES) { vu_s(o, ",\"data64\":"); b64(v[1].v.p, v[1].n, o); } else { vu_s(o, ",\"text\":"); wj_quote(b.v.p, b.n, 0, o); }
            vu_s(o, "}");
        }
        vu_s(o, "]"); if (!rc && !rows.n) rc = QR_NO(VU_E_DATA, "the query gives no rows, so there is nothing to add");
    }
    if (mine && d->in) vdb_rollback(d, NULL, e, sizeof e);
    return rc;
}
static int fl_where_words(Qp *p, WJBuf *b) {                          /* WHERE a = 1 AND b IS NULL .., or with OR between all of them */
    int any = -1, n = 0; if (qp_want(p, "where")) return -1;
    fl_key(b, "where"); vu_s(b, "[");
    for (;;) {
        const char *c = qp_name(p), *op = NULL; if (!c) return -1;
        vu_s(b, n++ ? ",[" : "["); vu_q(b, c); vu_s(b, ",");
        if (sq_take(&p->q, "is")) { op = sq_take(&p->q, "not") ? "notnull" : "null"; if (qp_want(p, "null")) return -1; vu_q(b, op); }
        else {
            const int two = sq_take(&p->q, "between");
            if (two) op = "between"; else { sq_next(&p->q); static const char *const o[] = {"=", "<>", "!=", "<=", ">=", "<", ">"}; for (size_t k = 0; k < sizeof o / sizeof *o; k++) if (sq_is(&p->q, o[k])) op = k == 1 ? "!=" : o[k]; if (!op) return QP_NO("=, <>, <, <=, >, >=, BETWEEN or IS NULL was expected, not '%.60s'", qp_here(p)); }
            vu_q(b, op);
            for (int k = 0; k <= two; k++) {
                if (k && qp_want(p, "and")) return -1;
                const int neg = sq_take(&p->q, "-"); sq_next(&p->q); vu_s(b, ",");
                if (p->q.t == SQ_NUM) { if (neg) vu_s(b, "-"); wjb_put(b, p->q.s.p, p->q.s.n); } else if (p->q.t == SQ_STR && !neg) wj_quote(p->q.s.p, p->q.s.n, 0, b); else if (sq_is(&p->q, "true") || sq_is(&p->q, "false")) vu_s(b, sq_is(&p->q, "true") ? "true" : "false"); else return QP_NO("a value was expected, not '%.60s'", qp_here(p));
            }
        }
        vu_s(b, "]");
        const int a = sq_take(&p->q, "and"), o = !a && sq_take(&p->q, "or"); if (!a && !o) break;
        if (any >= 0 && any != o) return QP_NO("either AND or OR between all tests of PURGE");
        any = o;
    }
    vu_s(b, "]"); if (any == 1) { fl_key(b, "any"); vu_s(b, "true"); }
    return 0;
}
/* WRITE | APPEND TABLE t TO PARTITION SET 'x.ptn.lku' [AS name] [BY ROWS n | BY VALUE column [YEAR|MONTH|DAY] | BY HASH column FILES n | BY SHUFFLE FILES n] */
static int fl_split(QRun *r, Qp *p, WJBuf *b) {
    const char *t = qp_tab(p), *dot, *as; char *in; if (!t || qp_want(p, "to") || qp_want(p, "partition") || qp_want(p, "set") || fl_arg(p, '$', "path", b)) return -1;
    dot = strrchr(t, '.'); if (!(in = (char *)qp_get(p, strlen(t) + 1))) return -1;
    if (dot) { memcpy(in, t, (size_t)(dot - t)); t = dot + 1; }
    if (!dot && !r->d->use) return QP_NO("which database?");
    fl_key(b, "from"); vu_q(b, r->d->file); fl_key(b, "from_table"); vu_q(b, t); fl_key(b, "from_database"); vu_q(b, dot ? in : r->d->use);
    as = sq_take(&p->q, "as") ? qp_name(p) : t; if (!as) return -1; fl_key(b, "table"); vu_q(b, as);
    if (sq_take(&p->q, "by")) {
        WJBuf z = {0}; int bad = 0; vu_s(&z, "{"); fl_key(&z, "by"); sq_next(&p->q);
        if (sq_is(&p->q, "rows")) { vu_s(&z, "\"rows\""); bad = fl_arg(p, '#', "rows", &z); }
        else if (sq_is(&p->q, "value")) { vu_s(&z, "\"value\""); bad = fl_arg(p, '=', "column", &z); static const char *const u[] = {"year", "month", "day"}; for (int k = 0; k < 3 && !bad; k++) if (sq_take(&p->q, u[k])) { fl_key(&z, "unit"); vu_q(&z, u[k]); } }
        else if (sq_is(&p->q, "hash")) { vu_s(&z, "\"hash\""); bad = fl_arg(p, '=', "column", &z) || qp_want(p, "files") || fl_arg(p, '#', "files", &z); }
        else if (sq_is(&p->q, "shuffle")) { vu_s(&z, "\"shuffle\""); bad = qp_want(p, "files") || fl_arg(p, '#', "files", &z); }
        else bad = QP_NO("ROWS, VALUE, HASH or SHUFFLE was expected, not '%.60s'", qp_here(p));
        vu_s(&z, "}"); if (!bad) { fl_key(b, "split"); wjb_put(b, z.p, z.n); } free(z.p); if (bad) return -1;
    }
    return p->q.bad;
}
/* PARTITION SET 'x.ptn.lku' DO '{..}': any other call of sets.h; the path is put in */
static int fl_ask(Qp *p, WJBuf *b) {
    const char *t; if (qp_want(p, "do") || !(t = qp_text(p))) return -1;
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)t, strlen(t)); int bad = x < 0 || j.node[x].t != WJ_OBJ ? QP_NO("the text behind DO is no JSON object") : 0; uint64_t i = (uint64_t)x + 1;
    for (uint64_t k = 0; !bad && k + 1 < j.node[x].n; k += 2) { char *w = vj_dup(&j, (int64_t)i); i = wj_next(&j, i); if (!strcmp(w, "path")) bad = QP_NO("the path stands behind PARTITION SET"); else { fl_key(b, w); wj_dump(&j, i, 0, b); } free(w); i = wj_next(&j, i); }
    wj_free(&j); return bad;
}
static int fl_command(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, VdbResult *s) {
    Vdb *d = r->d; Qp own, *p = &own; WJBuf o = {0}, out = {0}; int rc = VU_OK, port; const char *op, *a = NULL, *b = NULL; QSel *sel = NULL; char *dir = NULL;
    memset(p, 0, sizeof own); cv_mem(&p->in, text, n); p->q.in = &p->in; p->q.kind = SQ_VCOL; p->q.max = n + 1; p->q.err = r->err; p->q.errlen = r->errlen; p->mem = r->mem;
    do sq_next(&p->q); while (sq_is(&p->q, ";"));
    const FlCmd *c = fl_find(&p->q); Sq *q = &p->q; op = c->op; port = c->port;
    if (port == FL_ATTACH) { sq_take(q, "database"); if ((a = qp_text(p))) b = sq_take(q, "as") ? qp_name(p) : fl_stem(p, a); }
    else if (port == FL_DETACH) { sq_take(q, "database"); b = qp_name(p); }
    else if (port != FL_FILES) {
        vu_s(&o, "{");
        if (!fl_needs(p, c->need, &o)) {
            if (port == FL_BRANCH) {
                port = FL_VER; sq_next(q); static const char *const w[] = {"protect", "unprotect", "close", "reopen"}; op = NULL;
                for (int k = 0; k < 4; k++) if (sq_is(q, w[k])) op = w[k];
                if (sq_is(q, "rename")) { op = "rename"; qp_want(p, "to"); if (!q->bad) fl_arg(p, '=', "to", &o); } else if (sq_is(q, "reset")) { op = "reset"; qp_want(p, "to"); if (!q->bad) fl_arg(p, '=', "from", &o); }
                if (!op) QP_NO("RENAME TO, RESET TO, PROTECT, UNPROTECT, CLOSE or REOPEN was expected, not '%.60s'", qp_here(p));
            } else if (port == FL_SPLIT) { port = FL_SET; fl_split(r, p, &o); }
            else if (port == FL_ASK) { port = FL_SET; op = NULL; fl_ask(p, &o); }
            else if (port == FL_PURGE) { port = FL_VER; fl_where_words(p, &o); }
            else if (port == FL_FILL) { port = FL_ARC; if (sq_take(q, "as")) { sel = qp_select(p); dir = (char *)(uintptr_t)""; } else if (!qp_want(p, "from")) fl_arg(p, '$', "from", &o); }
            else if (port == FL_ALTER) {
                port = FL_ARC; sq_next(q);
                if (sq_is(q, "add")) { if (sq_take(q, "(")) { if ((sel = qp_select(p))) qp_want(p, ")"); } else { const int f = sq_take(q, "folder"); if (!fl_arg(p, '$', "name", &o)) { if (f) { fl_key(&o, "kind"); vu_s(&o, "\"folder\""); } else if (sq_take(q, "from")) fl_arg(p, '$', "from", &o); else if (!qp_want(p, "as")) fl_arg(p, '$', "text", &o); } } }
                else if (sq_is(q, "drop")) { op = "remove"; fl_arg(p, 'L', "names", &o); }
                else if (sq_is(q, "rename")) { op = "move"; if (!fl_arg(p, '$', "from", &o) && !qp_want(p, "to")) fl_arg(p, '$', "to", &o); }
                else QP_NO("ADD, DROP or RENAME was expected, not '%.60s'", qp_here(p));
            }
            if (!q->bad) fl_options(p, port, &o);
        }
    }
    if (!q->bad) *used = pg_end(p, alone);
    rc = q->bad; free(q->s.p); cv_close(&p->in);
    if (!rc) rc = fl_may(r);
    if (rc || port >= FL_ATTACH) {
        uint32_t k = 0; free(o.p); if (rc) return rc;
        if (port == FL_ATTACH) {
            for (k = 0; k < d->nlink; k++) if (!strcmp(d->link[k].name, b)) return QR_NO(VU_E_EXISTS, "another file is called '%s' already", b);
            if (strchr(b, '.')) return QR_NO(VU_E_ARG, "another file needs a name without a dot");
            WJBuf l = {0}; WJDoc j; if ((rc = vdb_db_list(d, &l, r->err, r->errlen))) { free(l.p); return rc; }
            wj_init(&j); const int64_t x = wj_parse(&j, l.p, l.n); uint64_t y = (uint64_t)x + 1; int hit = !strcmp(b, "temp");
            for (uint32_t z = 0; x >= 0 && z < j.node[x].n; z++, y = wj_next(&j, y)) hit |= ov_is(&j, ov_get(&j, (int64_t)y, "name"), b);
            wj_free(&j); free(l.p); return hit ? QR_NO(VU_E_EXISTS, "a database is called '%s' already: ATTACH 'file' AS another name", b) : fl_link(r, b, a, NULL, &k);
        }
        if (port == FL_DETACH) {
            if (d->in) return QR_NO(VU_E_ARG, "a file is not detached inside a transaction");
            for (k = 0; k < d->nlink; k++) if (!strcmp(d->link[k].name, b)) { fl_unlink(d, k); return VU_OK; }
            return QR_NO(VU_E_NOTFOUND, "no file is attached as '%s'", b);
        }
        static const char *const nm[] = {"name", "file"}; if ((rc = qs_head(r, s, 2, nm))) return rc;
        for (; k < d->nlink; k++) { if (d->link[k].name[0] < ' ') continue; XVal *v = qs_row(r, s); if (!v) return VU_E_LIMIT; v[0] = qs_text(r, d->link[k].name); v[1] = qs_text(r, d->link[k].path); }
        return VU_OK;
    }
    if (!c->reads && d->in) rc = QR_NO(VU_E_ARG, "'%s' cannot be done inside a transaction", c->w);
    if (!rc && (!c->reads || port == FL_VER)) rc = rg_need(d, NULL, NULL, RG_ALL | RG_GRANT, r->err, r->errlen);
    if (!rc && port == FL_VER && !fl_has(&o, "path")) { fl_key(&o, "path"); vu_q(&o, d->file); }
    if (!rc && op && !strcmp(op, "resolve") && !fl_has(&o, "n") && !fl_has(&o, "table")) { fl_key(&o, "all"); vu_s(&o, "true"); }
    WJBuf put = {0};
    if (!rc && sel) { wjb_put(&put, o.p, o.n); fl_key(&put, "do"); vu_s(&put, "\"put\""); if (!(rc = fl_rows_in(r, p, sel, &put))) vu_s(&put, "}"); }
    if (!rc && dir) {                                                 /* CREATE ARCHIVE .. AS SELECT: an empty one, then the rows */
        dir = tmp_name(d->file, "dir"); if (!dir || v9_mkdir(dir)) rc = QR_NO(VU_E_IO, "no folder beside the database can be made"); else { fl_key(&o, "from"); vu_q(&o, dir); }
    } else dir = NULL;
    const int fill = dir != NULL;
    if (!rc && (!sel || fill)) { if (op) { fl_key(&o, "do"); vu_q(&o, op); } vu_s(&o, "}"); rc = fl_port(r, port, &o, sel ? NULL : &out); }
    if (dir) { cv_rmdir(dir); free(dir); }
    if (!rc && sel && (rc = fl_port(r, port, &put, &out)) && fill) {
        WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n); char *f = x >= 0 ? vj_dup(&j, ov_get(&j, x, "path")) : NULL; if (f) { cv_sweep(f); v9_unlink(f); free(f); } wj_free(&j);      /* the one just made */
    }
    if (!rc) rc = fl_give(r, &out, c->cols, s);
    free(o.p); free(out.p); free(put.p);
    return rc;
}
