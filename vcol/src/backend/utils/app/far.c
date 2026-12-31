/* far.c: servers. Files on another computer, where `vcol net serve` runs, are folders of the page as well: folder 1000 and the number of the server. A page that uses one has a line to it: one connection of
 * `vcol net` that is kept, with a thread that hears. Questions go there as they are and answers come back as they are, so a file there can do what a file here can, at the price of one way there and back.
 *
 * WHEN A LINE BREAKS it is made again, by itself, until somebody ends it. The files on it are closed then: the page hears of both and opens them again. A question that only reads fails at once and can be asked
 * again. A change that was on its way is never sent twice: its answer waits until the server has said what became of it (host.c, Ended), also when the server itself was started anew meanwhile.
 *
 * LONG WORK runs in the thread of its file as always, with a connection of its own, so it goes on without its page and outlives a break: files to be read are taken in here first and then sent, and go on where they were after a break; exports and
 * copies are made there and written here, or into the folder there when that was chosen.
 *
 * WHAT THE PAGE HEARS of a server: its name, its address when that is a name, its state and the rights. Keys and passwords stay here. The list is the file "servers" among the settings of this account, own keys
 * lie in "keys" beside it; keys in the folders that vcol app was started with can be used as well. A password is never stored: it is asked for once in every run. */

enum { WAP_OFF, WAP_COMES, WAP_READY, WAP_LOST, WAP_REFUSED, WAP_LOCKED };      /* the states of a line. LOST: it is tried again; REFUSED, LOCKED (the key has a password): it is not */
#define WAP_OWN (1ull << 62)                                          /* numbers of questions that the page has not asked: above all of its own */
typedef struct WapServer { uint32_t no; char *name, *address, *key, server[65]; int64_t used; VslKey *k; } WapServer;      /* key: whole path; k: read already */
/* what a server says of itself. run: which start of it; boot: of its machine, 0: it can write no notes; version: what both sides know */
typedef struct { uint8_t run[16]; uint64_t boot; uint32_t version; char rights[8]; } WapThere;
/* a question that waits for its answer. sent: it has gone out; unsure: the line broke behind it, and token is the one of that line */
typedef struct WapOn { struct WapOn *next; uint64_t id; int kind, change, sent, unsure; uint8_t token[16]; WapThere there; WapFile *opens; uint8_t *p; uint64_t n; } WapOn;
typedef struct WapLine {
    WapConn *c; uint32_t no; pthread_t t; pthread_mutex_t mu, wm; pthread_cond_t some;      /* mu: all but l; wm: who writes to l, and l itself changes only with both */
    int state, want, quit, hurry, was; uint32_t session, pause; uint64_t retry_at, sent; char text[400]; uint8_t token[16]; WapThere there;
    VsoLink *l; WapOn *on;
} WapLine;

/* ---- the list */
static void wap_server_free(WapServer *s) { free(s->name); free(s->address); free(s->key); vsl_key_free(s->k); memset(s, 0, sizeof *s); }
static void wap_servers_free(Wap *a) { for (uint32_t k = 0; k < a->nserver; k++) wap_server_free(&a->server[k]); free(a->server); a->server = NULL; a->nserver = 0; }
static char *wap_settings(const char *name, int make) { char *d, *p, e[300]; if (vos_dir(VOS_CONFIG, make, &d, e, sizeof e)) return NULL; p = vu_path(d, name); free(d); return p; }
static WapServer *wap_server_of(Wap *a, uint32_t no) { for (uint32_t k = 0; k < a->nserver; k++) if (a->server[k].no == no) return &a->server[k]; return NULL; }
static void wap_servers_load(Wap *a) {                                /* with a->sm. Another vcol app may have changed it */
    char *p = wap_settings("servers", 0), e[300]; uint8_t *b = NULL; uint64_t n = 0; WJDoc j; wj_init(&j);
    const int64_t top = p && !vu_get_file(p, 4u << 20, &b, &n, e, sizeof e) ? wj_parse(&j, b, n) : -1, list = top >= 0 && j.node[top].t == WJ_OBJ ? ov_get(&j, top, "servers") : -1;
    WapServer *was = a->server; const uint32_t nwas = a->nserver; a->server = NULL; a->nserver = 0;
    if (list >= 0 && j.node[list].t == WJ_ARR) {
        a->server_next = (uint32_t)ov_int(&j, top, "next"); a->server = (WapServer *)edit_xcalloc(((size_t)j.node[list].n + 1) * sizeof *a->server);
        for (uint64_t k = 0, x = (uint64_t)list + 1; k < j.node[list].n; k++, x = wj_next(&j, x)) {
            WapServer s; memset(&s, 0, sizeof s); if (j.node[x].t != WJ_OBJ) continue;
            char *fp = vj_dup(&j, ov_get(&j, (int64_t)x, "server")); s.no = (uint32_t)ov_int(&j, (int64_t)x, "no"); s.name = vj_dup(&j, ov_get(&j, (int64_t)x, "name")); s.address = vj_dup(&j, ov_get(&j, (int64_t)x, "address"));
            s.key = vj_dup(&j, ov_get(&j, (int64_t)x, "key")); s.used = (int64_t)ov_int(&j, (int64_t)x, "used");
            if (fp && strlen(fp) == 64 && strspn(fp, "0123456789abcdef") == 64 && s.no && s.no < 1u << 30 && s.name && s.address && s.key && !wap_server_of(a, s.no)) {
                memcpy(s.server, fp, 65); if (s.no >= a->server_next) a->server_next = s.no + 1;
                for (uint32_t z = 0; z < nwas; z++) if (was[z].no == s.no && was[z].k && !strcmp(was[z].key, s.key)) { s.k = was[z].k; was[z].k = NULL; }
                a->server[a->nserver++] = s;
            } else wap_server_free(&s);
            free(fp);
        }
    }
    if (!a->server_next) a->server_next = 1;
    for (uint32_t z = 0; z < nwas; z++) wap_server_free(&was[z]);
    free(was); free(b); free(p); wj_free(&j);
}
static int wap_servers_save(Wap *a, char *err, size_t errlen) {       /* with a->sm */
    char *p = wap_settings("servers", 1); WJBuf o = {NULL, 0, 0}; if (!p) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no folder for the settings of this account");
    vu_f(&o, "{\"next\":%u,\"servers\":[", a->server_next);
    for (uint32_t k = 0; k < a->nserver; k++) {
        const WapServer *s = &a->server[k]; vu_f(&o, "%s\n{\"no\":%u,\"name\":", k ? "," : "", s->no); vu_q(&o, s->name); vu_s(&o, ",\"address\":"); vu_q(&o, s->address); vu_s(&o, ",\"key\":"); vu_q(&o, s->key);
        vu_f(&o, ",\"server\":\"%s\",\"used\":%lld}", s->server, (long long)s->used);
    }
    vu_s(&o, "\n]}\n");
    char *t = tmp_name(p, "take"); int rc = t ? VU_OK : vu_fail(err, errlen, VU_E_OTHER, "no random numbers");      /* only for this account */
    const int fd = t ? v9_open(t, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600) : -1;
    if (t && (fd < 0 || wall(fd, o.p, o.n, 0) || v9_fsync(fd))) rc = VU_SYS(p);
    if (fd >= 0) v9_close_fd(fd);
    if (!rc && v9_rename_replace(t, p)) rc = VU_SYS(p);
    if (rc && t) v9_unlink(t);
    free(t); free(o.p); free(p); return rc;
}
static int wap_hidden(const char *address) {                          /* a number of a computer is not shown; a name is */
    const char *colon = strrchr(address, ':'); const size_t n = *address == '[' ? 0 : colon ? (size_t)(colon - address) : strlen(address);
    for (size_t k = 0; k < n; k++) if (!isdigit((unsigned char)address[k]) && address[k] != '.') return 0;
    return 1;
}
static void wap_plain(char *text, const char *address, size_t room) {      /* a message, without the address when that is not shown */
    const char *at = wap_hidden(address) ? strstr(text, address) : NULL; if (!at) return;
    char *t = vu_dup(text, strlen(text)); const size_t from = (size_t)(at - text); snprintf(text, room, "%.*sthe server%s", (int)from, t, t + from + strlen(address)); free(t);
}
static int wap_file_name(const char *s) { const size_t n = strlen(s); return n <= 100 && !strchr(s, '/') && vso_part_ok(s, n) && vk()->utf8((const uint8_t *)s, n); }      /* one name, that leads nowhere else */
/* own keys. id: "own:NAME", "2:NAME.key" for one in folder 2, or "path:" and the whole path of one elsewhere, as the person has typed it. Such a path is never told to the page again */
static char *wap_key_path(const Wap *a, const char *id, char *err, size_t errlen) {
    const char *c = strchr(id, ':'), *name = c ? c + 1 : ""; char *dir = NULL, *p = NULL;
    if (!strncmp(id, "path:", 5)) {
        const size_t n = strlen(name); const char *home = getenv("HOME"); char *t = NULL; int ok = n > 4 && n < 1024 && !strcasecmp(name + n - 4, ".key"); for (size_t k = 0; k < n; k++) ok &= (unsigned char)name[k] >= 32 && name[k] != 127;
#ifdef _WIN32
        if (!home) home = getenv("USERPROFILE");
        const char *start = "C:\\"; const int whole = isalpha((unsigned char)*name) && name[1] == ':' && (name[2] == '/' || name[2] == '\\');
#else
        const char *start = "/"; const int whole = *name == '/';
#endif
        if (ok && whole) t = vu_dup(name, n); else if (ok && !strncmp(name, "~/", 2) && home && *home) t = vu_path(home, name + 2);
        for (char *q = t; q && *q; q++) if (sizeof(void *) && *q == '\\' && whole && *name != '/') *q = '/';
        if (!t) vu_fail(err, errlen, VU_E_ARG, "Give the whole path of the key: it begins with %s or ~/ and ends with .key.", start);
        return t;
    }
    if (wap_file_name(name)) {
        if (!strncmp(id, "own:", 4)) { char *f = vu_join(name, ".key"); if ((dir = wap_settings("keys", 0))) p = vu_path(dir, f); free(f); }
        else if (isdigit((unsigned char)*id) && strtoul(id, NULL, 10) < a->nfolder && vso_ends(name, strlen(name), ".key")) p = vu_path(a->folder[strtoul(id, NULL, 10)].root, name);
    }
    free(dir); if (!p) vu_fail(err, errlen, VU_E_ARG, "which key?");
    return p;
}
static char *wap_key_id(const Wap *a, const char *path) {
    char *dir = vu_dir_of(path), *keys = wap_settings("keys", 0), *id = NULL; const char *name = v9_base(path); const size_t n = strlen(name);
    if (keys && !strcmp(dir, keys) && n > 4) { char *s = vu_dup(name, n - 4); id = vu_join("own:", s); free(s); }
    for (uint32_t k = 0; k < a->nfolder && !id; k++) if (!strcmp(dir, a->folder[k].root)) { char t[16]; snprintf(t, sizeof t, "%u:", k); id = vu_join(t, name); }
    free(dir); free(keys); return id;
}
static void wap_keys(const Wap *a, WJBuf *o) {
    for (int64_t f = -1; f < (int64_t)a->nfolder; f++) {
        char *dir = f < 0 ? wap_settings("keys", 0) : vu_dup(a->folder[f].root, strlen(a->folder[f].root)), **name = NULL; const int64_t n = dir ? sys_names(dir, &name) : 0;
        for (int64_t k = 0; k < n; k++) {
            const size_t m = strlen(name[k]); char *p = vu_path(dir, name[k]), e[300]; VslKey *key = NULL;
            if (wap_file_name(name[k]) && vso_ends(name[k], m, ".key") && !sys_is_link(p) && vsl_key_is(p) == 1) {
                const int rc = vsl_key_read(&key, p, NULL, e, sizeof e); char t[24], *s = vu_dup(name[k], f < 0 ? m - 4 : m);
                if ((!rc && key->kind == VSL_PRIVATE) || rc == VU_E_PERM) {
                    const uint64_t at = pb_open(o, 2); if (f < 0) snprintf(t, sizeof t, "own:"); else snprintf(t, sizeof t, "%u:", (unsigned)f);
                    char *id = vu_join(t, s); pb_str(o, 1, id); free(id); char *shown = vu_dup(name[k], m - 4); pb_str(o, 2, shown); free(shown);
                    if (rc) pb_num(o, 4, 1); else pb_str(o, 3, key->hex);
                    if (f >= 0) pb_str(o, 5, a->folder[f].name);
                    pb_shut(o, at);
                }
                free(s); vsl_key_free(key);
            }
            free(p); free(name[k]);
        }
        free(name); free(dir);
    }
}

/* ---- saying how they are */
static void wap_server_put(WapConn *c, WJBuf *o, const WapServer *s) {      /* with a->sm */
    const uint64_t at = pb_open(o, 1); const char *base = v9_base(s->key); char *name = vu_dup(base, strlen(base) - (vso_ends(base, strlen(base), ".key") ? 4 : 0)), *id = wap_key_id(c->a, s->key);
    pb_num(o, 1, s->no); pb_str(o, 2, s->name); if (wap_hidden(s->address)) pb_num(o, 4, 1); else pb_str(o, 3, s->address);
    pb_str(o, 5, name); if (s->used) pb_int(o, 9, s->used); if (id) pb_str(o, 12, id); pb_str(o, 13, s->server); free(name); free(id);
    for (uint32_t k = 0; k < c->nline; k++) if (c->line[k]->no == s->no) {
        WapLine *n = c->line[k]; pthread_mutex_lock(&n->mu); const uint64_t now = sys_mono_ms();
        if (n->state) pb_num(o, 6, (uint64_t)n->state);
        if (*n->there.rights) pb_str(o, 7, n->there.rights);
        if (n->state == WAP_READY && n->there.version >= 2) pb_num(o, 14, n->there.version);
        if (*n->text && vk()->utf8((const uint8_t *)n->text, strlen(n->text))) pb_str(o, 8, n->text);
        if (n->state == WAP_LOST && n->retry_at > now) pb_num(o, 10, n->retry_at - now);
        pthread_mutex_unlock(&n->mu);
    }
    pb_shut(o, at);
}
static int wap_servers_say(WapConn *c, WJBuf *o, uint64_t id) {       /* all of them, as an answer */
    Wap *a = c->a;
    pthread_mutex_lock(&a->sm); wap_servers_load(a); __atomic_store_n(&c->wants, 1, __ATOMIC_RELAXED);
    wap_new(o, id); const uint64_t at = pb_open(o, 22); for (uint32_t k = 0; k < a->nserver; k++) wap_server_put(c, o, &a->server[k]);
    wap_keys(a, o); pb_num(o, 3, 1); pb_shut(o, at);
    pthread_mutex_unlock(&a->sm); return wap_out(c, o, 1);
}
static void wap_line_says(WapLine *n) {                               /* on any thread, without n->mu */
    WapConn *c = n->c; Wap *a = c->a; WJBuf o = {NULL, 0, 0}; if (!__atomic_load_n(&c->wants, __ATOMIC_RELAXED)) return;
    pthread_mutex_lock(&a->sm); const WapServer *s = wap_server_of(a, n->no);
    if (s) { wap_new(&o, 0); const uint64_t at = pb_open(&o, 22); wap_server_put(c, &o, s); pb_shut(&o, at); (void)wap_out(c, &o, 1); }
    pthread_mutex_unlock(&a->sm); free(o.p);
}
/* how: 1: whether it was done is not known; 2: it was not */
static int wap_cut(WapConn *c, WJBuf *o, uint64_t id, int how, const char *text) {
    wap_new(o, id); const uint64_t at = pb_open(o, 9); pb_int(o, 1, VU_E_IO); pb_str(o, 2, text); pb_num(o, 4, (uint64_t)how); pb_shut(o, at); return wap_out(c, o, 1);
}

/* ---- one connection */
typedef struct { char *name, *address, server[65]; VslKey *k; } WapWay;
static void wap_way_free(WapWay *w) { free(w->name); free(w->address); vsl_key_free(w->k); memset(w, 0, sizeof *w); }
static int wap_way(Wap *a, uint32_t no, WapWay *w, char *err, size_t errlen) {      /* what is needed to get there. VU_E_BUSY: the key has a password */
    int rc = VU_OK; memset(w, 0, sizeof *w);
    pthread_mutex_lock(&a->sm);
    if (!wap_server_of(a, no)) wap_servers_load(a);
    WapServer *s = wap_server_of(a, no);
    if (!s) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "this server is not in the list any more");
    else {
        if (!s->k && (rc = vsl_key_read(&s->k, s->key, NULL, err, errlen)) == VU_E_PERM) rc = vu_fail(err, errlen, VU_E_BUSY, "The key %s has a password.", v9_base(s->key));
        else if (rc) { char *d = vu_dir_of(s->key); vso_hide(err, d); free(d); }
        else if (s->k->kind != VSL_PRIVATE) rc = vu_fail(err, errlen, VU_E_ARG, "%s is not a private key", v9_base(s->key));
        if (!rc && !(w->k = vsl_key_new(VSL_PRIVATE))) rc = vu_fail(err, errlen, VU_E_OTHER, "out of memory");
        if (!rc) { *w->k = *s->k; w->name = vu_dup(s->name, strlen(s->name)); w->address = vu_dup(s->address, strlen(s->address)); memcpy(w->server, s->server, 65); }
    }
    pthread_mutex_unlock(&a->sm);
    if (rc) wap_way_free(w);
    return rc;
}
static int wap_dial(const WapWay *w, const uint8_t token[16], VsoLink **out, WapThere *h, char *err, size_t errlen) {
    memset(h, 0, sizeof *h);
    VsoLink *l = NULL; VsoMsg m; WJBuf in = {NULL, 0, 0}; int rc = vso_link_open(w->address, w->k, w->server, 0, &l, err, errlen); *out = NULL;
    for (int k = 0; k < 2 && !rc; k++) {                              /* the greeting, then the app */
        for (uint32_t v = WAP_VERSION, more = 1; more && !rc; v = 1) {      /* the highest one that is known here. A server from before there was a choice knows only 1 */
            if (k) rc = vso_say(l, VSO_M_APP, v, token, 16, err, errlen);
            if (!rc) { do rc = vso_hear(l, &m, &in, 65536, 15000, NULL, err, errlen); while (!rc && m.kind == VSO_M_WAIT); }
            more = k && rc == VU_E_UNSUPPORTED && v > 1; if (more) rc = 0;
        }
        if (rc > 0 || (!rc && (m.kind != VSO_M_YES || (k && in.n != 16 && in.n < 24)))) rc = vu_fail(err, errlen, VU_E_IO, "the server has ended the connection");
        else if (k && rc == VU_E_UNSUPPORTED) vu_fail(err, errlen, rc, "The Vcol on the server is from before this app, so it does not know its questions. It has to be renewed there.");
        if (!rc && k) { memcpy(h->run, in.p, 16); if (in.n >= 24) { memcpy(&h->boot, in.p + 16, 8); h->version = m.a && m.a < WAP_VERSION ? (uint32_t)m.a : WAP_VERSION; } else h->version = 1; }
        else if (!rc) { WJDoc j; wj_init(&j); const int64_t top = wj_parse(&j, in.p, in.n); char *r = top >= 0 && j.node[top].t == WJ_OBJ ? vj_dup(&j, ov_get(&j, top, "rights")) : NULL; snprintf(h->rights, 8, "%s", r ? r : ""); free(r); wj_free(&j); }
        if (!rc && !k && !strchr(h->rights, 'r')) rc = vu_fail(err, errlen, VU_E_PERM, "Your key may not read on this server.");
    }
    free(in.p);
    if (rc) { if (l) vso_link_close(l); wap_plain(err, w->address, errlen); } else *out = l;
    return rc;
}
/* the next message, for a second at most -> 1: it is there; 0: nothing yet; < 0: broken. It keeps the line alive and finds out when nobody is there any more */
static int wap_hear(VsoLink *l, pthread_mutex_t *wm, uint64_t *heard, uint64_t *sent, VsoMsg *m, WJBuf *in, char *err, size_t errlen) {
    const uint64_t now = sys_mono_ms();
    if (!l->left) {
        const int r = vso_link_next(l, now + 1000);
        if (r == VSO_AGAIN) {
            if (now - *heard > 45000) return vu_fail(err, errlen, VU_E_IO, "the server does not answer any more");
            if (now - __atomic_load_n(sent, __ATOMIC_RELAXED) > 15000) {
                if (wm) pthread_mutex_lock(wm);
                const int rc = vso_say(l, VSO_M_PING, 1, NULL, 0, err, errlen);
                if (wm) pthread_mutex_unlock(wm);
                __atomic_store_n(sent, now, __ATOMIC_RELAXED); if (rc) return rc;
            }
            return 0;
        }
        if (r != 1) return vu_fail(err, errlen, VU_E_IO, "the connection broke");
    }
    const int rc = vso_hear(l, m, in, VSO_ANSWER_MOST, 45000, NULL, err, errlen);
    *heard = sys_mono_ms(); char why[200];
    if (!rc && m->kind == VSO_M_SAID && vcol_safe_wire_say(in->p, in->n, why, sizeof why)) return vu_fail(err, errlen, VU_E_IO, "the server sent a broken answer: %s", why);
    return rc > 0 ? vu_fail(err, errlen, VU_E_IO, "the connection broke") : rc ? rc : 1;
}
static void wap_ask_new(WJBuf *o, uint64_t id) { o->n = 0; pb_num(o, 1, id); }

/* ---- a line */
static void wap_on_free(WapOn *x) { if (x->p) OPENSSL_cleanse(x->p, (size_t)x->n); free(x->p); free(x); }
static int wap_line_write(WapLine *n, const uint8_t *p, uint64_t m) {      /* 0, or it is broken: the thread that hears finds out as well */
    char e[100]; pthread_mutex_lock(&n->wm);
    const int bad = !n->l || vso_say(n->l, VSO_M_APP, 0, p, m, e, sizeof e);
    if (bad && n->l) vso_fd_stop(n->l->fd);
    __atomic_store_n(&n->sent, sys_mono_ms(), __ATOMIC_RELAXED);
    pthread_mutex_unlock(&n->wm); return bad;
}
static void wap_line_state(WapLine *n, int state, const char *text) {
    pthread_mutex_lock(&n->mu); n->state = state; snprintf(n->text, sizeof n->text, "%s", text ? text : ""); pthread_mutex_unlock(&n->mu); wap_line_says(n);
}
/* nobody answers these any more. all: also changes whose end is not known */
static void wap_line_fail(WapLine *n, int all, int64_t code, const char *text) {
    WJBuf o = {NULL, 0, 0}; WapOn *gone = NULL;
    pthread_mutex_lock(&n->mu);
    for (WapOn **p = &n->on, *x; (x = *p);) {
        if (!all && x->sent && x->change) { x->unsure = 1; p = &x->next; continue; }
        *p = x->next; x->next = gone; gone = x;
    }
    pthread_mutex_unlock(&n->mu);
    for (WapOn *x; (x = gone); wap_on_free(x)) {
        gone = x->next; char t[600];
        if (x->sent && x->change) { snprintf(t, sizeof t, "%s. Whether it was done is not known: look before you do it again", text); (void)wap_cut(n->c, &o, x->id, 1, t); }
        else if (code) { snprintf(t, sizeof t, "%s", text); (void)wap_fail(n->c, &o, x->id, code, t); }
        else (void)wap_cut(n->c, &o, x->id, 2, text);
        if (x->opens) __atomic_store_n(&x->opens->dead, 1, __ATOMIC_RELEASE);
    }
    free(o.p);
}
static int wap_line_ended(WapLine *n, const WapOn *x) {               /* asks what became of it */
    WJBuf q = {NULL, 0, 0}; wap_ask_new(&q, WAP_OWN | x->id); const uint64_t at = pb_open(&q, 28); pb_raw(&q, 1, x->token, 16); pb_num(&q, 2, x->id); if (n->there.version >= 2) { pb_raw(&q, 3, x->there.run, 16); pb_num(&q, 4, x->there.boot); } pb_shut(&q, at);
    const int bad = wap_line_write(n, q.p, q.n); free(q.p); return bad;
}
static int wap_line_begins(WapLine *n) {                              /* the connection is there: what waits goes out. Only this thread takes something from the list, so x stays */
    WapConn *c = n->c; int bad = 0; WJBuf o = {NULL, 0, 0};
    pthread_mutex_lock(&n->mu); WapOn *x = n->on; pthread_mutex_unlock(&n->mu);
    while (x && !bad) {
        pthread_mutex_lock(&n->mu); WapOn *const next = x->next; const int late = x->unsure && memcmp(x->there.run, n->there.run, 16) && (n->there.version < 2 || x->there.version < 2), first = !x->sent;
        if (first) { x->sent = 1; memcpy(x->token, n->token, 16); x->there = n->there; }
        if (late) for (WapOn **p = &n->on; *p; p = &(*p)->next) if (*p == x) { *p = next; break; }
        pthread_mutex_unlock(&n->mu);
        if (late) { (void)wap_cut(c, &o, x->id, 1, "The server was started anew while this was on its way. Whether it was done is not known: look before you do it again"); wap_on_free(x); }
        else if (first) bad = wap_line_write(n, x->p, x->n);
        else if (x->unsure) bad = wap_line_ended(n, x);
        x = next;
    }
    free(o.p); return bad;
}
static void wap_line_became(WapLine *n, uint64_t id, PbIn r, WJBuf *o) {      /* the answer of Ended */
    uint64_t state = 0, m = 0; const uint8_t *p = NULL; int rows = 0; char *known = NULL, t[400];
    while (pb_next(&r)) { if (r.f == 1 && !r.w) state = r.v; else if (r.f == 2 && r.w == 2) { p = r.s; m = r.v; } else if (r.f == 3) rows = r.v != 0; else if (r.f == 4) { free(known); known = wap_text(&r); } }
    pthread_mutex_lock(&n->mu); WapOn **q = &n->on, *x; while ((x = *q) && x->id != id) q = &x->next;
    if (x && state != 1) *q = x->next;
    pthread_mutex_unlock(&n->mu);
    if (!x) { free(known); return; }
    if (state == 1) { v9_sleep_ms(200); (void)wap_line_ended(n, x); free(known); return; }
    if (state == 2 && p && !rows) { o->n = 0; wjb_put(o, p, m); (void)wap_out(n->c, o, 0); }      /* it is the answer, late */
    else if (state == 2) (void)wap_cut(n->c, o, id, 1, "The connection to the server broke. It was done, only its answer is lost");
    else if (state >= 4) { snprintf(t, sizeof t, "The server was started anew while this was on its way. %s", known ? known : "Whether it was done is not known: look before you do it again"); (void)wap_cut(n->c, o, id, 1, t); }
    else (void)wap_cut(n->c, o, id, 2, "The connection to the server broke before this was done");
    free(known); wap_on_free(x);
}
static void wap_line_heard(WapLine *n, const WJBuf *in, WJBuf *o) {   /* one Say */
    PbIn r = pb_in(in->p, in->n); uint64_t id = 0; int end = 0, fail = 0, foreign = 0, notice = 1; const uint8_t *b = NULL; uint64_t nb = 0;
    while (pb_next(&r)) { if (r.f == 1 && !r.w) id = r.v; else if (r.f == 2 && !r.w) end = r.v != 0; else { foreign |= !((r.f >= 4 && r.f <= 11) || r.f == 24); notice &= r.f == 11; if (r.f == 9) fail = 1; if (r.f == 24 && r.w == 2) { b = r.s; nb = r.v; } } }
    if (r.bad || foreign || (!id && !notice)) return;                 /* a server speaks of its files only, never of the other servers or of this service */
    if (id & WAP_OWN) { if (b) wap_line_became(n, id & ~WAP_OWN, pb_in(b, nb), o); return; }
    WapOn *x = NULL;
    if (id) {
        pthread_mutex_lock(&n->mu); WapOn **q = &n->on; while ((x = *q) && x->id != id) q = &x->next;
        if (x && (end || fail)) *q = x->next;
        pthread_mutex_unlock(&n->mu);
        if (!x) return;                                               /* nobody waits for it */
    }
    o->n = 0; wjb_put(o, in->p, in->n); (void)wap_out(n->c, o, 0);
    if (x && (end || fail)) { if (fail && x->opens) __atomic_store_n(&x->opens->dead, 1, __ATOMIC_RELEASE); wap_on_free(x); }
    if (o->cap > 4u << 20) { free(o->p); memset(o, 0, sizeof *o); }
}
static void wap_line_wait(WapLine *n, uint32_t ms) {                  /* with n->mu; 0: until somebody wants something */
    if (!ms) { pthread_cond_wait(&n->some, &n->mu); return; }
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += ms / 1000; t.tv_nsec += (long)(ms % 1000) * 1000000; if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    pthread_cond_timedwait(&n->some, &n->mu, &t);
}
static void *wap_line_run(void *own) {
    static const uint32_t pauses[] = {300, 1000, 2000, 5000, 10000};
    WapLine *n = (WapLine *)own; Wap *a = n->c->a; WJBuf in = {NULL, 0, 0}, o = {NULL, 0, 0}; char err[600]; VsoMsg m;
    pthread_mutex_lock(&n->mu);
    while (!n->quit) {
        if (!n->want) { n->was = 0; wap_line_wait(n, 0); continue; }
        if (n->was && n->pause && !n->hurry) {                        /* it broke: a while, then once more */
            const uint64_t now = sys_mono_ms(); if (now < n->retry_at) { wap_line_wait(n, (uint32_t)(n->retry_at - now)); continue; }
        }
        n->hurry = 0; const int was = n->was; pthread_mutex_unlock(&n->mu);
        if (!was) wap_line_state(n, WAP_COMES, NULL);
        WapWay w; VsoLink *l = NULL; uint8_t token[16]; WapThere there; *err = 0;
        int rc = v9_random_bytes(token, 16) ? vu_fail(err, sizeof err, VU_E_OTHER, "no random numbers") : wap_way(a, n->no, &w, err, sizeof err);
        if (!rc) { rc = wap_dial(&w, token, &l, &there, err, sizeof err); wap_way_free(&w); }
        if (rc) {
            const int again = was && rc != VU_E_PERM && rc != VU_E_BUSY && rc != VU_E_ARG && rc != VU_E_UNSUPPORTED && !(rc == VU_E_NOTFOUND && strstr(err, "in the list"));
            pthread_mutex_lock(&n->mu);
            if (again && n->want) { const uint32_t k = n->pause < 4 ? n->pause++ : 4; n->retry_at = sys_mono_ms() + pauses[k]; pthread_mutex_unlock(&n->mu); wap_line_state(n, WAP_LOST, err); pthread_mutex_lock(&n->mu); continue; }
            n->want = n->was = 0; pthread_mutex_unlock(&n->mu);
            wap_line_state(n, rc == VU_E_BUSY ? WAP_LOCKED : rc == VU_E_PERM || rc == VU_E_UNSUPPORTED ? WAP_REFUSED : WAP_OFF, err);
            wap_line_fail(n, 1, rc == VU_E_BUSY ? VU_E_PERM : rc, err);
            pthread_mutex_lock(&n->mu); continue;
        }
        pthread_mutex_lock(&n->wm); pthread_mutex_lock(&n->mu);
        n->l = l; memcpy(n->token, token, 16); n->there = there; n->was = 1; n->pause = 0; n->state = WAP_READY; *n->text = 0;
        const int over = n->quit || !n->want;
        pthread_mutex_unlock(&n->mu); pthread_mutex_unlock(&n->wm);
        pthread_mutex_lock(&a->sm); { WapServer *s = wap_server_of(a, n->no); const int64_t now = vu_now_ms(); if (s && now - s->used > 60000) { char e[300]; wap_servers_load(a); if ((s = wap_server_of(a, n->no))) { s->used = now; (void)wap_servers_save(a, e, sizeof e); } } } pthread_mutex_unlock(&a->sm);
        uint64_t heard = sys_mono_ms(); int r = over || wap_line_begins(n) ? -1 : 0;
        wap_line_says(n);
        while (r >= 0) {
            r = wap_hear(l, &n->wm, &heard, &n->sent, &m, &in, err, sizeof err);
            if (r == 1 && m.kind == VSO_M_SAID) wap_line_heard(n, &in, &o); else if (r == 1 && m.kind != VSO_M_YES && m.kind != VSO_M_WAIT) r = -1;
            if (in.cap > 4u << 20) { free(in.p); memset(&in, 0, sizeof in); }
        }
        pthread_mutex_lock(&n->wm); pthread_mutex_lock(&n->mu);
        n->l = NULL; __atomic_store_n(&n->c->cuts, 1, __ATOMIC_RELEASE); __atomic_add_fetch(&n->session, 1, __ATOMIC_RELEASE); const int want = n->want && !n->quit; n->pause = 1; n->retry_at = sys_mono_ms() + pauses[0];
        pthread_mutex_unlock(&n->mu); pthread_mutex_unlock(&n->wm);
        vso_link_close(l);
        wap_line_state(n, want ? WAP_LOST : WAP_OFF, want ? "The connection broke." : NULL);
        wap_line_fail(n, !want, 0, "The connection to the server broke");
        pthread_mutex_lock(&n->mu);
    }
    pthread_mutex_unlock(&n->mu);
    wap_line_fail(n, 1, 0, "The page has gone");
    free(in.p); free(o.p); return NULL;
}
static WapLine *wap_line_of(WapConn *c, uint32_t no) { for (uint32_t k = 0; k < c->nline; k++) if (c->line[k]->no == no) return c->line[k]; return NULL; }
static WapLine *wap_line(WapConn *c, uint32_t no, char *err, size_t errlen) {      /* only on the thread of the page */
    WapLine *n = wap_line_of(c, no); if (n) return n;
    if (c->nline == WAP_LINES) { vu_fail(err, errlen, VU_E_LIMIT, "too many servers at once"); return NULL; }
    n = (WapLine *)edit_xcalloc(sizeof *n); n->c = c; n->no = no; pthread_mutex_init(&n->mu, NULL); pthread_mutex_init(&n->wm, NULL); pthread_cond_init(&n->some, NULL);
    if (pthread_create(&n->t, NULL, wap_line_run, n)) { pthread_cond_destroy(&n->some); pthread_mutex_destroy(&n->wm); pthread_mutex_destroy(&n->mu); free(n); vu_fail(err, errlen, VU_E_FULL, "no more threads"); return NULL; }
    pthread_mutex_lock(&c->a->sm); c->line[c->nline++] = n; pthread_mutex_unlock(&c->a->sm);      /* wap_server_put looks through them */
    return n;
}
static void wap_line_want(WapLine *n, int want) {                     /* 1: now, also when it waits after a break; 0: no more */
    pthread_mutex_lock(&n->wm); pthread_mutex_lock(&n->mu); n->want = want; n->hurry = want; if (!want && n->l) vso_fd_stop(n->l->fd);
    const int idle = !want && !n->l; if (idle) n->state = WAP_OFF, *n->text = 0;
    pthread_cond_signal(&n->some); pthread_mutex_unlock(&n->mu); pthread_mutex_unlock(&n->wm);
    if (idle) { wap_line_says(n); wap_line_fail(n, 1, 0, "The connection to the server was ended"); }
}
/* a question for a server. p: the whole Ask */
static int wap_line_ask(WapLine *n, uint64_t id, int kind, int change, WapFile *opens, const uint8_t *p, uint64_t m, WJBuf *o) {
    WapOn *x = (WapOn *)edit_xcalloc(sizeof *x); int go, lost;
    x->id = id; x->kind = kind; x->change = change; x->opens = opens;
    pthread_mutex_lock(&n->mu);
    go = n->state == WAP_READY; lost = n->state == WAP_LOST;
    if (!lost) {
        if (go) { x->sent = 1; memcpy(x->token, n->token, 16); x->there = n->there; }
        else { x->p = (uint8_t *)edit_xmalloc((size_t)m + 1); memcpy(x->p, p, (size_t)m); x->n = m; n->want = 1; pthread_cond_signal(&n->some); }
        WapOn **q = &n->on; while (*q) q = &(*q)->next;
        *q = x;
    }
    pthread_mutex_unlock(&n->mu);
    if (lost) { if (opens) opens->dead = 1; free(x); return wap_cut(n->c, o, id, 2, "There is no connection to the server"); }
    if (go) (void)wap_line_write(n, p, m);                            /* when it breaks, the thread of the line says so */
    return 0;
}

/* ---- the page */
static void wap_far_sweep(WapConn *c) {                               /* files of a line that broke, and those that could not be opened */
    if (!c->nline) return;
    for (uint32_t k = 0; k < WAP_FILES; k++) {
        WapFile *f = c->file[k];
        if (f && f->line && (__atomic_load_n(&f->dead, __ATOMIC_ACQUIRE) || f->born != __atomic_load_n(&f->line->session, __ATOMIC_ACQUIRE))) { c->file[k] = NULL; wap_file_leave(f); }
    }
}
static int wap_far_open(WapConn *c, WapLine *n, uint64_t id, const char *path, int create, WJBuf *o, char *err, size_t errlen) {
    uint32_t k = 0; char *dir; while (k < WAP_FILES && c->file[k]) k++;
    if (k == WAP_FILES) return vu_fail(err, errlen, VU_E_LIMIT, "too many files are open");
    int rc = vos_dir(VOS_CACHE, 1, &dir, err, errlen); if (rc) return rc;
    WapFile *f = (WapFile *)edit_xcalloc(sizeof *f); WJBuf q = {NULL, 0, 0};
    f->c = c; f->a = c->a; f->no = ++c->last; f->folder = WAP_FAR + n->no; f->server = n->no; f->there = vu_dup(path, strlen(path)); f->path = vu_path(dir, "server"); free(dir); pthread_mutex_init(&f->mu, NULL);
    for (int z = 0; z < WAP_LANES; z++) { f->lane[z].f = f; f->lane[z].change = z; pthread_cond_init(&f->lane[z].some, NULL); }
    f->line = n; f->born = __atomic_load_n(&n->session, __ATOMIC_ACQUIRE); c->file[k] = f;
    wap_ask_new(&q, id); const uint64_t at = pb_open(&q, 4); pb_str(&q, 2, path); if (create) pb_num(&q, 3, 1); pb_num(&q, 4, f->no); pb_shut(&q, at);
    rc = wap_line_ask(n, id, 4, 0, f, q.p, q.n, o); free(q.p); return rc;      /* making a file is no change that could be done twice: a file that is there is refused */
}
static void wap_far_cancel(WapConn *c, uint64_t id) {
    for (uint32_t k = 0; k < c->nline; k++) {
        WapLine *n = c->line[k]; int there = 0; pthread_mutex_lock(&n->mu); for (WapOn *x = n->on; x; x = x->next) there |= x->id == id && x->sent; there &= n->state == WAP_READY; pthread_mutex_unlock(&n->mu);
        if (there) { WJBuf q = {NULL, 0, 0}; wap_ask_new(&q, WAP_OWN); const uint64_t at = pb_open(&q, 9); pb_num(&q, 1, id); pb_shut(&q, at); (void)wap_line_write(n, q.p, q.n); free(q.p); }
    }
}
static int wap_desk(WapConn *c, uint64_t id, PbIn r, char *err, size_t errlen);
/* 1: this question was about a server, and rc says how that went; 0: it is one for here */
static int wap_far(WapConn *c, const WJBuf *q, uint64_t id, uint32_t kind, PbIn r, WapFile *f, int change, int *rc, WJBuf *o, char *err, size_t errlen) {
    if (kind == 25) { *rc = 0; (void)wap_servers_say(c, o, id); return 1; }
    if (kind == 26) { *rc = wap_desk(c, id, r, err, errlen); return 1; }
    if (kind == 9) { uint64_t of = 0; while (pb_next(&r)) if (r.f == 1) of = r.v; if (of) wap_far_cancel(c, of); return 0; }
    if (kind == 3 || kind == 4) {
        uint64_t folder = 0; char *rel = NULL; int bad = 0, create = 0;      /* create: field 3; of a list: also other files */
        while (pb_next(&r)) { if (r.f == 1) folder = r.v; else if (r.f == 2) { free(rel); bad |= !(rel = wap_text(&r)); } else if (r.f == 3) create = r.v != 0; }
        if (folder < WAP_FAR || folder >= UINT32_MAX) { free(rel); return 0; }
        WapLine *n = bad || r.bad ? NULL : wap_line(c, (uint32_t)folder - WAP_FAR, err, errlen);
        if (bad || r.bad) *rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
        else if (!n) *rc = VU_E_LIMIT;
        else if (kind == 4) *rc = wap_far_open(c, n, id, rel ? rel : "", create, o, err, errlen);
        else { WJBuf b = {NULL, 0, 0}; wap_ask_new(&b, id); const uint64_t at = pb_open(&b, 3); if (rel) pb_str(&b, 2, rel); if (create) pb_num(&b, 3, 1); pb_shut(&b, at); (void)wap_line_ask(n, id, 3, 0, NULL, b.p, b.n, o); free(b.p); *rc = 0; }
        if (*rc > 0) *rc = 0;
        free(rel); return 1;
    }
    if (f && f->line && kind == 32) { *rc = vu_fail(err, errlen, VU_E_PERM, "when a file on a server is saved is set on its computer"); return 1; }
    if (f && f->line && kind == 31) { *rc = vu_fail(err, errlen, VU_E_PERM, "a cluster of files is changed on its computer"); return 1; }
    if (f && f->line && kind == 29) {
        pthread_mutex_lock(&f->line->mu); const int old = f->line->state == WAP_READY && f->line->there.version < 3; pthread_mutex_unlock(&f->line->mu);
        if (old) { *rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "The Vcol on this server is older and cannot show the history here"); return 1; }
        *rc = 0; (void)wap_line_ask(f->line, id, 29, 0, NULL, q->p, q->n, o); return 1;
    }
    if (!f || !f->line || kind >= 20) return 0;                       /* files on their way and long work are taken in here (wap_far_work) */
    *rc = 0; WapLine *const n = f->line;
    if (kind == 5) { for (uint32_t k = 0; k < WAP_FILES; k++) if (c->file[k] == f) c->file[k] = NULL; wap_file_leave_as(f, 2); }
    (void)wap_line_ask(n, id, (int)kind, change && (kind == 6 || kind == 10), NULL, q->p, q->n, o);
    return 1;
}
static void wap_far_end(WapConn *c) {                                 /* the page has gone */
    if (c->desk_on) pthread_join(c->desk, NULL);
    c->desk_on = c->wants = 0;
    for (uint32_t k = 0; k < c->nline; k++) { WapLine *n = c->line[k]; pthread_mutex_lock(&n->wm); pthread_mutex_lock(&n->mu); n->quit = 1; n->want = 0; if (n->l) vso_fd_stop(n->l->fd); pthread_cond_signal(&n->some); pthread_mutex_unlock(&n->mu); pthread_mutex_unlock(&n->wm); }
    for (uint32_t k = 0; k < c->nline; k++) pthread_join(c->line[k]->t, NULL);
    for (uint32_t k = 0; k < WAP_FILES; k++) if (c->file[k] && c->file[k]->line) { WapFile *f = c->file[k]; c->file[k] = NULL; wap_file_leave(f); }
    for (uint32_t k = 0; k < c->nline; k++) { WapLine *n = c->line[k]; pthread_cond_destroy(&n->some); pthread_mutex_destroy(&n->wm); pthread_mutex_destroy(&n->mu); free(n); }
    c->nline = 0;
}

/* ---- adding, changing and trying servers, in a thread: finding out that nobody answers takes a while, and so does a password */
enum { WAP_TRY = 1, WAP_ADD, WAP_ALTER, WAP_REMOVE, WAP_CONNECT, WAP_LEAVE, WAP_KEYGEN };
typedef struct { WapConn *c; uint64_t id, what, no; char *name, *address, *key, *password, *peer; } WapDesk;
static void wap_desk_free(WapDesk *d) { if (d->password) OPENSSL_cleanse(d->password, strlen(d->password)); free(d->name); free(d->address); free(d->key); free(d->password); free(d->peer); free(d); }
static int wap_peer(const char *text, char fp[65], char *err, size_t errlen) {      /* the key of a server: 64 hex digits, or what stands in its file NAME.pub */
    char t[65]; size_t n = strspn(text, " \t\r\n"), m = strspn(text + n, "0123456789abcdefABCDEF");
    if (m == 64 && !text[n + 64 + strspn(text + n + 64, " \t\r\n")]) { for (int k = 0; k < 64; k++) t[k] = (char)tolower((unsigned char)text[n + k]); t[64] = 0; memcpy(fp, t, 65); return VU_OK; }
    if (strncmp(text, "vcol-key 1\n", 11) || strlen(text) > 32768) return vu_fail(err, errlen, VU_E_ARG, "This is no key of a server. It is a file NAME.pub, or its fingerprint of 64 letters and digits.");
    if (strstr(text, "\nseeds: ")) return vu_fail(err, errlen, VU_E_ARG, "This is a private key, which nobody else may have. The key of the server ends with .pub.");
    char *dir, *p; int rc = vos_dir(VOS_CACHE, 1, &dir, err, errlen); if (rc) return rc;
    char *b = vu_path(dir, "server.pub"); free(dir); p = tmp_name(b, "take"); free(b); if (!p) return vu_fail(err, errlen, VU_E_OTHER, "no random numbers");
    const int fd = v9_open(p, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600);
    rc = fd < 0 || wall(fd, text, strlen(text), 0) ? VU_SYS(p) : VU_OK; if (fd >= 0) v9_close_fd(fd);
    if (!rc && vso_who(p, fp, err, errlen)) rc = vu_fail(err, errlen, VU_E_ARG, "This file is no key of a server, or it is damaged.");
    v9_unlink(p); free(p); return rc;
}
static int wap_desk_key(Wap *a, const WapDesk *d, const char *path, VslKey **k, char *err, size_t errlen) {
    (void)a; const int rc = vsl_key_read(k, path, d->password && *d->password ? d->password : NULL, err, errlen);
    if (rc == VU_E_PERM) return vu_fail(err, errlen, VU_E_PERM, d->password && *d->password ? "This is not the password of the key." : "This key has a password.");
    if (rc && d->key && !strncmp(d->key, "path:", 5)) return vu_fail(err, errlen, VU_E_NOTFOUND, "At this path there is no private key of Vcol that this account can read.");      /* the same for all: this is no way to look around */
    if (rc) { char *dir = vu_dir_of(path); vso_hide(err, dir); free(dir); return rc; }
    return (*k)->kind == VSL_PRIVATE ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "This is not a private key.");
}
static int wap_try(const WapWay *w, WJBuf *out, char *err, size_t errlen) {      /* -> {"rights","files"} */
    uint8_t token[16]; WapThere there; VsoLink *l; VsoMsg m; WJBuf in = {NULL, 0, 0}, q = {NULL, 0, 0}; uint64_t files = 0;
    int rc = v9_random_bytes(token, 16) ? vu_fail(err, errlen, VU_E_OTHER, "no random numbers") : wap_dial(w, token, &l, &there, err, errlen); if (rc) return rc;
    wap_ask_new(&q, 1); pb_shut(&q, pb_open(&q, 3));
    if (!(rc = vso_say(l, VSO_M_APP, 0, q.p, q.n, err, errlen)) && !(rc = vso_hear(l, &m, &in, VSO_ANSWER_MOST, 15000, NULL, err, errlen)) && m.kind == VSO_M_SAID && !vcol_safe_wire_say(in.p, in.n, NULL, 0)) {
        PbIn r = pb_in(in.p, in.n); while (pb_next(&r)) if (r.f == 4 && r.w == 2) { PbIn e = pb_in(r.s, r.v); while (pb_next(&e)) if (e.f == 1 && e.w == 2) { PbIn x = pb_in(e.s, e.v); int dir = 0; while (pb_next(&x)) dir |= x.f == 2 && x.v; files += !dir; } }
    }
    vso_link_close(l); free(in.p); free(q.p); if (rc) return rc > 0 ? vu_fail(err, errlen, VU_E_IO, "the server has ended the connection") : rc;
    vu_f(out, "{\"rights\":\"%s\",\"files\":%llu}", there.rights, VU_U(files)); return VU_OK;
}
static int wap_name_ok(const char *s) { size_t n = strlen(s); if (!n || n > 100) return 0; for (; *s; s++) if ((unsigned char)*s < 32 || *s == 127 || *s == '/' || *s == '\\') return 0; return 1; }
static int wap_desk_does(WapDesk *d, WJBuf *out, char *err, size_t errlen) {
    WapConn *c = d->c; Wap *a = c->a; int rc = VU_OK;
    if (d->what == WAP_KEYGEN) {
        char *dir = wap_settings("keys", 1), fp[65]; if (!dir) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no folder for the settings of this account");
        if (!d->name || !wap_file_name(d->name)) { free(dir); return vu_fail(err, errlen, VU_E_ARG, "A key needs a name that can be the name of a file."); }
        if (v9_mkdir_own(dir) && errno != EEXIST) rc = VU_SYS(dir);
        char *base = vu_path(dir, d->name), *key = vu_join(base, ".key"), *pub = vu_join(base, ".pub");
        if (!rc && (vu_exists(key) || vu_exists(pub))) rc = vu_fail(err, errlen, VU_E_EXISTS, "There is a key with this name already.");
        if (!rc) rc = vsl_keygen(key, pub, d->password && *d->password ? d->password : NULL, 0, fp, err, errlen);
        if (!rc) { char *id = vu_join("own:", d->name); vu_s(out, "{\"key\":"); vu_q(out, id); vu_f(out, ",\"fingerprint\":\"%s\"}", fp); free(id); }
        free(dir); free(base); free(key); free(pub); return rc;
    }
    if (d->what == WAP_CONNECT) {                                     /* the password of its key */
        VslKey *k = NULL; char *path = NULL; pthread_mutex_lock(&a->sm); wap_servers_load(a); WapServer *s = wap_server_of(a, (uint32_t)d->no); if (s) path = vu_dup(s->key, strlen(s->key)); pthread_mutex_unlock(&a->sm);
        if (!path) return vu_fail(err, errlen, VU_E_NOTFOUND, "this server is not in the list any more");
        if (!(rc = wap_desk_key(a, d, path, &k, err, errlen))) { pthread_mutex_lock(&a->sm); if ((s = wap_server_of(a, (uint32_t)d->no)) && !strcmp(s->key, path)) { vsl_key_free(s->k); s->k = k; k = NULL; } pthread_mutex_unlock(&a->sm); }
        vsl_key_free(k); free(path); return rc;
    }
    /* WAP_TRY, WAP_ADD, WAP_ALTER. What is not given stays as it is */
    WapServer s, *old; memset(&s, 0, sizeof s); char *path = NULL;
    pthread_mutex_lock(&a->sm); wap_servers_load(a);
    if (d->no && (old = wap_server_of(a, (uint32_t)d->no))) { s.name = vu_dup(old->name, strlen(old->name)); s.address = vu_dup(old->address, strlen(old->address)); path = vu_dup(old->key, strlen(old->key)); memcpy(s.server, old->server, 65); if (old->k && (s.k = vsl_key_new(VSL_PRIVATE))) *s.k = *old->k; }
    else if (d->no) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "this server is not in the list any more");
    pthread_mutex_unlock(&a->sm);
    if (d->name) { free(s.name); s.name = vu_dup(d->name, strlen(d->name)); }
    if (d->address && *d->address) { free(s.address); s.address = strrchr(d->address, ':') && d->address[strlen(d->address) - 1] != ']' ? vu_dup(d->address, strlen(d->address)) : vu_join(d->address, ":" VSO_PORT); }
    if (!rc && d->key && *d->key) { char *p = wap_key_path(a, d->key, err, errlen); if (!p) rc = VU_E_ARG; else if (!path || strcmp(p, path)) { free(path); path = p; vsl_key_free(s.k); s.k = NULL; } else free(p); }
    if (!rc && d->peer && *d->peer) rc = wap_peer(d->peer, s.server, err, errlen);
    if (!rc && d->what != WAP_TRY && (!s.name || !wap_name_ok(s.name))) rc = vu_fail(err, errlen, VU_E_ARG, "A server needs a name, without / in it.");
    if (!rc && (!s.address || strlen(s.address) > 300 || strpbrk(s.address, " \t\r\n"))) rc = vu_fail(err, errlen, VU_E_ARG, "The address is the name of the computer and a port, like store.example:8266.");
    if (!rc && !path) rc = vu_fail(err, errlen, VU_E_ARG, "Choose your key, or make a new one.");
    if (!rc && !*s.server) rc = vu_fail(err, errlen, VU_E_ARG, "The key of the server is missing.");
    if (!rc && (!s.k || (d->password && *d->password))) { vsl_key_free(s.k); s.k = NULL; rc = wap_desk_key(a, d, path, &s.k, err, errlen); }
    if (!rc && d->what == WAP_TRY) { WapWay w; memset(&w, 0, sizeof w); w.name = s.name; w.address = s.address; memcpy(w.server, s.server, 65); w.k = s.k; rc = wap_try(&w, out, err, errlen); }
    else if (!rc) {
        pthread_mutex_lock(&a->sm); wap_servers_load(a); old = d->no ? wap_server_of(a, (uint32_t)d->no) : NULL;
        for (uint32_t k = 0; k < a->nserver; k++) if (&a->server[k] != old && !strcmp(a->server[k].name, s.name)) rc = vu_fail(err, errlen, VU_E_EXISTS, "There is a server with this name already.");
        if (!rc && d->no && !old) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "this server is not in the list any more");
        if (!rc) {
            s.key = path; path = NULL; s.used = old ? old->used : 0; s.no = old ? old->no : a->server_next++;
            if (old) wap_server_free(old); else { a->server = (WapServer *)conv_xrealloc(a->server, ((size_t)a->nserver + 1) * sizeof *a->server); old = &a->server[a->nserver++]; }
            *old = s; rc = wap_servers_save(a, err, errlen); vu_f(out, "{\"no\":%u}", s.no); memset(&s, 0, sizeof s);
        }
        pthread_mutex_unlock(&a->sm);
    }
    free(path); wap_server_free(&s); return rc;
}
static void *wap_desk_run(void *own) {
    WapDesk *d = (WapDesk *)own; WapConn *c = d->c; WJBuf o = {NULL, 0, 0}, out = {NULL, 0, 0}; char err[600] = ""; const int rc = wap_desk_does(d, &out, err, sizeof err);
    __atomic_store_n(&c->desk_busy, 0, __ATOMIC_RELEASE);             /* before the answer: the page may ask the next thing at once */
    if (rc) (void)wap_fail(c, &o, d->id, rc, err); else (void)wap_done(c, &o, d->id, 0, &out);
    free(o.p); free(out.p); wap_desk_free(d); return NULL;
}
static int wap_desk(WapConn *c, uint64_t id, PbIn r, char *err, size_t errlen) {
    WapDesk *d = (WapDesk *)edit_xcalloc(sizeof *d); int bad = 0, rc = VU_OK; Wap *a = c->a; WJBuf o = {NULL, 0, 0}; d->c = c; d->id = id;
    while (pb_next(&r)) {
        char **s = r.f == 3 ? &d->name : r.f == 4 ? &d->address : r.f == 5 ? &d->key : r.f == 6 ? &d->password : r.f == 7 ? &d->peer : NULL;
        if (r.f == 1 && !r.w) d->what = r.v; else if (r.f == 2 && !r.w) d->no = r.v; else if (s) { free(*s); bad |= !(*s = wap_text(&r)); }
    }
    if (bad || r.bad || !d->what || d->what > WAP_KEYGEN || d->no > 1u << 30 || (d->what >= WAP_ALTER && d->what <= WAP_LEAVE && !d->no)) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else if (__atomic_load_n(&c->desk_busy, __ATOMIC_ACQUIRE)) rc = vu_fail(err, errlen, VU_E_BUSY, "The last step with a server is not finished yet.");
    else if (d->what == WAP_REMOVE || d->what == WAP_LEAVE || (d->what == WAP_CONNECT && !(d->password && *d->password))) {
        WapLine *n = wap_line_of(c, (uint32_t)d->no);
        if (d->what == WAP_CONNECT) { if (!n) n = wap_line(c, (uint32_t)d->no, err, errlen); if (n) wap_line_want(n, 1); else rc = VU_E_LIMIT; }
        else if (n) wap_line_want(n, 0);
        if (d->what == WAP_REMOVE) {
            pthread_mutex_lock(&a->sm); wap_servers_load(a);
            for (uint32_t k = 0; k < a->nserver; k++) if (a->server[k].no == d->no) { wap_server_free(&a->server[k]); memmove(&a->server[k], &a->server[k + 1], (a->nserver - k - 1) * sizeof *a->server); a->nserver--; rc = wap_servers_save(a, err, errlen); break; }
            pthread_mutex_unlock(&a->sm);
        }
        if (!rc) (void)wap_done(c, &o, id, 0, NULL);
        free(o.p); wap_desk_free(d); return rc;
    } else {
        if (c->desk_on) pthread_join(c->desk, NULL);
        c->desk_busy = 1; c->desk_on = !pthread_create(&c->desk, NULL, wap_desk_run, d);
        if (c->desk_on) return VU_OK;
        c->desk_busy = 0; rc = vu_fail(err, errlen, VU_E_FULL, "no more threads");
    }
    wap_desk_free(d); return rc;
}

/* ---- long work with a file on a server: in the third thread of that file, on a connection of its own */
typedef struct {
    WapTell *t; WapWay w; VsoLink *l; uint8_t token[16]; WapThere there; WJBuf in, q; uint64_t id, heard, sent; uint32_t file;
    char *dir, *base; FILE *f; uint64_t left, got, size;              /* what comes: into dir, under base and names below it */
} WapTrip;
static void wap_trip_shut(WapTrip *s) { if (s->l) vso_link_close(s->l); s->l = NULL; if (s->f) fclose(s->f); s->f = NULL; }
static int wap_trip_dial(WapTrip *s, char *err, size_t errlen) {
    if (v9_random_bytes(s->token, 16)) return vu_fail(err, errlen, VU_E_OTHER, "no random numbers");
    const int rc = wap_dial(&s->w, s->token, &s->l, &s->there, err, errlen); s->id = 0; s->heard = s->sent = sys_mono_ms(); return rc;
}
static uint64_t wap_trip_ask(WapTrip *s, uint32_t kind) { wap_ask_new(&s->q, ++s->id); return pb_open(&s->q, kind); }
static int wap_trip_send(WapTrip *s, uint64_t at, char *err, size_t errlen) { pb_shut(&s->q, at); s->sent = sys_mono_ms(); return vso_say(s->l, VSO_M_APP, 0, s->q.p, s->q.n, err, errlen); }
static int wap_trip_bytes(WapTrip *s, PbIn r, char *err, size_t errlen) {
    char *name = NULL; const uint8_t *p = NULL; uint64_t size = 0, n = 0; int rc = VU_OK;
    while (pb_next(&r)) { if (r.f == 1) { free(name); name = wap_text(&r); } else if (r.f == 2 && !r.w) size = r.v; else if (r.f == 3 && r.w == 2) { p = r.s; n = r.v; } }
    if (name) {                                                       /* a new file. Nothing in this name is believed */
        const size_t m = strlen(s->base); char *to;
        if (s->f || s->left || strncmp(name, s->base, m) || (name[m] && name[m] != '/') || !wap_take_name(name)) { free(name); return vu_fail(err, errlen, VU_E_DATA, "the server sent something else than was asked for"); }
        to = vu_path(s->dir, name);
        for (char *c = to + strlen(s->dir) + 1; (c = strchr(c, '/')); c++) { *c = 0; const int bad = v9_mkdir_own(to) && errno != EEXIST; *c = '/'; if (bad && !rc) rc = VU_SYS(name); }
        const int fd = rc ? -1 : v9_open(to, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0666);
        if (!rc && (fd < 0 || !(s->f = fdopen(fd, "wb")))) { rc = VU_SYS(name); if (fd >= 0) v9_close_fd(fd); }
        s->left = size; s->size += size; free(to); free(name);
    }
    if (!rc && (r.bad || n > s->left || !s->f)) rc = vu_fail(err, errlen, VU_E_DATA, "the server sent something else than was asked for");
    if (!rc && n && fwrite(p, 1, (size_t)n, s->f) != n) rc = VU_SYS(s->base);
    if (!rc) { s->left -= n; s->got += n; if (!s->left) { FILE *f = s->f; const int bad = fflush(f) || v9_fsync(fileno(f)); s->f = NULL; if (fclose(f) || bad) rc = VU_SYS(s->base); } }
    if (!rc && sys_mono_ms() - s->t->at >= 100) { s->t->phase = "fetch"; wap_say(s->t, s->got, s->size); }
    return rc;
}
/* the end of question id -> VU_OK, *value and out, or the Fail. cut: it was the connection. stop: 1: a stop goes there as well, and the end is waited for; 2: it is waited for in any case */
static int64_t wap_trip_end(WapTrip *s, uint64_t id, int stop, uint64_t *value, WJBuf *out, WJBuf *faults, int *cut, char *err, size_t errlen) {
    VsoMsg m; int told = 0; volatile int *const flag = &s->t->l->stop; *cut = 0;
    for (;;) {
        if (v9_told(flag) && !told && stop < 2) {
            if (!stop) return vu_fail(err, errlen, VU_E_OTHER, "stopped");
            WJBuf q = {NULL, 0, 0}; wap_ask_new(&q, WAP_OWN); const uint64_t at = pb_open(&q, 9); pb_num(&q, 1, id); pb_shut(&q, at); told = 1;
            const int rc = vso_say(s->l, VSO_M_APP, 0, q.p, q.n, err, errlen); free(q.p); if (rc) { *cut = 1; return rc; }
        }
        const int r = wap_hear(s->l, NULL, &s->heard, &s->sent, &m, &s->in, err, errlen);
        if (r < 0) { *cut = 1; return VU_E_IO; }
        if (!r || m.kind != VSO_M_SAID) continue;
        PbIn x = pb_in(s->in.p, s->in.n); uint64_t of = 0, nb = 0; uint32_t kind = 0; const uint8_t *b = NULL; int end = 0;
        while (pb_next(&x)) { if (x.f == 1 && !x.w) of = x.v; else if (x.f == 2 && !x.w) end = x.v != 0; else if (x.w == 2) { kind = x.f; b = x.s; nb = x.v; } }
        if (of & WAP_OWN) continue;
        if (kind != 9 && of != id) continue;                          /* the answers of pieces that were sent */
        PbIn y = pb_in(b, nb); int64_t code = VU_E_OTHER;
        if (kind == 9) {
            snprintf(err, errlen, "failed");
            while (pb_next(&y)) { if (y.f == 1 && !y.w) code = pb_zag(y.v); else if (y.f == 2 && y.w == 2) snprintf(err, errlen, "%.*s", (int)(y.v < errlen ? y.v : errlen - 1), (const char *)y.s); else if (y.f == 3 && y.w == 2 && faults) { faults->n = 0; wjb_put(faults, y.s, y.v); } }
            return code < 0 && code >= VU_E_OTHER ? code : VU_E_OTHER;
        }
        if (kind == 20) { char ph[16] = ""; uint64_t done = 0, total = 0; static const char *const known[] = {"look", "read", "add", "write"}; while (pb_next(&y)) { if (y.f == 1 && y.w == 2 && y.v < sizeof ph) { memcpy(ph, y.s, (size_t)y.v); ph[y.v] = 0; } else if (y.f == 2) done = y.v; else if (y.f == 3) total = y.v; }
            for (size_t k = 0; k < 4; k++) if (!strcmp(ph, known[k])) { s->t->phase = known[k]; wap_say(s->t, done, total); } }
        else if (kind == 23) { const int rc = s->dir ? wap_trip_bytes(s, y, err, errlen) : vu_fail(err, errlen, VU_E_DATA, "the server sent something else than was asked for"); if (rc) return rc; }
        else if (kind == 5) { while (pb_next(&y)) if (y.f == 1) *value = y.v; }
        else if (kind == 10) { while (pb_next(&y)) { if (y.f == 1 && !y.w) *value = (uint64_t)pb_zag(y.v); else if (y.f == 2 && y.w == 2 && out) { out->n = 0; wjb_put(out, y.s, y.v); } } }
        else if (kind == 21) { if (out) { out->n = 0; wjb_put(out, b, nb); } }
        else if (kind == 24) { if (out) { out->n = 0; wjb_put(out, b, nb); } *value = 0; while (pb_next(&y)) if (y.f == 1) *value = y.v; }
        if (end) return VU_OK;
    }
}
/* first the old connection has to be gone, with all that it had begun. id, was: what became of that question, *state (host.c, Ended) and all of the answer; 0: that is not asked */
static int64_t wap_trip_ended(WapTrip *s, const uint8_t old[16], uint64_t id, const WapThere *was, uint64_t *state, WJBuf *out, int *cut, char *err, size_t errlen) {
    int64_t rc = VU_OK; *state = 1; *cut = 0;
    while (!rc && *state == 1) {
        const uint64_t at = wap_trip_ask(s, 28); pb_raw(&s->q, 1, old, 16); pb_num(&s->q, 2, id); if (s->there.version >= 2) { pb_raw(&s->q, 3, was->run, 16); pb_num(&s->q, 4, was->boot); }
        if ((rc = wap_trip_send(s, at, err, errlen))) *cut = 1; else rc = wap_trip_end(s, s->id, 1, state, out, NULL, cut, err, errlen);
    }
    return rc;
}
/* the file that is to be read there -> its number there. mark: what has come of it before a break is still there; have: so much of it */
static int64_t wap_trip_upload(WapTrip *s, const WapTake *k, const uint8_t mark[16], uint64_t *have, uint64_t *no, int *cut, char *err, size_t errlen) {
    const char *name = v9_base(k->path); const size_t cut_at = strlen(k->path) + 1; int64_t rc; uint64_t none; uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20); uint64_t at = wap_trip_ask(s, 20), got = 0, way[8]; uint32_t w = 0;
    pb_num(&s->q, 1, s->file); pb_str(&s->q, 2, name); pb_num(&s->q, 3, k->size);
    for (uint32_t z = 0; k->folder && z < k->npiece; z++) { const uint64_t x = pb_open(&s->q, 4); pb_str(&s->q, 1, k->piece[z].path + cut_at); pb_num(&s->q, 2, k->piece[z].size); pb_shut(&s->q, x); }
    pb_raw(&s->q, 5, mark, 16); WJBuf had = {NULL, 0, 0}; *have = 0;
    if ((rc = wap_trip_send(s, at, err, errlen))) *cut = 1; else rc = wap_trip_end(s, s->id, 0, no, &had, NULL, cut, err, errlen);
    if (!rc && had.n) { WJDoc j; wj_init(&j); const int64_t top = wj_parse(&j, had.p, had.n); if (top >= 0 && j.node[top].t == WJ_OBJ) *have = ov_int(&j, top, "have"); wj_free(&j); if (*have > k->size) rc = vu_fail(err, errlen, VU_E_DATA, "the server sent something else than was asked for"); }
    free(had.p); uint64_t skip = *have; got = *have;
    s->t->phase = "send"; if (!rc) wap_say(s->t, got, k->size);
    for (uint32_t z = 0; z < k->npiece && !rc; z++) {
        if (skip && skip >= k->piece[z].size) { skip -= k->piece[z].size; continue; }
        const int fd = v9_open(k->piece[z].path, (O_RDONLY | O_CLOEXEC) | O_BINARY); if (fd < 0) { rc = VU_SYS(name); break; }
        const uint64_t first = skip; skip = 0;
        for (uint64_t from = first; from < k->piece[z].size && !rc;) {
            const uint64_t left = k->piece[z].size - from, n = left < 1 << 20 ? left : 1 << 20;
            if (read_full(fd, b, (size_t)n, from) != (int64_t)n) { rc = VU_SYS(name); break; }
            if (w == 8) { rc = wap_trip_end(s, way[0], 0, &none, NULL, NULL, cut, err, errlen); memmove(way, way + 1, 7 * sizeof *way); w--; if (rc) break; }      /* eight are on their way at once */
            at = wap_trip_ask(s, 21); pb_num(&s->q, 1, s->file); pb_num(&s->q, 2, *no); pb_raw(&s->q, 3, b, n);
            if ((rc = wap_trip_send(s, at, err, errlen))) { *cut = 1; break; }
            way[w++] = s->id; from += n; got += n; if (sys_mono_ms() - s->t->at >= 100) wap_say(s->t, got, k->size);
        }
        v9_close_fd(fd);
    }
    if (!rc && w) rc = wap_trip_end(s, way[w - 1], 0, &none, NULL, NULL, cut, err, errlen);
    if (rc && !*cut && *no && s->there.version >= 2) {                /* stopped: nothing has to wait there for more */
        char e[300]; int c; at = wap_trip_ask(s, 21); pb_num(&s->q, 1, s->file); pb_num(&s->q, 2, *no); pb_num(&s->q, 4, 1);
        if (!wap_trip_send(s, at, e, sizeof e)) (void)wap_trip_end(s, s->id, 2, &none, NULL, NULL, &c, e, sizeof e);
    }
    free(b); return rc;
}
static int wap_far_work(WapLane *l, const WapJob *job, WapTell *t, WapTake *k, const char *what, const char *json, const char *rel, uint64_t folder, WJBuf *out, WJBuf *faults, char *err, size_t errlen) {
    WapFile *f = l->f; Wap *a = f->a; WapTrip s; int64_t rc = VU_OK; char *path = NULL, mark[40]; uint8_t r16[16], old[16], last[16]; WapThere was; uint64_t value = 0, asked = 0, have = 0, most = 0; int began = 0, sent = 0, settled = 1, cut = 0, over = 0, tries = 0; uint64_t since = 0;
    const int makes = !strcmp(what, "export") || !strcmp(what, "backup"), stays = makes && folder == WAP_FAR + (uint64_t)f->server, brings = makes && !stays, looks = brings || !strcmp(what, "verify"); (void)job;
    memset(&s, 0, sizeof s); s.t = t; WJDoc j; wj_init(&j); const int64_t top = json ? wj_parse(&j, (const uint8_t *)json, strlen(json)) : -1; V9Stat st;
    memset(&was, 0, sizeof was); memset(old, 0, sizeof old); memset(last, 0, sizeof last);      /* old: the connection on which the work began, last: the one that broke */
    if (strcmp(what, "import") && strcmp(what, "vacuum") && !looks && !stays) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "there is no such work");
    else if (v9_random_bytes(r16, 16)) rc = vu_fail(err, errlen, VU_E_OTHER, "no random numbers");
    else if ((rc = wap_way(a, f->server, &s.w, err, errlen)) == VU_E_BUSY) rc = VU_E_PERM;
    for (int z = 0; z < 16; z++) sprintf(mark + 2 * z, "%02x", r16[z]);
    if (!rc && brings) {
        const int again = top >= 0 && j.node[top].t == WJ_OBJ && wap_flag(&j, top, "replace");
        if (folder >= a->nfolder || !rel || !*rel) rc = vu_fail(err, errlen, VU_E_ARG, folder >= WAP_FAR ? "It can be saved on this computer or on the server where the file is, not on another one." : "Choose a folder.");
        else if (!(rc = vso_path(a->folder[folder].root, rel, strlen(rel), 1, &path, err, errlen)) && !v9_stat(path, &st) && (!again || !V9_ISREG(st.st_mode) || wap_ends(path, ".vcol")))
            rc = vu_fail(err, errlen, !again && V9_ISREG(st.st_mode) ? VU_E_EXISTS : VU_E_PERM, wap_ends(path, ".vcol") ? "%s: it exists already, and a .vcol file is never replaced here" : "%s: it exists already", rel);
        if (!rc) s.base = vu_dup(v9_base(path), strlen(v9_base(path)));
    }
    if (!rc && stays && (!rel || !*rel)) rc = vu_fail(err, errlen, VU_E_ARG, "under which name?");
    while (!rc && !over) {
        if (v9_told(&l->stop) && (!began || looks)) { rc = vu_fail(err, errlen, VU_E_OTHER, "stopped"); break; }
        if (!s.l) {
            char e[600]; const int d = wap_trip_dial(&s, e, sizeof e);
            if (d) {
                const uint64_t now = sys_mono_ms(); if (!since) since = now;
                if (d != VU_E_IO || now - since > (began ? WAP_KEEP_MS : tries ? 120000 : 5000) || (began && v9_told(&l->stop))) {
                    if (began && !looks) rc = vu_fail(err, errlen, VU_E_IO, "The connection to %s broke. Whether it was done is not known: look there before you do it again", s.w.name); else rc = vu_fail(err, errlen, d, "%s", e);
                    break;
                }
                t->phase = "wait"; wap_say(t, 0, 0); for (int z = 0; z < 10 && (began || !v9_told(&l->stop)); z++) v9_sleep_ms(100);
                continue;
            }
            since = 0;
            if (stays && s.there.version < 2) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "The Vcol on %s is older and cannot save files there. Save it on this computer.", s.w.name); break; }
        }
        cut = 0;
        if (began && !looks) {                                        /* it goes on there, or is over: what became of it? */
            const int anew = memcmp(was.run, s.there.run, 16) != 0; WJBuf end = {NULL, 0, 0};
            if (anew && (s.there.version < 2 || was.version < 2)) { rc = vu_fail(err, errlen, VU_E_IO, "%s was started anew during the work. Whether it was done is not known: look there before you do it again", s.w.name); break; }
            uint64_t job_no = 0; WJBuf list = {NULL, 0, 0}; int found = 0;
            settled = 0; rc = wap_trip_ended(&s, last, 0, &was, &value, NULL, &cut, err, errlen); settled = !rc;
            if (!rc && anew) rc = wap_trip_ended(&s, old, asked, &was, &value, &end, &cut, err, errlen);
            if (!rc && anew) {                                        /* its notes tell */
                PbIn x = pb_in(end.p, end.n); const uint8_t *say = NULL; uint64_t m = 0; int refused = 0; while (pb_next(&x)) if (x.f == 2 && x.w == 2) { say = x.s; m = x.v; } else if (x.f == 3) refused = x.v != 0;
                if (value == 0 || value == 3) { free(end.p); began = 0; tries++; continue; }
                if (value == 2 && say) {
                    PbIn y = pb_in(say, m); value = 0;
                    while (pb_next(&y)) {
                        if ((y.f != 9 && y.f != 10) || y.w != 2) continue;
                        PbIn q = pb_in(y.s, y.v); if (y.f == 9) { rc = VU_E_OTHER; snprintf(err, errlen, "failed"); }
                        while (pb_next(&q)) { if (q.f == 1 && !q.w) { if (y.f == 9) rc = pb_zag(q.v) < 0 && pb_zag(q.v) >= VU_E_OTHER ? pb_zag(q.v) : VU_E_OTHER; else value = (uint64_t)pb_zag(q.v); } else if (q.f == 2 && q.w == 2) { if (y.f == 9) snprintf(err, errlen, "%.*s", (int)(q.v < errlen ? q.v : errlen - 1), (const char *)q.s); else { out->n = 0; wjb_put(out, q.s, q.v); } } }
                    }
                    if (rc && refused) { const size_t z = strlen(err); snprintf(err + z, errlen - z, " (which rows, is lost)"); }
                } else if (value == 2) rc = vu_fail(err, errlen, VU_E_IO, "%s was started anew. The work was done, only its answer is lost", s.w.name);
                else rc = vu_fail(err, errlen, VU_E_IO, "%s was started anew during the work. Whether it was done is not known: look there before you do it again", s.w.name);
                free(end.p); break;
            }
            free(end.p);
            if (!rc) { const uint64_t at = wap_trip_ask(&s, 23); if ((rc = wap_trip_send(&s, at, err, errlen))) cut = 1; else rc = wap_trip_end(&s, s.id, 1, &value, &list, NULL, &cut, err, errlen); }
            if (!rc) { PbIn x = pb_in(list.p, list.n); while (pb_next(&x)) if (x.f == 1 && x.w == 2) { PbIn y = pb_in(x.s, x.v); uint64_t no = 0; int mine = 0; while (pb_next(&y)) { if (y.f == 1 && !y.w) no = y.v; else if (y.f == 2 && y.w == 2) mine = y.v > 32 && v9_memmem(y.s, (size_t)y.v, mark, 32) != NULL; } if (mine) { found = 1; job_no = no; } } }
            free(list.p);
            if (!rc && !found) { began = 0; tries++; continue; }      /* it never came there */
            if (!rc) { const uint64_t at = wap_trip_ask(&s, 24); pb_num(&s.q, 1, job_no); if ((rc = wap_trip_send(&s, at, err, errlen))) cut = 1; else rc = wap_trip_end(&s, s.id, 1, &value, out, faults, &cut, err, errlen); }
        } else {
            began = 0;
            if (sent) { settled = 0; if (!(rc = wap_trip_ended(&s, last, 0, &was, &value, NULL, &cut, err, errlen))) { sent = 0; settled = 1; } }
            uint64_t at = 0, no = 0; value = 0; if (rc) goto broke;
            at = wap_trip_ask(&s, 4); pb_str(&s.q, 2, f->there);
            if ((rc = wap_trip_send(&s, at, err, errlen))) cut = 1; else rc = wap_trip_end(&s, s.id, 0, &value, NULL, NULL, &cut, err, errlen);
            s.file = (uint32_t)value;
            if (!rc && k) { sent = 1; was = s.there; rc = wap_trip_upload(&s, k, r16, &have, &no, &cut, err, errlen); if (have > most) { most = have; tries = 0; } }      /* as long as more comes there each time, it is worth it */
            if (!rc && brings) { if (s.dir) { wap_sweep(s.dir, 6); free(s.dir); } s.left = s.got = s.size = 0; if (!(s.dir = tmp_name(path, "take")) || v9_mkdir_own(s.dir)) rc = VU_SYS(rel); }
            if (!rc) {
                char note[80]; snprintf(note, sizeof note, "{\"name\":\"%s\",\"mark\":\"%s\"}", what, mark);
                at = wap_trip_ask(&s, 22); pb_num(&s.q, 1, s.file); pb_str(&s.q, 2, what); if (no) pb_num(&s.q, 3, no); if (json) pb_str(&s.q, 4, json); if (stays) pb_num(&s.q, 5, 1); if (makes) pb_str(&s.q, 6, stays ? rel : s.base); pb_str(&s.q, 7, note);
                began = 1; sent = 0; asked = s.id; memcpy(old, s.token, 16); was = s.there;
                if ((rc = wap_trip_send(&s, at, err, errlen))) cut = 1; else rc = wap_trip_end(&s, s.id, 1, &value, out, faults, &cut, err, errlen);
            }
        }
    broke:
        if (cut) {                                                    /* once more, from the beginning or from where it is */
            wap_trip_shut(&s); if (settled) memcpy(last, s.token, 16);      /* else the one before still has to be ended: this one has done nothing yet */
            if (++tries > 20 || (looks && tries > 5)) rc = vu_fail(err, errlen, VU_E_IO, began && !looks ? "The connection to %s breaks again and again. Whether it was done is not known: look there before you do it again" : "The connection to %s breaks again and again", s.w.name);
            else rc = VU_OK;
        } else over = 1;
    }
    if (!rc && brings) {
        char *from = vu_path(s.dir, s.base);
        if (s.f || s.left || v9_stat(from, &st)) rc = vu_fail(err, errlen, VU_E_DATA, "not everything has come");
        else if (vu_exists(path) > 0 && (wap_ends(path, ".vcol") || !wap_flag(&j, top, "replace"))) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", rel);
        else if (v9_rename_replace(from, path)) rc = VU_SYS(rel);
        else { char *d = vu_dir_of(path); v9_fsync_dir(d); free(d); }
        free(from);
    }
    wap_trip_shut(&s); if (s.dir) wap_sweep(s.dir, 6);
    free(s.dir); free(s.base); free(s.in.p); if (s.q.p) free(s.q.p); wap_way_free(&s.w); free(path); wj_free(&j);
    return (int)rc;
}
