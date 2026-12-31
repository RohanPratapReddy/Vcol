/* connect.c: part of vcol.c, which includes it behind porting/tools/version/version.c (vp_tests) and before workers/workport.c. See connect.h */
#include "connect.h"
#include "../../../utils/seal/seal.h"
#include "../../../utils/users/ucred.h"
#include "../../../utils/replication/replication.h"
#include "../../../utils/socks/socks.h"
#include "../../../fs/mount/mount.h"
#include "../../../utils/sys/sys.h"
#include "../../../workers/workers.h"

/* ================================================================ what stays open: each has a number */

enum { CN_SEAL = 1, CN_COPY, CN_MOUNT, CN_LEASE, CN_CHANNEL, CN_FAR };
static const char *const cn_names[] = {"", "seal", "replica", "mount", "lease", "channel", "far"};
typedef struct CnHeld { struct CnHeld *next; uint64_t id; int kind; uint32_t users; int gone; void *p; void (*end)(void *p); } CnHeld;
static struct { pthread_mutex_t mu; pthread_cond_t free; CnHeld *all; uint64_t last; int first; } cn = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, NULL, 0, 0};
#ifndef _WIN32
static void cn_forked(void) { pthread_mutex_init(&cn.mu, NULL); pthread_cond_init(&cn.free, NULL); cn.all = NULL; }      /* they belong to the parent, with its threads */
#endif
static uint64_t cn_hold(int kind, void *p, void (*end)(void *p)) {
    CnHeld *h = (CnHeld *)edit_xcalloc(sizeof *h); h->kind = kind; h->p = p; h->end = end;
    pthread_mutex_lock(&cn.mu);
    const int first = !cn.first; cn.first = 1; const uint64_t id = h->id = ++cn.last; h->next = cn.all; cn.all = h;
    pthread_mutex_unlock(&cn.mu);
    if (first) {
#ifndef _WIN32
        pthread_atfork(NULL, NULL, cn_forked);
#endif
        vos_at_end(cn_end);
    }
    return id;
}
static CnHeld *cn_use(int kind, int64_t id, int alone, char *err, size_t errlen) {      /* alone: nobody else uses it meanwhile */
    CnHeld *h;
    pthread_mutex_lock(&cn.mu);
    for (;;) {
        for (h = cn.all; h && ((int64_t)h->id != id || h->kind != kind || h->gone); h = h->next) {}
        if (!h || !alone || !h->users) break;
        pthread_cond_wait(&cn.free, &cn.mu);
    }
    if (h) h->users++;
    pthread_mutex_unlock(&cn.mu);
    if (!h) vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s %lld, or it is closed", cn_names[kind], (long long)id);
    return h;
}
static void cn_back(CnHeld *h) { pthread_mutex_lock(&cn.mu); h->users--; pthread_cond_broadcast(&cn.free); pthread_mutex_unlock(&cn.mu); }
static void cn_out(CnHeld *h) {                                        /* h->gone was set by the caller, who holds the lock; gives the lock back */
    while (h->users) pthread_cond_wait(&cn.free, &cn.mu);
    for (CnHeld **p = &cn.all; *p; p = &(*p)->next) if (*p == h) { *p = h->next; break; }
    pthread_mutex_unlock(&cn.mu);
    h->end(h->p); free(h);
}
static int cn_close(int kind, int64_t id, char *err, size_t errlen) {
    CnHeld *h;
    pthread_mutex_lock(&cn.mu);
    for (h = cn.all; h && ((int64_t)h->id != id || h->kind != kind || h->gone); h = h->next) {}
    if (!h) { pthread_mutex_unlock(&cn.mu); return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s %lld, or it is closed", cn_names[kind], (long long)id); }
    h->gone = 1; if (kind == CN_CHANNEL) wk_chan_close((WkChan *)h->p);      /* those that wait there wake up */
    cn_out(h); return VU_OK;
}
void cn_end(void) {
    for (;;) {
        pthread_mutex_lock(&cn.mu);
        CnHeld *h = cn.all; while (h && h->gone) h = h->next;
        if (!h) { pthread_mutex_unlock(&cn.mu); return; }
        h->gone = 1; if (h->kind == CN_CHANNEL) wk_chan_close((WkChan *)h->p);
        cn_out(h);
    }
}

/* ================================================================ options */

static int cn_do(LpOpt *o, const char *ask, uint64_t n, const char *names, const char *what, char *err, size_t errlen) {      /* -> which word of what, "a b c"; -1: o->rc. lp_close in any case */
    if (lp_open(o, ask, n, names, err, errlen)) return -1;
    const char *d = lp_text(o, "do"), *p = what; int k = 0;
    if (o->rc) return -1;
    for (const size_t m = d ? strlen(d) : 0; m && *p; k++) { const size_t z = strcspn(p, " "); if (z == m && !strncmp(p, d, m)) return k; p += z; p += *p == ' '; }
    lp_bad(o, "do", what); return -1;
}
static const char *cn_need(LpOpt *o, const char *key) { const char *t = lp_text(o, key); if (!t || !*t) lp_bad(o, key, "given"); return t && *t ? t : NULL; }
static int64_t cn_id(LpOpt *o, const char *key) { const int64_t v = lp_in(o, o->x, key, 0, 1, INT64_MAX); if (!v) lp_bad(o, key, "given"); return v; }
static uint64_t cn_u(LpOpt *o, const char *key, uint64_t none) { return (uint64_t)lp_in(o, o->x, key, (int64_t)none, 0, INT64_MAX); }
typedef struct { VslKey *k[8]; uint32_t n; } CnKeys;
static void cn_keys_free(CnKeys *k) { while (k->n) vsl_key_free(k->k[--k->n]); }
static int cn_key(LpOpt *o, const char *name, uint64_t at, CnKeys *k) {
    const WJNode *b = &o->d.node[at]; const char *file = NULL, *pw = NULL;
    if (k->n == 8) return lp_bad(o, name, "a list of up to 8 keys");
    if (b->t == WJ_STR) file = lp_node_text(o, b, name);
    else if (b->t == WJ_OBJ) {
        const WJNode *f = lp_get(o, (int64_t)at, "file"), *p = lp_get(o, (int64_t)at, "password");
        if (lp_known(o, (int64_t)at, " file password ")) return o->rc;
        if (f) file = lp_node_text(o, f, name);
        if (p) pw = lp_node_text(o, p, name);
    }
    if (o->rc) return o->rc;
    if (!file && !(pw && *pw)) return lp_bad(o, name, "a file NAME.key or NAME.pub, or an object with file and password");
    const int rc = file ? vsl_key_read(&k->k[k->n], file, pw, o->err, o->errlen) : vsl_key_password(&k->k[k->n], pw, o->err, o->errlen);
    if (!rc) k->n++;
    return o->rc = rc;
}
static int cn_keys(LpOpt *o, const char *name, int must, CnKeys *k) {
    const int64_t x = ov_get(&o->d, o->x, name);
    if (o->rc) return o->rc;
    if (x < 0 || o->d.node[x].t == WJ_NULL) return must ? lp_bad(o, name, "given") : 0;
    if (o->d.node[x].t != WJ_ARR) return cn_key(o, name, (uint64_t)x, k);
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t z = 0; z < o->d.node[x].n && !o->rc; z++, at = wj_next(&o->d, at)) cn_key(o, name, at, k);
    if (!o->rc && must && !k->n) lp_bad(o, name, "given");
    return o->rc;
}
#define CN_KEYS(K) (const VslKey *const *)(K).k, (K).n
static void cn_kv(WJBuf *b, const char *key, const char *text) { vu_s(b, b->n && b->p[b->n - 1] != '{' ? "," : ""); vu_q(b, key); vu_s(b, ":"); if (text) vu_q(b, text); else vu_s(b, "null"); }
static void cn_kn(WJBuf *b, const char *key, int64_t v) { vu_s(b, b->n && b->p[b->n - 1] != '{' ? "," : ""); vu_q(b, key); vu_f(b, ":%lld", (long long)v); }
static void cn_kb(WJBuf *b, const char *key, int yes) { vu_s(b, b->n && b->p[b->n - 1] != '{' ? "," : ""); vu_q(b, key); vu_s(b, yes ? ":true" : ":false"); }

/* ================================================================ seals */

static void cn_seal_say(const VslInfo *i, int proven, WJBuf *b) {      /* behind an open { */
    static const char *const kinds[] = {"", "table", "table with changes", "database", "partitions"};
    char id[33]; for (int k = 0; k < 16; k++) sprintf(id + 2 * k, "%02x", i->id[k]);
    cn_kb(b, "sealed", i->sealed); if (!i->sealed) return;
    if (proven) { cn_kb(b, "proven", i->proven); cn_kb(b, "whole", i->whole); cn_kv(b, "who", *i->who ? i->who : NULL); }
    cn_kn(b, "level", i->level); cn_kv(b, "kind", i->kind > 0 && i->kind < 5 ? kinds[i->kind] : NULL); cn_kn(b, "number", (int64_t)i->number); cn_kn(b, "time_ms", i->time); cn_kv(b, "id", id);
    vu_s(b, ",\"by\":["); for (uint32_t k = 0; k < i->nproofs; k++) { if (k) vu_s(b, ","); vu_q(b, i->fp[k]); } vu_s(b, "],\"attributes\":{");
    int some = 0; for (const char *p = i->attributes; *p;) {
        const size_t m = strcspn(p, "\n"); const char *e = (const char *)memchr(p, '=', m);
        if (e) { if (some++) vu_s(b, ","); wj_quote((const uint8_t *)p, (uint64_t)(e - p), 0, b); vu_s(b, ":"); wj_quote((const uint8_t *)e + 1, m - (size_t)(e - p) - 1, 0, b); }
        p += m + (p[m] == '\n');
    }
    vu_s(b, "}");
}
static void cn_seal_end(void *p) { vsl_unmount((char *)p); }
int vcol_seal(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; CnKeys key = {{0}, 0}, own = {{0}, 0}, to = {{0}, 0}; VslInfo i; memset(&i, 0, sizeof i); int rc = 0;
    enum { KEYGEN, SEAL, INFO, CHECK, UNSEAL, OPEN, CLOSE, FORGET };
    const int w = cn_do(&o, ask, n, " do path key own to pub password strong level each argon_d cipher name note out replace quick remember min_number force seal ", "keygen seal info check unseal open close forget", err, errlen);
    const char *path = w < 0 || w == KEYGEN || w == CLOSE ? NULL : cn_need(&o, "path"), *to_file = w < 0 ? NULL : lp_text(&o, "out");
    if (w == KEYGEN) {
        const char *k = cn_need(&o, "key"), *p = cn_need(&o, "pub"), *pw = lp_text(&o, "password"); const int strong = lp_flag(&o, "strong"); char fp[65];
        if (!o.rc && !(rc = vsl_keygen(k, p, pw, strong, fp, err, errlen))) { vu_s(out, "{"); cn_kv(out, "fingerprint", fp); vu_s(out, "}"); }
    } else if (w == CLOSE) { const int64_t id = cn_id(&o, "seal"); if (!o.rc) rc = cn_close(CN_SEAL, id, err, errlen); }
    else if (w == FORGET) { if (!o.rc) rc = vsl_forget(path, err, errlen); }
    else if (w == INFO) { if (!o.rc && !(rc = vsl_info(path, &i, err, errlen))) { vu_s(out, "{"); cn_seal_say(&i, 0, out); vu_s(out, "}"); } }
    else if (w >= 0) {
        const char *name = lp_text(&o, "name"), *cipher = lp_text(&o, "cipher"), *note = lp_text(&o, "note");
        const int c = !cipher || !strcmp(cipher, "auto") ? VSL_AUTO : !strcmp(cipher, "aes") ? VSL_AES : !strcmp(cipher, "chacha") ? VSL_CHACHA : -1, level = (int)lp_in(&o, o.x, "level", 1, 1, 3);
        const int each = lp_flag(&o, "each"), d = lp_flag(&o, "argon_d"), replace = lp_flag(&o, "replace"), quick = lp_flag(&o, "quick"), remember = lp_flag(&o, "remember"), force = lp_flag(&o, "force"); const uint64_t least = cn_u(&o, "min_number", 0);
        if (c < 0) lp_bad(&o, "cipher", "auto, aes or chacha");
        if (w == SEAL && level == 3 && !to_file) lp_bad(&o, "out", "given: level 3 writes a new file");
        if (w == SEAL && level != 3 && to_file) lp_bad(&o, "out", "for level 1 and 2, which stay in the file");
        cn_keys(&o, "key", 1, &key); cn_keys(&o, "own", 0, &own); cn_keys(&o, "to", 0, &to);
        if (!o.rc && w == SEAL) {
            const VslSeal s = {.keys = (const VslKey *const *)key.k, .nkeys = key.n, .to = (const VslKey *const *)to.k, .nto = to.n, .level = level, .each = each, .argon_d = d, .cipher = c, .replace = replace, .file = name, .note = note, .out = to_file, .now = &i};
            if (!(rc = vsl_seal(path, &s, err, errlen))) { vu_s(out, "{"); cn_seal_say(&i, 0, out); cn_kv(out, "who", *i.who ? i.who : NULL); vu_s(out, "}"); }
        } else if (!o.rc) {
            const VslOpen s = {.keys = (const VslKey *const *)key.k, .nkeys = key.n, .own = (const VslKey *const *)own.k, .nown = own.n, .quick = quick, .remember = remember, .min_number = least, .file = name}; char *as = NULL;
            rc = w == CHECK ? vsl_check(path, &s, &i, err, errlen) : w == OPEN ? vsl_mount(path, &s, &as, &i, err, errlen) : vsl_unseal(path, to_file, &s, force, replace, &i, err, errlen);
            if (!rc) { vu_s(out, "{"); if (as) { cn_kn(out, "seal", (int64_t)cn_hold(CN_SEAL, as, cn_seal_end)); cn_kv(out, "name", as); } cn_seal_say(&i, 1, out); vu_s(out, "}"); }
        }
    }
    if (o.rc) rc = o.rc;
    cn_keys_free(&key); cn_keys_free(&own); cn_keys_free(&to); lp_close(&o); return rc;
}

/* ================================================================ the file of users */

static int64_t cn_user(LpOpt *o, VucStore *c) {                       /* a number, a name or an address */
    const WJNode *b = lp_get(o, o->x, "user"); int64_t id = 0;
    if (!b) { lp_bad(o, "user", "given"); return 0; }
    if (b->t == WJ_INT && b->v.i > 0) id = b->v.i;
    else { const char *t = lp_node_text(o, b, "user"); if (t && !(id = vuc_find(c, t)) && !o->rc) o->rc = vu_fail(o->err, o->errlen, VU_E_NOTFOUND, "there is no user '%.200s'", t); }
    return o->rc ? 0 : id;
}
int vcol_users(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; CnKeys key = {{0}, 0}, next = {{0}, 0}; VucStore *c = NULL; int rc = 0, opened = 0; int64_t id = 0; char fp[65], own[300] = ""; WJBuf pol = {NULL, 0, 0};
    enum { PLACE, INIT, LIST, ADD, SET, REMOVE, CHECK, REKEY, PROVIDERS, PROVIDER, REMOVE_PROVIDER, PROTECT, UNPROTECT, UNLOCK };
    const int w = cn_do(&o, ask, n, " do key new_key user name email password permissions policies oauth_issuer oauth_subject net_key active must_change issuer client_id client_secret path ",
                        "place init list add set remove check rekey providers provider remove_provider protect unprotect unlock", err, errlen);
    if (w == PLACE) { char *p; if (!(rc = vuc_place(&p, err, errlen))) { vu_s(out, "{"); cn_kv(out, "path", p); cn_kb(out, "exists", vu_exists(p) > 0); vu_s(out, "}"); free(p); } lp_close(&o); return rc; }
    VucSet s = {.status = -1, .must_change = -1}; VucProvider v; memset(&v, 0, sizeof v); const char *path = NULL, *pw = NULL;
    if (w >= 0) {
        pw = s.password = lp_text(&o, "password");
        if (w == ADD || w == SET) {
            s.name = w == ADD ? cn_need(&o, "name") : lp_text(&o, "name"); s.email = lp_text(&o, "email"); s.permissions = lp_text(&o, "permissions"); s.oauth_issuer = lp_text(&o, "oauth_issuer"); s.oauth_subject = lp_text(&o, "oauth_subject");
            const int64_t x = ov_get(&o.d, o.x, "policies"); if (x >= 0 && o.d.node[x].t != WJ_NULL) { if (o.d.node[x].t == WJ_STR) s.policies = lp_text(&o, "policies"); else { wj_dump(&o.d, (uint64_t)x, 0, &pol); wjb_put(&pol, "", 1); s.policies = (const char *)pol.p; } }
            const char *net = lp_text(&o, "net_key"); if (net && !*net) s.net_key = ""; else if (net && !o.rc && !(o.rc = vso_who(net, fp, err, errlen))) s.net_key = fp;
            if (lp_get(&o, o.x, "active")) s.status = lp_flag(&o, "active") ? VUC_ACTIVE : VUC_OFF;
            if (lp_get(&o, o.x, "must_change")) s.must_change = lp_flag(&o, "must_change");
        }
        if (w == PROVIDER || w == REMOVE_PROVIDER) {
            const char *a = cn_need(&o, "name"), *b = w == PROVIDER ? cn_need(&o, "issuer") : "", *d = w == PROVIDER ? cn_need(&o, "client_id") : "", *e = lp_text(&o, "client_secret");
            if (!o.rc && (strlen(a) >= sizeof v.name || strlen(b) >= sizeof v.issuer || strlen(d) >= sizeof v.client_id || (e && strlen(e) >= sizeof v.client_secret))) lp_bad(&o, "name", "short enough, or one of the others is not");
            if (!o.rc) { strcpy(v.name, a); strcpy(v.issuer, b); strcpy(v.client_id, d); if (e) strcpy(v.client_secret, e); }
        }
        if (w >= PROTECT) path = cn_need(&o, "path");
        if (w == CHECK && !pw) lp_bad(&o, "password", "given");
        cn_keys(&o, "key", 1, &key); if (w == REKEY) cn_keys(&o, "new_key", 1, &next);
        if (!o.rc && (key.n != 1 || (w == REKEY && next.n != 1))) lp_bad(&o, "key", "one key");
        if (!o.rc && !(rc = vuc_open(&c, key.k[0], w == INIT ? VUC_CREATE : VUC_OPEN, err, errlen))) opened = 1;
    }
    if (opened && ((w >= SET && w <= CHECK) || (w == LIST && lp_get(&o, o.x, "user")))) { if (w == CHECK && lp_get(&o, o.x, "user") && lp_get(&o, o.x, "user")->t == WJ_STR) {} else id = cn_user(&o, c); }
    if (opened && !o.rc) switch (w) {
    case INIT: break;
    case LIST: rc = vuc_list(c, id, out, err, errlen); break;
    case ADD: if (!(rc = vuc_set(c, 0, &s, &id, err, errlen))) vu_f(out, "{\"idx\":%lld}", (long long)id); break;
    case SET: rc = vuc_set(c, id, &s, NULL, err, errlen); break;
    case REMOVE: rc = vuc_remove(c, id, err, errlen); break;
    case CHECK: { int how = 0; const char *who = lp_text(&o, "user"); if (!o.rc && !(rc = vuc_login(c, who, pw, &id, &how, err, errlen))) vu_f(out, "{\"idx\":%lld,\"change\":%s}", (long long)id, how == VUC_IN_CHANGE ? "true" : "false"); break; }      /* a wrong name and a wrong password look the same */
    case REKEY: rc = vuc_rekey(c, next.k[0], err, errlen); break;
    case PROVIDERS:
        vu_s(out, "["); for (uint32_t k = 0; !(rc = vuc_provider(c, NULL, k, &v, err, errlen)); k++) { vu_s(out, k ? ",{" : "{"); cn_kv(out, "name", v.name); cn_kv(out, "issuer", v.issuer); cn_kv(out, "client_id", v.client_id); vu_s(out, "}"); }
        if (rc == VU_E_NOTFOUND) { rc = 0; err[0] = 0; vu_s(out, "]"); } break;
    case PROVIDER: case REMOVE_PROVIDER: rc = vuc_provider_set(c, &v, err, errlen); break;
    case PROTECT: case UNPROTECT: rc = vuc_protect(c, path, w == PROTECT, err, errlen); break;
    default: rc = vuc_guard(c, path, 0, err, errlen);
    }
    if (o.rc) rc = o.rc;
    if (opened) { const int r = vuc_close(c, own, sizeof own); if (r && !rc) rc = vu_fail(err, errlen, r, "%s", own); }
    OPENSSL_cleanse(&v, sizeof v); free(pol.p); cn_keys_free(&key); cn_keys_free(&next); lp_close(&o); return rc;      /* the keys after the file: it needs its key to close */
}

/* ================================================================ live copies */

typedef struct CnLine { struct CnLine *next; struct CnCopy *r; VrepIo io; pthread_t t; int over; } CnLine;
typedef struct CnCopy { char *path, *node, *at; Vrep *v; SysChan *l; CnLine *line; pthread_t t; volatile int stop; pthread_mutex_t mu; int on, over; char err[400]; } CnCopy;      /* v: it gives copies; else it is one. mu: line, on, over, err */
static VrepIo cn_io(SysChan *c) { VrepIo io; memset(&io, 0, sizeof io); io.read = sys_chan_read; io.write = sys_chan_write; io.close = sys_chan_close; io.ctx = c; io.trusted = 1; return io; }      /* a socket of this user on this computer */
static void cn_copy_say(CnCopy *r, int on, int over, const char *err) { pthread_mutex_lock(&r->mu); r->on = on; r->over = over; snprintf(r->err, sizeof r->err, "%s", err); pthread_mutex_unlock(&r->mu); }
static void *cn_line(void *who) {
    CnLine *l = (CnLine *)who; CnCopy *r = l->r; char err[400] = "";
    if (vrep_serve(r->v, &l->io, err, sizeof err)) { pthread_mutex_lock(&r->mu); memcpy(r->err, err, sizeof err); pthread_mutex_unlock(&r->mu); }
    __atomic_store_n(&l->over, 1, __ATOMIC_RELEASE); OPENSSL_thread_stop(); return NULL;
}
static void cn_lines(CnCopy *r, int all) {                            /* those that have ended, or all of them */
    pthread_mutex_lock(&r->mu);
    for (CnLine **p = &r->line; *p;) { CnLine *l = *p; if (!all && !__atomic_load_n(&l->over, __ATOMIC_ACQUIRE)) { p = &l->next; continue; } *p = l->next; pthread_mutex_unlock(&r->mu); pthread_join(l->t, NULL); free(l); pthread_mutex_lock(&r->mu); p = &r->line; }
    pthread_mutex_unlock(&r->mu);
}
static void *cn_serve(void *who) {
    CnCopy *r = (CnCopy *)who;
    while (!__atomic_load_n(&r->stop, __ATOMIC_ACQUIRE)) {
        SysChan *c; const int k = sys_accept(r->l, 300, &c);
        if (!k) {
            CnLine *l = (CnLine *)edit_xcalloc(sizeof *l); l->r = r; l->io = cn_io(c);
            pthread_mutex_lock(&r->mu); const int bad = pthread_create(&l->t, NULL, cn_line, l); if (!bad) { l->next = r->line; r->line = l; } pthread_mutex_unlock(&r->mu);
            if (bad) { sys_chan_close(c); free(l); }                  /* it comes again */
        } else if (k != SYS_AGAIN && !__atomic_load_n(&r->stop, __ATOMIC_ACQUIRE)) { cn_copy_say(r, 0, 1, strerror(errno)); break; }
        cn_lines(r, 0);
    }
    return NULL;
}
static void *cn_follow(void *who) {
    CnCopy *r = (CnCopy *)who; char err[400];
    while (!__atomic_load_n(&r->stop, __ATOMIC_ACQUIRE)) {
        SysChan *c; int rc; err[0] = 0;
        if (sys_connect(r->at, &c)) { rc = VU_E_IO; snprintf(err, sizeof err, "%s", strerror(errno)); }
        else { const VrepIo io = cn_io(c); cn_copy_say(r, 1, 0, ""); rc = vrep_follow(r->path, r->node, &io, &r->stop, err, sizeof err); }
        const int over = rc && !vu_retryable(rc);
        cn_copy_say(r, 0, over, err);
        if (over) break;
        for (int k = 0; k < 10 && !__atomic_load_n(&r->stop, __ATOMIC_ACQUIRE); k++) v9_sleep_ms(100);
    }
    OPENSSL_thread_stop(); return NULL;
}
static void cn_copy_free(CnCopy *r) { pthread_mutex_destroy(&r->mu); free(r->path); free(r->node); free(r->at); free(r); }
static void cn_copy_end(void *p) {
    CnCopy *r = (CnCopy *)p; __atomic_store_n(&r->stop, 1, __ATOMIC_RELEASE); pthread_join(r->t, NULL);
    if (r->v) { vrep_close(r->v); cn_lines(r, 1); sys_chan_close(r->l); }
    cn_copy_free(r);
}
int vcol_replica(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0;
    enum { INIT, STATUS, WAIT, PROMOTE, LEAVE, SERVE, FOLLOW, LIST, STOP };
    const int w = cn_do(&o, ask, n, " do path node socket term generation transaction ms force confirm confirm_ms alone_ms replica ", "init status wait promote leave serve follow list stop", err, errlen);
    const char *path = w < 0 || w >= LIST ? NULL : cn_need(&o, "path"), *node = w == INIT || w == FOLLOW ? cn_need(&o, "node") : NULL, *at = w == SERVE || w == FOLLOW ? cn_need(&o, "socket") : NULL;
    const VrepPos to = {w == WAIT ? cn_u(&o, "term", 0) : 0, w == WAIT ? cn_u(&o, "generation", 0) : 0, w == WAIT ? cn_u(&o, "transaction", 0) : 0}; const uint32_t ms = w == WAIT ? (uint32_t)lp_in(&o, o.x, "ms", 30000, 0, UINT32_MAX) : 0;
    const int force = w == PROMOTE && lp_flag(&o, "force"); const int64_t id = w == STOP ? cn_id(&o, "replica") : 0;
    VrepOpt p; memset(&p, 0, sizeof p); p.size = sizeof p; if (w == SERVE) { p.confirm = (uint32_t)lp_in(&o, o.x, "confirm", 0, 0, 64); p.confirm_ms = (uint32_t)lp_in(&o, o.x, "confirm_ms", 0, 0, 3600000); p.alone_ms = (uint32_t)lp_in(&o, o.x, "alone_ms", 0, 0, 3600000); }
    if (!o.rc) switch (w) {
    case INIT: rc = vrep_init(path, node, err, errlen); break;
    case STATUS: rc = vrep_status(path, out, err, errlen); break;
    case WAIT: rc = vrep_wait(path, &to, ms, err, errlen); break;
    case PROMOTE: rc = vrep_promote(path, force, err, errlen); break;
    case LEAVE: rc = vrep_leave(path, err, errlen); break;
    case STOP: rc = cn_close(CN_COPY, id, err, errlen); break;
    case LIST: {
        int some = 0; vu_s(out, "["); pthread_mutex_lock(&cn.mu);
        for (CnHeld *h = cn.all; h; h = h->next) if (h->kind == CN_COPY && !h->gone) {
            CnCopy *r = (CnCopy *)h->p; uint32_t copies = 0; vu_s(out, some++ ? ",{" : "{"); pthread_mutex_lock(&r->mu); for (CnLine *l = r->line; l; l = l->next) copies += !__atomic_load_n(&l->over, __ATOMIC_ACQUIRE);
            cn_kn(out, "replica", (int64_t)h->id); cn_kv(out, "path", r->path); cn_kv(out, "socket", r->at); cn_kb(out, "serves", r->v != NULL);
            if (r->v) cn_kn(out, "copies", copies); else cn_kb(out, "connected", r->on);
            cn_kb(out, "ended", r->over); cn_kv(out, "error", *r->err ? r->err : NULL); pthread_mutex_unlock(&r->mu); vu_s(out, "}");
        }
        pthread_mutex_unlock(&cn.mu); vu_s(out, "]"); break;
    }
    default: if (w >= 0) {
        CnCopy *r = (CnCopy *)edit_xcalloc(sizeof *r); pthread_mutex_init(&r->mu, NULL); r->path = v9_strdup(path); r->node = node ? v9_strdup(node) : NULL; r->at = v9_strdup(at);
        if (w == SERVE && !(rc = vrep_open(path, &p, &r->v, err, errlen)) && sys_listen(at, &r->l)) rc = errno == EADDRINUSE ? vu_fail(err, errlen, VU_E_BUSY, "%s: another program listens there", at) : VU_SYS(at);
        if (!rc && pthread_create(&r->t, NULL, w == SERVE ? cn_serve : cn_follow, r)) { rc = vu_fail(err, errlen, VU_E_FULL, "no more threads"); if (r->l) sys_chan_close(r->l); }
        if (rc) { if (r->v) vrep_close(r->v); cn_copy_free(r); }
        else vu_f(out, "{\"replica\":%llu}", VU_U(cn_hold(CN_COPY, r, cn_copy_end)));
    }
    }
    if (o.rc) rc = o.rc;
    lp_close(&o); return rc;
}

/* ================================================================ a folder of files as one table */

static VuPart *cn_parts(LpOpt *o, uint32_t *n) {                      /* values: {"day":"2026-12-30"} */
    const int64_t x = ov_get(&o->d, o->x, "values"); uint64_t *k = NULL, *v = NULL; *n = 0;
    if (x < 0 || o->d.node[x].t != WJ_OBJ || !o->d.node[x].n) { lp_bad(o, "values", "an object with names and values"); return NULL; }
    const uint32_t m = wj_items(&o->d, (uint64_t)x, &k, &v); VuPart *p = (VuPart *)edit_xcalloc((m + 1ull) * sizeof *p);
    for (uint32_t z = 0; z < m && !o->rc; z++) {
        const WJNode *a = &o->d.node[k[z]], *b = &o->d.node[v[z]]; WJBuf t = {NULL, 0, 0};
        p[z].key = (char *)(uintptr_t)lp_node_text(o, a, "values");
        if (b->t == WJ_NULL) continue;
        if (b->t == WJ_STR) p[z].val = (char *)(uintptr_t)lp_node_text(o, b, "values");
        else if (b->t == WJ_ARR || b->t == WJ_OBJ) lp_bad(o, "values", "made of texts and numbers");
        else { wj_dump(&o->d, v[z], 0, &t); p[z].val = (char *)edit_kept(&o->keep, vu_dup(t.p, (size_t)t.n)); free(t.p); }
    }
    free(k); free(v); *n = m; return p;
}
static void cn_parts_say(const char *path, WJBuf *b) {
    VuPart *p = NULL; const uint32_t m = vu_part_parse(path, &p);
    vu_s(b, "{"); for (uint32_t k = 0; k < m; k++) cn_kv(b, p[k].key, p[k].val); vu_s(b, "}"); vu_part_free(p, m);
}
int vcol_folder(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0; uint32_t nc = 0, nt = 0, nf = 0; VuTest *t = NULL; const char *const *cols = NULL, *const *files = NULL;
    enum { LIST, READ, ADD, REMOVE, COMPACT, VACUUM, FILES, NAME };
    const int w = cn_do(&o, ask, n, " do path state columns where any sort skip most files id digest if_state op bytes level states older_ms apply pattern values ", "list read add remove compact vacuum files name", err, errlen);
    const char *dir = w < 0 || w == NAME ? NULL : cn_need(&o, "path"); const uint64_t state = w < 0 ? 0 : cn_u(&o, "state", 0);
    if (w >= 0 && lp_get(&o, o.x, "where")) t = vp_tests(&o, &nt);
    if (w == READ && !o.rc) {
        cols = lp_texts(&o, "columns", &nc); const VuFind f = {cols, nc, t, nt, lp_flag(&o, "any"), lp_text(&o, "sort"), cn_u(&o, "skip", 0), cn_u(&o, "most", 1000)};
        if (!o.rc) rc = vu_ds_rows(dir, state, &f, out, err, errlen);
    } else if (w == LIST && !o.rc) {
        VuDataset d; if (!(rc = vu_ds_open(dir, state, &d, err, errlen))) {
            vu_f(out, "{\"state\":%llu,\"time_ms\":%lld,\"files\":[", VU_U(d.snapshot), (long long)d.time_ms);
            for (uint32_t k = 0; k < d.n; k++) { vu_s(out, k ? ",{" : "{"); cn_kv(out, "path", d.f[k].path); cn_kn(out, "rows", (int64_t)d.f[k].rows); cn_kn(out, "bytes", (int64_t)d.f[k].bytes); cn_kv(out, "sha256", *d.f[k].sha256 ? d.f[k].sha256 : NULL); vu_s(out, "}"); }
            vu_s(out, "]}"); vu_ds_close(&d);
        }
    } else if ((w == ADD || w == REMOVE) && !o.rc) {
        VuCommit c; memset(&c, 0, sizeof c); uint64_t made = 0; if (!(files = lp_texts(&o, "files", &nf))) lp_bad(&o, "files", "given");
        if (w == ADD) { c.add = files; c.nadd = nf; } else { c.remove = files; c.nremove = nf; }
        c.op = lp_text(&o, "op"); if (!c.op) c.op = w == ADD ? "append" : "remove";
        c.batch_id = lp_text(&o, "id"); c.digest = lp_flag(&o, "digest"); c.if_snapshot = cn_u(&o, "if_state", 0);
        if (!o.rc && (rc = vu_ds_commit(dir, &c, &made, err, errlen)) >= 0) { vu_f(out, "{\"state\":%llu,\"known\":%s}", VU_U(made), rc ? "true" : "false"); rc = 0; }
    } else if (w == COMPACT && !o.rc) {
        W5Write e; w5_write_defaults(&e); e.level = (int)lp_in(&o, o.x, "level", e.level, -1, 22); const uint64_t to = cn_u(&o, "bytes", 256ull << 20); uint32_t m = 0;
        if (!o.rc && (rc = vu_ds_compact(dir, to, &e, &m, err, errlen)) >= 0) { vu_f(out, "{\"merged\":%u}", (unsigned)m); rc = 0; }
    } else if (w == VACUUM && !o.rc) {
        const uint32_t keep = (uint32_t)lp_in(&o, o.x, "states", 1, 1, UINT32_MAX); const int64_t old = lp_in(&o, o.x, "older_ms", 24 * 3600000ll, 0, INT64_MAX); const int go = lp_flag(&o, "apply");
        if (!o.rc && (rc = vu_ds_vacuum(dir, keep, old, go, out, err, errlen)) > 0) rc = 0;
    } else if (w == FILES && !o.rc) {
        VuFile *f = NULL; uint32_t m = 0; const char *pat = lp_text(&o, "pattern");
        if (!o.rc && !(rc = vu_list(dir, pat, &f, &m, err, errlen))) {
            const uint32_t all = m; if (nt) m = vu_prune(f, m, t, nt);
            vu_f(out, "{\"found\":%u,\"files\":[", (unsigned)all);
            for (uint32_t k = 0; k < m; k++) { vu_s(out, k ? ",{" : "{"); cn_kv(out, "path", f[k].path); cn_kn(out, "bytes", (int64_t)f[k].size); cn_kn(out, "time_ms", f[k].mtime_ms); vu_s(out, ",\"values\":"); cn_parts_say(f[k].path, out); vu_s(out, "}"); }
            vu_s(out, "]}"); vu_files_free(f, m);
        }
    } else if (w == NAME) {
        uint32_t m; VuPart *p = cn_parts(&o, &m); if (!o.rc) { WJBuf b = {NULL, 0, 0}; vu_part_path(p, m, &b); vu_s(out, "{"); cn_kv(out, "name", (const char *)b.p); vu_s(out, "}"); free(b.p); } free(p);
    }
    if (o.rc) rc = o.rc;
    free(t); free((void *)(uintptr_t)cols); free((void *)(uintptr_t)files); lp_close(&o); return rc;
}

/* ================================================================ files by age */

typedef struct { const char *to[64], *then[64]; int apply; char *root, *plain; char **used; uint32_t nused, cap; WJBuf *out; int some; } CnTidy;      /* root: the dataset whose files are in used; plain: a folder without a set */
static int cn_text_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void cn_tidy_forget(CnTidy *t) { for (uint32_t k = 0; k < t->nused; k++) free(t->used[k]); t->nused = 0; free(t->root); t->root = NULL; }
static int cn_tidy_used(CnTidy *t, const char *dir, char *err, size_t errlen) {      /* the files of all states that are kept: who reads an old one needs them */
    uint64_t at = 0; cn_tidy_forget(t);
    do {
        VuDataset d; const int rc = vu_ds_open(dir, at, &d, err, errlen);
        if (rc == VU_E_NOTFOUND && at) break;                          /* vacuum takes the oldest ones */
        if (rc) return rc;                                             /* what cannot be read may name any file */
        at = d.snapshot;
        for (uint32_t k = 0; k < d.n; k++) { if (t->nused == t->cap) t->used = (char **)conv_xrealloc(t->used, (t->cap = t->cap ? 2 * t->cap : 64) * sizeof *t->used); t->used[t->nused++] = v9_strdup(d.f[k].path); }
        vu_ds_close(&d);
    } while (at-- > 1);
    if (t->nused) qsort(t->used, t->nused, sizeof *t->used, cn_text_cmp);
    t->root = v9_strdup(dir); return VU_OK;
}
/* a file that something else names: a state of a dataset in this folder or above it, or a set (NAME.ptn.lku, NAME.ver.lku) beside it */
static int cn_tidy_held(CnTidy *t, const char *path, char *err, size_t errlen) {
    char full[PATH_MAX]; if (!v9_realpath(path, full)) return VU_SYS(path);
    char *cut = strrchr(full, '/'); if (!cut) return VU_OK;
    if (!strcasecmp(cut + 1, "Config.vcol")) return vu_fail(err, errlen, VU_E_BUSY, "it holds what belongs to the files of this folder");
    *cut = 0;
    if (!t->plain || strcmp(t->plain, full)) {
        VuFile *f = NULL; uint32_t n = 0; int rc = vu_list(full, "*.lku", &f, &n, err, errlen); vu_files_free(f, n);
        if (rc) return rc;
        WJBuf b = {NULL, 0, 0}; static const char ask[] = "{\"do\":\"list\"}";      /* they lie in the Config.vcol of the folder, or beside the files */
        rc = vcol_config(full, ask, sizeof ask - 1, &b, err, errlen); wjb_put(&b, "", 1); n += !rc && strstr((const char *)b.p, ".lku\"") != NULL; free(b.p);
        if (rc) return rc;
        if (n) return vu_fail(err, errlen, VU_E_BUSY, "a set of files is in this folder");
        free(t->plain); t->plain = v9_strdup(full);
    }
    for (*cut = '/'; (cut = strrchr(full, '/')) != NULL;) {
        *cut = 0; char *m = vu_path(*full ? full : "/", "_vcol"); V9Stat st; const int is = !path_stat(m, &st) && V9_ISDIR(st.st_mode); free(m);
        if (is) {
            char dir[PATH_MAX]; snprintf(dir, sizeof dir, "%s", *full ? full : "/"); const size_t z = strlen(full);
            if (!t->root || strcmp(t->root, dir)) { const int rc = cn_tidy_used(t, dir, err, errlen); if (rc) return rc; }
            char whole[PATH_MAX]; if (!v9_realpath(path, whole)) return VU_SYS(path);
            const char *key = whole + z + 1; if (t->nused && bsearch(&key, t->used, t->nused, sizeof *t->used, cn_text_cmp)) return vu_fail(err, errlen, VU_E_BUSY, "a state of the dataset %.200s has it", dir);
        }
    }
    return VU_OK;
}
static int cn_tidy_one(void *ctx, const char *dir, const VuFile *f, const char *action) {
    CnTidy *t = (CnTidy *)ctx; const int k = atoi(action); const char *then = t->then[k]; char err[400] = ""; int rc = 0, done = 0; char *path = vu_path(dir, f->path);
    if (*then != 't') rc = cn_tidy_held(t, path, err, sizeof err);
    if (!rc && t->apply && *then != 't') {
        if (*then == 'r') rc = vu_remove(path, 1, err, sizeof err);
        else if (*then == 'c') { W5Write w; w5_write_defaults(&w); if (w5_compact(path, &w, err, sizeof err)) rc = vu_classify(0, err); }
        else { char *to = vu_path(t->to[k], f->path), *cut = strrchr(to, '/'); if (cut && cut != to) { *cut = 0; rc = vu_mkdirs(to, err, sizeof err); *cut = '/'; } if (!rc) rc = vu_move(path, to, VU_CREATE, err, sizeof err); free(to); }
        done = !rc;
    }
    vu_s(t->out, t->some++ ? ",{" : "{"); cn_kv(t->out, "path", f->path); cn_kv(t->out, "then", then); cn_kb(t->out, "done", done); cn_kv(t->out, "error", rc ? err : NULL); vu_s(t->out, "}");
    free(path); return wk_stopped();
}
int vcol_tidy(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; CnTidy t; memset(&t, 0, sizeof t); VuRule r[64]; char no[64][12]; int rc = 0; const char *dir = NULL; int64_t now = 0, x = -1; uint32_t m = 0;
    if (!lp_open(&o, ask, n, " path rules apply now_ms ", err, errlen)) { dir = cn_need(&o, "path"); t.apply = lp_flag(&o, "apply"); now = lp_in(&o, o.x, "now_ms", 0, 0, INT64_MAX); x = ov_get(&o.d, o.x, "rules"); }
    if (!o.rc && (x < 0 || o.d.node[x].t != WJ_ARR || !(m = o.d.node[x].n) || m > 64)) lp_bad(&o, "rules", "a list of 1 to 64 rules");
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; k < m && !o.rc; k++, at = wj_next(&o.d, at)) {
        if (o.d.node[at].t != WJ_OBJ) { lp_bad(&o, "rules", "a list of objects"); break; }
        if (lp_known(&o, (int64_t)at, " files days then to ")) break;
        const WJNode *f = lp_get(&o, (int64_t)at, "files"), *d = lp_get(&o, (int64_t)at, "days"), *a = lp_get(&o, (int64_t)at, "then"), *to = lp_get(&o, (int64_t)at, "to");
        r[k].pattern = f ? lp_node_text(&o, f, "files") : NULL; t.then[k] = a ? lp_node_text(&o, a, "then") : "tell"; t.to[k] = to ? lp_node_text(&o, to, "to") : NULL;
        const double days = d && d->t == WJ_FLOAT ? d->v.f : d && d->t == WJ_INT ? (double)d->v.i : -1;
        if (o.rc) break;
        if (!(days >= 0 && days <= 1e6)) { lp_bad(&o, "days", "how old a file has to be"); break; }
        if (strcmp(t.then[k], "remove") && strcmp(t.then[k], "move") && strcmp(t.then[k], "compact") && strcmp(t.then[k], "tell")) { lp_bad(&o, "then", "remove, move, compact or tell"); break; }
        if (!strcmp(t.then[k], "move") != (t.to[k] != NULL)) { lp_bad(&o, "to", "given with move, and only with it"); break; }
        r[k].after_ms = (int64_t)(days * 86400000.0); snprintf(no[k], sizeof no[k], "%u", (unsigned)k); r[k].action = no[k];
    }
    if (!o.rc) { t.out = out; vu_s(out, "{\"files\":["); rc = vu_lifecycle(dir, r, m, now, cn_tidy_one, &t, err, errlen); if (rc > 0) rc = 0; vu_s(out, "]}"); }
    if (o.rc) rc = o.rc;
    cn_tidy_forget(&t); free(t.used); free(t.plain); lp_close(&o); return rc;
}

/* ================================================================ a file system as a folder */

typedef struct { char *file, *folder, err[400]; VmtOpt o; volatile int stop; int state; pthread_t t; pthread_mutex_t mu; pthread_cond_t c; } CnMount;      /* state: 0 begins, 1 is there, 2 has ended */
static void cn_mount_state(CnMount *m, int state) { pthread_mutex_lock(&m->mu); m->state = state; pthread_cond_broadcast(&m->c); pthread_mutex_unlock(&m->mu); }
static void cn_mount_there(void *who) { cn_mount_state((CnMount *)who, 1); }
static void *cn_mount_run(void *who) { CnMount *m = (CnMount *)who; if (!vfs_mount(m->file, m->folder, &m->o, &m->stop, cn_mount_there, m, m->err, sizeof m->err)) m->err[0] = 0; cn_mount_state(m, 2); OPENSSL_thread_stop(); return NULL; }
static void cn_mount_end(void *p) { CnMount *m = (CnMount *)p; __atomic_store_n(&m->stop, 1, __ATOMIC_RELEASE); pthread_join(m->t, NULL); pthread_mutex_destroy(&m->mu); pthread_cond_destroy(&m->c); free(m->file); free(m->folder); free(m); }
typedef struct { WJBuf *out; int some; } CnMounts;
static int cn_mounts_see(void *who, const char *file, const char *folder, int read_only) {
    CnMounts *l = (CnMounts *)who; int64_t id = 0; pthread_mutex_lock(&cn.mu); for (const CnHeld *h = cn.all; h; h = h->next) if (h->kind == CN_MOUNT && !strcmp(((CnMount *)h->p)->folder, folder)) id = (int64_t)h->id; pthread_mutex_unlock(&cn.mu);
    vu_s(l->out, l->some++ ? ",{" : "{"); cn_kv(l->out, "path", file); cn_kv(l->out, "at", folder); cn_kb(l->out, "read_only", read_only); if (id) cn_kn(l->out, "mount", id); vu_s(l->out, "}"); return 0;
}
int vcol_mount(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0; const int w = cn_do(&o, ask, n, " do path at mount user read_only sync allow_other no_exec ", "open close list", err, errlen);
    if (!w) {
        const char *file = cn_need(&o, "path"), *at = cn_need(&o, "at"); CnMount *m = (CnMount *)edit_xcalloc(sizeof *m); char full[PATH_MAX];
        m->o.user = cn_u(&o, "user", 0); m->o.read_only = lp_flag(&o, "read_only"); m->o.sync = lp_flag(&o, "sync"); m->o.allow_other = lp_flag(&o, "allow_other"); m->o.no_exec = lp_flag(&o, "no_exec");
        if (o.rc) { free(m); lp_close(&o); return o.rc; }
        m->file = v9_strdup(file); m->folder = v9_strdup(v9_realpath(at, full) ? full : at); pthread_mutex_init(&m->mu, NULL); pthread_cond_init(&m->c, NULL);
        if (pthread_create(&m->t, NULL, cn_mount_run, m)) { pthread_mutex_destroy(&m->mu); pthread_cond_destroy(&m->c); free(m->file); free(m->folder); free(m); rc = vu_fail(err, errlen, VU_E_FULL, "no more threads"); }
        else {
            pthread_mutex_lock(&m->mu); while (!m->state) pthread_cond_wait(&m->c, &m->mu); const int there = m->state == 1; pthread_mutex_unlock(&m->mu);
            if (there) vu_f(out, "{\"mount\":%llu}", VU_U(cn_hold(CN_MOUNT, m, cn_mount_end)));
            else { pthread_join(m->t, NULL); const int code = vu_classify(0, m->err); rc = vu_fail(err, errlen, code < 0 ? code : VU_E_IO, "%s", *m->err ? m->err : "it ended at once"); pthread_mutex_destroy(&m->mu); pthread_cond_destroy(&m->c); free(m->file); free(m->folder); free(m); }
        }
    } else if (w == 1) {
        if (lp_get(&o, o.x, "mount")) { const int64_t id = cn_id(&o, "mount"); if (!o.rc) rc = cn_close(CN_MOUNT, id, err, errlen); }
        else { const char *at = cn_need(&o, "at"); if (!o.rc) rc = vfs_unmount(at, err, errlen); }
    } else if (w == 2) { CnMounts l = {out, 0}; vu_s(out, "["); rc = vfs_mounts(cn_mounts_see, &l, err, errlen); vu_s(out, "]"); }
    if (o.rc) rc = o.rc;
    lp_close(&o); return rc;
}

/* ================================================================ leases, channels */

static void cn_lease_end(void *p) { vu_lease_drop((VuLease *)p); free(p); }
int vcol_lease(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0; const int w = cn_do(&o, ask, n, " do path ms lease ", "take renew check drop", err, errlen);
    const char *path = !w ? cn_need(&o, "path") : NULL; const uint32_t ms = !w || w == 1 ? (uint32_t)lp_in(&o, o.x, "ms", 30000, 1, UINT32_MAX) : 0; const int64_t id = w > 0 ? cn_id(&o, "lease") : 0;
    if (o.rc) rc = o.rc;
    else if (!w) {
        VuLease *l = (VuLease *)edit_xcalloc(sizeof *l); if ((rc = vu_lease_take(path, ms, l, err, errlen))) free(l);
        else { const uint64_t token = l->token; const int64_t until = l->until_ms; vu_f(out, "{\"lease\":%llu,\"token\":%llu,\"until_ms\":%lld}", VU_U(cn_hold(CN_LEASE, l, cn_lease_end)), VU_U(token), (long long)until); }
    } else if (w == 3) rc = cn_close(CN_LEASE, id, err, errlen);
    else {
        CnHeld *h = cn_use(CN_LEASE, id, 1, err, errlen); if (!h) rc = VU_E_NOTFOUND;
        else { VuLease *l = (VuLease *)h->p; if (!(rc = w == 1 ? vu_lease_renew(l, ms, err, errlen) : vu_lease_check(l, err, errlen))) vu_f(out, "{\"lease\":%lld,\"token\":%llu,\"until_ms\":%lld}", (long long)id, VU_U(l->token), (long long)l->until_ms); cn_back(h); }
    }
    lp_close(&o); return rc;
}
typedef struct { uint8_t *p; uint64_t n; } CnValue;
static void cn_channel_end(void *p) { WkChan *c = (WkChan *)p; CnValue v; wk_chan_close(c); while (!wk_recv(c, &v, 0)) free(v.p); wk_chan_free(c); }
int vcol_channel(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0; const int w = cn_do(&o, ask, n, " do size channel value ms ", "new send receive close free", err, errlen);
    const int64_t id = w > 0 ? cn_id(&o, "channel") : 0, ms = w == 1 || w == 2 ? lp_in(&o, o.x, "ms", -1, -1, INT64_MAX / 2) : 0; const uint32_t size = !w ? (uint32_t)lp_in(&o, o.x, "size", 64, 1, 1 << 20) : 0;
    if (o.rc) rc = o.rc;
    else if (!w) { WkChan *c = wk_chan_new(sizeof(CnValue), size); if (!c) rc = vu_fail(err, errlen, VU_E_LIMIT, "no memory for a channel"); else vu_f(out, "{\"channel\":%llu}", VU_U(cn_hold(CN_CHANNEL, c, cn_channel_end))); }
    else if (w == 4) rc = cn_close(CN_CHANNEL, id, err, errlen);
    else {
        CnHeld *h = cn_use(CN_CHANNEL, id, 0, err, errlen); WkChan *c = h ? (WkChan *)h->p : NULL; int64_t r = 0; CnValue v = {NULL, 0};
        if (!h) rc = VU_E_NOTFOUND;
        else if (w == 3) wk_chan_close(c);
        else if (w == 1) {
            const int64_t x = ov_get(&o.d, o.x, "value"); WJBuf b = {NULL, 0, 0}; if (x < 0) wjb_put(&b, "null", 4); else wj_dump(&o.d, (uint64_t)x, 0, &b);
            v.p = b.p; v.n = b.n; if ((r = wk_send(c, &v, ms))) free(v.p);
        } else if (!(r = wk_recv(c, &v, ms))) { vu_s(out, "{\"value\":"); wjb_put(out, v.p, v.n); vu_s(out, "}"); free(v.p); }
        else if (r == WK_CLOSED) { r = 0; vu_s(out, "{\"closed\":true}"); }
        if (h) cn_back(h);
        if (r) rc = r == WK_NOT_YET ? vu_fail(err, errlen, VU_E_BUSY, w == 1 ? "the channel is full" : "nothing came") : r == WK_CLOSED ? vu_fail(err, errlen, VU_E_ARG, "the channel is closed") : vu_fail(err, errlen, VU_E_OTHER, "the task was ended");
    }
    lp_close(&o); return rc;
}

/* ================================================================ a file on another computer */

typedef struct { VsoClient *c; char *name; } CnFar;
static void cn_far_end(void *p) { CnFar *f = (CnFar *)p; vso_unmount(f->name); free(f->name); vso_close(f->c); free(f); }
int vcol_far_open(const char *address, const char *key, const char *password, const char *server, const char *path, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; char fp[65]; VslKey *k = NULL; CnFar *f = (CnFar *)edit_xcalloc(sizeof *f);
    int rc = !address || !key || !path ? vu_fail(err, errlen, VU_E_ARG, "'address', 'key' (a file NAME.key) and 'path' (there) are needed") : vso_who(server, fp, err, errlen);
    if (!rc) rc = vsl_key_read(&k, key, password, err, errlen);
    if (!rc) rc = vso_open(address, k, fp, &f->c, err, errlen);
    vsl_key_free(k);
    if (!rc) rc = vso_mount(f->c, path, &f->name, err, errlen);
    if (rc) { if (f->c) vso_close(f->c); free(f); return rc; }
    char *name = v9_strdup(f->name); vu_f(out, "{\"far\":%llu,\"name\":", VU_U(cn_hold(CN_FAR, f, cn_far_end))); vu_q(out, name); vu_s(out, "}"); free(name); return VU_OK;
}
int vcol_far_close(int64_t far, char *err, size_t errlen) { VU_ERR; return cn_close(CN_FAR, far, err, errlen); }

/* ================================================================ parts of one tree or graph */

static int cn_wanted(LpOpt *o, const char *const *f, uint32_t nf, int all, const uint8_t *name, uint32_t len) { (void)o; if (!nf) return all; for (uint32_t k = 0; k < nf; k++) if (strlen(f[k]) == len && !memcmp(f[k], name, len)) return 1; return 0; }
static int cn_data_say(LpOpt *o, const W5NodeData *d, uint64_t at, const char *const *f, uint32_t nf, WJBuf *b, char *err, size_t errlen) {      /* behind an open { */
    if (d->has_kind) { vu_s(b, b->p[b->n - 1] != '{' ? ",\"kind\":" : "\"kind\":"); if (w5v_json(&d->kind, at, 0, b)) goto bad; }
    if (d->has_key) { vu_s(b, b->p[b->n - 1] != '{' ? ",\"key\":" : "\"key\":"); if (w5v_json(&d->key, at, 0, b)) goto bad; }
    int some = 0;
    for (uint32_t k = 0; k < d->nfields; k++) if (cn_wanted(o, f, nf, 1, d->names[k], d->name_len[k])) {
        vu_s(b, some++ ? "," : b->p[b->n - 1] != '{' ? ",\"fields\":{" : "\"fields\":{"); wj_quote(d->names[k], d->name_len[k], 0, b); vu_s(b, ":"); if (w5v_json(&d->fields[k], at, 0, b)) goto bad;
    }
    if (some) vu_s(b, "}");
    return 0;
bad: return vu_fail(err, errlen, VU_E_UNSUPPORTED, "these values have no form in JSON");
}
int vcol_nodes(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0; uint32_t nf = 0, lc = 0, col = 0; const char *const *f = NULL; W5Many *s = NULL; W5R *r = NULL; uint64_t at = 0;
    enum { TREE, CHILDREN, SUBTREE, VALUES, GRAPH, NEXT_TO, TOUCHING };
    const int w = cn_do(&o, ask, n, " do path column row version node fields field first count arriving ", "tree children subtree values graph near touching", err, errlen);
    const char *path = w < 0 ? NULL : cn_need(&o, "path"), *name = w < 0 ? NULL : cn_need(&o, "column"), *field = w == VALUES ? cn_need(&o, "field") : NULL;
    const uint64_t row = w < 0 ? 0 : cn_u(&o, "row", 0), ver = w < 0 ? 0 : cn_u(&o, "version", 0), first = cn_u(&o, "first", 0), count = cn_u(&o, "count", INT64_MAX); const int64_t node = lp_in(&o, o.x, "node", -1, 0, INT64_MAX); const int in = w >= 0 && lp_flag(&o, "arriving");
    if (w == TREE || w == GRAPH) f = lp_texts(&o, "fields", &nf);
    if (node < 0 && (w == SUBTREE || w >= NEXT_TO)) lp_bad(&o, "node", "given");
    if (o.rc) { rc = o.rc; goto out; }
    s = ver ? w5set_open_at(path, 2, ver, err, errlen) : w5set_open(path, 2, err, errlen); if (!s) { rc = vu_classify(0, err); goto out; }
    for (col = 0; col < w5set_ncols(s); col++) { uint32_t len; const uint8_t *q = w5set_col_name(s, col, &len); if (q && len == strlen(name) && !memcmp(q, name, len)) break; }
    if (col == w5set_ncols(s)) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no column '%.200s'", name); goto out; }
    if (ov_one(s, col, row, &r, &lc, &at, err, errlen)) { rc = vu_classify(0, err); goto out; }
#define CN_BAD(call) if (call) { rc = vu_classify(0, err); goto out; }
    if (w <= SUBTREE) {
        W5Tree t; memset(&t, 0, sizeof t); CN_BAD(w5t_read(r, lc, at, 1, w == TREE, &t, err, errlen))
        const uint64_t m = t.valid && !(t.valid[0] & 1) ? 0 : t.ends[0];
        if (node >= 0 && (uint64_t)node >= m) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no node %lld", (long long)node);
        else if (w == TREE) { vu_s(out, "{\"nodes\":["); for (uint64_t k = 0; k < m && !rc; k++) { vu_f(out, "%s{\"parent\":%lld,\"depth\":%u", k ? "," : "", (long long)t.parent[k], (unsigned)t.depth[k]); rc = cn_data_say(&o, &t.d, k, f, nf, out, err, errlen); vu_s(out, "}"); } vu_s(out, "]}"); }
        else if (w == SUBTREE) {                                       /* breadth first its nodes do not stand together: then by their parents */
            const uint64_t z = w5t_subtree(&t, 0, (uint64_t)node); vu_s(out, "{\"nodes\":["); int some = 0;
            if (z) for (uint64_t k = 0; k < z; k++) vu_f(out, "%s%llu", some++ ? "," : "", VU_U((uint64_t)node + k));
            else { uint8_t *is = (uint8_t *)edit_xcalloc(m); is[node] = 1; for (uint64_t k = (uint64_t)node; k < m; k++) { if (t.parent[k] >= 0 && is[t.parent[k]]) is[k] = 1; if (is[k]) vu_f(out, "%s%llu", some++ ? "," : "", VU_U(k)); } free(is); }
            vu_s(out, "]}");
        } else {
            const uint64_t z = m ? w5t_children(&t, 0, node < 0 ? UINT64_MAX : (uint64_t)node, NULL, 0) : 0; uint64_t *c = (uint64_t *)edit_xcalloc((z + 1) * 8); if (z) w5t_children(&t, 0, node < 0 ? UINT64_MAX : (uint64_t)node, c, z);
            vu_s(out, "{\"nodes\":["); for (uint64_t k = 0; k < z; k++) vu_f(out, "%s%llu", k ? "," : "", VU_U(c[k])); vu_s(out, "]}"); free(c);
        }
        w5t_free(&t);
    } else if (w == VALUES) {
        uint64_t a = 0, m = 0; uint32_t k = 0, len, all = w5t_fields(r, lc); CN_BAD(w5t_nodes(r, lc, at, &a, &m, err, errlen))
        for (; k < all; k++) { const uint8_t *q = w5t_field_name(r, lc, k, &len); if (q && len == strlen(field) && !memcmp(q, field, len)) break; }
        if (k == all) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the nodes have no field '%.200s'", field); goto out; }
        const uint64_t from = first > m ? m : first, z = count > m - from ? m - from : count; vu_s(out, "{\"values\":[");
        if (z) { W5Val v; memset(&v, 0, sizeof v); CN_BAD(w5t_field(r, lc, k, a + from, z, &v, err, errlen)) for (uint64_t q = 0; q < z && !rc; q++) { if (q) vu_s(out, ","); if (w5v_json(&v, q, 0, out)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "these values have no form in JSON"); } w5v_free(&v); }
        vu_s(out, "]}");
    } else if (w == GRAPH) {
        W5Graph g; memset(&g, 0, sizeof g); CN_BAD(w5g_read(r, lc, at, 1, 1, &g, err, errlen)) const int none = g.valid && !(g.valid[0] & 1); const uint64_t nn = none ? 0 : g.node_ends[0], ne = none ? 0 : g.edge_ends[0];
        vu_f(out, "{\"directed\":%s,\"nodes\":[", g.directed == W5G_DIRECTED ? "true" : g.directed == W5G_UNDIRECTED ? "false" : "null");
        for (uint64_t k = 0; k < nn && !rc; k++) { vu_s(out, k ? ",{" : "{"); rc = cn_data_say(&o, &g.nodes, k, f, nf, out, err, errlen); vu_s(out, "}"); }
        vu_s(out, "],\"edges\":[");
        for (uint64_t k = 0; k < ne && !rc; k++) {
            vu_s(out, k ? ",{" : "{");
            if (!g.wide) vu_f(out, "\"source\":%lld,\"target\":%lld", (long long)g.source[k], (long long)g.target[k]);
            else { vu_s(out, "\"members\":["); for (uint64_t q = k ? g.member_ends[k - 1] : 0, z = q; q < g.member_ends[k]; q++) vu_f(out, "%s[%lld,%u]", q > z ? "," : "", (long long)g.member[q], g.side ? (unsigned)g.side[q] : 0u); vu_s(out, "]"); }
            if (g.mixed) vu_f(out, ",\"directed\":%s", g.mixed[k] ? "true" : "false");
            rc = cn_data_say(&o, &g.edges, k, f, nf, out, err, errlen); vu_s(out, "}");
        }
        vu_s(out, "]}"); w5g_free(&g);
    } else {
        uint64_t *e = NULL, *other = NULL, m = 0; uint8_t *side = NULL; static const char *const sides[] = {"neither", "leaves", "arrives"};
        int bad = w == NEXT_TO ? w5g_near(r, lc, at, (uint64_t)node, in, &e, &other, &m, err, errlen) : w5g_touching(r, lc, at, (uint64_t)node, &e, &side, &m, err, errlen);
        if (bad && strstr(err, "not indexed")) {                       /* the file has no list for this question: all edges are looked at */
            W5Graph g; memset(&g, 0, sizeof g); err[0] = 0; CN_BAD(w5g_read(r, lc, at, 1, 0, &g, err, errlen)) const uint64_t ne = g.valid && !(g.valid[0] & 1) ? 0 : g.edge_ends[0], nn = ne ? g.node_ends[0] : 0;
            if (g.wide != (w == TOUCHING)) rc = vu_fail(err, errlen, VU_E_ARG, g.wide ? "its edges have any number of nodes: touching" : "its edges have two nodes: near");
            else if ((uint64_t)node >= nn) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no node %lld", (long long)node);
            else {
                const uint64_t all = g.wide && ne ? g.member_ends[ne - 1] : ne; e = (uint64_t *)edit_xcalloc((all + 1) * 8); if (g.wide) side = (uint8_t *)edit_xcalloc(all + 1); else other = (uint64_t *)edit_xcalloc((all + 1) * 8);
                if (g.wide) { for (uint64_t k = 0, q = 0; k < ne; k++) for (; q < g.member_ends[k]; q++) if (g.member[q] == node) { side[m] = g.side ? g.side[q] : 0; e[m++] = k; } }
                else for (uint64_t k = 0; k < ne; k++) if ((in ? g.target : g.source)[k] == node) { other[m] = (uint64_t)(in ? g.source : g.target)[k]; e[m++] = k; }
            }
            w5g_free(&g); bad = 0; if (rc) goto out;
        }
        CN_BAD(bad)
        vu_s(out, "{\"edges\":["); for (uint64_t k = 0; k < m; k++) { vu_f(out, "%s{\"edge\":%llu", k ? "," : "", VU_U(e[k])); if (other) vu_f(out, ",\"node\":%llu", VU_U(other[k])); else cn_kv(out, "side", side && side[k] < 3 ? sides[side[k]] : "neither"); vu_s(out, "}"); }
        vu_s(out, "]}"); free(e); free(other); free(side);
    }
#undef CN_BAD
out:
    if (s) w5set_close(s);
    free((void *)(uintptr_t)f); lp_close(&o); return rc;
}
