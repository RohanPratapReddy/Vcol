/* archive.c: archive: a whole folder as one file, that is read and changed while it stays packed (../utils/archive/archive.h). Part of cmd.c */

#ifdef _WIN32
#define C_SLASH(c) ((c) == '/' || (c) == '\\')
#else
#define C_SLASH(c) ((c) == '/')
#endif

static int c_arc_go(void *who, uint64_t done, uint64_t all) {          /* how far it is; packing tells more by itself */
    *(double *)who = 1;
    if (c_stop) return 1;
    if (!c_at.step || !strcmp(c_at.step, "working")) c_see(NULL, "working", done, all);
    return 0;
}
static void c_arc_quiet(const double *last) { if (*last > 0) c_see(NULL, NULL, 0, 0); }      /* that line goes */
/* files with which something went wrong, one line each -> how the program ends */
static int c_arc_notes(VacReport *r, int rc) {
    for (uint64_t k = 0; k < r->n; k++) { const VacNote *t = &r->note[k]; const int e = c_say(t->code, "%s%s%s", t->path ? t->path : "", t->path && *t->path ? ": " : "", t->text ? t->text : ""); if (!rc) rc = e; }
    vac_report_free(r);
    return rc;
}
static VacPack c_arc_pack(const CArgs *a, double *last) {
    VacPack p;
    memset(&p, 0, sizeof p);
    p.flags = (c_has(a, "owners") ? VAC_OWNERS : 0) | (c_has(a, "xattr") ? VAC_XATTR : 0) | (c_has(a, "keep-packed") ? VAC_NO_OPEN : 0) | (c_has(a, "sha256") ? VAC_SHA256 : 0) | (c_has(a, "lepton") ? VAC_LEPTON : 0);
    p.threads = (uint32_t)c_num(a, "threads", 0); p.cores = (uint32_t)c_num(a, "cores", 0); p.group = (uint32_t)c_num(a, "group", 0); p.limits.memory = c_num(a, "memory", 0);
    p.go = c_arc_go; p.who = last;
    return p;
}
typedef struct { COut o; uint64_t most, n; } CArc;
static int c_arc_see(void *who, const VacEntry *e) {
    static const char *const kinds[] = {"other", "file", "folder", "symlink", "hardlink"};
    CArc *l = (CArc *)who;
    char s[32];
    if (c_stop || (l->most && l->n >= l->most)) return 1;
    l->n++;
    const char *kind = kinds[e->kind >= VAC_FILE && e->kind <= VAC_HARDLINK ? e->kind : 0];
    c_out(&l->o, CT_TEXT, e->path, strlen(e->path)); c_out(&l->o, CT_TEXT, kind, strlen(kind));
    if (e->kind == VAC_FOLDER || e->kind == VAC_SYMLINK) c_out(&l->o, CT_NULL, NULL, 0);
    else if (l->o.form == CP_TABLE) { c_size(e->size, s); c_out(&l->o, CT_TEXT, s, strlen(s)); }
    else c_outf(&l->o, CT_NUMBER, "%llu", (unsigned long long)e->size);
    c_when(e->mtime / 1000000, s); c_out(&l->o, CT_TEXT, s, strlen(s));
    c_outf(&l->o, CT_TEXT, "%04o", (unsigned)e->mode);
    if (e->target) c_out(&l->o, CT_TEXT, e->target, strlen(e->target)); else c_out(&l->o, CT_NULL, NULL, 0);
    return 0;
}
static int c_arc_hit(void *who, const VacHit *h) {
    CArc *l = (CArc *)who;
    if (c_stop || (l->most && l->n >= l->most)) return 1;
    l->n++;
    c_out(&l->o, CT_TEXT, h->path, strlen(h->path)); c_outf(&l->o, CT_NUMBER, "%llu", (unsigned long long)h->line); c_out(&l->o, CT_TEXT, h->len ? h->text : "", h->len);
    return 0;
}
typedef struct { FILE *f; int tty, bad; } CArcOut;
static int c_arc_show(void *who, const uint8_t *p, uint64_t n) {       /* bytes as they are; on a terminal without those that change it */
    CArcOut *o = (CArcOut *)who;
    if (c_stop) return 1;
    if (o->tty) {
        WJBuf b = {NULL, 0, 0};
        for (uint64_t k = 0, from = 0; k <= n; k++) if (k == n || p[k] == '\n') { if (from) c_put(&b, "\n"); c_clean(p + from, k - from, 0, &b); from = k + 1; }
        o->bad = fwrite(b.p, 1, (size_t)b.n, o->f) != (size_t)b.n;
        free(b.p);
    } else o->bad = fwrite(p, 1, (size_t)n, o->f) != (size_t)n;
    return o->bad;
}
static int c_arc_list(const CArgs *a, Vac *v, const char *path, uint32_t depth) {      /* also ls */
    static const char *const names[] = {"path", "kind", "size", "changed", "mode", "target"};
    char err[512] = "";
    CArc l;
    memset(&l, 0, sizeof l);
    l.most = c_num(a, "rows", 0);
    c_out_open(&l.o, c_form(a), 6, names);
    const int r = vac_list(v, path, depth, c_arc_see, &l, err, sizeof err);
    c_out_close(&l.o);
    return r || c_stop ? c_say(r, "%s", err) : CX_OK;
}
static int c_arc_test(Vac *v, const char *file) {                      /* also verify */
    char err[512] = "";
    double last = 0;
    VacReport r;
    memset(&r, 0, sizeof r);
    c_stoppable = 1;
    const int e = vac_test(v, c_arc_go, &last, &r, err, sizeof err);
    c_stoppable = 0;
    c_arc_quiet(&last);
    int rc = c_arc_notes(&r, CX_OK);                                   /* the damaged files; then what is wrong as a whole */
    if (e && !rc) rc = c_say(e, "%s", err);
    if (!rc) c_note("%s: good", file);
    return rc;
}
static Vac *c_arc_open(const CArgs *a, const char *file, int write, int *rc) {
    char err[512] = "";
    Vac *v = NULL;
    VacOpen o;
    memset(&o, 0, sizeof o);
    o.flags = write ? VAC_WRITE : 0; o.threads = a ? (uint32_t)c_num(a, "threads", 0) : 0; o.limits.memory = a ? c_num(a, "memory", 0) : 0;
    const int e = vu_exists(c_path(file));
    if (e <= 0) { *rc = c_say(e ? e : VU_E_NOTFOUND, "%s: %s", file, e ? "it cannot be read" : "there is no such file"); return NULL; }
    const int r = vac_open(c_path(file), &o, &v, err, sizeof err);
    *rc = r ? c_say(r, "%s", err) : CX_OK;
    return r ? NULL : v;
}
static int c_arc_close(Vac *v, int rc) { char err[512] = ""; const int r = vac_close(v, err, sizeof err); return r && !rc ? c_say(r, "%s", err) : rc; }      /* removed bytes leave the file here */
static int c_arc_put(const CArgs *a, Vac *v, const char *from, const char *to) {
    char err[512] = "", *own = NULL;
    double last = 0;
    int rc = CX_OK, r;
    VacReport q;
    VacPut p;
    VacPack k = c_arc_pack(a, &last);
    WJBuf b = {NULL, 0, 0};
    memset(&q, 0, sizeof q); memset(&p, 0, sizeof p);
    if (!strcmp(from, "-")) {
        if (!to) return c_usage("standard input has no name: put - PATH");
        if ((rc = c_slurp("-", UINT32_MAX, &b))) { free(b.p); return rc; }
        p.data = b.p ? (const void *)b.p : ""; p.n = b.n;
    } else {
        p.from = c_path(from);
        if (!to) {                                                     /* its own name */
            size_t n = strlen(from), k0;
            while (n && C_SLASH(from[n - 1])) n--;
            for (k0 = n; k0 && !C_SLASH(from[k0 - 1]);) k0--;
            to = own = c_dup(from + k0, n - k0);
            if (!*own || !strcmp(own, ".") || !strcmp(own, "..")) { free(own); return c_usage("%s gives no name: put FROM PATH", from); }
        }
    }
    p.path = to;
    c_stoppable = 1;
    r = vac_put(v, &p, 1, &k, &q, err, sizeof err);
    c_stoppable = 0;
    c_arc_quiet(&last);
    if (r) rc = c_say(r, "%s", err); else c_note("%llu %s, %llu bytes", (unsigned long long)q.files, q.files == 1 ? "file" : "files", (unsigned long long)q.bytes);
    rc = c_arc_notes(&q, rc);
    free(own); free(b.p);
    return rc;
}
/* an archive from somebody else: a process that can do nothing else unpacks it (vac_boxed). b: what is to be done, without the options that are the same for all */
static int c_arc_boxed(const CArgs *a, const char *file, VacBoxed *b) {
    char err[512] = "";
    CSafe x;
    VacReport q;
    double last = 0;
    memset(&q, 0, sizeof q);
    b->report = &q;
    VacOut o;
    memset(&o, 0, sizeof o);
    if (b->out) o = *b->out;
    o.limits.memory = c_num(a, "memory", 0); o.go = c_arc_go; o.who = &last;
    b->out = &o;
    int rc = c_safe(a, &x);
    if (!rc) {
        c_stoppable = 1;
        const int r = vac_boxed(c_path(file), &x.o, b, err, sizeof err);
        c_stoppable = 0;
        c_arc_quiet(&last);
        if (!r && *x.by) c_note("sealed by %s", x.by);
        if (!r && b->op == VAC_DO_GET) c_note("%llu %s, %llu bytes", (unsigned long long)q.files, q.files == 1 ? "file" : "files", (unsigned long long)q.bytes);
        rc = c_arc_notes(&q, CX_OK);
        if (r && (!rc || b->op != VAC_DO_TEST)) rc = c_say(r, "%s", err);
        else if (c_stop && !rc) rc = c_say(VU_E_OTHER, "%s", "stopped");
    }
    c_safe_done(&x);
    return rc;
}
static int c_arc_rows(const CArgs *a, const char *file, VacBoxed *b) {   /* list, find, grep */
    static const char *const found[] = {"path", "kind", "size", "changed", "mode", "target"}, *const hits[] = {"path", "line", "text"};
    CArc l;
    memset(&l, 0, sizeof l);
    l.most = c_num(a, "rows", 0);
    b->see = c_arc_see; b->hit = c_arc_hit; b->who = &l;
    c_out_open(&l.o, c_form(a), b->op == VAC_DO_GREP ? 3 : 6, b->op == VAC_DO_GREP ? hits : found);
    const int rc = c_arc_boxed(a, file, b);
    if (l.n || b->op == VAC_DO_LIST) c_out_close(&l.o); else c_out_drop(&l.o);
    return rc || l.n || b->op == VAC_DO_LIST ? rc : CX_NONE;
}
static void c_arc_facts(const CArgs *a, const VacInfo *i) {
    static const char *const names[] = {"what", "value"}, *const what[] = {"files", "folders", "contents", "groups", "bytes", "size", "index", "dead", "above"};
    const uint64_t of[] = {i->files, i->folders, i->contents, i->groups, i->bytes, i->size, i->index, i->dead, i->above};
    COut o;
    c_out_open(&o, c_form(a), 2, names);
    for (size_t z = 0; z < sizeof of / sizeof *of; z++) { c_out(&o, CT_TEXT, what[z], strlen(what[z])); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)of[z]); }
    c_out_close(&o);
}
/* for ls and verify, when the file is an archive */
static int c_arc_stranger(const CArgs *a, const char *file, int op) {
    VacBoxed b;
    memset(&b, 0, sizeof b);
    b.op = op; b.number = op == VAC_DO_LIST && !c_has(a, "recursive");
    return op == VAC_DO_LIST ? c_arc_rows(a, file, &b) : c_arc_boxed(a, file, &b);
}
static int c_archive(CArgs *a) {
    enum { LIST, PACK, UNPACK, FIND, GREP, CAT, PUT, RM, MV, INFO, TEST, CLEAN, REPACK };
    static const struct { const char *name; uint32_t least, most; int write; const char *use; } sub[] = {
        {"list", 0, 1, 0, "[PATH]"}, {"pack", 1, 1, 0, "FOLDER"}, {"unpack", 1, UINT32_MAX, 0, "FOLDER [PATH...]"}, {"find", 1, 1, 0, "PATTERN"}, {"grep", 1, 2, 0, "TEXT [PATH]"}, {"cat", 1, UINT32_MAX, 0, "PATH..."},
        {"put", 1, 2, 1, "FROM [PATH]"}, {"rm", 1, UINT32_MAX, 1, "PATH..."}, {"mv", 2, 2, 1, "OLD NEW"}, {"info", 0, 0, 0, ""}, {"test", 0, 0, 0, ""}, {"clean", 0, 0, 1, ""}, {"repack", 0, 1, 0, "[NEW.vcol]"}
    };
    const char *file = a->pos[0], *what = a->n > 1 ? a->pos[1] : "list", *x = a->n > 2 ? a->pos[2] : NULL, *y = a->n > 3 ? a->pos[3] : NULL;
    const uint32_t given = a->n > 2 ? a->n - 2 : 0;
    char err[512] = "";
    double last = 0;
    int k = 0, rc = CX_OK, r = 0, n = (int)(sizeof sub / sizeof *sub);
    while (k < n && strcmp(sub[k].name, what)) k++;
    if (k == n) return c_usage("'%s' is none of list, pack, unpack, find, grep, cat, put, rm, mv, info, test, clean, repack", what);
    if (given < sub[k].least || given > sub[k].most) return c_usage("vcol archive FILE %s %s", what, sub[k].use);
    if (c_num(a, "threads", 0) > 1024 || c_num(a, "cores", 0) > 4096) return c_usage("--threads goes to 1024, --cores to 4096");
    if (c_num(a, "group", 0) > VAC_GROUP_MOST) return c_usage("--group goes to 16M");
    VacReport q;
    memset(&q, 0, sizeof q);
    if (c_has(a, "untrusted") && (k == PACK || k == REPACK)) return c_usage("--untrusted is for list, find, grep, cat, unpack, info and test: an archive from somebody else is read, not changed");
    if (k == PACK || k == REPACK) {
        VacPack p = c_arc_pack(a, &last);
        if (k == REPACK && !x && vu_exists(c_path(file)) > 0) c_note("%s is written anew beside itself and then replaced", file);
        c_stoppable = 1;
        r = k == PACK ? vac_create(c_path(x), c_path(file), &p, &q, err, sizeof err) : vac_repack(c_path(file), x ? c_path(x) : NULL, &p, err, sizeof err);
        c_stoppable = 0;
        c_arc_quiet(&last);
        if (r) rc = c_say(r, "%s", err);
        else if (k == PACK) {                                         /* what was in it, and what the whole file takes */
            V9Stat st; char from[40], to[40]; c_size(q.bytes, from); c_size(v9_stat(c_path(file), &st) ? q.packed : (uint64_t)st.st_size, to);
            c_note("%llu %s, %s; %s takes %s", (unsigned long long)q.files, q.files == 1 ? "file" : "files", from, file, to);
        }
        return c_arc_notes(&q, rc);
    }
    if (c_has(a, "untrusted")) {
        const char *in[2] = {k == GREP ? y ? y : "" : x ? x : "", x};
        VacBoxed b;
        VacInfo i;
        VacOut o;
        CArcOut to = {c_file ? c_file : stdout, 0, 0};
        memset(&b, 0, sizeof b); memset(&i, 0, sizeof i); memset(&o, 0, sizeof o);
        b.text = in; b.ntext = 1;
        switch (k) {
        case LIST: b.op = VAC_DO_LIST; b.number = c_num(a, "depth", 0) > VAC_DEPTH_MOST ? 0 : c_num(a, "depth", 0); return c_arc_rows(a, file, &b);
        case FIND: b.op = VAC_DO_FIND; return c_arc_rows(a, file, &b);
        case GREP: b.op = VAC_DO_GREP; b.ntext = 2; b.flags = (c_has(a, "ignore-case") ? VAC_GREP_NOCASE : 0) | (c_has(a, "binary") ? VAC_GREP_BINARY : 0); return c_arc_rows(a, file, &b);
        case CAT: to.tty = c_tty(to.f); b.op = VAC_DO_SHOW; b.text = a->pos + 2; b.ntext = given; b.sink = c_arc_show; b.who = &to; return c_arc_boxed(a, file, &b);
        case UNPACK:
            o.flags = (c_has(a, "force") ? VAC_OVER : 0) | (c_has(a, "links-out") ? VAC_LINKS_OUT : 0) | (c_has(a, "restore") ? VAC_RESTORE : 0) | (c_has(a, "setuid") ? VAC_SETUID : 0) | (c_has(a, "flat") ? VAC_FLAT : 0);
            b.op = VAC_DO_GET; b.dir = c_path(x); b.out = &o; b.text = a->pos + 3; b.ntext = given - 1;
            return c_arc_boxed(a, file, &b);
        case INFO: b.op = VAC_DO_INFO; b.ntext = 0; b.info = &i; if (!(rc = c_arc_boxed(a, file, &b))) c_arc_facts(a, &i); return rc;
        case TEST: if (!(rc = c_arc_stranger(a, file, VAC_DO_TEST))) c_note("%s: good", file); return rc;
        default: return c_usage("--untrusted is for list, find, grep, cat, unpack, info and test: an archive from somebody else is read, not changed");
        }
    }
    V9Stat was, now; int cleaned = 0; memset(&was, 0, sizeof was); (void)v9_stat(c_path(file), &was);
    Vac *v = c_arc_open(a, file, sub[k].write, &rc);
    if (!v) return rc;
    switch (k) {
    case LIST: c_stoppable = 1; rc = c_arc_list(a, v, x ? x : "", (uint32_t)(c_num(a, "depth", 0) > VAC_DEPTH_MOST ? 0 : c_num(a, "depth", 0))); break;
    case FIND: case GREP: {
        static const char *const found[] = {"path", "kind", "size", "changed", "mode", "target"}, *const hits[] = {"path", "line", "text"};
        CArc l;
        memset(&l, 0, sizeof l);
        l.most = c_num(a, "rows", 0);
        c_stoppable = 1;
        c_out_open(&l.o, c_form(a), k == FIND ? 6 : 3, k == FIND ? found : hits);
        r = k == FIND ? vac_find(v, x, c_arc_see, &l, err, sizeof err)
            : vac_grep(v, y ? y : "", x, strlen(x), (c_has(a, "ignore-case") ? VAC_GREP_NOCASE : 0) | (c_has(a, "binary") ? VAC_GREP_BINARY : 0), c_arc_hit, &l, err, sizeof err);
        if (l.n) c_out_close(&l.o); else c_out_drop(&l.o);
        rc = r || c_stop ? c_say(r, "%s", err) : l.n ? CX_OK : CX_NONE;
        break;
    }
    case CAT: {
        CArcOut o = {c_file ? c_file : stdout, 0, 0};
        o.tty = c_tty(o.f);
        c_stoppable = 1;
        for (uint32_t i = 2; i < a->n && !rc; i++) if ((r = vac_show(v, a->pos[i], 0, VAC_NONE, c_arc_show, &o, err, sizeof err))) rc = o.bad && !c_stop ? c_say(VU_E_IO, "the output cannot be written") : c_say(r, "%s", err);
        break;
    }
    case UNPACK: {
        VacOut o;
        memset(&o, 0, sizeof o);
        o.flags = (c_has(a, "force") ? VAC_OVER : 0) | (c_has(a, "links-out") ? VAC_LINKS_OUT : 0) | (c_has(a, "restore") ? VAC_RESTORE : 0) | (c_has(a, "setuid") ? VAC_SETUID : 0) | (c_has(a, "flat") ? VAC_FLAT : 0);
        o.threads = (uint32_t)c_num(a, "threads", 0); o.limits.memory = c_num(a, "memory", 0); o.go = c_arc_go; o.who = &last;
        c_stoppable = 1;
        r = vac_get(v, a->n > 3 ? a->pos + 3 : NULL, a->n > 3 ? a->n - 3 : 0, c_path(x), &o, &q, err, sizeof err);
        c_arc_quiet(&last);
        if (r) rc = c_say(r, "%s", err); else c_note("%llu %s, %llu bytes", (unsigned long long)q.files, q.files == 1 ? "file" : "files", (unsigned long long)q.bytes);
        rc = c_arc_notes(&q, rc);
        break;
    }
    case PUT: rc = c_arc_put(a, v, x, y); break;
    case RM:
        if (!c_sure("%s: %u %s, folders with all that is in them", file, given, given == 1 ? "path goes" : "paths go")) { rc = CX_USAGE; break; }
        r = vac_remove(v, a->pos + 2, given, &q, err, sizeof err);
        if (r) rc = c_say(r, "%s", err);
        rc = c_arc_notes(&q, rc);
        break;
    case MV: if ((r = vac_move(v, x, y, err, sizeof err))) rc = c_say(r, "%s", err); break;
    case INFO: {
        VacInfo i;
        if ((r = vac_info(v, &i, err, sizeof err))) { rc = c_say(r, "%s", err); break; }
        c_arc_facts(a, &i);
        if (i.above >= VAC_REPACK_AT) c_note("about %u percent larger than a new one: vcol archive %s repack", i.above, file);
        break;
    }
    case TEST: rc = c_arc_test(v, file); break;
    default: {
        if ((r = vac_clean(v, NULL, err, sizeof err))) rc = c_say(r, "%s", err);
        else cleaned = 1;
    }
    }
    c_stoppable = 0;
    rc = c_arc_close(v, rc);
    if (cleaned && !rc && !v9_stat(c_path(file), &now)) {             /* closing it makes a small one shorter */
        char s[40], t[40]; c_size((uint64_t)was.st_size, s); c_size((uint64_t)now.st_size, t);
        if (now.st_size < was.st_size) c_note("%s takes %s, before %s", file, t, s);
        else c_note("%s takes %s. What is not used any more is given back by vcol vacuum %s; vcol archive %s repack packs all of it anew", file, t, file, file);
    }
    return rc;
}
/* for ls and verify, when the file is an archive */
static int c_arc_ls(const CArgs *a, const char *file) {
    int rc;
    Vac *v = c_arc_open(a, file, 0, &rc);
    if (!v) return rc;
    rc = c_arc_list(a, v, "", c_has(a, "recursive") ? 0 : 1);
    return c_arc_close(v, rc);
}
static int c_arc_verify(const char *file) {
    int rc;
    Vac *v = c_arc_open(NULL, file, 0, &rc);
    if (!v) return rc;
    rc = c_arc_test(v, file);
    return c_arc_close(v, rc);
}
