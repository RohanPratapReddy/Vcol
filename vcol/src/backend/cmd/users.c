/* users.c: vcol users, the encrypted file of users (utils/users/ucred.h). Part of cmd.c, after safety.c and live.c */
#include "../utils/users/ucred.h"

/* what opens the file: --key, or its password. again: a new one, typed twice. The names of the options differ from those for the password of a user */
static int c_users_key(const CArgs *a, const char *key, const char *from, const char *ask, int again, VslKey **k) {
    char err[512] = "", *pw = NULL;
    const char *f = c_opt(a, key);
    int rc = CX_OK, r;
    if (c_has(a, from)) { pw = c_password_as(a, from, from, 0, &rc); if (rc) return rc; }
    if (f) {
        r = vsl_key_read(k, c_path(f), pw, err, sizeof err);
        if (r == VU_E_PERM && !pw && (pw = c_hidden("Password of the key: "))) r = vsl_key_read(k, c_path(f), pw, err, sizeof err);
        if (!r && !vsl_key_private(*k)) { vsl_key_free(*k); *k = NULL; rc = c_usage("--%s: the private key NAME.key is needed", key); }
    } else {
        if (!pw && (pw = c_hidden(ask)) && again) {
            char *t = c_hidden("Again: ");
            const int same = t && !strcmp(pw, t);
            c_forget(t);
            if (!same) { c_forget(pw); return c_say(VU_E_ARG, "the two are not the same"); }
        }
        if (!pw || !*pw) { c_forget(pw); return c_say(VU_E_ARG, "the password of the file is needed: from a terminal, or with --%s FILE", from); }
        r = vsl_key_password(k, pw, err, sizeof err);
    }
    c_forget(pw);
    return r ? c_say(r, "%s", err) : rc;
}
/* the password of a user: from --password-file, or typed. *pw NULL with CX_OK: none was asked for */
static int c_users_password(const CArgs *a, int must, int again, char **pw) {
    int rc = CX_OK;
    *pw = NULL;
    if (c_has(a, "password-file")) *pw = c_password(a, 0, &rc);
    else if (must || c_has(a, "password")) {
        char *s = c_hidden("Password of the user: "), *t = s && again ? c_hidden("Again: ") : NULL;
        if (!s || !*s) rc = c_say(VU_E_ARG, "a password is needed: from a terminal, or with --password-file");
        else if (again && (!t || strcmp(s, t))) rc = c_say(VU_E_ARG, "the two are not the same");
        c_forget(t);
        if (rc) c_forget(s); else *pw = s;
    }
    return rc;
}
static void c_wipe(void *p, size_t n) { for (volatile uint8_t *q = (volatile uint8_t *)p; n--;) *q++ = 0; }
/* provider: all of them; provider NAME: one is set, or with --off taken away */
static int c_users_provider(const CArgs *a, VucStore *c) {
    char err[600] = "";
    VucProvider v;
    int r, rc = CX_OK;
    if (a->n < 2) {
        for (uint32_t k = 0; !(r = vuc_provider(c, NULL, k, &v, err, sizeof err)); k++) fprintf(c_file ? c_file : stdout, "%s\t%s\t%s\n", v.name, v.issuer, v.client_id);
        c_wipe(&v, sizeof v);
        return r == VU_E_NOTFOUND ? CX_OK : c_say(r, "%s", err);
    }
    memset(&v, 0, sizeof v);
    const char *name = a->pos[1], *issuer = c_opt(a, "oauth-issuer"), *id = c_opt(a, "client-id"), *f = c_opt(a, "client-secret-file");
    if (c_has(a, "off") ? issuer || id || f : !issuer || !id) return c_usage("vcol users provider NAME --oauth-issuer https://.. --client-id ID [--client-secret-file FILE], or --off");
    if (strlen(name) >= sizeof v.name || (issuer && strlen(issuer) >= sizeof v.issuer) || (id && strlen(id) >= sizeof v.client_id)) return c_usage("this is too long");
    strcpy(v.name, name);
    if (issuer) { strcpy(v.issuer, issuer); strcpy(v.client_id, id); }
    if (f) {
        WJBuf b = {NULL, 0, 0};
        if (!(rc = c_slurp(c_path(f), sizeof v.client_secret - 1, &b))) {
            while (b.n && (b.p[b.n - 1] == '\n' || b.p[b.n - 1] == '\r')) b.n--;
            memcpy(v.client_secret, b.p, (size_t)b.n);
        }
        if (b.p) c_wipe(b.p, (size_t)b.cap);
        free(b.p);
    }
    if (!rc && (r = vuc_provider_set(c, &v, err, sizeof err))) rc = c_say(r, "%s", err);
    c_wipe(&v, sizeof v);
    return rc;
}
static int c_users(CArgs *a) {
    static const char *const what[] = {"init", "list", "add", "set", "remove", "check", "rekey", "path", "provider", "protect", "unprotect"};
    static const char *const keys[] = {"idx", "name", "email", "oauth_issuer", "oauth_subject", "net_key", "password", "permissions", "policies", "status", "must_change", "failed", "locked_until_ms", "created_ms", "changed_ms", "password_ms", "login_ms", NULL};
    enum { INIT, LIST, ADD, SET, REMOVE, CHECK, REKEY, PLACE, PROVIDER, PROTECT, UNPROTECT, N };
    char err[600] = "", fp[65], *pw = NULL;
    VslKey *k = NULL, *next = NULL;
    VucStore *c = NULL;
    VucSet s = {.status = -1, .must_change = -1};
    int w = 0, rc = CX_OK, r = 0;
    int64_t idx = 0;
    while (w < N && strcmp(a->pos[0], what[w])) w++;
    if (w == N) return c_usage("'%s' is none of init, list, add, set, remove, check, rekey, path, provider, protect, unprotect", a->pos[0]);
    const int named = w == ADD || w == SET || w == REMOVE || w == CHECK, file = w == PROTECT || w == UNPROTECT, may = w == LIST || w == PROVIDER;
    if (named || file ? a->n != 2 : a->n > (may ? 2u : 1u)) return c_usage("vcol users %s%s", what[w], file ? " FILE.vcol" : named ? " NAME" : may ? " [NAME]" : "");
    if (w == PLACE) {
        char *p;
        if ((r = vuc_place(&p, err, sizeof err))) return c_say(r, "%s", err);
        fprintf(c_file ? c_file : stdout, "%s\n", p);
        free(p);
        return CX_OK;
    }
    if (w == ADD || w == SET) {
        s.name = w == ADD ? a->pos[1] : c_opt(a, "name"); s.email = c_opt(a, "email"); s.permissions = c_opt(a, "permissions"); s.policies = c_opt(a, "policies");
        s.oauth_issuer = c_opt(a, "oauth-issuer"); s.oauth_subject = c_opt(a, "oauth-subject");
        if (c_opt(a, "net-key")) {                                    /* NAME.pub, or its fingerprint */
            const char *f = c_opt(a, "net-key");
            if (!*f) s.net_key = "";
            else if ((r = vso_who(strlen(f) == 64 ? f : c_path(f), fp, err, sizeof err))) return c_say(r, "%s", err);
            else s.net_key = fp;
        }
        if (c_has(a, "off") && c_has(a, "on")) return c_usage("--on or --off");
        if (c_has(a, "off")) s.status = VUC_OFF; else if (c_has(a, "on")) s.status = VUC_ACTIVE;
        if (c_has(a, "must-change")) s.must_change = 1;
        if (c_has(a, "no-password") && (c_has(a, "password") || c_has(a, "password-file"))) return c_usage("--no-password goes alone");
    }
    if (w == REMOVE && !c_sure("user '%s' goes for good", a->pos[1])) return CX_USAGE;
    if ((rc = c_users_key(a, "key", "master-file", w == INIT ? "New password of the file of users: " : "Password of the file of users: ", w == INIT, &k))) return rc;
    if (w == REKEY && (rc = c_users_key(a, "new-key", "new-master-file", "New password of the file of users: ", 1, &next))) goto out;
    if (w == CHECK) rc = c_users_password(a, 1, 0, &pw);
    else if (w == ADD || w == SET) { if (c_has(a, "no-password")) s.password = ""; else { rc = c_users_password(a, w == ADD && !s.oauth_issuer && !s.net_key, 1, &pw); s.password = pw; } }
    if (rc) goto out;
    if ((r = vuc_open(&c, k, w == INIT ? VUC_CREATE : VUC_OPEN, err, sizeof err))) { rc = c_say(r, "%s%s", err, r == VU_E_NOTFOUND ? " (vcol users init)" : ""); goto out; }
    if ((named && w != ADD && w != CHECK) || (w == LIST && a->n == 2)) {
        idx = vuc_find(c, a->pos[1]);
        if (!idx) { rc = c_say(VU_E_NOTFOUND, "there is no user '%s'", a->pos[1]); goto out; }
    }
    switch (w) {
    case INIT: { char *p; if (!vuc_place(&p, err, sizeof err)) { c_note("%s: encrypted. Without its %s nobody can open it again, also not you", p, c_has(a, "key") ? "key" : "password"); free(p); } break; }
    case LIST: { WJBuf b = {NULL, 0, 0}; r = vuc_list(c, idx, &b, err, sizeof err); if (!r) c_list(c_form(a), &b, NULL, keys); free(b.p); break; }
    case ADD: r = vuc_set(c, 0, &s, &idx, err, sizeof err); if (!r) fprintf(c_file ? c_file : stdout, "%lld\n", (long long)idx); break;
    case SET: r = vuc_set(c, idx, &s, NULL, err, sizeof err); break;
    case PROVIDER: rc = c_users_provider(a, c); break;
    case PROTECT: case UNPROTECT:
        if (!(r = vuc_protect(c, c_path(a->pos[1]), w == PROTECT, err, sizeof err)) && w == PROTECT) c_note("only vcol app opens it now, with this file of users: keep a copy of both (vcol users path). Older bytes of it may still stand in free places of the disk");
        break;
    case REMOVE: r = vuc_remove(c, idx, err, sizeof err); break;
    case CHECK: { int how; r = vuc_login(c, a->pos[1], pw, &idx, &how, err, sizeof err); if (!r) { fprintf(c_file ? c_file : stdout, "%lld\n", (long long)idx); if (how == VUC_IN_CHANGE) c_note("right, but the password has to be changed"); } break; }
    default: r = vuc_rekey(c, next, err, sizeof err); if (!r) c_note("copies of the old file still open with the old one: delete them"); break;
    }
    if (r) rc = c_say(r, "%s", err);
out:
    if (c && (r = vuc_close(c, err, sizeof err)) && !rc) rc = c_say(r, "%s", err);
    vsl_key_free(k); vsl_key_free(next);                              /* after the file: it needs its key to close */
    c_forget(pw);
    return rc;
}
