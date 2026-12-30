/* cluster.c: keys shared out over several files, on this computer or on others. keys.c includes this file. Design: qvcol.md, section 6; layout of the map: SPEC 20.12.
 *
 * 16384 slots; a key belongs to the slot of its CRC-16, or of what stands in its first {..}. The map says which node has which slot. Every node has a copy of it in its .qvcol; the one with the
 * higher epoch counts. A new map goes first to the first node in it, which takes it only when it is the next one: so two changes at the same time cannot both be made.
 *
 * Everybody sees names. The addresses behind them stand in the same map: what is, or may be, the number of a computer (IP) always encrypted, all others when CLUSTER HIDE all was said. One random key
 * encrypts them; every node and every live copy has it in the map, given with ML-KEM for its own node.key. Who leaves does not get the next one. Files on one computer have no such numbers.
 *
 * Nothing moves by itself. While slots are moved nobody writes to their keys (TRYAGAIN), reading goes on; the old node gives them up only when the new one has everything. */

#define CL_SLOTS 16384
#define CL_NODES 1000
enum { CL_HERE = 1, CL_MOVE = 2 };                                    /* VdbKeyConn.raw: 1: another node asks, it is not sent on; 2: keys are being moved, whoever has them */
typedef struct { char name[64], *at; WJBuf box, pk, lock; } ClAddr;     /* at: "" when it cannot be read here; box: it, encrypted (none: it is not); pk: the public key of whoever is there; lock: the key of the addresses, for pk */
typedef struct { char id[33]; ClAddr a, *rep; uint32_t nrep; } ClNode;
struct ClMap { int net, all, has, renew, tried; uint8_t k[32]; char id[33]; uint64_t epoch; ClNode *n; uint32_t nn; uint16_t own[CL_SLOTS], mov[CL_SLOTS]; };      /* own, mov: node + 1, 0: nobody. all: no address is readable; k: the key of the addresses, when has; renew: somebody left, so it changes */
struct ClLink { ClLink *next; char *at; Vdb *d; VdbKeys *s; VsoClient *net; char *path; };      /* another node: its file, or the connection to its computer */

static uint32_t cl_crc(const uint8_t *p, uint64_t n) { uint32_t c = 0; for (uint64_t k = 0; k < n; k++) { c ^= (uint32_t)p[k] << 8; for (int b = 0; b < 8; b++) c = c & 0x8000 ? (c << 1 ^ 0x1021) & 0xFFFF : c << 1 & 0xFFFF; } return c; }
static uint32_t cl_slot(const uint8_t *p, uint64_t n) {
    const uint8_t *a = n ? (const uint8_t *)memchr(p, '{', (size_t)n) : NULL, *b = a ? (const uint8_t *)memchr(a, '}', (size_t)(n - (uint64_t)(a - p))) : NULL;
    return (b && b > a + 1 ? cl_crc(a + 1, (uint64_t)(b - a - 1)) : cl_crc(p, n)) % CL_SLOTS;
}

/* ================================================================ the map as text */

static void cl_a_free(ClAddr *a) { free(a->at); free(a->box.p); free(a->pk.p); free(a->lock.p); memset(a, 0, sizeof *a); }
static void cl_n_free(ClNode *n) { cl_a_free(&n->a); for (uint32_t z = 0; z < n->nrep; z++) cl_a_free(&n->rep[z]); free(n->rep); n->rep = NULL; n->nrep = 0; }
static void cl_free(ClMap *m) { if (!m) return; for (uint32_t k = 0; k < m->nn; k++) cl_n_free(&m->n[k]); free(m->n); vsl_wipe(m->k, 32); free(m); }
static int cl_node(const ClMap *m, const char *id) { for (uint32_t k = 0; k < m->nn; k++) if (!strcmp(m->n[k].id, id)) return (int)k; return -1; }
static ClAddr *cl_named(const ClMap *m, const char *name, uint32_t *node) {      /* a node or a live copy */
    for (uint32_t k = 0; k < m->nn; k++) for (uint32_t z = 0; z <= m->n[k].nrep; z++) { ClAddr *a = z ? &m->n[k].rep[z - 1] : &m->n[k].a; if (!strcasecmp(a->name, name)) { if (node) *node = k; return a; } }
    return NULL;
}
static int cl_which(const ClMap *m, const char *t) { const int k = cl_node(m, t); if (k >= 0) return k; for (uint32_t z = 0; z < m->nn; z++) if (!strcasecmp(m->n[z].a.name, t)) return (int)z; return -1; }      /* by its id or its name */
static void cl_new_name(const ClMap *m, const ClNode *of, char out[64]) {      /* node-a .. node-z, node-aa ..; NAME-copy, NAME-copy2 .. */
    for (uint32_t k = 0;; k++) {
        if (of) { if (k) snprintf(out, 64, "%.48s-copy%u", of->a.name, k + 1); else snprintf(out, 64, "%.48s-copy", of->a.name); }
        else { char t[8]; int n = 0; for (uint32_t v = k + 1; v; v = (v - 1) / 26) t[n++] = (char)('a' + (v - 1) % 26); int at = snprintf(out, 64, "node-"); while (n) out[at++] = t[--n]; out[at] = 0; }
        if (!cl_named(m, out, NULL)) return;
    }
}
/* the part before the port: is it, or may it be, the number of a computer? Whatever has not clearly the form of a name counts as one */
static int cl_is_ip(const char *at) {
    const size_t n = strcspn(at, "/#"); size_t e = n; for (size_t k = n; k-- > 0;) if (at[k] == ':') { e = k; break; }
    while (e && at[e - 1] == '.') e--;
    if (!e) return 1;
    for (size_t k = 0; k < e; k++) if (!isalnum((unsigned char)at[k]) && !strchr("-._", at[k])) return 1;
    size_t a = e; while (a && at[a - 1] != '.') a--;
    return isdigit((unsigned char)at[a]) && (strspn(at + a, "0123456789") >= e - a || (at[a] == '0' && (at[a + 1] | 32) == 'x'));      /* 10.0.0.1, 167772161, 10.0.0.0x1 */
}
static int cl_is_id(const char *s);
static int cl_name_ok(const char *s) { const size_t n = strlen(s); if (!n || n > 63 || !isalnum((unsigned char)*s) || strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._") != n) return 0; return !cl_is_ip(s) && !(n == 32 && cl_is_id(s)); }
static ClNode *cl_add(ClMap *m, const char *id, const char *name, const char *at) { char t[64]; if (name) snprintf(t, sizeof t, "%s", name); else cl_new_name(m, NULL, t); m->n = (ClNode *)conv_xrealloc(m->n, ((size_t)m->nn + 1) * sizeof *m->n); ClNode *x = &m->n[m->nn++]; memset(x, 0, sizeof *x); snprintf(x->id, sizeof x->id, "%s", id); memcpy(x->a.name, t, sizeof t); x->a.at = v9_strdup(at); return x; }
static ClAddr *cl_replica_add(ClMap *m, ClNode *x, const char *name, const char *at) { char t[64]; if (name) snprintf(t, sizeof t, "%s", name); else cl_new_name(m, x, t); x->rep = (ClAddr *)conv_xrealloc(x->rep, ((size_t)x->nrep + 1) * sizeof *x->rep); ClAddr *a = &x->rep[x->nrep++]; memset(a, 0, sizeof *a); memcpy(a->name, t, sizeof t); a->at = v9_strdup(at); return a; }
static int cl_is_id(const char *s) { for (int k = 0; k < 32; k++) if (!((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'a' && s[k] <= 'f'))) return 0; return s[32] == 0; }
static int cl_address_ok(const char *s) { const size_t n = strlen(s); if (!n || n > 4000 || !wj_utf8((const uint8_t *)s, n)) return 0; for (; *s; s++) if ((uint8_t)*s < 32) return 0; return 1; }
static void cl_b64(const void *p, uint64_t n, WJBuf *o) { WJBuf b = {0}; b64((const uint8_t *)p, n, &b); wjb_put(o, b.p + 1, b.n - 2); free(b.p); }      /* without the quotes */
static void cl_a_text(const char *how, const char *id, const ClAddr *a, WJBuf *o) {
    vu_f(o, "%s %s %s %s ", how, id, a->name, a->box.n ? "sealed" : "plain"); if (a->box.n) cl_b64(a->box.p, a->box.n, o); else vu_s(o, a->at); vu_s(o, "\n");
    if (a->pk.n) { vu_f(o, "key %s ", a->name); cl_b64(a->pk.p, a->pk.n, o); if (a->lock.n) { vu_s(o, " "); cl_b64(a->lock.p, a->lock.n, o); } vu_s(o, "\n"); }
}
static void cl_text(const ClMap *m, WJBuf *o) {                      /* always the same text for the same map */
    vu_f(o, "cluster %s\nmode %s\nepoch %llu\n", m->id, m->net ? "net" : "files", VU_U(m->epoch));
    if (m->all) vu_s(o, "hide all\n");
    for (uint32_t k = 0; k < m->nn; k++) { cl_a_text("at", m->n[k].id, &m->n[k].a, o); for (uint32_t z = 0; z < m->n[k].nrep; z++) cl_a_text("copy", m->n[k].id, &m->n[k].rep[z], o); }
    for (uint32_t k = 0; k < m->nn; k++) {
        int any = 0;
        for (uint32_t a = 0; a < CL_SLOTS; a++) { if (m->own[a] != k + 1) continue; uint32_t b = a; while (b + 1 < CL_SLOTS && m->own[b + 1] == k + 1) b++; if (!any++) vu_f(o, "slots %s", m->n[k].id); vu_f(o, " %u-%u", a, b); a = b; }
        if (any) vu_s(o, "\n");
    }
    for (uint32_t a = 0; a < CL_SLOTS; a++) {
        if (!m->mov[a]) continue;
        uint32_t b = a; while (b + 1 < CL_SLOTS && m->mov[b + 1] == m->mov[a] && m->own[b + 1] == m->own[a]) b++;
        vu_f(o, "moving %u-%u %s %s\n", a, b, m->n[m->own[a] - 1].id, m->n[m->mov[a] - 1].id); a = b;
    }
    wjb_put(o, "", 1); o->n--;
}
static int cl_range(const char *s, uint32_t *a, uint32_t *b) {        /* 5 or 5-9 */
    char *e; if (*s < '0' || *s > '9') return -1;
    unsigned long x = strtoul(s, &e, 10), y = x; if (*e == '-') { if (e[1] < '0' || e[1] > '9') return -1; y = strtoul(e + 1, &e, 10); }
    if (*e || x > y || y >= CL_SLOTS) return -1;
    *a = (uint32_t)x; *b = (uint32_t)y; return 0;
}
static ClMap *cl_parse(const char *t, char *err, size_t errlen) {    /* everything is tested: whoever sent it */
    ClMap *m = (ClMap *)edit_xcalloc(sizeof *m); int line = 0, ok = 1, mode = 0; const char *s; size_t n; char *own = NULL;
    while (ok && rg_next(&t, &s, &n)) {
        free(own); own = (char *)edit_xmalloc(n + 1); memcpy(own, s, n); own[n] = 0; line++; ok = 0;
        char *w = strchr(own, ' '); if (!w) break;
        *w++ = 0;
        if (!strcmp(own, "cluster")) { if (cl_is_id(w) && !*m->id) { memcpy(m->id, w, 33); ok = 1; } }
        else if (!strcmp(own, "mode")) { m->net = !strcmp(w, "net"); ok = mode = m->net || !strcmp(w, "files"); }
        else if (!strcmp(own, "epoch")) { char *e; m->epoch = *w >= '0' && *w <= '9' ? strtoull(w, &e, 10) : 0; ok = m->epoch && !*e; }
        else if (!strcmp(own, "hide")) ok = m->all = !strcmp(w, "all");
        else if (!strcmp(own, "node") || !strcmp(own, "replica")) {   /* before 2026-12-27: without names, and readable */
            char *at = strchr(w, ' '); if (!at) break;
            *at++ = 0; if (!cl_is_id(w) || !cl_address_ok(at)) break;
            const int k = cl_node(m, w);
            if (*own == 'n') { if (k < 0 && m->nn < CL_NODES) { cl_add(m, w, NULL, at); ok = 1; } } else if (k >= 0 && m->n[k].nrep < 100) { cl_replica_add(m, &m->n[k], NULL, at); ok = 1; }
        } else if (!strcmp(own, "at") || !strcmp(own, "copy")) {
            char *name = strchr(w, ' '), *how = name ? strchr(name + 1, ' ') : NULL, *at = how ? strchr(how + 1, ' ') : NULL; WJBuf b = {0}; if (!at) break;
            *name++ = *how++ = *at++ = 0; const int box = !strcmp(how, "sealed"), k = cl_node(m, w);
            if (!cl_is_id(w) || !cl_name_ok(name) || cl_named(m, name, NULL) || (!box && (strcmp(how, "plain") || !cl_address_ok(at))) || (box && (cv_unb64((const uint8_t *)at, strlen(at), &b) || !b.n || b.n > 5000))) { free(b.p); break; }
            ClAddr *a = *own == 'a' ? k < 0 && m->nn < CL_NODES ? &cl_add(m, w, name, box ? "" : at)->a : NULL : k >= 0 && m->n[k].nrep < 100 ? cl_replica_add(m, &m->n[k], name, box ? "" : at) : NULL;
            if (a) { a->box = b; ok = 1; } else free(b.p);
        } else if (!strcmp(own, "key")) {
            char *pk = strchr(w, ' '), *lock = pk ? strchr(pk + 1, ' ') : NULL; if (!pk) break;
            *pk++ = 0; if (lock) *lock++ = 0;
            ClAddr *a = cl_named(m, w, NULL); ok = a && !a->pk.n && !cv_unb64((const uint8_t *)pk, strlen(pk), &a->pk) && a->pk.n && a->pk.n < 5000 && (!lock || (!cv_unb64((const uint8_t *)lock, strlen(lock), &a->lock) && a->lock.n && a->lock.n < 5000));
        } else if (!strcmp(own, "slots")) {
            char *p = strchr(w, ' '); if (!p) break;
            *p++ = 0; const int k = cl_node(m, w); ok = k >= 0;
            while (ok && p) { char *z = strchr(p, ' '); uint32_t a, b; if (z) *z++ = 0; if (cl_range(p, &a, &b)) { ok = 0; break; } for (; a <= b; a++) { if (m->own[a]) ok = 0; m->own[a] = (uint16_t)(k + 1); } p = z; }
        } else if (!strcmp(own, "moving")) {
            char r[24], x[40], y[40], z[2]; uint32_t a, b; if (sscanf(w, "%23s %39s %39s %1s", r, x, y, z) != 3 || cl_range(r, &a, &b)) break;
            const int k = cl_node(m, x), q = cl_node(m, y); ok = k >= 0 && q >= 0 && k != q;
            for (; ok && a <= b; a++) { if (m->own[a] != k + 1 || m->mov[a]) ok = 0; m->mov[a] = (uint16_t)(q + 1); }
        }
    }
    free(own);
    if (ok && *m->id && mode && m->epoch && m->nn) return m;
    cl_free(m); vu_fail(err, errlen, VU_E_CORRUPT, "the map of the cluster cannot be read (line %d)", line);
    return NULL;
}
/* the private key of this computer among the nodes: node.key in the settings folder, or VCOL_NODE_KEY */
static int cl_node_key(VslKey **key, char *err, size_t errlen) {
    const char *own = getenv("VCOL_NODE_KEY"); char *dir = NULL, *file = NULL; int rc = VU_OK; *key = NULL;
    if (own && *own) file = v9_strdup(own); else if (!(rc = vos_dir(VOS_CONFIG, 0, &dir, err, errlen))) file = vu_path(dir, "node.key");
    if (!rc && (rc = vsl_key_read(key, file, NULL, err, errlen))) {       /* whoever asks may sit elsewhere: where the key lies is not said */
        char x[300]; const size_t n = strlen(file); snprintf(x, sizeof x, "%s", !strncmp(err, file, n) && !strncmp(err + n, ": ", 2) ? err + n + 2 : strstr(err, file) ? "it cannot be read" : err);
        vu_fail(err, errlen, rc, "the key by which other nodes know this computer (node.key in the settings folder, or VCOL_NODE_KEY; vcol keygen node --pq makes one): %s", x);
    }
    if (!rc && !vsl_key_private(*key)) { vsl_key_free(*key); *key = NULL; rc = vu_fail(err, errlen, VU_E_ARG, "node.key (in the settings folder, or VCOL_NODE_KEY) is no private key: vcol keygen node --pq"); }
    free(dir); free(file);
    return rc;
}
#define CL_EACH(m_, v_) for (uint32_t k_ = 0; k_ < (m_)->nn; k_++) for (uint32_t z_ = 0; z_ <= (m_)->n[k_].nrep; z_++) for (ClAddr *v_ = z_ ? &(m_)->n[k_].rep[z_ - 1] : &(m_)->n[k_].a; v_; v_ = NULL)
static void cl_bound(const ClMap *m, const char *id, const ClAddr *a, char out[200]) { snprintf(out, 200, "cluster %s node %s name %s", m->id, id, a->name); }      /* an address is not taken for that of another one */
/* the addresses that are encrypted, when this computer has one of the keys. Asked for only when one is needed */
static void cl_open(ClMap *m) {
    int any = 0; if (!m || m->tried || !m->net) return;
    m->tried = 1; CL_EACH(m, a) any |= a->box.n != 0;
    VslKey *key = NULL; char e[400]; const uint8_t *pk; const int code = vt_code; if (!any || cl_node_key(&key, e, sizeof e)) { vt_code = code; return; }
    const size_t npk = vsl_key_kem(key, &pk);
    CL_EACH(m, a) if (!m->has && a->lock.n && a->pk.n == npk && !memcmp(a->pk.p, pk, npk)) m->has = !vsl_given(key, m->id, a->lock.p, a->lock.n, m->k);
    vsl_key_free(key); vt_code = code;
    if (m->has) CL_EACH(m, a) if (a->box.n) { char w[200]; cl_bound(m, m->n[k_].id, a, w); char *t = vsl_text_open(m->k, w, a->box.p, a->box.n); if (t && cl_address_ok(t)) { free(a->at); a->at = t; } else free(t); }
}
/* before a map goes out: what has to be hidden is, and everybody in it has the key */
static int cl_seal(ClMap *m, char *err, size_t errlen) {
    int need = 0, keys = 1, shut = 0; if (!m->net) return VU_OK;
    cl_open(m); CL_EACH(m, a) { need |= !*a->at || m->all || cl_is_ip(a->at); keys &= a->pk.n != 0; shut |= !*a->at; }
    if (shut && (m->renew || !m->has)) return vu_fail(err, errlen, VU_E_PERM, "this computer cannot read the addresses of the cluster: its key (node.key) is none of those that may");
    if (!keys && !m->has) return VU_OK;                               /* a map from before, and somebody could not be asked for the key: CLUSTER SYNC does it later */
    if (need && (!m->has || m->renew)) { if (v9_random_bytes(m->k, 32)) return vu_fail(err, errlen, VU_E_OTHER, "no random numbers"); m->has = 1; CL_EACH(m, a) a->box.n = a->lock.n = 0; }
    if (!need) { m->has = 0; vsl_wipe(m->k, 32); }
    m->renew = 0;
    CL_EACH(m, a) {
        char w[200]; cl_bound(m, m->n[k_].id, a, w);
        if (!need || (*a->at && !m->all && !cl_is_ip(a->at))) a->box.n = 0;
        else if (!a->box.n && vsl_text_shut(m->k, w, a->at, &a->box)) return vu_fail(err, errlen, VU_E_OTHER, "an address could not be encrypted");
        if (!need) a->lock.n = 0;
        else if (!a->lock.n && a->pk.n && vsl_give(a->pk.p, (size_t)a->pk.n, m->id, m->k, &a->lock)) return vu_fail(err, errlen, VU_E_DATA, "%s has a key that is none", a->name);
    }
    return VU_OK;
}
static void cl_b_copy(WJBuf *o, const WJBuf *b) { memset(o, 0, sizeof *o); if (b->n) wjb_put(o, b->p, b->n); }
static void cl_a_copy(ClAddr *o, const ClAddr *a) { memcpy(o->name, a->name, sizeof o->name); o->at = v9_strdup(a->at); cl_b_copy(&o->box, &a->box); cl_b_copy(&o->pk, &a->pk); cl_b_copy(&o->lock, &a->lock); }
static ClMap *cl_copy(const ClMap *m) {
    ClMap *x = (ClMap *)edit_xmalloc(sizeof *x); *x = *m; x->n = (ClNode *)edit_xcalloc(((size_t)m->nn + 1) * sizeof *x->n);
    for (uint32_t k = 0; k < m->nn; k++) { const ClNode *a = &m->n[k]; ClNode *b = &x->n[k]; memcpy(b->id, a->id, 33); cl_a_copy(&b->a, &a->a); b->nrep = a->nrep; b->rep = (ClAddr *)edit_xcalloc(((size_t)a->nrep + 1) * sizeof *b->rep); for (uint32_t z = 0; z < a->nrep; z++) cl_a_copy(&b->rep[z], &a->rep[z]); }
    return x;
}
/* the text of an error without addresses: the names stand there instead */
static void cl_names_in(const ClMap *m, char *e, size_t cap) {
    if (!m || !cap) return;
    for (int z = 0; z < 3; z++) CL_EACH(m, a) {                       /* whole addresses, then HOST:PORT, then the host: two nodes may share that */
        size_t n = z ? strcspn(a->at, "/#") : strlen(a->at); if (z == 2) for (size_t k = n; k-- > 0;) if (a->at[k] == ':') { n = k; break; }
        if (!n || (z && !m->net) || (z == 2 && !cl_is_ip(a->at))) continue;
        char *w, *p = e, *t = (char *)edit_xmalloc(n + 1); memcpy(t, a->at, n); t[n] = 0;
        while ((w = strstr(p, t))) { WJBuf o = {0}; wjb_put(&o, e, (uint64_t)(w - e)); vu_s(&o, a->name); const size_t at = (size_t)o.n; vu_s(&o, w + n); wjb_put(&o, "", 1); snprintf(e, cap, "%s", (const char *)o.p); free(o.p); if (at >= cap - 1) break; p = e + at; }
        free(t);
    }
}

/* the map of this file; *out NULL: it is in no cluster. For a session that holds its file it is looked at ten times a second: keys can only be moved away by that session itself */
static int cl_map(VdbKeys *s, ClMap **out, char *err, size_t errlen) {
    QvCache *c; const int64_t now = vu_now_ms();
    *out = s->map; if (s->cv) return VU_OK;
    if (s->holds && s->map_at && now >= s->map_at && now - s->map_at < 100) return VU_OK;
    int rc = qv_look(s->d, &c, err, errlen); if (rc) return rc;
    s->map_at = now; s->map_ok = c->trusted;
    if (!c->have) { cl_free(s->map); s->map = *out = NULL; memset(s->map_hash, 0, 32); return VU_OK; }
    if (!memcmp(s->map_hash, c->f.hash, 32)) return VU_OK;
    const QvObj *x = qv_find(&c->f, QV_SLOTS, VR_NONE, "cluster"); ClMap *m = NULL;
    if (x && !(m = cl_parse(x->text, err, errlen))) return VU_E_CORRUPT;
    cl_free(s->map); s->map = *out = m; memcpy(s->map_hash, c->f.hash, 32);
    return VU_OK;
}
static int cl_self(VdbKeys *s, char id[33], char *err, size_t errlen) { if (!*s->map_me) { uint8_t b[16]; const int rc = qv_id(s->d, b, err, errlen); if (rc) return rc; qv_hex(b, 16, s->map_me); } memcpy(id, s->map_me, 33); return VU_OK; }
static int cl_is_replica(VdbKeys *s) {                               /* asked once a second: only somebody's command changes it */
    const int64_t now = vu_now_ms(); if (s->rep_at && now >= s->rep_at && now - s->rep_at < 1000) return s->rep;
    WJBuf b = {0}; char e[300]; s->rep = 0; const int code = vt_code;
    if (!vrep_status(s->d->file, &b, e, sizeof e)) { wjb_put(&b, "", 1); s->rep = strstr((const char *)b.p, "\"role\":\"replica\"") != NULL; }
    free(b.p); vt_code = code; s->rep_at = now;
    return s->rep;
}
static int cl_me(VdbKeys *s, const ClMap *m, char *err, size_t errlen) { char id[33]; if (cl_self(s, id, err, errlen)) return -1; const int k = cl_node(m, id); return k >= 0 && !cl_is_replica(s) ? k : -1; }      /* -1: a replica, or not in it */

/* ================================================================ other nodes */

static void cl_unlink(ClLink *l) {
    char e[200]; if (!l) return;
    if (l->s) vdb_key_abandon(l->s);
    if (l->d) (void)vdb_close(l->d, e, sizeof e);
    if (l->net) vso_close(l->net);
    free(l->at); free(l->path); free(l);
}
static void cl_links_free(VdbKeys *s) { while (s->link) { ClLink *l = s->link; s->link = l->next; cl_unlink(l); } cl_free(s->map); s->map = NULL; }
static void cl_leave(VdbKeyConn *c) { for (uint32_t k = 0; k < c->nfar; k++) vdb_key_leave(c->far[k].c); free(c->far); c->far = NULL; c->nfar = 0; }
static void cl_drop(VdbKeys *s, ClLink *l) {                         /* a connection that broke: the next command makes a new one */
    for (ClLink **p = &s->link; *p; p = &(*p)->next) if (*p == l) { *p = l->next; break; }
    cl_unlink(l);
}
/* HOST:PORT/PATH#FINGERPRINT */
static int cl_dial(ClLink *l, char *err, size_t errlen) {
    char *t = v9_strdup(l->at), *fp = strrchr(t, '#'), *path = strchr(t, '/'); VslKey *key = NULL; int rc = VU_OK;
    if (!fp || !path || path > fp || path == t || !path[1] || path + 1 == fp || strlen(fp + 1) != 64) rc = vu_fail(err, errlen, VU_E_ARG, "'%s': the address of a node is HOST:PORT/PATH#FINGERPRINT", l->at);
    else {
        *fp++ = 0; *path++ = 0; rc = cl_node_key(&key, err, errlen);
        if (!rc) rc = vso_open(t, key, fp, &l->net, err, errlen);
        l->path = v9_strdup(path); vsl_key_free(key);
    }
    free(t);
    return rc;
}
/* may the files of a cluster on this computer be changed from here? Yes where commands may name files, and for the page of the person who works here, as far as its service lets it reach */
static int cl_files(const Vdb *d) { return !d->no_files || (d->reach && !d->frame && rg_page(d)); }
static ClLink *cl_link(VdbKeys *s, int net, const char *at, char *err, size_t errlen) {
    if (!net && s->d->no_files) { if (!cl_files(s->d)) { (void)vu_fail(err, errlen, VU_E_PERM, "a cluster of files is changed on its computer"); return NULL; } if (s->d->reach(s->d->reach_ctx, at, err, errlen)) return NULL; }
    for (ClLink *l = s->link; l; l = l->next) if (!strcmp(l->at, at) && !l->net == !net) return l;
    ClLink *l = (ClLink *)edit_xcalloc(sizeof *l); int rc; l->at = v9_strdup(at);
    if (net) rc = cl_dial(l, err, errlen);
    else {
        VdbOpt o = s->d->o; o.create = 0;
        if (!(rc = vdb_open(at, &o, &l->d, err, errlen))) {
            l->d->no_files = s->d->no_files; l->d->page = s->d->page; l->d->stop = s->d->stop; l->d->cap = rg_cap_hold(s->d->cap); l->d->capu = s->d->capu; if (s->d->ident) l->d->ident = v9_strdup(s->d->ident);
            rc = vdb_key_open(l->d, NULL, &l->s, err, errlen);
        }
    }
    if (rc) { cl_unlink(l); return NULL; }
    l->next = s->link; s->link = l;
    return l;
}
static VdbKeyConn *cl_conn(VdbKeyConn *c, ClLink *l) {
    for (uint32_t k = 0; k < c->nfar; k++) if (c->far[k].l == l) return c->far[k].c;
    c->far = (ClFar *)conv_xrealloc(c->far, ((size_t)c->nfar + 1) * sizeof *c->far); ClFar *f = &c->far[c->nfar++]; f->l = l; f->c = vdb_key_connect(l->s); return f->c;
}
/* one command, there. 1: it waits, *ms: how long still, -1: for ever. < 0: nobody answered */
static int cl_send_go(VdbKeyConn *c, int net, const char *at, int raw, uint32_t n, const RA *a, WJBuf *o, int late, int64_t *ms, char *err, size_t errlen) {
    if (!*at) return vu_fail(err, errlen, VU_E_PERM, "its address is encrypted, and the key of this computer (node.key) is none of those that may read it: CLUSTER ADDRESS, at a node that can, gives it to the key that is there now");
    VdbKeys *s = c->st; ClLink *l = cl_link(s, net, at, err, errlen); int rc; if (!l) return vu_classify(0, err) < 0 ? vu_classify(0, err) : VU_E_OTHER;
    *ms = -1;
    if (!net) {
        VdbKeyConn *x = cl_conn(c, l); const char **v = (const char **)edit_xmalloc((size_t)n * sizeof *v); uint64_t *w = (uint64_t *)edit_xmalloc((size_t)n * 8);
        for (uint32_t k = 0; k < n; k++) { v[k] = (const char *)a[k].p; w[k] = a[k].n; }
        x->raw = raw; x->proto = c->proto; x->ro = 0; free(x->user); x->user = c->user ? v9_strdup(c->user) : s->d->user ? v9_strdup(s->d->user) : NULL;
        l->s->rep_at = l->s->map_at = 0;
        rc = vdb_key_run(x, n, v, w, o, late, err, errlen);
        if (rc == 1 && x->until) { *ms = x->until - vu_now_ms(); if (*ms < 0) *ms = 0; }
        free(v); free(w);
        return rc;
    }
    WJBuf t = {0}, r = {0}; WJDoc d; wj_init(&d);
    vu_s(&t, "{\"op\":\"key\",\"path\":"); vu_q(&t, l->path); vu_f(&t, ",\"how\":\"%s\",\"late\":%s,\"proto\":%d,\"command\":[", raw == CL_MOVE ? "move" : "here", late ? "true" : "false", c->proto);
    for (uint32_t k = 0; k < n; k++) { if (k) vu_s(&t, ","); b64(a[k].p, a[k].n, &t); }
    vu_s(&t, "]}");
    rc = vso_work(l->net, (const char *)t.p, t.n, &r, err, errlen);
    if (rc) { if (rc == VU_E_IO) cl_drop(s, l); }
    else {
        int64_t x = wj_parse(&d, r.p, r.n); const int64_t no = x < 0 ? -1 : ov_get(&d, x, "error"); if (no >= 0 && d.node[no].t == WJ_STR) { const int64_t code = ov_get(&d, x, "code"); rc = vu_fail(err, errlen, code >= 0 && d.node[code].t == WJ_INT && d.node[code].v.i < 0 && d.node[code].v.i > -100 ? (int)d.node[code].v.i : VU_E_OTHER, "%.*s", (int)(d.node[no].v.s.b < 400 ? d.node[no].v.s.b : 400), (const char *)d.text + d.node[no].v.s.a); goto out; }
        x = x < 0 ? -1 : ov_get(&d, x, "result"); const int64_t y = x < 0 ? -1 : ov_get(&d, x, "reply"), z = x < 0 ? -1 : ov_get(&d, x, "wait");
        if (y < 0 || d.node[y].t != WJ_STR) rc = vu_fail(err, errlen, VU_E_CORRUPT, "an answer that cannot be read");
        else { cv_unb64(d.text + d.node[y].v.s.a, d.node[y].v.s.b, o); if (z >= 0 && d.node[z].t == WJ_INT) { *ms = d.node[z].v.i; rc = 1; } }
    }
out:
    wj_free(&d); free(t.p); free(r.p);
    return rc;
}
static int cl_send(VdbKeyConn *c, int net, const char *at, int raw, uint32_t n, const RA *a, WJBuf *o, int late, int64_t *ms, char *err, size_t errlen) {
    const int rc = cl_send_go(c, net, at, raw, n, a, o, late, ms, err, errlen); if (rc < 0) cl_names_in(c->st->map, err, errlen);
    return rc;
}
/* the other side of it: a task {"op":"key","path","how":"here"|"move" (none: whoever asks is no node, and does not follow a name: it is passed on),"late","proto","command":[base64..]} -> {"reply":base64} and "wait": ms when it waits. d: opened for whoever asks */
int vdb_key_task(Vdb *d, const char *task, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    WJDoc j; wj_init(&j); int rc = VU_OK; const int64_t x = wj_parse(&j, (const uint8_t *)task, n), how = x < 0 ? -1 : ov_get(&j, x, "how"), late = x < 0 ? -1 : ov_get(&j, x, "late"), pr = x < 0 ? -1 : ov_get(&j, x, "proto"), cmd = x < 0 ? -1 : ov_get(&j, x, "command");
    if (cmd < 0 || j.node[cmd].t != WJ_ARR) { wj_free(&j); return vu_fail(err, errlen, VU_E_ARG, "a task for keys needs \"command\": a list of texts in base64"); }
    const uint32_t argc = (uint32_t)j.node[cmd].n; uint64_t k = (uint64_t)cmd + 1;
    WJBuf *b = (WJBuf *)edit_xcalloc(((size_t)argc + 1) * sizeof *b), r = {0}; const char **v = (const char **)edit_xcalloc(((size_t)argc + 1) * sizeof *v); uint64_t *w = (uint64_t *)edit_xcalloc(((size_t)argc + 1) * 8); 
    for (uint32_t z = 0; z < argc && !rc; z++, k = wj_next(&j, k)) {
        if (j.node[k].t != WJ_STR || cv_unb64(j.text + j.node[k].v.s.a, j.node[k].v.s.b, &b[z])) rc = vu_fail(err, errlen, VU_E_ARG, "word %u of the command is not base64", z + 1);
        else { w[z] = b[z].n; wjb_put(&b[z], "", 1); v[z] = (const char *)b[z].p; }
    }
    const int move = how >= 0 && j.node[how].t == WJ_STR && j.node[how].v.s.b == 4 && !memcmp(j.text + j.node[how].v.s.a, "move", 4);
    if (!rc && !argc) rc = vu_fail(err, errlen, VU_E_ARG, "an empty command");
    if (!rc && move) rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen);
    VdbKeys *s = NULL;
    if (!rc && !(rc = vdb_key_open(d, NULL, &s, err, errlen))) {
        VdbKeyConn *c = vdb_key_connect(s); c->raw = move ? CL_MOVE : how >= 0 && j.node[how].t != WJ_NULL ? CL_HERE : 0; c->proto = pr >= 0 && j.node[pr].t == WJ_INT && j.node[pr].v.i == 3 ? 3 : 2;
        rc = vdb_key_run(c, argc, v, w, &r, late >= 0 && j.node[late].t == WJ_TRUE, err, errlen);
        if (rc >= 0) { vu_s(out, "{\"reply\":"); b64(r.p, r.n, out); if (rc == 1) { const int64_t ms = c->until ? c->until - vu_now_ms() : -1; vu_f(out, ",\"wait\":%lld", (long long)(c->until && ms < 0 ? 0 : ms)); } vu_s(out, "}"); rc = VU_OK; }
        vdb_key_leave(c); vdb_key_abandon(s);
    }
    for (uint32_t z = 0; z < argc; z++) free(b[z].p);
    free(b); free(v); free(w); free(r.p); wj_free(&j);
    return rc;
}

/* ================================================================ whose key is it */

/* the keys of a command: 0: there are some, all in *slot; 1: none; -1: said why not */
static int cl_keys(RQ *q, const RCmd *f, uint32_t *slot) {
    uint32_t first = (uint32_t)f->first, last, step = f->step ? (uint32_t)f->step : 1, many = 0; int64_t n; int any = 0;
    static const struct { const char *c; uint32_t at; } num[] = {{"blmpop", 2}, {"bzmpop", 2}, {"lmpop", 1}, {"zmpop", 1}, {"sintercard", 1}, {"zintercard", 1}, {"zdiff", 1}, {"zinter", 1}, {"zunion", 1}, {"zunionstore", 2}, {"zinterstore", 2}, {"zdiffstore", 2}};
#define CL_KEY(i) do { const uint32_t s_ = cl_slot(q->a[i].p, q->a[i].n); if (any && s_ != *slot) { ro_err(q, "CROSSSLOT Keys in request don't hash to the same slot"); return -1; } *slot = s_; any = 1; } while (0)
    for (size_t k = 0; k < sizeof num / sizeof *num; k++) if (!strcmp(f->name, num[k].c)) { if (num[k].at == 2 && f->first) CL_KEY(1); if (num[k].at < q->n && rx_int(q->a[num[k].at].p, q->a[num[k].at].n, &n) && n > 0 && n < q->n - num[k].at) many = (uint32_t)n; for (uint32_t z = 1; z <= many; z++) CL_KEY(num[k].at + z); return any ? 0 : 1; }
    if (!strcmp(f->name, "xread") || !strcmp(f->name, "xreadgroup")) {
        uint32_t k = 1; while (k < q->n && !ra_is(q->a[k], "streams")) k++;
        if (k < q->n) for (uint32_t z = 0; z < (q->n - k - 1) / 2; z++) CL_KEY(k + 1 + z);
        return any ? 0 : 1;
    }
    if (!first && !strcmp(f->name, "memory") && q->n > 2 && ra_is(q->a[1], "usage")) first = 2, last = 2;
    else if (!first) return 1;
    else last = f->last < 0 ? q->n + (uint32_t)f->last : (uint32_t)f->last;
    if ((!strcmp(f->name, "object") || !strcmp(f->name, "xinfo") || !strcmp(f->name, "xgroup")) && q->n > 2) first = last = 2;
    for (uint32_t k = first; k <= last && k < q->n; k += step) CL_KEY(k);
    if (!strncmp(f->name, "sort", 4) || !strncmp(f->name, "georadius", 9)) for (uint32_t k = 2; k + 1 < q->n; k++) if (ra_is(q->a[k], "store") || ra_is(q->a[k], "storedist")) CL_KEY(k + 1);
#undef CL_KEY
    return any ? 0 : 1;
}
/* 0: here; 1: *node has it; -1: said why not */
static int cl_where(RQ *q, const RCmd *f, uint32_t *node, uint32_t *slot) {
    VdbKeyConn *c = q->c; VdbKeys *s = q->st; ClMap *m; char e[400] = "";
    if (!c || s->cv || c->raw == CL_MOVE) return 0;
    if (cl_map(s, &m, e, sizeof e)) { ro_err(q, "ERR %s", e); vt_code = 0; return -1; }
    if (!m) return 0;
    if ((!strcmp(f->name, "select") && !ra_is(q->a[1], "0")) || !strcmp(f->name, "swapdb") || !strcmp(f->name, "move")) { ro_err(q, "ERR %s is not allowed in cluster mode: the keys are in database 0", f->name); return -1; }
    if (!strcmp(f->name, "copy")) for (uint32_t k = 3; k + 1 < q->n; k++) if (ra_is(q->a[k], "db") && !ra_is(q->a[k + 1], "0")) { ro_err(q, "ERR DB is not allowed in cluster mode"); return -1; }
    const int k = cl_keys(q, f, slot); if (k) return k < 0 ? -1 : 0;
    if (c->db) { ro_err(q, "ERR in a cluster the keys are in database 0"); return -1; }
    const uint32_t o = m->own[*slot]; const int w = (f->flags & RF_W) != 0;
    if (!o) { ro_err(q, "CLUSTERDOWN Hash slot not served"); return -1; }
    if (w && m->mov[*slot]) { ro_err(q, "TRYAGAIN slot %u is being moved", *slot); return -1; }
    *node = o - 1;
    if (strcmp(m->n[o - 1].id, s->map_me) && (cl_self(s, (char[33]){0}, e, sizeof e) || strcmp(m->n[o - 1].id, s->map_me))) return 1;
    return m->n[o - 1].nrep && !(c->ro && !w) && cl_is_replica(s) ? 1 : 0;
}
static int cl_since(VdbKeyConn *c, const uint8_t was[32]) { ClMap *m; char e[300]; VdbKeys *s = c->st; if (s->cv || c->raw == CL_MOVE || s->holds) return 0; const int bad = cl_map(s, &m, e, sizeof e); vt_code = 0; return bad || memcmp(was, s->map_hash, 32) != 0; }
static void cl_moved(RQ *q, const ClMap *m, uint32_t node, uint32_t slot) { ro_err(q, "MOVED %u %s", slot, m->n[node].a.name); }
static int cl_adopt(VdbKeyConn *c, const char *at);
/* the command goes to the node that has its keys. 1: it waits */
static int cl_go(RQ *q, const RCmd *f, uint32_t node, uint32_t slot, int late, int64_t *ms) {
    VdbKeyConn *c = q->c; VdbKeys *s = q->st; char e[500] = ""; const uint64_t at = q->o->n;
    for (int turn = 0;; turn++) {
        ClMap *m = s->map; QvCache *qc = (QvCache *)s->d->prog;
        if (c->raw || (s->d->no_files && !m->net) || s->apart) { cl_moved(q, m, node, slot); return 0; }
        if (!s->map_ok) { if (!qv_trusted(qc, e, sizeof e)) snprintf(e, sizeof e, "the map of the cluster is not approved"); vt_code = 0; ro_err(q, "ERR %s", e); return 0; }
        if (m->net && (!strcmp(f->name, "xread") || !strcmp(f->name, "xreadgroup"))) for (uint32_t k = 1; k < q->n; k++) if (ra_is(q->a[k], "block")) for (uint32_t z = k; z < q->n; z++) if (q->a[z].n == 1 && *q->a[z].p == '$') { ro_err(q, "ERR waiting for what comes after $ works only at the node that has the stream: %s", m->n[node].a.name); return 0; }
        cl_open(m); char *to = v9_strdup(m->n[node].a.at), name[64]; memcpy(name, m->n[node].a.name, sizeof name); const int rc = cl_send(c, m->net, to, CL_HERE, q->n, q->a, q->o, late, ms, e, sizeof e); int again = 0;
        if (rc < 0) { q->o->n = at; ro_err(q, "%s node %s: %s", rc == VU_E_BUSY ? "TRYAGAIN" : "CLUSTERDOWN", name, e); vt_code = 0; }
        else if (q->o->n - at > 7 && !memcmp(q->o->p + at, "-MOVED ", 7) && turn < 3) {      /* its map is newer than ours, or older */
            if (cl_adopt(c, to) == 1) { q->o->n = at; q->bad = 0; const int w = cl_where(q, f, &node, &slot); if (w < 0) { free(to); return 0; } if (!w) { free(to); return 2; } again = 1; }
            else { q->o->n = at; ro_err(q, "TRYAGAIN the nodes do not agree on slot %u: CLUSTER SYNC", slot); }
        }
        free(to);
        if (!again) return rc > 0;
    }
}

/* ================================================================ keys on their way: only for CL_MOVE */

static void rc_keysin(RQ *q) {                                       /* a b [most]: the keys of these slots */
    int64_t a, b, most = INT64_MAX; if (ra_int(q, q->a[1], &a) || ra_int(q, q->a[2], &b) || (q->n > 3 && ra_int(q, q->a[3], &most))) return;
    uint64_t at = q->o->n; int64_t n = 0;
    for (uint32_t k = 0; k < q->db->n && n < most; k++) { const RK *e = &q->db->k[k]; const uint32_t s = cl_slot(e->k.p, e->k.n); if (s < a || s > b || rk_late(q, e)) continue; ro_b(q, e->k.p, e->k.n); n++; }
    ro_len(q, at, '*', (uint64_t)n);
}
static void rc_fetch(RQ *q) {                                        /* key.. -> when it goes (0: never), its value as DUMP gives it; for each one. Not there: nothing */
    const uint64_t at = q->o->n; uint64_t n = 0;
    for (uint32_t k = 1; k < q->n && !q->bad; k++) {
        const RK *e = rk_of(q, q->db, q->a[k]); if (!e) continue;
        char t[24]; snprintf(t, sizeof t, "%lld", e->exp == INT64_MIN ? 0ll : (long long)e->exp); RQ x = *q; const RA one[2] = {{(const uint8_t *)"dump", 4}, q->a[k]}; x.a = one; x.n = 2;
        ro_b(q, q->a[k].p, q->a[k].n); ro_z(q, t); rc_dump(&x); q->bad |= x.bad; n += 3;
    }
    if (!q->bad) ro_len(q, at, '*', n);
}
static void rc_store(RQ *q) {                                        /* key, when, value; again and again */
    if ((q->n - 1) % 3) { ro_err(q, "%s", RE_SYN); return; }
    WJBuf o = {0};
    for (uint32_t k = 1; k + 2 < q->n; k += 3) {
        RQ x = *q; const RA a[6] = {{(const uint8_t *)"restore", 7}, q->a[k], q->a[k + 1], q->a[k + 2], {(const uint8_t *)"replace", 7}, {(const uint8_t *)"absttl", 6}}; x.a = a; x.n = 6; x.o = &o; o.n = 0; rc_restore(&x);
        if (x.bad) { wjb_put(q->o, o.p, o.n); q->bad = 1; free(o.p); return; }
    }
    free(o.p); ro_s(q, "OK");
}
static const RCmd cl_own[] = {{"vcol.keysin", rc_keysin, -3, 0, 0, 0, 0}, {"vcol.fetch", rc_fetch, -2, 0, 0, 0, 0}, {"vcol.store", rc_store, -4, RF_W, 0, 0, 0}};
static const RCmd *cl_find(RA a) { for (size_t k = 0; k < sizeof cl_own / sizeof *cl_own; k++) if (ra_is(a, cl_own[k].name)) return &cl_own[k]; return NULL; }

/* ================================================================ CLUSTER: asking the nodes */

static RA cl_z(const char *t) { return (RA){(const uint8_t *)t, strlen(t)}; }
/* the next text of an answer; heads of lists are passed over. 0: no more */
static int cl_next(const uint8_t **p, const uint8_t *e, RA *o) {
    while (*p < e) {
        const uint8_t *z = *p, k = *z++; while (z + 1 < e && *z != '\r') z++;
        if (z + 1 >= e) return 0;
        const uint8_t *w = *p + 1; const int64_t n = strtoll((const char *)w, NULL, 10); *p = z + 2;
        if (k == '+' || k == ':') { *o = (RA){w, (uint64_t)(z - w)}; return 1; }
        if (k == '$') { if (n < 0) { *o = (RA){NULL, 0}; return 1; } if (n > e - *p - 2) return 0; *o = (RA){*p, (uint64_t)n}; *p += n + 2; return 1; }
        if (k != '*' && k != '%' && k != '~') return 0;
    }
    return 0;
}
static int rq_go(VdbKeyConn *c, const RCmd *f, const RA *a, uint32_t n, WJBuf *o, int late, int64_t *ms);
/* node < 0: here. 0, or an error and its text in e */
static int cl_ask(RQ *q, int net, const char *at, uint32_t n, const RA *a, WJBuf *o, char *e, size_t cap) {
    VdbKeys *s = q->st; int rc; int64_t ms; o->n = 0; *e = 0;
    if (!at) {
        VdbKeyConn c; memset(&c, 0, sizeof c); c.st = s; c.proto = 2; c.raw = CL_MOVE; const RCmd *f = rc_find(a[0]); if (!f) f = cl_find(a[0]);
        if (!f) return vu_fail(e, cap, VU_E_ARG, "unknown command");
        rq_go(&c, f, a, n, o, 1, &ms); s->rc = 0; s->err[0] = 0; cl_leave(&c); free(c.xid); rc = VU_OK;
    } else rc = cl_send(q->c, net, at, CL_MOVE, n, a, o, 1, &ms, e, cap);
    vt_code = 0;
    if (rc < 0) return rc;
    if (o->n && *o->p == '-') { uint64_t w = 1; while (w < o->n && o->p[w] != '\r') w++; const int later = w > 10 && !memcmp(o->p, "-TRYAGAIN ", 10); return vu_fail(e, cap, later ? VU_E_CONFLICT : VU_E_DATA, "%.*s", (int)(w - (later ? 10 : 1)), (const char *)o->p + (later ? 10 : 1)); }
    wjb_put(o, "", 1); o->n--;                                        /* numbers in it end */
    return VU_OK;
}
static ClMap *cl_ask_map(RQ *q, int net, const char *at, char *e, size_t cap) {      /* NULL and an empty e: it is in no cluster */
    WJBuf o = {0}; const RA a[2] = {cl_z("cluster"), cl_z("map")}; RA t; ClMap *m = NULL;
    if (!cl_ask(q, net, at, 2, a, &o, e, cap)) { const uint8_t *p = o.p; if (cl_next(&p, o.p + o.n, &t) && t.n) { char *z = (char *)rb_dup(t.p, t.n); m = cl_parse(z, e, cap); free(z); } }
    free(o.p);
    return m;
}
/* the map m for this file. next: only when it follows on the one that is here. rc, or 0 */
static int cl_take_now(VdbKeys *s, ClMap *m, int next, int *again, char *err, size_t errlen) {
    ClMap *was; QvCache *c; char id[33]; int rc; s->map_at = 0;
    if ((rc = cl_map(s, &was, err, errlen)) || (rc = cl_self(s, id, err, errlen))) return rc;
    c = (QvCache *)s->d->prog; const int64_t rev = c->have ? (int64_t)c->f.rev : 0; const int in = cl_node(m, id) >= 0;
    if (!was) {
        if (!in) return VU_OK;
        if (next) return vu_fail(err, errlen, VU_E_CONFLICT, "this file is in no cluster");
        RQ q; WJBuf b = {0}; const RA z[1] = {cl_z("dbsize")}; memset(&q, 0, sizeof q); q.st = s; rc = cl_ask(&q, 0, NULL, 1, z, &b, err, errlen); const int64_t n = rc ? 0 : strtoll((const char *)b.p + 1, NULL, 10); free(b.p);
        if (rc) return rc;
        if (n) return vu_fail(err, errlen, VU_E_EXISTS, "this file has keys of its own: only a file without keys can join a cluster");
    } else {
        if (strcmp(was->id, m->id)) return vu_fail(err, errlen, VU_E_CONFLICT, "this file is in another cluster");
        if (m->epoch == was->epoch) { WJBuf a = {0}, b = {0}; cl_text(m, &a); cl_text(was, &b); const int same = a.n == b.n && !memcmp(a.p, b.p, (size_t)a.n); free(a.p); free(b.p); return same ? VU_OK : vu_fail(err, errlen, VU_E_CONFLICT, "somebody else has changed the cluster at the same time: try again"); }
        if (m->epoch < was->epoch || (next && m->epoch != was->epoch + 1)) return vu_fail(err, errlen, VU_E_CONFLICT, "the cluster was changed meanwhile (epoch %llu here): try again", VU_U(was->epoch));
    }
    WJBuf t = {0}; cl_text(m, &t); QvObj o; memset(&o, 0, sizeof o); o.kind = QV_SLOTS; o.db = o.tab = VR_NONE; o.name = (char *)(uintptr_t)"cluster"; o.nname = 7; o.head = (char *)(uintptr_t)"{}"; o.nhead = 2; o.text = (char *)t.p; o.ntext = (uint32_t)t.n;
    rc = qv_change(s->d, in ? &o : NULL, in ? NULL : &o, 1, rev, err, errlen);
    free(t.p); s->map_at = 0; *again = rc == VU_E_CONFLICT;
    return rc ? rc : cl_map(s, &was, err, errlen);
}
static int cl_take(VdbKeys *s, ClMap *m, int next, char *err, size_t errlen) {      /* another node may give the same map at the same moment: then it is looked at again, and is there */
    int rc, again, turn = 0; do { again = 0; rc = cl_take_now(s, m, next, &again, err, errlen); } while (again && ++turn < 50);
    if (!rc && errlen) *err = 0;
    return rc;
}
static int cl_give(RQ *q, const ClMap *m, const char *at, int next, char *e, size_t cap) {      /* at NULL: here */
    if (!at) { ClMap *x = cl_copy(m); if (!x) return VU_E_LIMIT; const int rc = cl_take(q->st, x, next, e, cap); cl_free(x); vt_code = 0; return rc; }
    WJBuf t = {0}, o = {0}; cl_text(m, &t); const RA a[4] = {cl_z("cluster"), cl_z("take"), {t.p, t.n}, cl_z("next")}; const int rc = cl_ask(q, m->net, at, next ? 4 : 3, a, &o, e, cap); free(t.p); free(o.p); return rc;
}
static int cl_adopt(VdbKeyConn *c, const char *at) {                 /* the newer map of the two for both: whoever told the other nodes was cut off. 1: they agree now */
    RQ q; char e[400]; memset(&q, 0, sizeof q); q.st = c->st; q.c = c; ClMap *was = c->st->map, *m = cl_ask_map(&q, was->net, at, e, sizeof e); int yes = 0;
    if (m && !strcmp(m->id, was->id) && m->epoch > was->epoch) yes = !cl_take(c->st, m, 0, e, sizeof e);
    else if (m && !strcmp(m->id, was->id) && m->epoch < was->epoch) yes = !cl_give(&q, was, at, 0, e, sizeof e);
    cl_free(m); vt_code = 0;
    return yes;
}
/* the address of node k as cl_ask takes it: NULL for this file */
static const char *cl_at(ClMap *m, int me, uint32_t k) { if ((int)k == me) return NULL; cl_open(m); return m->n[k].a.at; }
/* the public key by which whoever is there gets the key of the addresses */
static int cl_ask_key(RQ *q, const ClMap *m, const char *at, ClAddr *x, char *e, size_t cap) {
    WJBuf o = {0}, b = {0}; const RA a[2] = {cl_z("cluster"), cl_z("key")}; RA t; int rc = cl_ask(q, m->net, at, 2, a, &o, e, cap); const uint8_t *p = o.p;
    if (!rc && (!cl_next(&p, o.p + o.n, &t) || !t.n || cv_unb64(t.p, t.n, &b) || (b.n != 1184 && b.n != 1568))) rc = vu_fail(e, cap, VU_E_CORRUPT, "an answer that cannot be read");
    if (!rc && (b.n != x->pk.n || memcmp(b.p, x->pk.p, (size_t)b.n))) { free(x->pk.p); x->pk = b; memset(&b, 0, sizeof b); x->lock.n = 0; }
    free(b.p); free(o.p); return rc;
}
/* a change: to the first node, then a and b (nodes, -1: none), then the others. miss: how many of the others did not hear of it. 0, or said why not */
static int cl_publish(RQ *q, ClMap *m, int first, int a, int b, uint32_t *miss) {
    char e[500]; const int me = cl_me(q->st, m, e, sizeof e); int rc; m->epoch++; cl_open(m);
    if (m->net) CL_EACH(m, y) if (!y->pk.n && *y->at) (void)cl_ask_key(q, m, !z_ && (int)k_ == me ? NULL : y->at, y, e, sizeof e);      /* a map from before there were keys in it */
    if (cl_seal(m, e, sizeof e)) { ro_err(q, "ERR %s", e); vt_code = 0; return -1; }
    if ((rc = cl_give(q, m, cl_at(m, me, (uint32_t)first), 1, e, sizeof e))) { ro_err(q, "%s node %s: %s", rc == VU_E_CONFLICT ? "TRYAGAIN" : "CLUSTERDOWN", m->n[first].a.name, e); return -1; }
    if (m->net && !m->has) CL_EACH(m, y) if (*y->at && cl_is_ip(y->at)) { ++*miss; k_ = m->nn - 1; z_ = m->n[k_].nrep; }      /* still readable: somebody could not be asked for the key */
    const int two[2] = {a, b};
    for (int z = 0; z < 2; z++) if (two[z] >= 0 && two[z] != first && cl_give(q, m, cl_at(m, me, (uint32_t)two[z]), 0, e, sizeof e)) { ro_err(q, "CLUSTERDOWN node %s: %s. CLUSTER SYNC goes on with it", m->n[two[z]].a.name, e); return -1; }
    for (uint32_t k = 0; k < m->nn; k++) if ((int)k != first && (int)k != a && (int)k != b && cl_give(q, m, cl_at(m, me, k), 0, e, sizeof e)) ++*miss;
    return 0;
}
static void cl_done(RQ *q, uint32_t miss) { char t[100]; if (!miss) ro_s(q, "OK"); else { snprintf(t, sizeof t, "OK, but %u node%s could not be told: CLUSTER SYNC later", miss, miss == 1 ? "" : "s"); ro_s(q, t); } }
/* the newest map of all nodes that answer; it belongs to the caller */
static ClMap *cl_newest(RQ *q, const ClMap *m, uint32_t *silent) {
    ClMap *base = cl_copy(m), *best = base; char e[400]; const int me = cl_me(q->st, m, e, sizeof e);
    for (uint32_t k = 0; k < m->nn; k++) {
        if ((int)k == me) continue;
        ClMap *x = cl_ask_map(q, m->net, cl_at(base, me, k), e, sizeof e);
        if (!x && *e) ++*silent;
        if (x && !strcmp(x->id, m->id) && x->epoch > best->epoch) { if (best != base) cl_free(best); best = x; } else cl_free(x);
    }
    if (best != base) cl_free(base);
    vt_code = 0;
    return best;
}

/* ================================================================ moving */

typedef struct { RA *a; uint32_t n, cap; } ClWords;
static void cl_word(ClWords *w, RA a) { if (w->n == w->cap) w->a = (RA *)conv_xrealloc(w->a, (size_t)(w->cap = w->cap * 2 + 64) * sizeof *w->a); w->a[w->n++] = a; }
/* the keys of slots lo..hi at a node, away with them */
static int cl_clear(RQ *q, int net, const char *at, uint32_t lo, uint32_t hi, char *e, size_t cap) {
    char x[12], y[12]; snprintf(x, sizeof x, "%u", lo); snprintf(y, sizeof y, "%u", hi); const RA a[3] = {cl_z("vcol.keysin"), cl_z(x), cl_z(y)}; WJBuf o = {0}, r = {0}; RA k; ClWords w = {0};
    int rc = cl_ask(q, net, at, 3, a, &o, e, cap); const uint8_t *p = o.p;
    while (!rc) {
        w.n = 0; cl_word(&w, cl_z("unlink")); while (w.n < 4000 && cl_next(&p, o.p + o.n, &k)) cl_word(&w, k);
        if (w.n == 1) break;
        rc = cl_ask(q, net, at, w.n, w.a, &r, e, cap);
    }
    free(w.a); free(o.p); free(r.p);
    return rc;
}
static int cl_carry(RQ *q, int net, const char *from, const char *to, uint32_t lo, uint32_t hi, uint64_t *many, char *e, size_t cap) {
    char x[12], y[12]; snprintf(x, sizeof x, "%u", lo); snprintf(y, sizeof y, "%u", hi); const RA h[2] = {cl_z("cluster"), cl_z("settle")}, a[3] = {cl_z("vcol.keysin"), cl_z(x), cl_z(y)}; WJBuf l = {0}, o = {0}, r = {0}; RA k; ClWords w = {0}, v = {0}; uint32_t most = 256;
    int rc = cl_ask(q, net, from, 2, h, &o, e, cap);                  /* whoever was still writing is through */
    if (!rc) rc = cl_clear(q, net, to, lo, hi, e, cap);               /* what an earlier try has left */
    if (!rc) rc = cl_ask(q, net, from, 3, a, &l, e, cap);
    const uint8_t *p = l.p;
    while (!rc) {
        if (v9_told(q->st->d->stop)) { rc = vu_fail(e, cap, VU_E_OTHER, "stopped: CLUSTER SYNC goes on with it"); break; }
        const uint8_t *from_ = p; w.n = v.n = 0; cl_word(&w, cl_z("vcol.fetch")); while (w.n <= most && cl_next(&p, l.p + l.n, &k)) cl_word(&w, k);
        if (w.n == 1) break;
        rc = cl_ask(q, net, from, w.n, w.a, &o, e, cap);
        if (rc && most > 1) { p = from_; most = most > 16 ? 16 : 1; rc = 0; continue; }      /* perhaps too much for one message */
        if (rc) break;
        const uint8_t *z = o.p; cl_word(&v, cl_z("vcol.store")); while (cl_next(&z, o.p + o.n, &k)) cl_word(&v, k);
        if (z != o.p + o.n) { rc = vu_fail(e, cap, VU_E_CORRUPT, "an answer that cannot be read"); break; }
        if (v.n > 1) rc = cl_ask(q, net, to, v.n, v.a, &r, e, cap);
        if (rc && most > 1) { p = from_; most = most > 16 ? 16 : 1; rc = 0; continue; }
        *many += (v.n - 1) / 3; most = o.n > 8u << 20 ? (most > 8 ? most / 4 : 1) : most < 1024 && o.n < 1u << 20 ? most * 2 : most;
    }
    free(w.a); free(v.a); free(l.p); free(o.p); free(r.p);
    return rc;
}
/* what is marked as moving from node f to node t is carried over; then t has it. 0, or said */
static int cl_finish(RQ *q, ClMap *m, uint32_t f, uint32_t t, uint32_t *miss) {
    char e[500]; const int me = cl_me(q->st, m, e, sizeof e); uint64_t many = 0; int rc = 0; char *gone = (char *)edit_xcalloc(CL_SLOTS);
    for (uint32_t a = 0; a < CL_SLOTS && !rc; a++) {
        if (m->own[a] != f + 1 || m->mov[a] != t + 1) continue;
        uint32_t b = a; while (b + 1 < CL_SLOTS && m->own[b + 1] == f + 1 && m->mov[b + 1] == t + 1) b++;
        if ((rc = cl_carry(q, m->net, cl_at(m, me, f), cl_at(m, me, t), a, b, &many, e, sizeof e))) ro_err(q, "CLUSTERDOWN moving slots %u-%u: %s. They stay where they are, and CLUSTER SYNC goes on", a, b, e);
        memset(gone + a, 1, b - a + 1); a = b;
    }
    if (!rc) { for (uint32_t a = 0; a < CL_SLOTS; a++) if (gone[a]) { m->own[a] = (uint16_t)(t + 1); m->mov[a] = 0; } rc = cl_publish(q, m, 0, (int)f, (int)t, miss); }
    for (uint32_t a = 0; a < CL_SLOTS && !rc; a++) if (gone[a]) { uint32_t b = a; while (b + 1 < CL_SLOTS && gone[b + 1]) b++; if (cl_clear(q, m->net, cl_at(m, me, f), a, b, e, sizeof e)) { ++*miss; break; } a = b; }
    free(gone); vt_code = 0;
    return rc;
}
static int cl_move(RQ *q, ClMap *m, uint32_t lo, uint32_t hi, uint32_t t, uint32_t *miss) {      /* one owner after the other */
    for (uint32_t a = lo; a <= hi; a++) if (!m->own[a]) { ro_err(q, "ERR slot %u belongs to nobody: CLUSTER ADDSLOTS", a); return -1; } else if (m->mov[a] && m->mov[a] != t + 1) { ro_err(q, "ERR slot %u is being moved elsewhere: CLUSTER SYNC first", a); return -1; }
    for (uint32_t f = 0; f < m->nn; f++) {
        int any = 0; if (f == t) continue;
        for (uint32_t a = lo; a <= hi; a++) if (m->own[a] == f + 1) { m->mov[a] = (uint16_t)(t + 1); any = 1; }
        if (any && (cl_publish(q, m, 0, (int)f, (int)t, miss) || cl_finish(q, m, f, t, miss))) return -1;
    }
    return 0;
}

/* ================================================================ CLUSTER */

static void cl_host(RQ *q, const ClAddr *a, const char *id) { ro_a(q, 4); ro_z(q, a->name); ro_i(q, 0); ro_z(q, id); ro_a(q, 0); }      /* the name, no port, id, nothing more */
static void cl_slots(RQ *q, const ClMap *m) {
    const uint64_t at = q->o->n; uint64_t n = 0;
    for (uint32_t a = 0; a < CL_SLOTS; a++) { if (!m->own[a]) continue; uint32_t b = a; while (b + 1 < CL_SLOTS && m->own[b + 1] == m->own[a]) b++; const ClNode *x = &m->n[m->own[a] - 1]; ro_a(q, 3 + x->nrep); ro_i(q, a); ro_i(q, b); cl_host(q, &x->a, x->id); for (uint32_t z = 0; z < x->nrep; z++) cl_host(q, &x->rep[z], x->id); n++; a = b; }
    ro_len(q, at, '*', n);
}
static void cl_shards(RQ *q, const ClMap *m) {
    ro_a(q, m->nn);
    for (uint32_t k = 0; k < m->nn; k++) {
        const ClNode *x = &m->n[k]; ro_m(q, 2); ro_z(q, "slots"); uint64_t at = q->o->n, n = 0;
        for (uint32_t a = 0; a < CL_SLOTS; a++) { if (m->own[a] != k + 1) continue; uint32_t b = a; while (b + 1 < CL_SLOTS && m->own[b + 1] == k + 1) b++; ro_i(q, a); ro_i(q, b); n += 2; a = b; }
        ro_len(q, at, '*', n); ro_z(q, "nodes"); ro_a(q, 1 + x->nrep);
        for (uint32_t z = 0; z <= x->nrep; z++) { ro_m(q, 3); ro_z(q, "id"); ro_z(q, x->id); ro_z(q, "endpoint"); ro_z(q, z ? x->rep[z - 1].name : x->a.name); ro_z(q, "role"); ro_z(q, z ? "replica" : "master"); }
    }
}
static void cl_nodes(RQ *q, const ClMap *m, int only, WJBuf *o) {
    for (uint32_t k = 0; k < m->nn; k++) {
        const ClNode *x = &m->n[k]; const int mine = !strcmp(x->id, q->st->map_me), rep = mine && cl_is_replica(q->st); if (only >= 0 && (int)k != only) continue;
        if (only < 0) { vu_f(o, "%s ", x->id); vu_s(o, x->a.name); vu_f(o, " %smaster - 0 0 %llu connected", mine && !rep ? "myself," : "", VU_U(m->epoch));
            for (uint32_t a = 0; a < CL_SLOTS; a++) { if (m->own[a] != k + 1) continue; uint32_t b = a; while (b + 1 < CL_SLOTS && m->own[b + 1] == k + 1) b++; if (b > a) vu_f(o, " %u-%u", a, b); else vu_f(o, " %u", a); a = b; }
            for (uint32_t a = 0; a < CL_SLOTS; a++) { if (m->own[a] != k + 1 || !m->mov[a]) continue; vu_f(o, " [%u->-%s]", a, m->n[m->mov[a] - 1].id); }
            vu_s(o, "\n"); }
        for (uint32_t z = 0; z < x->nrep; z++) { vu_f(o, "%s ", x->id); vu_s(o, x->rep[z].name); vu_f(o, " %sslave %s 0 0 %llu connected\n", rep && x->nrep == 1 ? "myself," : "", x->id, VU_U(m->epoch)); }
    }
}
static char *cl_full(const char *path) {                             /* from the root on, so that every node finds it */
#ifdef _WIN32
    char *p = _fullpath(NULL, path, 0);
#else
    char *p = realpath(path, NULL);
#endif
    if (!p) return v9_strdup(path);
    char *o = v9_strdup(p); free(p); return o;
}
static char *cl_str(RA a) { return (char *)rb_dup(a.p, a.n); }        /* ends with a zero */
static int cl_reads(RA w) { static const char *const r[] = {"info", "myid", "myshardid", "slots", "shards", "nodes", "keyslot", "countkeysinslot", "getkeysinslot", "replicas", "slaves", "links", "help"}; for (size_t k = 0; k < sizeof r / sizeof *r; k++) if (ra_is(w, r[k])) return 1; return 0; }
static int cl_ranges(RQ *q, uint32_t from, int pairs, uint8_t *set) {      /* 1 2 3-7, or in pairs. 0, or said */
    if (from >= q->n || (pairs && (q->n - from) % 2)) { rq_sub(q, "cluster"); return -1; }
    for (uint32_t k = from; k < q->n; k += pairs ? 2 : 1) {
        uint32_t a, b, c; char *x = cl_str(q->a[k]), *y = pairs ? cl_str(q->a[k + 1]) : NULL; const int bad = cl_range(x, &a, &b) || (y && (cl_range(y, &b, &c) || a > b)); free(x); free(y);
        if (bad) { ro_err(q, "ERR Invalid or out of range slot"); return -1; }
        memset(set + a, 1, b - a + 1);
    }
    return 0;
}
#define CL_BAD_NAME "ERR a name has up to 48 letters, digits and - . _, begins with a letter or digit, and is no number of a computer"
static uint32_t cl_copy_at(const ClNode *n, const char *at, const char *name) { uint32_t z = 0; while (z < n->nrep && strcmp(n->rep[z].at, at) && strcasecmp(n->rep[z].name, name)) z++; return z; }
static void rc_cluster(RQ *q) {
    VdbKeys *s = q->st; const RA w = q->a[1]; ClMap *m = NULL, *x = NULL; char e[500] = "", id[33], *t = NULL, *at = NULL; uint32_t miss = 0; int me;
    if (cl_map(s, &m, e, sizeof e) || cl_self(s, id, e, sizeof e)) { ro_err(q, "ERR %s", e); vt_code = 0; return; }
#define CL_N(lo, hi) if (q->n < (uint32_t)(lo) || q->n > (uint32_t)(hi)) { rq_sub(q, "cluster"); return; }
    if (ra_is(w, "help")) {
        static const char *const h[] = {"CLUSTER INFO | MYID | SLOTS | SHARDS | NODES | REPLICAS id | MAP", "CLUSTER KEYSLOT key | COUNTKEYSINSLOT slot | GETKEYSINSLOT slot count", "CLUSTER MODE [files | net address [name] | off]: this file begins a cluster and has all slots", "CLUSTER MEET address [name]: a file without keys joins. address: a path, or HOST:PORT/PATH#FINGERPRINT",
            "CLUSTER NAME id|name new: how a node or a live copy is called", "CLUSTER ADDRESS id|name address: where it is now", "CLUSTER ADDRESSES: the names and where they are", "CLUSTER HIDE [ips | all]: which addresses are encrypted in the file", "CLUSTER MOVESLOTS slot|from-to id: with their keys. SETSLOT slot NODE id: one. An id can always be a name",
            "CLUSTER SETSLOT slot STABLE: it stays, a move that was cut off is given up", "CLUSTER ADDSLOTS slot.. | ADDSLOTSRANGE from to.. | DELSLOTS slot.. | DELSLOTSRANGE from to..", "CLUSTER FORGET id: a node without slots leaves", "CLUSTER REPLICATE id address|name [DROP]: where a live copy of a node is", "CLUSTER FAILOVER [FORCE] [address|name]: asked at a live copy, it takes over", "CLUSTER SYNC: the newest map to all nodes, and what was cut off is finished"};
        ro_a(q, sizeof h / sizeof *h); for (size_t k = 0; k < sizeof h / sizeof *h; k++) ro_z(q, h[k]); return;
    }
    if (ra_is(w, "keyslot")) { CL_N(3, 3) ro_i(q, cl_slot(q->a[2].p, q->a[2].n)); return; }
    if (ra_is(w, "myid") || ra_is(w, "myshardid")) { ro_z(q, id); return; }
    if (ra_is(w, "map")) { WJBuf b = {0}; if (m) cl_text(m, &b); ro_b(q, b.p, b.n); free(b.p); return; }
    if (ra_is(w, "countkeysinslot") || ra_is(w, "getkeysinslot")) {
        const int get = ra_is(w, "getkeysinslot"); int64_t v, z = 0; WJBuf o = {0}; CL_N(get ? 4 : 3, get ? 4 : 3)
        if (ra_int(q, q->a[2], &v) || (get && ra_int(q, q->a[3], &z))) return;
        if (v < 0 || v >= CL_SLOTS || z < 0) { ro_err(q, "ERR Invalid slot%s", get ? " or number of keys" : ""); return; }
        const RA a[4] = {cl_z("vcol.keysin"), q->a[2], q->a[2], get ? q->a[3] : cl_z("0")};
        if (cl_ask(q, 0, NULL, get ? 4 : 3, a, &o, e, sizeof e)) ro_err(q, "ERR %s", e); else if (get) wjb_put(q->o, o.p, o.n); else ro_i(q, strtoll((const char *)o.p + 1, NULL, 10));
        free(o.p); return;
    }
    if (ra_is(w, "settle")) {                                        /* a new map has come: whoever began to write before is through, and nobody else holds the file */
        if (q->c->raw != CL_MOVE) { rq_sub(q, "cluster"); return; }
        int fd = -1; if (!s->holds) { const int rc = vd_lease(s->d, &fd, e, sizeof e); if (rc) { ro_err(q, "TRYAGAIN %s", e); vt_code = 0; return; } vd_release(s->d, fd); }
        s->map_at = 0; ro_s(q, "OK"); return;
    }
    if (ra_is(w, "key")) {                                           /* for MEET: the public key of this computer */
        VslKey *key; const uint8_t *pk; WJBuf b = {0}; if (q->c->raw != CL_MOVE) { rq_sub(q, "cluster"); return; }
        if (cl_node_key(&key, e, sizeof e)) { ro_err(q, "ERR %s", e); vt_code = 0; return; }
        const size_t n = vsl_key_kem(key, &pk); cl_b64(pk, n, &b); ro_b(q, b.p, b.n); free(b.p); vsl_key_free(key); return;
    }
    if (ra_is(w, "take")) {
        CL_N(3, 4) t = cl_str(q->a[2]); x = cl_parse(t, e, sizeof e); int rc = x ? cl_take(s, x, q->n > 3, e, sizeof e) : VU_E_CORRUPT;
        if (rc) { ro_err(q, "%s %s", rc == VU_E_CONFLICT ? "TRYAGAIN" : "ERR", e); vt_code = 0; } else ro_s(q, "OK");
        goto out;
    }
    if (ra_is(w, "info")) {
        WJBuf b = {0}; uint32_t n = 0, mov = 0, with = 0; uint8_t has[CL_NODES + 1] = {0};
        if (m) for (uint32_t k = 0; k < CL_SLOTS; k++) { n += m->own[k] != 0; mov += m->mov[k] != 0; if (m->own[k] && !has[m->own[k]]) { has[m->own[k]] = 1; with++; } }
        vu_f(&b, "cluster_enabled:%d\r\ncluster_mode:%s\r\ncluster_state:%s\r\ncluster_slots_assigned:%u\r\ncluster_slots_ok:%u\r\ncluster_slots_moving:%u\r\ncluster_known_nodes:%u\r\ncluster_size:%u\r\ncluster_current_epoch:%llu\r\n", m != NULL, !m ? "off" : m->net ? "net" : "files", m && n < CL_SLOTS ? "fail" : "ok", n, n, mov, m ? m->nn : 0, with, VU_U(m ? m->epoch : 0));
        ro_b(q, b.p, b.n); free(b.p); return;
    }
    if (ra_is(w, "mode")) {
        CL_N(2, 5) if (q->n == 2) { ro_z(q, !m ? "off" : m->net ? "net" : "files"); return; }
        const int net = ra_is(q->a[2], "net"); int rc = 0;
        if (ra_is(q->a[2], "off")) {
            if (!m) { ro_s(q, "OK"); return; }
            if (m->nn > 1) { ro_err(q, "ERR there are other nodes: move the slots to one of them, and CLUSTER FORGET the others"); return; }
            QvObj o; memset(&o, 0, sizeof o); o.kind = QV_SLOTS; o.db = o.tab = VR_NONE; o.name = (char *)(uintptr_t)"cluster";
            rc = qv_change(s->d, NULL, &o, 0, -1, e, sizeof e);
        } else if (!net && !ra_is(q->a[2], "files")) { ro_err(q, "ERR CLUSTER MODE files, net or off"); return; }
        else if (m) { ro_err(q, "ERR this file is in a cluster already"); return; }
        else if (net && q->n < 4) { ro_err(q, "ERR CLUSTER MODE net HOST:PORT/PATH#FINGERPRINT: where the other nodes find this file"); return; }
        else {
            uint8_t r[16]; char cid[33]; at = q->n > 3 ? cl_str(q->a[3]) : cl_full(s->d->file);
            if (!cl_address_ok(at)) { ro_err(q, "ERR this address cannot be kept: it has to be UTF-8 without control characters"); goto out; }
            if (v9_random_bytes(r, 16)) { ro_err(q, "ERR no random numbers"); goto out; }
            if (q->n > 4) { t = cl_str(q->a[4]); if (!cl_name_ok(t) || strlen(t) > 48) { ro_err(q, "%s", CL_BAD_NAME); goto out; } }
            qv_hex(r, 16, cid); x = (ClMap *)edit_xcalloc(sizeof *x); memcpy(x->id, cid, 33); x->net = net; x->epoch = 1; cl_add(x, id, t, at); for (uint32_t k = 0; k < CL_SLOTS; k++) x->own[k] = 1;
            if (net) { VslKey *key; const uint8_t *pk; if (cl_node_key(&key, e, sizeof e)) { ro_err(q, "ERR %s", e); vt_code = 0; goto out; } const size_t n = vsl_key_kem(key, &pk); wjb_put(&x->n[0].a.pk, pk, n); vsl_key_free(key); if (cl_seal(x, e, sizeof e)) { ro_err(q, "ERR %s", e); vt_code = 0; goto out; } }
            WJBuf b = {0}; cl_text(x, &b); QvObj o; memset(&o, 0, sizeof o); o.kind = QV_SLOTS; o.db = o.tab = VR_NONE; o.name = (char *)(uintptr_t)"cluster"; o.nname = 7; o.head = (char *)(uintptr_t)"{}"; o.nhead = 2; o.text = (char *)b.p; o.ntext = (uint32_t)b.n;
            rc = qv_change(s->d, &o, NULL, 0, -1, e, sizeof e); free(b.p);
        }
        s->map_at = 0; if (rc) { ro_err(q, "ERR %s", e); vt_code = 0; } else ro_s(q, "OK");
        goto out;
    }
    if (!m) { ro_err(q, "ERR This instance has cluster support disabled: CLUSTER MODE files, or net"); return; }
    if (ra_is(w, "slots")) { cl_slots(q, m); return; }
    if (ra_is(w, "shards")) { cl_shards(q, m); return; }
    if (ra_is(w, "links")) { ro_a(q, 0); return; }
    if (ra_is(w, "addresses")) {                                      /* asks for the right to grant, as every change does */
        uint64_t n = 0; const uint64_t z = q->o->n; cl_open(m); CL_EACH(m, a) { ro_a(q, 5); ro_z(q, a->name); ro_z(q, m->n[k_].id); ro_z(q, z_ ? "copy" : "node"); ro_z(q, a->box.n ? "encrypted" : "readable"); if (*a->at) ro_z(q, a->at); else ro_nil(q); n++; }
        ro_len(q, z, '*', n); return;
    }
    if (ra_is(w, "hide") && q->n == 2) { ro_z(q, m->all ? "all" : "ips"); return; }
    if (ra_is(w, "nodes") || ra_is(w, "replicas") || ra_is(w, "slaves")) {
        int only = -1; WJBuf b = {0}; if (!ra_is(w, "nodes")) { CL_N(3, 3) t = cl_str(q->a[2]); only = cl_which(m, t); free(t); t = NULL; if (only < 0) { ro_err(q, "ERR Unknown node"); return; } }
        cl_nodes(q, m, only, &b); if (only < 0) ro_b(q, b.p, b.n); else { uint64_t n = 0; const uint64_t z = q->o->n; for (uint64_t k = 0, a = 0; k < b.n; k++) if (b.p[k] == '\n') { ro_b(q, b.p + a, k - a); a = k + 1; n++; } ro_len(q, z, '*', n); }
        free(b.p); return;
    }
    /* from here on the map changes: the newest one, wherever it is */
    if (m->net == 0 && !cl_files(s->d)) { ro_err(q, "ERR a cluster of files is changed on its computer"); return; }
    if (!s->map_ok) { ro_err(q, "ERR the map of the cluster was made elsewhere: approve it first, vcol-query programs FILE --approve"); return; }
    { uint32_t silent = 0; x = cl_newest(q, m, &silent); }
    cl_open(x);
    if (x->epoch > m->epoch && cl_take(s, x, 0, e, sizeof e)) { ro_err(q, "ERR %s", e); vt_code = 0; goto out; }
    me = cl_me(s, x, e, sizeof e);
    if (ra_is(w, "meet")) {
        if (q->n != 3 && q->n != 4) { rq_sub(q, "cluster"); goto out; }
        if (q->n == 4) { t = cl_str(q->a[3]); if (!cl_name_ok(t) || strlen(t) > 48) { ro_err(q, "%s", CL_BAD_NAME); goto out; } if (cl_named(x, t, NULL)) { ro_err(q, "ERR there is a '%s' in the cluster already", t); goto out; } }
        at = cl_str(q->a[2]); if (!x->net) { char *f = cl_full(at); free(at); at = f; }
        if (!cl_address_ok(at)) { ro_err(q, "ERR this is no address of a node"); goto out; }
        WJBuf o = {0}; const RA a[2] = {cl_z("cluster"), cl_z("myid")}, z[1] = {cl_z("dbsize")}; RA v; const uint8_t *p; char nid[33] = "";
        int rc = cl_ask(q, x->net, at, 2, a, &o, e, sizeof e); p = o.p; if (!rc && cl_next(&p, o.p + o.n, &v) && v.n == 32) { memcpy(nid, v.p, 32); nid[32] = 0; }
        if (!rc && !cl_is_id(nid)) rc = vu_fail(e, sizeof e, VU_E_CORRUPT, "an answer that cannot be read");
        if (!rc && cl_node(x, nid) >= 0) { free(o.p); ro_err(q, "ERR this file is in the cluster already"); goto out; }
        if (!rc) { ClMap *y = cl_ask_map(q, x->net, at, e, sizeof e); if (y || *e) rc = VU_E_EXISTS; if (y) snprintf(e, sizeof e, "this file is in another cluster"); cl_free(y); }
        if (!rc && !(rc = cl_ask(q, x->net, at, 1, z, &o, e, sizeof e)) && strtoll((const char *)o.p + 1, NULL, 10)) rc = vu_fail(e, sizeof e, VU_E_EXISTS, "this file has keys of its own: only a file without keys can join a cluster");
        free(o.p); if (rc) { ro_err(q, "ERR %s: %s", at, e); vt_code = 0; goto out; }
        ClNode *y = cl_add(x, nid, t, at); if (x->net && cl_ask_key(q, x, at, &y->a, e, sizeof e)) { ro_err(q, "ERR %s: %s", at, e); vt_code = 0; goto out; }
        if (!cl_publish(q, x, 0, (int)x->nn - 1, -1, &miss)) cl_done(q, miss);
    } else if (ra_is(w, "moveslots") || ra_is(w, "setslot")) {
        const int mv = ra_is(w, "moveslots"); uint32_t a, b; int k;
        if (!mv && q->n == 4 && ra_is(q->a[3], "stable")) {
            t = cl_str(q->a[2]); if (cl_range(t, &a, &b)) { ro_err(q, "ERR Invalid or out of range slot"); goto out; }
            int any = 0; uint8_t had[CL_NODES + 1] = {0}; for (uint32_t z = a; z <= b; z++) if (x->mov[z]) { had[x->mov[z]] = 1; x->mov[z] = 0; any = 1; }
            if (!any) { ro_s(q, "OK"); goto out; }
            if (cl_publish(q, x, 0, -1, -1, &miss)) goto out;
            for (uint32_t z = 0; z < x->nn; z++) if (had[z + 1]) for (uint32_t c = a; c <= b; c++) if (x->own[c] != z + 1) { uint32_t f = c; while (f < b && x->own[f + 1] != z + 1) f++; if (cl_clear(q, x->net, cl_at(x, me, z), c, f, e, sizeof e)) miss++; c = f; }
            cl_done(q, miss); goto out;
        }
        if (!mv && q->n > 3 && (ra_is(q->a[3], "migrating") || ra_is(q->a[3], "importing"))) { ro_err(q, "ERR CLUSTER MOVESLOTS %.*s ID does all of it", (int)(q->a[2].n < 20 ? q->a[2].n : 20), (const char *)q->a[2].p); goto out; }
        if (q->n != (mv ? 4u : 5u) || (!mv && !ra_is(q->a[3], "node"))) { rq_sub(q, "cluster"); goto out; }
        t = cl_str(q->a[2]); at = cl_str(q->a[mv ? 3 : 4]); k = cl_which(x, at);
        if (cl_range(t, &a, &b)) ro_err(q, "ERR Invalid or out of range slot"); else if (k < 0) ro_err(q, "ERR Unknown node %s", at);
        else if (!cl_move(q, x, a, b, (uint32_t)k, &miss)) cl_done(q, miss);
    } else if (ra_is(w, "addslots") || ra_is(w, "addslotsrange") || ra_is(w, "delslots") || ra_is(w, "delslotsrange")) {
        uint8_t *set = (uint8_t *)edit_xcalloc(CL_SLOTS); const int add = tolower(*w.p) == 'a'; int bad = cl_ranges(q, 2, w.n > 8, set);
        if (!bad && me < 0) { ro_err(q, "ERR this is a live copy: its primary has the slots"); bad = 1; }
        for (uint32_t k = 0; k < CL_SLOTS && !bad; k++) if (set[k]) {
            if (add && x->own[k]) { ro_err(q, "ERR Slot %u is already busy", k); bad = 1; } else if (!add && (x->own[k] != me + 1 || x->mov[k])) { ro_err(q, "ERR Slot %u is not of this node, or it is being moved", k); bad = 1; }
            else if (!add) { char v[12]; WJBuf o = {0}; snprintf(v, sizeof v, "%u", k); const RA a[4] = {cl_z("vcol.keysin"), cl_z(v), cl_z(v), cl_z("1")}; if (cl_ask(q, 0, NULL, 4, a, &o, e, sizeof e) || o.p[1] != '0') { ro_err(q, "ERR slot %u has keys: CLUSTER MOVESLOTS takes them along", k); bad = 1; } free(o.p); }
            x->own[k] = (uint16_t)(add ? me + 1 : 0);
        }
        free(set); if (!bad && !cl_publish(q, x, 0, me, -1, &miss)) cl_done(q, miss);
    } else if (ra_is(w, "forget")) {
        if (q->n != 3) { rq_sub(q, "cluster"); goto out; }
        t = cl_str(q->a[2]); int k = cl_which(x, t); if (k < 0) { ro_err(q, "ERR Unknown node %s", t); goto out; }
        if (x->nn == 1) { ro_err(q, "ERR it is the only node: CLUSTER MODE off"); goto out; }
        for (uint32_t z = 0; z < CL_SLOTS; z++) if (x->own[z] == k + 1 || x->mov[z] == k + 1) { ro_err(q, "ERR this node has slots: CLUSTER MOVESLOTS first"); goto out; }
        const int old = k ? -1 : (int)x->nn - 1;
        if (!k) {                                                    /* the first one leaves: the second becomes the first, which it has to hear while it is still in it */
            ClNode f = x->n[0]; memmove(x->n, x->n + 1, (x->nn - 1) * sizeof *x->n); x->n[old] = f; for (uint32_t z = 0; z < CL_SLOTS; z++) { x->own[z] = (uint16_t)(x->own[z] == 1 ? x->nn : x->own[z] ? x->own[z] - 1u : 0u); x->mov[z] = (uint16_t)(x->mov[z] == 1 ? x->nn : x->mov[z] ? x->mov[z] - 1u : 0u); }
            if (cl_publish(q, x, old, 0, -1, &miss)) goto out;
            k = old;
        }
        ClNode f = x->n[k]; memmove(x->n + k, x->n + k + 1, (x->nn - (uint32_t)k - 1) * sizeof *x->n); x->nn--; for (uint32_t z = 0; z < CL_SLOTS; z++) { if (x->own[z] > k + 1) x->own[z]--; if (x->mov[z] > k + 1) x->mov[z]--; }
        x->renew = 1; cl_open(x);                                     /* the new addresses are not for it */
        if (!cl_publish(q, x, 0, -1, -1, &miss)) { if (cl_give(q, x, strcmp(f.id, id) || cl_is_replica(s) ? f.a.at : NULL, 0, e, sizeof e)) miss++; cl_done(q, miss); }
        cl_n_free(&f);
    } else if (ra_is(w, "replicate")) {
        if (q->n < 4 || q->n > 5 || (q->n == 5 && !ra_is(q->a[4], "drop"))) { rq_sub(q, "cluster"); goto out; }
        t = cl_str(q->a[2]); at = cl_str(q->a[3]); if (!x->net) { char *f = cl_full(at); free(at); at = f; }
        const int k = cl_which(x, t); if (k < 0) { ro_err(q, "ERR Unknown node %s", t); goto out; }
        ClNode *n = &x->n[k]; char *word = cl_str(q->a[3]); const uint32_t z = cl_copy_at(n, at, word); free(word);
        if (q->n == 5) { if (z == n->nrep) { ro_err(q, "ERR this node has no live copy there"); goto out; } cl_a_free(&n->rep[z]); memmove(n->rep + z, n->rep + z + 1, (n->nrep - z - 1) * sizeof *n->rep); n->nrep--; x->renew = 1; }
        else {
            WJBuf o = {0}; const RA a[2] = {cl_z("cluster"), cl_z("myid")}; RA v; if (z < n->nrep) { ro_s(q, "OK"); goto out; }
            const int rc = cl_ask(q, x->net, at, 2, a, &o, e, sizeof e); const uint8_t *p = o.p; const int same = !rc && cl_next(&p, o.p + o.n, &v) && v.n == 32 && !memcmp(v.p, n->id, 32); free(o.p);
            if (!same || !strcmp(at, n->a.at)) { ro_err(q, "ERR %s: %s", at, rc ? e : "this is no live copy of this node (vcol replica)"); goto out; }
            if (n->nrep >= 100 || !cl_address_ok(at)) { ro_err(q, "ERR this address cannot be kept"); goto out; }
            ClAddr *y = cl_replica_add(x, n, NULL, at); if (x->net && cl_ask_key(q, x, at, y, e, sizeof e)) { ro_err(q, "ERR %s: %s", at, e); vt_code = 0; goto out; }
        }
        if (!cl_publish(q, x, 0, k, -1, &miss)) cl_done(q, miss);
    } else if (ra_is(w, "failover")) {
        const int force = q->n > 2 && (ra_is(q->a[2], "force") || ra_is(q->a[2], "takeover")), k = cl_node(x, id); if (q->n > 3u + (uint32_t)force || (!force && q->n > 3)) { rq_sub(q, "cluster"); goto out; }
        if (k < 0 || !cl_is_replica(s)) { ro_err(q, "ERR You should send CLUSTER FAILOVER to a replica"); goto out; }
        ClNode *n = &x->n[k]; uint32_t z = 0; const uint32_t given = 2u + (uint32_t)force; at = q->n > given ? cl_str(q->a[given]) : x->net ? n->nrep == 1 ? v9_strdup(n->rep[0].at) : NULL : cl_full(s->d->file);
        if (at) z = cl_copy_at(n, at, at);
        if (!at || z == n->nrep) { ro_err(q, "ERR which live copy is this one? CLUSTER FAILOVER address, as CLUSTER REPLICAS says it"); goto out; }
        if (vrep_promote(s->d->file, force, e, sizeof e)) { ro_err(q, "ERR %s", e); vt_code = 0; goto out; }
        s->rep_at = 0; { char name[64]; memcpy(name, n->a.name, sizeof name); cl_a_free(&n->a); n->a = n->rep[z]; memcpy(n->a.name, name, sizeof name); } x->renew = 1;      /* the node keeps its name; the one that was there gets no more addresses */
        memmove(n->rep + z, n->rep + z + 1, (n->nrep - z - 1) * sizeof *n->rep); n->nrep--;
        if (!cl_publish(q, x, 0, k, -1, &miss)) cl_done(q, miss);
    } else if (ra_is(w, "name") || ra_is(w, "address")) {
        const int nm = ra_is(w, "name"); uint32_t k = 0; if (q->n != 4) { rq_sub(q, "cluster"); goto out; }
        t = cl_str(q->a[2]); at = cl_str(q->a[3]); const int byid = cl_node(x, t); ClAddr *a = byid >= 0 ? &x->n[k = (uint32_t)byid].a : cl_named(x, t, &k), *o; if (!a) { ro_err(q, "ERR Unknown node %s", t); goto out; }
        if (nm) {
            if (!cl_name_ok(at) || strlen(at) > 48) { ro_err(q, "%s", CL_BAD_NAME); goto out; }
            if ((o = cl_named(x, at, NULL)) && o != a) { ro_err(q, "ERR there is a '%s' in the cluster already", at); goto out; }
            if (!strcmp(a->name, at)) { ro_s(q, "OK"); goto out; }
            if (!*a->at) { ro_err(q, "ERR this computer cannot read the address, which is bound to the name: do it at a node that can"); goto out; }
            snprintf(a->name, sizeof a->name, "%s", at); a->box.n = 0;
        } else {
            if (!x->net) { char *f = cl_full(at); free(at); at = f; }
            if (!cl_address_ok(at)) { ro_err(q, "ERR this is no address of a node"); goto out; }
            const int here = (int)k == me && a == &x->n[k].a; WJBuf b = {0}; const RA c[2] = {cl_z("cluster"), cl_z("myid")}; RA v; int rc = here ? 0 : cl_ask(q, x->net, at, 2, c, &b, e, sizeof e); const uint8_t *z = b.p;
            if (!rc && !here && (!cl_next(&z, b.p + b.n, &v) || v.n != 32 || memcmp(v.p, x->n[k].id, 32))) rc = vu_fail(e, sizeof e, VU_E_CONFLICT, "another file is there");
            WJBuf old; cl_b_copy(&old, &a->pk); if (!rc && x->net) rc = cl_ask_key(q, x, here ? NULL : at, a, e, sizeof e);
            if (!rc && old.n && (old.n != a->pk.n || memcmp(old.p, a->pk.p, (size_t)old.n))) x->renew = 1;
            free(old.p); free(b.p); if (rc) { ro_err(q, "ERR %s: %s", at, e); vt_code = 0; goto out; }
            free(a->at); a->at = v9_strdup(at); a->box.n = 0;
        }
        if (!cl_publish(q, x, 0, (int)k, -1, &miss)) cl_done(q, miss);
    } else if (ra_is(w, "hide")) {
        const int all = q->n == 3 && ra_is(q->a[2], "all"); if (q->n != 3 || (!all && !ra_is(q->a[2], "ips"))) { ro_err(q, "ERR CLUSTER HIDE ips, or all"); goto out; }
        if (!x->net) { ro_err(q, "ERR a cluster of files on one computer has no addresses to hide"); goto out; }
        if (x->all == all) { ro_s(q, "OK"); goto out; }
        x->all = all; if (!cl_publish(q, x, 0, -1, -1, &miss)) cl_done(q, miss);
    } else if (ra_is(w, "sync")) {
        int bad = 0, open = 0; if (x->net) CL_EACH(x, a) open |= !a->pk.n || (a->box.n && !a->lock.n) || (*a->at && !a->box.n && (x->all || cl_is_ip(a->at)));
        if (open && cl_publish(q, x, 0, -1, -1, &miss)) goto out;     /* somebody could not be asked for the key before */
        for (uint32_t k = 0; k < x->nn; k++) if (cl_give(q, x, cl_at(x, me, k), 0, e, sizeof e)) miss++;
        for (uint32_t a = 0; a < CL_SLOTS && !bad; a++) if (x->mov[a]) bad = cl_finish(q, x, x->own[a] - 1u, x->mov[a] - 1u, &miss);
        for (uint32_t k = 0; k < x->nn && !bad; k++) for (uint32_t a = 0; a < CL_SLOTS; a++) {      /* keys that a node still has although it gave them away */
            if (x->own[a] == k + 1) continue;
            uint32_t b = a; while (b + 1 < CL_SLOTS && x->own[b + 1] != k + 1) b++;
            if (cl_clear(q, x->net, cl_at(x, me, k), a, b, e, sizeof e)) { miss++; break; }
            a = b;
        }
        if (!bad) cl_done(q, miss);
    } else rq_sub(q, "cluster");
#undef CL_N
out:
    cl_free(x); free(t); free(at); vt_code = 0;
}
static void rc_readonly(RQ *q) { if (q->c) q->c->ro = !ra_is(q->a[0], "readwrite"); ro_s(q, "OK"); }
