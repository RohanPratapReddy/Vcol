/* rights.c: who may do what in a database file. db/sql/query.c includes this file, after trig.c. Commands and rules: qvcol.md, section 5; layout: SPEC 20.12.
 * They hold for whoever comes over the network, and for accounts that the file does not belong to. The account that owns the file has all rights, until it logs in as somebody:
 * it could put another file of programs there as well. A file that is not sealed can be read with other programs by whoever may read it; that is for the system to forbid. */

static const char *const rg_word[] = {"select", "insert", "update", "delete", "create", "alter", "drop", "execute", "grant"};
enum { RG_OFF, RG_ACCOUNTS, RG_NETWORK, RG_PASSWORDS, RG_ODD };
static const char *const rg_modes[] = {"off", "accounts", "network", "passwords"};
typedef struct { const char *ident, *user; int far, owner; } RgWho;      /* ident: "key:.." or "account:..", from vdb_as. user: logged in. far: it comes over the network */

/* ---- the texts of users, roles and grants: lines. A user: "account 1000", "key FINGERPRINT", "password ..", "role NAME". A grant: "<database or -> <table or -> <rights>", "<database> f|p <rights> <name>" */
static int rg_next(const char **p, const char **s, size_t *n) { if (!**p) return 0; const char *e = strchr(*p, '\n'); *s = *p; *n = e ? (size_t)(e - *p) : strlen(*p); *p += *n + (e != NULL); return 1; }
static int rg_is(const char *s, size_t n, const char *what, const char *value) { const size_t w = strlen(what), v = value ? strlen(value) : 0; return n > w && !memcmp(s, what, w) && s[w] == ' ' && (!value || (n == w + 1 + v && !strncasecmp(s + w + 1, value, v))); }
static int rg_has(const char *text, const char *what, const char *value) { const char *s; size_t n; while (rg_next(&text, &s, &n)) if (rg_is(s, n, what, value)) return 1; return 0; }
static void rg_without(const char *text, const char *what, const char *value, WJBuf *o) { const char *s; size_t n; while (rg_next(&text, &s, &n)) if (!rg_is(s, n, what, value)) { wjb_put(o, s, n); vu_s(o, "\n"); } }
static int rg_mode(const QvFile *f) { const QvObj *x = qv_find(f, QV_SETTING, VR_NONE, "rights"); if (!x) return RG_OFF; for (int k = 0; k < 4; k++) if (!strcmp(x->text, rg_modes[k])) return k; return RG_ODD; }
static const QvObj *rg_grantee(const QvFile *f, const char *name) { const QvObj *x = qv_find(f, QV_USER, VR_NONE, name); return x ? x : qv_find(f, QV_ROLE, VR_NONE, name); }
static const char *rg_by(const QvFile *f, const char *what, const char *value) { for (uint32_t k = 0; k < f->n; k++) if (f->o[k].kind == QV_USER && rg_has(f->o[k].text, what, value)) return f->o[k].name; return NULL; }

/* ---- who is it */
#ifdef _WIN32
#include <aclapi.h>
#undef small                                   /* rpcndr.h: a macro for char */
#undef hyper
#undef interface
static void rg_account(char *o, size_t cap) { DWORD n = (DWORD)cap; if (!GetUserNameA(o, &n)) *o = 0; }
static int rg_owns(const char *file) {
    PSID own = NULL; PSECURITY_DESCRIPTOR sd = NULL; BOOL in = FALSE;
    if (GetNamedSecurityInfoA((char *)(uintptr_t)file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &own, NULL, NULL, NULL, &sd) != ERROR_SUCCESS) return 0;
    if (!CheckTokenMembership(NULL, own, &in)) in = FALSE;
    LocalFree(sd);
    return in != FALSE;
}
#else
static void rg_account(char *o, size_t cap) { snprintf(o, cap, "%lu", (unsigned long)geteuid()); }
static int rg_owns(const char *file) { V9Stat st; return !geteuid() || (!v9_stat(file, &st) && st.st_uid == geteuid()); }
#endif
static int rg_owner(Vdb *d) { if (!d->owner) d->owner = rg_owns(d->file) ? 1 : 2; return d->owner == 1; }
/* the page of vcol app on this computer (page, and nobody at the other end) is the account itself. If the service ever knows users of its own, whoever is signed in there must be left out here */
static int rg_page(const Vdb *d) { return d->no_files && d->page && !d->ident; }
static RgWho rg_who(Vdb *d, const char *user) { const RgWho w = {d->ident, user ? user : d->user, d->no_files && !rg_page(d), rg_owner(d)}; return w; }
/* 1: all rights. 0: those of *name, NULL: of nobody in particular */
static int rg_name(const QvFile *f, int mode, const RgWho *w, const char **name) {
    char own[300]; *name = NULL;
    if (mode == RG_OFF) return 1;
    if (!w->ident && !w->far && w->owner && !(mode == RG_PASSWORDS && w->user)) return 1;
    if (mode == RG_PASSWORDS) { const QvObj *x = w->user ? qv_find(f, QV_USER, VR_NONE, w->user) : NULL; *name = x ? x->name : NULL; return 0; }
    if (mode != RG_ACCOUNTS && mode != RG_NETWORK) return 0;
    if (w->ident && !strncmp(w->ident, "key:", 4)) { *name = rg_by(f, "key", w->ident + 4); return 0; }
    if (w->far) return 0;
    if (mode == RG_NETWORK) return 1;
    if (w->ident) *name = !strncmp(w->ident, "account:", 8) ? rg_by(f, "account", w->ident + 8) : NULL;
    else { rg_account(own, sizeof own); *name = rg_by(f, "account", own); }
    return 0;
}
/* PUBLIC, the name (or NULL), its roles and their roles */
static const char **rg_circle(const QvFile *f, const char *name, uint32_t *many) {
    const char **set = (const char **)edit_xmalloc(((size_t)f->n + 2) * sizeof *set); uint32_t n = 0; const char *s; size_t w;
    set[n++] = "public"; if (name) set[n++] = name;
    for (uint32_t k = 1; k < n; k++) {
        const QvObj *x = rg_grantee(f, set[k]); if (!x) continue;
        for (const char *p = x->text; rg_next(&p, &s, &w);) {
            if (!rg_is(s, w, "role", NULL)) continue;
            for (uint32_t z = 0; z < f->n; z++) if (f->o[z].kind == QV_ROLE && f->o[z].nname == w - 5 && !strncasecmp(f->o[z].name, s + 5, w - 5)) { int in = 0; for (uint32_t y = 0; y < n; y++) in |= !strcasecmp(set[y], f->o[z].name); if (!in && n < f->n + 2) set[n++] = f->o[z].name; }
        }
    }
    *many = n;
    return set;
}
static int rg_among(const char *const *set, uint32_t n, const char *name) { for (uint32_t y = 0; y < n; y++) if (!strcasecmp(set[y], name)) return 1; return 0; }
/* the rights of a name, with its roles and PUBLIC, on a table (tab), a database (tab: none) or everything (db: none), or on a function (fn; how: 'f' or 'p'). RG_ANY: it has some right somewhere */
static uint32_t rg_have(const QvFile *f, const char *name, uint32_t db, uint32_t tab, const char *fn, int how) {
    uint32_t n, all = 0; const char **set = rg_circle(f, name, &n), *s; size_t w;
    for (uint32_t k = 0; k < f->n; k++) {
        const QvObj *x = &f->o[k]; if (x->kind != QV_GRANT) continue;
        const int mine = rg_among(set, n, x->name);
        for (const char *p = x->text; mine && rg_next(&p, &s, &w);) {
            char a[16], b[16]; unsigned bits; int at = 0; if (sscanf(s, "%15s %15s %u%n", a, b, &bits, &at) != 3 || (size_t)at > w) continue;
            all |= RG_ANY; const int odd = *b == 'f' || *b == 'p';
            if (*a != '-' && (db == VR_NONE || strtoul(a, NULL, 10) != db)) continue;
            if (odd) { if (!fn || *b != how || w < (size_t)at + 1 || strlen(fn) != w - (size_t)at - 1 || strncasecmp(s + at + 1, fn, strlen(fn))) continue; }
            else if (*b != '-' && (fn || tab == VR_NONE || strtoul(b, NULL, 10) != tab)) continue;
            all |= bits & (RG_ALL | RG_GRANT);
        }
    }
    free(set);
    return all;
}
/* the numbers of a database and a table. A partition stands for its table. What is not there has none, so that only rights on all of the database count */
static int rg_number(Vdb *d, const char *db, const char *tab, uint32_t *dbno, uint32_t *tabno, char *err, size_t errlen) {
    char e[300]; VrDb *b = NULL; VrTab *t = NULL; *dbno = *tabno = VR_NONE; if (!db) return VU_OK;
    VReg *r = d->in ? d->was : vd_look(d, err, errlen); if (!r) return vu_classify(0, err);
    const VSnap *was = vt_snap; if (d->in) vt_snap = &d->snap;
    if (!vr_need(r, db, NULL, &b, NULL, e, sizeof e)) { *dbno = b->no; 
        if (tab && vr_need(r, db, tab, &b, &t, e, sizeof e)) {       /* one that differs in capital letters alone, as in queries */
            t = NULL; int n = 0; for (uint32_t k = 0; k < b->nt; k++) if (!vr_head(r, &b->t[k], e, sizeof e) && b->t[k].name && qr_same(b->t[k].name, tab)) { t = &b->t[k]; n++; }
            if (n != 1) t = NULL;
        }
        if (t) *tabno = t->parent != VR_NONE ? t->parent : t->no;
    }
    vt_snap = was; if (!d->in) vr_free(r);
    vt_code = 0;
    return VU_OK;
}
static int rg_there(Vdb *d, const char *db) { uint32_t a, b; char e[300]; return !rg_number(d, db, NULL, &a, &b, e, sizeof e) && a != VR_NONE; }
static void rg_bits(uint32_t bits, WJBuf *o) { int n = 0; for (int k = 0; k < 9; k++) if (bits >> k & 1) { if (n++) vu_s(o, ", "); vu_s(o, rg_word[k]); } }
/* ---- permissions as a text, as utils/users/ucred.h keeps them for each user: RIGHTS [on "FILE[#DATABASE[.TABLE]]"]; RIGHTS ..
 * Rights add up. Without "on" they are for every file; FILE is a whole path, a folder with / and * at its end for all in it, or * for every file. A table alone cannot be named: "#main.orders".
 * The word users (who may change the users themselves) belongs to no file */
enum { RG_USERS = 512 };
typedef struct { uint32_t bits; char *file, *db, *tab; } RgRule;
typedef struct RgCap { int refs; char *name; uint32_t all, any, n; struct { char *db, *tab; uint32_t bits; } *t; } RgCap;      /* what holds for one file. name: of the user, for the history, or NULL; all: on all of it; any: these and those of the tables together */
static void rg_rule_free(RgRule *r) { free(r->file); free(r->db); free(r->tab); memset(r, 0, sizeof *r); }
static void rg_strokes(char *p) {
#ifdef _WIN32
    for (; *p; p++) if (*p == '\\') *p = '/';
#else
    (void)p;
#endif
}
static int rg_rule_file(const char *s, size_t n, RgRule *r, char *err, size_t errlen) {
    char *p = vu_dup(s, n), *cut = NULL; const char *no = NULL; rg_strokes(p);
    if (!strncmp(p, "*#", 2)) cut = p + 1; else for (char *q = p; (q = strstr(q, ".vcol")); q++) { char *z = q + 5 + (q[5] == 'x'); if (*z == '#') cut = z; }
    if (cut) {
        *cut++ = 0; const char *dot = strchr(cut, '.'); const size_t m = dot ? (size_t)(dot - cut) : strlen(cut);
        if (!m || (dot && !dot[1])) no = "behind # stand DATABASE or DATABASE.TABLE"; else { r->db = vu_dup(cut, m); if (dot && strcmp(dot + 1, "*")) r->tab = vu_dup(dot + 1, strlen(dot + 1)); }
    }
    const size_t k = strlen(p); int whole = *p == '/' || !strcmp(p, "*");
#ifdef _WIN32
    whole |= k > 3 && isalpha((unsigned char)*p) && p[1] == ':' && p[2] == '/';
#endif
    if (!no && !whole) no = "a file is named by its whole path, from / on";
    if (!no && r->db && k > 1 && p[k - 1] == '*') no = "a table is named in one file, or in * for every file";
    if (!no && (strstr(p, "/../") || strstr(p, "/./") || strstr(p, "//") || (k > 2 && !strcmp(p + k - 3, "/..")))) no = "a path without .. and .";
    r->file = p;
    return no ? vu_fail(err, errlen, VU_E_ARG, "permissions, '%.200s': %s", p, no) : VU_OK;
}
/* the next one. 1: *r (rg_rule_free, also after an error), 0: there is none, < 0 */
static int rg_rule(const char **at, RgRule *r, char *err, size_t errlen) {
    const char *s = *at; int rc = VU_OK, words = 0; memset(r, 0, sizeof *r); s += strspn(s, " ;"); if (!*s) { *at = s; return 0; }
    while (*(s += strspn(s, ", ")) && *s != ';') {
        const size_t n = strcspn(s, ", ;\""); uint32_t b = n == 3 && !strncasecmp(s, "all", 3) ? RG_ALL : n == 5 && !strncasecmp(s, "users", 5) ? RG_USERS : 0;      /* all: as in GRANT, without grant itself */
        if (n == 2 && !strncasecmp(s, "on", 2)) {
            WJBuf o = {0}; s += 2; s += strspn(s, " ");
            if (*s == '"') { for (s++; *s && (*s != '"' || s[1] == '"'); s++) { wjb_put(&o, s, 1); s += *s == '"'; } if (*s) s++; else rc = vu_fail(err, errlen, VU_E_ARG, "permissions: a \" is missing"); }
            else { size_t m = strcspn(s, ";"); const size_t all = m; while (m && s[m - 1] == ' ') m--; wjb_put(&o, s, m); s += all; }
            if (!rc) rc = rg_rule_file(o.n ? (const char *)o.p : "", (size_t)o.n, r, err, errlen);
            free(o.p); s += strspn(s, " ");
            if (!rc && *s && *s != ';') rc = vu_fail(err, errlen, VU_E_ARG, "permissions: behind a file comes ; or nothing");
            break;
        }
        for (int k = 0; k < 9; k++) if (n == strlen(rg_word[k]) && !strncasecmp(s, rg_word[k], n)) b = 1u << k;
        if (!b) { rc = vu_fail(err, errlen, VU_E_ARG, "'%.*s' is no right: they are select, insert, update, delete, create, alter, drop, execute, grant, all, and users", (int)(n < 60 ? n : 60), s); break; }
        r->bits |= b; s += n; words = 1;
    }
    if (!rc && !words) rc = vu_fail(err, errlen, VU_E_ARG, "permissions: which rights?");
    if (!rc && r->file && r->bits & RG_USERS) rc = vu_fail(err, errlen, VU_E_ARG, "permissions: users stands without a file");
    *at = s; return rc ? rc : 1;
}
static void rg_rule_say(const RgRule *r, WJBuf *o) {
    if (o->n) vu_s(o, "; ");
    rg_bits(r->bits, o); if (r->bits & RG_USERS) vu_s(o, r->bits & ~(uint32_t)RG_USERS ? ", users" : "users");
    if (!r->file) return;
    vu_s(o, " on \""); for (const char *p = r->file; *p; p++) { if (*p == '"') vu_s(o, "\""); wjb_put(o, p, 1); }
    for (int k = 0; k < 2; k++) { const char *p = k ? r->tab : r->db; if (p) vu_s(o, k ? "." : "#"); for (; p && *p; p++) { if (*p == '"') vu_s(o, "\""); wjb_put(o, p, 1); } }
    vu_s(o, "\"");
}
/* is this rule about that file? folder: the file is a folder, and the question is whether the rule is about anything in it */
static int rg_rule_is(const RgRule *r, const char *path, int folder) {
    if (!r->file || !strcmp(r->file, "*")) return 1;
    const size_t n = strlen(r->file), m = strlen(path);
    if (n > 1 && !strcmp(r->file + n - 2, "/*") && (!strncmp(r->file, path, n - 1) || (folder && m == n - 2 && !strncmp(r->file, path, m)))) return 1;
    return folder ? !strncmp(r->file, path, m) && r->file[m] == '/' : !strcmp(r->file, path);
}
static int rg_rule_all(const RgRule *r, const char *path) {            /* a folder: is the rule about everything in it, and not only about something? */
    const size_t n = r->file ? strlen(r->file) : 0, m = strlen(path);
    return !r->file || !strcmp(r->file, "*") || (n > 1 && !strcmp(r->file + n - 2, "/*") && (!strncmp(r->file, path, n - 1) || (m == n - 2 && !strncmp(r->file, path, m))));
}
/* all rights that the text gives on anything of this file or folder; *whole: those on all of it */
static uint32_t rg_text_on(const char *text, const char *path, int folder, uint32_t *whole) {
    RgRule r; char e[300]; uint32_t any = 0; int k; if (whole) *whole = 0;
    while ((k = rg_rule(&text, &r, e, sizeof e)) > 0) { if (rg_rule_is(&r, path, folder)) { any |= r.bits; if (whole && !r.db && (!folder || rg_rule_all(&r, path))) *whole |= r.bits; } rg_rule_free(&r); }
    rg_rule_free(&r); return k < 0 ? (whole ? *whole = 0 : 0) : any & (RG_ALL | RG_GRANT);
}
static void rg_cap_name(RgCap *c, const char *name) { free(c->name); c->name = v9_strdup(name); }      /* before anybody else holds it */
static const char *rg_cap_who(const Vdb *d) { return d->cap ? d->cap->name : NULL; }
static RgCap *rg_cap_hold(RgCap *c) { if (c) __atomic_add_fetch(&c->refs, 1, __ATOMIC_RELAXED); return c; }
static void rg_cap_drop(RgCap *c) {
    if (!c || __atomic_sub_fetch(&c->refs, 1, __ATOMIC_ACQ_REL)) return;
    for (uint32_t k = 0; k < c->n; k++) { free(c->t[k].db); free(c->t[k].tab); }
    free(c->t); free(c->name); free(c);
}
static int rg_cap_make(const char *text, const char *path, RgCap **out, char *err, size_t errlen) {
    RgCap *c = (RgCap *)edit_xcalloc(sizeof *c); RgRule r; int k; char *p = vu_dup(path, strlen(path)); rg_strokes(p); c->refs = 1; *out = NULL;
    while ((k = rg_rule(&text, &r, err, errlen)) > 0) {
        r.bits &= RG_ALL | RG_GRANT;
        if (r.bits && rg_rule_is(&r, p, 0)) {
            c->any |= r.bits;
            if (!r.db) c->all |= r.bits;
            else { c->t = conv_xrealloc(c->t, ((size_t)c->n + 1) * sizeof *c->t); c->t[c->n].db = r.db; c->t[c->n].tab = r.tab; c->t[c->n++].bits = r.bits; r.db = r.tab = NULL; }
        }
        rg_rule_free(&r);
    }
    rg_rule_free(&r); free(p);
    if (k < 0) { rg_cap_drop(c); return k; }
    *out = c; return VU_OK;
}
/* the upper limit of a handle there, with RG_ANY. It comes before all else, also for who owns the file; what a .qvcol forbids stays forbidden beside it. need: nothing more has to be found out */
static uint32_t rg_limit(Vdb *d, const char *db, const char *tab, uint32_t need) {
    const RgCap *c = d->cap; char e[300]; uint32_t a, b, x, y;
    if (!c) return RG_ALL | RG_GRANT | RG_ANY;
    uint32_t have = c->all | (c->any ? (uint32_t)RG_ANY : 0);
    if (!c->n || !db || (need && (have & need) == need) || rg_number(d, db, tab, &a, &b, e, sizeof e) || a == VR_NONE) return have;
    for (uint32_t k = 0; k < c->n; k++) {
        if (c->t[k].tab && (!tab || b == VR_NONE)) continue;
        if (!rg_number(d, c->t[k].db, c->t[k].tab, &x, &y, e, sizeof e) && x == a && (!c->t[k].tab || y == b)) have |= c->t[k].bits;
    }
    return have;
}
/* may it? need: all of these; 0: only *have is wanted. RG_ANY: any right in this file is enough. have (or NULL): what it has */
static int rg_ask(Vdb *d, const char *user, const char *db, const char *tab, const char *fn, int how, uint32_t need, uint32_t *have, char *err, size_t errlen) {
    if (have) *have = RG_ALL | RG_GRANT;
    if (d->sys) return VU_OK;
    const uint32_t most = rg_limit(d, db, tab, need);
    if (have) *have &= most;
    if (need & ~most) {
        WJBuf o = {0}; const uint32_t no = need & ~most & (RG_ALL | RG_GRANT); if (no) rg_bits(no, &o); else vu_s(&o, "use this file"); wjb_put(&o, "", 1);
        vu_fail(err, errlen, VU_E_PERM, "this user has no right to %s%s%s%s", (const char *)o.p, no && tab ? " '" : "", no && tab ? tab : "", no && tab ? "'" : ""); free(o.p); return VU_E_PERM;
    }
    if (d->as) return VU_OK;                                          /* a program: what its maker may do in this file was asked when it was made */
    if ((!d->ident && !d->user && !user && !d->no_files && rg_owner(d))) return VU_OK;
    QvCache *c; uint32_t a, b, got; const char *name; int rc = qv_look(d, &c, err, errlen); if (rc) return rc;
    const int mode = c->have ? rg_mode(&c->f) : RG_OFF; const RgWho w = rg_who(d, user);
    if (rg_name(&c->f, mode, &w, &name)) return VU_OK;
    if ((rc = rg_number(d, db, tab, &a, &b, err, errlen))) return rc;
    got = tab && b == VR_NONE ? rg_have(&c->f, name, a, VR_NONE, NULL, 0) : rg_have(&c->f, name, a, b, fn, how);
    if (have) *have = got & most;
    if ((got & need) == need) return VU_OK;
    WJBuf o = {0}; if (need & RG_ANY) vu_s(&o, "use"); else rg_bits(need & ~got, &o); wjb_put(&o, "", 1);
    if (name) vu_fail(err, errlen, VU_E_PERM, "%s has no right to %s %s%s%s%s", name, (const char *)o.p, tab ? "'" : fn ? "'" : db ? "in database '" : "in this file", tab ? tab : fn ? fn : db ? db : "", tab || fn || db ? "'" : "", "");
    else vu_fail(err, errlen, VU_E_PERM, "no right to %s %s%s%s: %s", (const char *)o.p, tab ? "'" : fn ? "'" : db ? "in database '" : "in this file", tab ? tab : fn ? fn : db ? db : "", tab || fn || db ? "'" : "", mode == RG_PASSWORDS ? "LOGIN says who it is" : "this account or key is no user of this file");
    free(o.p);
    return VU_E_PERM;
}
static int rg_need(Vdb *d, const char *db, const char *tab, uint32_t need, char *err, size_t errlen) { return rg_ask(d, NULL, db, tab, NULL, 0, need, NULL, err, errlen); }
static int rg_keys(Vdb *d, const char *user, const char *db, uint32_t need, char *err, size_t errlen) { return rg_ask(d, user, db, "keys", NULL, 0, need, NULL, err, errlen); }
static int rg_run(Vdb *d, const char *name, int kind, char *err, size_t errlen) { return rg_ask(d, NULL, d->use, NULL, name, kind == QV_FUNCTION ? 'f' : 'p', RG_EXECUTE, NULL, err, errlen); }
/* only the limit of a handle (Vdb.cap) hides names. Who has fewer rights by the .qvcol of the file is told that they are missing */
static int rg_sees(Vdb *d, const char *db, const char *tab) { if (d->sys || !d->cap) return 1; const int code = vt_code; const uint32_t have = rg_limit(d, db, tab, 0); vt_code = code; return (have & RG_SEES) != 0; }
static int rg_sees_all(Vdb *d) { return rg_sees(d, NULL, NULL); }
static int rg_shown(Vdb *d, const char *tab, char *err, size_t errlen) {
    if (!tab || !d->use || rg_sees_all(d) || rg_sees(d, d->use, tab)) return VU_OK;
    return vu_fail(err, errlen, VU_E_NOTFOUND, "no table '%s' in database '%s'", tab, d->use);
}
static uint32_t rg_ops(const W5Op *ops, uint32_t n) { uint32_t b = 0; for (uint32_t k = 0; k < n; k++) b |= ops[k].op == W5OP_APPEND ? RG_INSERT : ops[k].op == W5OP_DELETE ? RG_DELETE : ops[k].op == W5OP_UPSERT ? RG_INSERT | RG_UPDATE : RG_UPDATE; return b; }

/* ---- passwords: "m t p salt hash", Argon2id */
static int rg_hash(const char *pw, uint32_t m, uint32_t t, uint32_t p, const uint8_t salt[16], uint8_t out[32]) { return vsl_argon2id_hash_raw(t, m, p, pw, strlen(pw), salt, 16, out, 32); }
static int rg_unhex(const char *s, uint8_t *o, int n) { for (int k = 0; k < n; k++) { unsigned v; if (!isxdigit((uint8_t)s[2 * k]) || !isxdigit((uint8_t)s[2 * k + 1]) || sscanf(s + 2 * k, "%2x", &v) != 1) return -1; o[k] = (uint8_t)v; } return s[2 * n] ? -1 : 0; }
static int rg_secret(const char *pw, WJBuf *o, char *err, size_t errlen) {
    uint8_t salt[16], h[32]; char a[33], b[65];
    if (strlen(pw) < 8) return vu_fail(err, errlen, VU_E_ARG, "a password has at least 8 characters");
    if (v9_random_bytes(salt, 16)) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if (rg_hash(pw, 19456, 2, 1, salt, h)) return vu_fail(err, errlen, VU_E_LIMIT, "no memory for the password");
    qv_hex(salt, 16, a); qv_hex(h, 32, b); vu_f(o, "password 19456 2 1 %s %s\n", a, b);
    return VU_OK;
}
static int rg_right(const char *text, const char *pw) {              /* text NULL: nobody of this name; it takes as long */
    const char *s; size_t n; unsigned m = 19456, t = 2, p = 1; char a[40] = "", b[80] = ""; uint8_t salt[16] = {0}, h[32] = {0}, is[32]; int ok = 0, no = 0;
    while (text && rg_next(&text, &s, &n)) if (rg_is(s, n, "password", NULL) && n < 200) { char z[200]; memcpy(z, s, n); z[n] = 0; ok = sscanf(z + 9, "%u %u %u %39s %79s", &m, &t, &p, a, b) == 5 && m >= 8 && m <= 1u << 20 && t && t <= 64 && p && p <= 16 && !rg_unhex(a, salt, 16) && !rg_unhex(b, h, 32); break; }
    if (!ok) { m = 19456; t = 2; p = 1; }
    if (rg_hash(pw, m, t, p, salt, is)) return 0;
    for (int k = 0; k < 32; k++) no |= is[k] ^ h[k];
    return ok && !no;
}
static int rg_login(Vdb *d, const char *name, const char *pw, char *err, size_t errlen) {
    QvCache *c; int rc = qv_look(d, &c, err, errlen); if (rc) return rc;
    if (!c->have || rg_mode(&c->f) != RG_PASSWORDS) return vu_fail(err, errlen, VU_E_ARG, "this file knows no logins: SET RIGHTS passwords switches them on");
    const QvObj *x = qv_find(&c->f, QV_USER, VR_NONE, name);
    return rg_right(x ? x->text : NULL, pw) ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "wrong name or password");
}

static int rg_logins(Vdb *d) { QvCache *c; char e[300]; const int yes = !qv_look(d, &c, e, sizeof e) && c->have && rg_mode(&c->f) == RG_PASSWORDS; vt_code = 0; return yes; }

/* ---- the commands */
static int rg_about(Sq *q) {
    if (sq_is(q, "grant") || sq_is(q, "revoke") || sq_is(q, "login") || sq_is(q, "logout")) return 1;
    const int show = sq_is(q, "show"), set = sq_is(q, "set"); if (!show && !set && !sq_is(q, "create") && !sq_is(q, "drop") && !sq_is(q, "alter")) return 0;
    sq_next(q);
    if (set) return sq_is(q, "rights");
    if (show) return sq_is(q, "rights") || sq_is(q, "grants") || sq_is(q, "users") || sq_is(q, "roles");
    return sq_is(q, "user") || sq_is(q, "role");
}
static int rg_save(Vdb *d, int kind, const char *name, const char *text, int replace, char *err, size_t errlen) {
    QvObj o; memset(&o, 0, sizeof o); o.kind = (uint8_t)kind; o.db = o.tab = VR_NONE; o.name = (char *)(uintptr_t)name; o.nname = (uint32_t)strlen(name); o.head = (char *)(uintptr_t)"{}"; o.nhead = 2; o.text = (char *)(uintptr_t)text; o.ntext = (uint32_t)strlen(text);
    return qv_change(d, &o, NULL, replace, -1, err, errlen);
}
static int rg_good(QRun *r, const char *n) { for (const char *p = n; *p; p++) if ((uint8_t)*p < 32) return QR_NO(VU_E_ARG, "a name of a user cannot have control characters"); return strlen(n) > 200 ? QR_NO(VU_E_LIMIT, "a name of a user has at most 200 bytes") : !strcasecmp(n, "public") ? QR_NO(VU_E_ARG, "PUBLIC stands for everybody") : VU_OK; }
/* one change of what somebody has been given: the lines of the same object come together */
static int rg_give(Vdb *d, const char *who, const char *key, const char *fn, uint32_t bits, int take, char *err, size_t errlen) {      /* key: "<database> <table>" */
    QvCache *c; int rc = qv_may_run(d, &c, err, errlen); if (rc) return rc;
    const QvObj *x = c->have ? qv_find(&c->f, QV_GRANT, VR_NONE, who) : NULL; WJBuf o = {0}; const char *s; size_t n; const size_t nk = strlen(key), nf = fn ? strlen(fn) : 0; uint32_t had = 0;
    for (const char *p = x ? x->text : ""; rg_next(&p, &s, &n);) {
        unsigned b = 0; int at = 0;
        if (n > nk && !memcmp(s, key, nk) && s[nk] == ' ' && sscanf(s + nk, "%u%n", &b, &at) == 1 && (fn ? n == nk + (size_t)at + 1 + nf && !strncasecmp(s + nk + at + 1, fn, nf) : n == nk + (size_t)at)) { had |= b; continue; }
        wjb_put(&o, s, n); vu_s(&o, "\n");
    }
    const uint32_t now = take ? had & ~bits : had | bits;
    if (now) { vu_f(&o, "%s %u", key, now); if (fn) vu_f(&o, " %s", fn); vu_s(&o, "\n"); }
    wjb_put(&o, "", 1);
    if (now == had) rc = VU_OK;
    else if (o.n > 1) rc = rg_save(d, QV_GRANT, who, (const char *)o.p, 1, err, errlen);
    else { QvObj z; memset(&z, 0, sizeof z); z.kind = QV_GRANT; z.db = z.tab = VR_NONE; z.name = (char *)(uintptr_t)who; rc = qv_change(d, NULL, &z, 0, -1, err, errlen); }
    free(o.p);
    return rc;
}
/* a line comes to a user or a role, or goes */
static int rg_role(Vdb *d, const char *who, const char *role, int take, char *err, size_t errlen) {
    QvCache *c; int rc = qv_may_run(d, &c, err, errlen); if (rc) return rc;
    const QvObj *x = c->have ? rg_grantee(&c->f, who) : NULL; if (!x) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no user or role '%s'", who);
    if (!take && !qv_find(&c->f, QV_ROLE, VR_NONE, role)) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no role '%s'", role);
    if (rg_has(x->text, "role", role) != take) return VU_OK;
    WJBuf o = {0}; const int kind = x->kind; char *name = v9_strdup(x->name); rg_without(x->text, "role", role, &o); if (!take) vu_f(&o, "role %s\n", role); wjb_put(&o, "", 1);
    rc = rg_save(d, kind, name, (const char *)o.p, 1, err, errlen); free(o.p); free(name);
    return rc;
}
static int rg_drop(Vdb *d, int kind, const char *name, int may, char *err, size_t errlen) {
    QvCache *c; int rc = qv_may_run(d, &c, err, errlen); if (rc) return rc;
    if (!c->have || !qv_find(&c->f, kind, VR_NONE, name)) return may ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s '%s'", qv_kind[kind], name);
    QvObj z; memset(&z, 0, sizeof z); z.db = z.tab = VR_NONE; z.name = (char *)(uintptr_t)name; z.kind = QV_GRANT;      /* first what it was given: a new one of this name begins with nothing */
    if (qv_find(&c->f, QV_GRANT, VR_NONE, name) && (rc = qv_change(d, NULL, &z, 0, -1, err, errlen))) return rc;
    while (kind == QV_ROLE && !(rc = qv_may_run(d, &c, err, errlen))) {
        const char *in = NULL; for (uint32_t k = 0; k < c->f.n && !in; k++) if ((c->f.o[k].kind == QV_USER || c->f.o[k].kind == QV_ROLE) && rg_has(c->f.o[k].text, "role", name)) in = c->f.o[k].name;
        if (!in) break;
        char *w = v9_strdup(in); rc = rg_role(d, w, name, 1, err, errlen); free(w); if (rc) break;
    }
    z.kind = (uint8_t)kind;
    return rc ? rc : qv_change(d, NULL, &z, 0, -1, err, errlen);
}
static char *rg_dbname(Vdb *d, uint32_t no) { char e[300], *n = NULL; VReg *r = d->in ? d->was : vd_look(d, e, sizeof e); if (!r) return NULL; VrDb *b = vr_find_db_no(r, no); if (b && !vr_db_in(r, b, e, sizeof e)) n = v9_strdup(b->name); if (!d->in) vr_free(r); vt_code = 0; return n; }
static int rg_heads(QRun *r, VdbResult *s, uint32_t n, const char *const *nm) { if (s->ncol) return VU_OK; const char **z = (const char **)qr_get(r, n * sizeof *z); if (!z) return QR_BIG(); memcpy(z, nm, n * sizeof *z); s->name = z; s->ncol = s->rows.w = n; return VU_OK; }
/* what it is called: the name of a user, else "account 1000" or "key .." */
static void rg_me(Vdb *d, WJBuf *o) {
    QvCache *c; char e[300], a[300]; const char *name = NULL; const RgWho w = rg_who(d, NULL);
    if (!qv_look(d, &c, e, sizeof e) && c->have) rg_name(&c->f, rg_mode(&c->f), &w, &name);
    vt_code = 0;
    if (name) vu_s(o, name);
    else if (d->ident) { const char *k = strchr(d->ident, ':'); wjb_put(o, d->ident, (uint64_t)(k - d->ident)); vu_f(o, " %s", k + 1); }
    else if (d->no_files && !rg_page(d)) vu_s(o, "unknown");
    else { rg_account(a, sizeof a); vu_f(o, "account %s", a); }
}
static int rg_show(QRun *r, int what, const char *only, VdbResult *s) {      /* what: 'r' rights, 'g' grants, 'u' users, 'o' roles */
    static const char *const nr[] = {"rights", "user"}, *const ng[] = {"name", "on", "object", "rights"}, *const nu[] = {"name", "known_by", "roles"}; Vdb *d = r->d; QvCache *c; int rc = qv_look(d, &c, r->err, r->errlen); if (rc) return rc;
    const int mode = c->have ? rg_mode(&c->f) : RG_OFF;
    if (what == 'r') { WJBuf o = {0}; rg_me(d, &o); wjb_put(&o, "", 1); const XVal v[] = {pg_txt(mode == RG_ODD ? "not known here" : rg_modes[mode]), pg_txt((const char *)o.p)}; rc = pg_cells(r, s, 2, nr, v); free(o.p); return rc; }
    const RgWho w = rg_who(d, NULL); const char *me; char e[300]; const int all = (rg_name(&c->f, mode, &w, &me) && (rg_limit(d, NULL, NULL, RG_GRANT) & RG_GRANT)) || !rg_need(d, NULL, NULL, RG_GRANT, e, sizeof e); vt_code = 0;
    const char **own = NULL; uint32_t nown = 0;                      /* without the right to grant: what counts for oneself, also through roles and PUBLIC */
    if (!all && what == 'g' && c->have) { const char **set = rg_circle(&c->f, me, &nown); own = (const char **)xm_get(r->mem, nown * sizeof *own); if (own) for (uint32_t k = 0; k < nown; k++) if (!(own[k] = qp_dup_mem(r->mem, set[k]))) own = NULL; free(set); if (!own) return QR_BIG(); }
    if (!all && (what != 'g' || (only && !rg_among(own, nown, only)))) return QR_NO(VU_E_PERM, "only who has the right to grant sees this; SHOW GRANTS shows the own rights");
    if (only && strcasecmp(only, "public") && (!c->have || !rg_grantee(&c->f, only))) return QR_NO(VU_E_NOTFOUND, "there is no user or role '%s'", only);
    const char *t; size_t n; if (only) only = qp_dup_mem(r->mem, only);
    for (uint32_t k = 0; c->have && k < c->f.n && !rc; k++) {
        const QvObj *x = &c->f.o[k]; const char *p = x->text; if ((only && strcasecmp(only, x->name)) || (own && !rg_among(own, nown, x->name))) continue;
        if (what == 'g' && x->kind == QV_GRANT) while (!rc && rg_next(&p, &t, &n)) {
            char a[16], b[16], *z = NULL, *y = NULL; unsigned bits; int at = 0; WJBuf o = {0}, ob = {0}; if (sscanf(t, "%15s %15s %u%n", a, b, &bits, &at) != 3) continue;
            const uint32_t no = (uint32_t)strtoul(a, NULL, 10); const int odd = *b == 'f' || *b == 'p', tab = !odd && *b != '-';
            if (*a != '-') z = rg_dbname(d, no);
            if (z && tab) y = tg_name(d, no, (uint32_t)strtoul(b, NULL, 10));
            if ((*a == '-' || z) && (!tab || y)) {                    /* what is gone has no line */
                if (*a != '-') vu_s(&ob, z);
                if (y) vu_f(&ob, ".%s", y);
                if (odd && n > (size_t)at) { vu_s(&ob, "."); wjb_put(&ob, t + at + 1, n - (size_t)at - 1); }
                wjb_put(&ob, "", 1); rg_bits(bits, &o); wjb_put(&o, "", 1);
                const XVal v[] = {pg_txt(x->name), pg_txt(*a == '-' ? "all" : *b == 'f' ? "function" : *b == 'p' ? "procedure" : tab ? "table" : "database"), *a == '-' ? xv_null() : pg_txt((const char *)ob.p), pg_txt((const char *)o.p)}; rc = pg_cells(r, s, 4, ng, v);
            }
            free(z); free(y); free(o.p); free(ob.p);
        }
        if ((what == 'u' && x->kind == QV_USER) || (what == 'o' && x->kind == QV_ROLE)) {
            WJBuf by = {0}, ro = {0};
            while (rg_next(&p, &t, &n)) { const int role = rg_is(t, n, "role", NULL); WJBuf *o = role ? &ro : &by; if (o->n) vu_s(o, ", "); if (role) wjb_put(o, t + 5, n - 5); else if (rg_is(t, n, "password", NULL)) vu_s(o, "password"); else wjb_put(o, t, n); }
            wjb_put(&by, "", 1); wjb_put(&ro, "", 1); const XVal v[] = {pg_txt(x->name), pg_txt((const char *)by.p), pg_txt((const char *)ro.p)}; rc = pg_cells(r, s, 3, nu, v); free(by.p); free(ro.p);
        }
    }
    return rc ? rc : what == 'g' ? rg_heads(r, s, 4, ng) : rg_heads(r, s, 3, nu);
}
static int rg_command(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, VdbResult *s) {
    Vdb *d = r->d; char *err = r->err; const size_t errlen = r->errlen; Qp own, *p = &own; Sq *q = &p->q; memset(p, 0, sizeof own); cv_mem(&p->in, text, n); q->in = &p->in; q->kind = SQ_VCOL; q->max = n + 1; q->err = err; q->errlen = errlen; p->mem = r->mem;
    enum { MAKE = 1, CHANGE, DROP, GIVE, TAKE, SET, SHOW, LOGIN, LOGOUT }; int what = 0, kind = 0, may = 0, on = 0, mode = -1, show = 0, rc; uint32_t bits = 0; const char *name = NULL, *pw = NULL, *acc = NULL, *obj = NULL; const char **key = NULL, **who = NULL, **role = NULL; uint32_t nkey = 0, nwho = 0, nrole = 0;
    do sq_next(q); while (sq_is(q, ";"));
    what = sq_is(q, "create") ? MAKE : sq_is(q, "alter") ? CHANGE : sq_is(q, "drop") ? DROP : sq_is(q, "grant") ? GIVE : sq_is(q, "revoke") ? TAKE : sq_is(q, "set") ? SET : sq_is(q, "show") ? SHOW : sq_is(q, "login") ? LOGIN : LOGOUT;
    if (what <= DROP) {
        sq_next(q); kind = sq_is(q, "user") ? QV_USER : QV_ROLE; if (what == DROP) may = qp_if(p, 0);
        if ((name = qp_name(p)) && kind == QV_USER && what != DROP) for (;;) {
            if (sq_take(q, "account")) { if (!(acc = qp_text(p))) break; }
            else if (sq_take(q, "password")) { if (!(pw = qp_text(p))) break; }
            else if (sq_take(q, "key")) { if (qp_more(p, &key, nkey, sizeof *key) || !(key[nkey] = qp_text(p))) break; nkey++; }
            else break;
        }
        if (name && !q->bad && what == CHANGE && (kind == QV_ROLE || !(acc || pw || nkey))) QP_NO("ALTER USER name ACCOUNT '..', KEY '..' or PASSWORD '..'");
    } else if (what == GIVE || what == TAKE) {
        do {
            int hit = 0; sq_next(q); for (int k = 0; k < 9; k++) if (sq_is(q, rg_word[k])) { bits |= 1u << k; hit = 1; }
            if (sq_is(q, "all")) { sq_take(q, "privileges"); bits |= RG_ALL; hit = 1; }
            if (hit) { on = 1; continue; }
            q->back = 1; if (!(name = qp_name(p)) || qp_more(p, &role, nrole, sizeof *role)) break;
            role[nrole++] = name;
        } while (sq_take(q, ","));
        if (!q->bad && nrole && !on && sq_take(q, "on")) on = 1;
        if (!q->bad && on && nrole) QP_NO("'%s' is no right: they are select, insert, update, delete, create, alter, drop, execute, grant, and all", role[0]);
        if (!q->bad && on && !qp_want(p, "on")) {
            if (sq_take(q, "*")) on = '*';
            else if (sq_take(q, "database")) { on = 'd'; obj = qp_name(p); }
            else if (sq_take(q, "function")) { on = 'f'; obj = qp_name(p); }
            else if (sq_take(q, "procedure")) { on = 'p'; obj = qp_name(p); }
            else { on = 't'; sq_take(q, "table"); obj = qp_tab(p); }
        }
        if (!q->bad && !qp_want(p, what == GIVE ? "to" : "from")) do { if (qp_more(p, &who, nwho, sizeof *who) || !(who[nwho] = qp_name(p))) break; nwho++; } while (sq_take(q, ","));
    } else if (what == SET) {
        sq_next(q); if (!sq_take(q, "=")) sq_take(q, "to");
        sq_next(q); for (int k = 0; k < 4; k++) if (q->t != SQ_END && !strcasecmp((const char *)q->s.p, rg_modes[k])) mode = k;
        if (mode < 0) QP_NO("SET RIGHTS off, accounts, network or passwords, not '%.60s'", qp_here(p));
        if (mode == RG_PASSWORDS && sq_take(q, "as") && (name = qp_name(p)) && !qp_want(p, "password")) pw = qp_text(p);
    } else if (what == SHOW) { sq_next(q); show = sq_is(q, "rights") ? 'r' : sq_is(q, "grants") ? 'g' : sq_is(q, "users") ? 'u' : 'o'; if (show == 'g' && sq_take(q, "for")) name = qp_name(p); }
    else if (what == LOGIN) { if ((name = qp_name(p)) && !qp_want(p, "password")) pw = qp_text(p); }
    if (!q->bad) *used = pg_end(p, alone);
    rc = q->bad; if (q->s.p) memset(q->s.p, 0, (size_t)q->s.n); free(q->s.p); cv_close(&p->in); if (rc) return rc;
    if (what == SHOW) return rg_show(r, show, name, s);
    if (d->frame) return QR_NO(VU_E_UNSUPPORTED, "a program cannot change rights, and not log in");
    if (what == LOGIN) return vdb_login(d, name, pw, err, errlen);
    if (what == LOGOUT) return vdb_login(d, NULL, NULL, err, errlen);
    if (d->in) return QR_NO(VU_E_UNSUPPORTED, "rights are not changed inside a transaction");
    QvCache *c;
    if (what == SET) {
        if ((rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen)) || (rc = qv_look(d, &c, err, errlen))) return rc;
        const RgWho w = rg_who(d, NULL); const char *me; QvFile none; memset(&none, 0, sizeof none); const QvFile *f = c->have ? &c->f : &none;
        if (name) {                                                  /* over the network nobody is logged in yet: whoever switches it on says here who they will be, and is that from then on */
            const QvObj *x = qv_find(f, QV_USER, VR_NONE, name);
            if (!rg_right(x ? x->text : NULL, pw)) return QR_NO(VU_E_PERM, "wrong name or password");
            if (!(rg_have(f, x->name, VR_NONE, VR_NONE, NULL, 0) & RG_GRANT)) return QR_NO(VU_E_ARG, "'%s' could not switch it off again: first GRANT grant ON * TO that user", name);
            char *who = v9_strdup(x->name);
            if ((rc = rg_save(d, QV_SETTING, "rights", rg_modes[mode], 1, err, errlen))) { free(who); return rc; }
            free(d->user); d->user = who;
            return VU_OK;
        }
        if (!rg_name(f, mode, &w, &me) && !(rg_have(f, me, VR_NONE, VR_NONE, NULL, 0) & RG_GRANT)) return QR_NO(VU_E_ARG, mode == RG_PASSWORDS ? "then you could not switch it off again: SET RIGHTS passwords AS name PASSWORD '..' names a user who has the right to grant on *, or first GRANT grant ON * TO a user that stands for you" : "then you could not switch it off again: first GRANT grant ON * TO a user that stands for you");
        return rg_save(d, QV_SETTING, "rights", rg_modes[mode], 1, err, errlen);
    }
    if (what <= DROP) {
        if ((rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen)) || (rc = rg_good(r, name))) return rc;
        if (what == DROP) return rg_drop(d, kind, name, may, err, errlen);
        if ((rc = qv_may_run(d, &c, err, errlen))) return rc;
        const QvObj *x = c->have ? rg_grantee(&c->f, name) : NULL; if (what == MAKE && x) return QR_NO(VU_E_EXISTS, "there is a %s '%s' already", qv_kind[x->kind], x->name);
        if (what == CHANGE && (!x || x->kind != QV_USER)) return QR_NO(VU_E_NOTFOUND, "there is no user '%s'", name);
        const char *twice = NULL; for (uint32_t k = 0; k <= nkey && c->have && !twice; k++) { const char *v = k < nkey ? key[k] : acc; if (v && (twice = rg_by(&c->f, k < nkey ? "key" : "account", v)) && !strcasecmp(twice, name)) twice = NULL; }
        if (twice) return QR_NO(VU_E_EXISTS, "this account or key belongs to user '%s' already", twice);
        for (uint32_t k = 0; k <= nkey; k++) { const char *v = k < nkey ? key[k] : acc; if (v && (!*v || strpbrk(v, "\r\n") || strlen(v) > 200)) return QR_NO(VU_E_ARG, "this is no account and no key"); }
        WJBuf o = {0}, b = {0}; if (x) { rg_without(x->text, acc ? "account" : "\x01", NULL, &o); wjb_put(&o, "", 1); rg_without((const char *)o.p, pw ? "password" : "\x01", NULL, &b); wjb_put(&b, "", 1); o.n = 0; rg_without((const char *)b.p, nkey ? "key" : "\x01", NULL, &o); }
        if (acc) vu_f(&o, "account %s\n", acc);
        for (uint32_t k = 0; k < nkey; k++) vu_f(&o, "key %s\n", key[k]);
        if (pw) rc = rg_secret(pw, &o, err, errlen);
        wjb_put(&o, "", 1); if (!rc) rc = rg_save(d, kind, name, (const char *)o.p, what == CHANGE, err, errlen);
        free(o.p); free(b.p);
        return rc;
    }
    if (nrole) {                                                      /* GRANT role TO user */
        if ((rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen))) return rc;
        for (uint32_t k = 0; k < nwho; k++) for (uint32_t z = 0; z < nrole; z++) if ((rc = rg_role(d, who[k], role[z], what == TAKE, err, errlen))) return rc;
        return VU_OK;
    }
    char place[40]; const char *db = NULL, *fn = NULL, *tab = NULL; uint32_t a, b, have;
    if (on != '*') {
        db = on == 'd' ? obj : d->use; if (on == 'f' || on == 'p') fn = obj;
        if (on == 't') { tab = obj; const char *dot = strchr(obj, '.'); if (dot) { db = qp_dup_mem(r->mem, obj); if (!db) return QR_BIG(); ((char *)(uintptr_t)db)[dot - obj] = 0; tab = dot + 1; if (!strcmp(db, "public")) db = d->use; } }
        if (!db) return QR_NO(VU_E_ARG, "which database?");
    }
    if ((rc = rg_ask(d, NULL, db, tab, fn, on, RG_GRANT, &have, err, errlen))) return rc;
    if (bits & ~have) { WJBuf o = {0}; rg_bits(bits & ~have, &o); wjb_put(&o, "", 1); rc = QR_NO(VU_E_PERM, "who does not have the right to %s cannot give or take it", (const char *)o.p); free(o.p); return rc; }
    if ((rc = rg_number(d, db, tab, &a, &b, err, errlen)) || (rc = qv_may_run(d, &c, err, errlen))) return rc;
    if (db && a == VR_NONE) return QR_NO(VU_E_NOTFOUND, "no database '%s' in this file", db);
    if (tab && b == VR_NONE) return QR_NO(VU_E_NOTFOUND, "no table '%s' in database '%s'", tab, db);
    if (fn && (!c->have || !qv_find(&c->f, on == 'f' ? QV_FUNCTION : QV_PROCEDURE, a, fn)) && what == GIVE) return QR_NO(VU_E_NOTFOUND, "there is no %s '%s'", on == 'f' ? "function" : "procedure", fn);
    if (fn) { if (bits == RG_ALL) bits = RG_EXECUTE; if (bits & ~(uint32_t)(RG_EXECUTE | RG_GRANT)) return QR_NO(VU_E_ARG, "functions and procedures know the rights execute and grant"); }
    if (on == 't' && bits == RG_ALL) bits &= ~(uint32_t)(RG_CREATE | RG_EXECUTE);
    if (on == 't' && bits & (RG_CREATE | RG_EXECUTE)) return QR_NO(VU_E_ARG, "create and execute are rights on a database");
    for (uint32_t k = 0; k < nwho; k++) if (strcasecmp(who[k], "public") && (!c->have || !rg_grantee(&c->f, who[k]))) return QR_NO(VU_E_NOTFOUND, "there is no user or role '%s'", who[k]);
    if (on == '*') strcpy(place, "- -"); else if (fn) snprintf(place, sizeof place, "%u %c", a, on); else if (tab) snprintf(place, sizeof place, "%u %u", a, b); else snprintf(place, sizeof place, "%u -", a);
    for (uint32_t k = 0; k < nwho && !rc; k++) {
        const QvObj *x = (rc = qv_may_run(d, &c, err, errlen)) ? NULL : rg_grantee(&c->f, who[k]); char *name1 = rc ? NULL : v9_strdup(x ? x->name : "public");
        if (!rc) rc = rg_give(d, name1, place, fn, bits, what == TAKE, err, errlen);
        free(name1);
    }
    return rc;
}

/* ---- the calls */
int vdb_as(Vdb *d, const char *who, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (who && strncmp(who, "key:", 4) && strncmp(who, "account:", 8)) return vu_fail(err, errlen, VU_E_ARG, "who is key:FINGERPRINT or account:NUMBER");
    if (d->in) return vu_fail(err, errlen, VU_E_ARG, "not inside a transaction");
    free(d->ident); free(d->user); d->user = NULL; d->ident = who ? v9_strdup(who) : NULL;
    return VU_OK;
}
int vdb_login(Vdb *d, const char *name, const char *password, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (d->in) return vu_fail(err, errlen, VU_E_ARG, "not inside a transaction");
    if (name) { const int rc = password ? rg_login(d, name, password, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "a password is needed"); if (rc) return rc; }
    free(d->user); d->user = name ? v9_strdup(name) : NULL;
    return VU_OK;
}
int vdb_may(Vdb *d, const char *table, uint32_t rights, char *err, size_t errlen) { VD_BEGIN(d); return rg_need(d, d->use, table, rights ? rights : RG_ANY, err, errlen); }
int vdb_whole_file(const char *path, const char *who, char *err, size_t errlen) {
    Vdb *d; VdbOpt o; char e[300]; V9Stat st; char *p; memset(&o, 0, sizeof o); o.read_only = 1;
    if (!path || vt_is(path) || !vr_is(path)) return VU_OK;
    p = qv_path(path); const int no = v9_stat(p, &st) ? errno == ENOENT ? 1 : VU_SYS(p) : 0; free(p); if (no) return no > 0 ? VU_OK : no;
    int rc = vdb_open(path, &o, &d, err, errlen); if (rc) return rc;
    if (!(rc = vdb_as(d, who, err, errlen))) { d->no_files = 1; rc = rg_need(d, NULL, NULL, RG_ALL | RG_GRANT, err, errlen); }
    vdb_close(d, e, sizeof e);
    return rc;
}
