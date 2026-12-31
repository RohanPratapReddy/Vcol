/* trust.c: whose code may run, and who may build over a server: CONFIG/code.json, never in a .vcol, so that no file brings its own permission. Part of code.c
 *   {"trust":{ID:{"file","folder","strict","less","files":{path: 32 signs of its SHA-256}}},"builders":[..]} */
static pthread_mutex_t lgx_list_mu = PTHREAD_MUTEX_INITIALIZER;
static int lgx_list_read(char **at, uint8_t **p, uint64_t *n, int make, char *err, size_t errlen) {
    char *c = NULL; *p = NULL; *n = 0; int rc = xtn_own(err, errlen); if (!rc) rc = vos_dir(VOS_CONFIG, make, &c, err, errlen); if (rc) return rc;
    *at = vu_path(c, "code.json"); free(c); return vu_exists(*at) == 0 ? VU_OK : vu_get_file(*at, 256u << 20, p, n, err, errlen);
}
/* part: "trust" or "builders"; key: which one of it. value NULL: it goes */
static int lgx_list_set(const char *part, const char *key, const WJBuf *value, char *err, size_t errlen) {
    char *at = NULL; uint8_t *p = NULL; uint64_t n = 0; WJBuf o = {NULL, 0, 0}, id = {NULL, 0, 0}; static const char *const parts[] = {"trust", "builders"}; pthread_mutex_lock(&lgx_list_mu); W5Lock lock; int locked = 0, rc = lgx_list_read(&at, &p, &n, 1, err, errlen);
    if (!rc && !(rc = vu_lock(at, 10000, &lock, err, errlen))) { locked = 1; free(p); p = NULL; n = 0; if (vu_exists(at) != 0) rc = vu_get_file(at, 256u << 20, &p, &n, err, errlen); }
    if (!rc) {
        WJDoc d; wj_init(&d); const int64_t x = n ? wj_parse(&d, p, n) : -1; if (n && (x < 0 || d.node[x].t != WJ_OBJ)) rc = vu_fail(err, errlen, VU_E_DATA, "%s: this is no JSON any more; nothing was changed", at);
        vu_s(&o, "{"); for (int k = 0; !rc && k < 2; k++) {
            const int64_t y = x < 0 ? -1 : ov_get(&d, x, parts[k]); const int here = !strcmp(part, parts[k]), list = k; int any = 0; vu_f(&o, "%s\"%s\":%s", k ? "," : "", parts[k], list ? "[" : "{");
            if (y >= 0 && d.node[y].t == (list ? WJ_ARR : WJ_OBJ)) { uint64_t c = (uint64_t)y + 1; for (uint32_t i = 0; i < d.node[y].n; i += list ? 1 : 2) { const uint64_t v = list ? c : wj_next(&d, c); char *t = list ? xtn_text(&d, (int64_t)c) : NULL; if (!here || !(list ? t && !strcmp(t, key) : ov_is(&d, (int64_t)c, key))) { if (any++) vu_s(&o, ","); wj_dump(&d, c, 0, &o); if (!list) { vu_s(&o, ":"); wj_dump(&d, v, 0, &o); } } free(t); c = wj_next(&d, v); } }
            if (here && value) { if (any) vu_s(&o, ","); vu_q(&o, key); if (!list) { vu_s(&o, ":"); wjb_put(&o, value->p, value->n); } }
            vu_s(&o, list ? "]" : "}");
        }
        vu_s(&o, "}\n"); wj_free(&d); if (!rc) rc = vu_put_file(at, o.p, o.n, VU_REPLACE, 1, err, errlen);
    }
    if (locked) vu_unlock(&lock);
    pthread_mutex_unlock(&lgx_list_mu); free(at); free(p); free(o.p); free(id.p); return rc;
}
static int lgx_builders(WJBuf *o, const char *name, int *is, char *err, size_t errlen) {      /* the list, or whether somebody is on it */
    char *at = NULL; uint8_t *p = NULL; uint64_t n = 0; pthread_mutex_lock(&lgx_list_mu); const int rc = lgx_list_read(&at, &p, &n, 0, err, errlen); pthread_mutex_unlock(&lgx_list_mu); if (is) *is = 0;
    if (!rc) {
        WJDoc d; wj_init(&d); const int64_t x = n ? wj_parse(&d, p, n) : -1, y = x < 0 ? -1 : ov_get(&d, x, "builders"); if (o) { if (y >= 0 && d.node[y].t == WJ_ARR) wj_dump(&d, (uint64_t)y, 0, o); else vu_s(o, "[]"); }
        if (is && y >= 0 && d.node[y].t == WJ_ARR) { uint64_t c = (uint64_t)y + 1; for (uint32_t k = 0; k < d.node[y].n; k++, c = wj_next(&d, c)) { char *t = xtn_text(&d, (int64_t)c); if (t && !strcmp(t, name)) *is = 1; free(t); } }
        wj_free(&d);
    }
    free(at); free(p); return rc;
}

/* ================================================================ what counts */

typedef struct { const char *path; char sum[33]; } LgxSum;
typedef struct { LgxSum *p; uint32_t n; char state[65]; } LgxSums;
static int lgx_sum_file(Lgx *l, const LgxFile *f, char out[33]) {
    LX_E; const char *path = lgx_in_fs(l, f->path); Sha s; uint8_t h[32]; sha_init_big(&s); sha_update(&s, (const uint8_t *)(f->kind == 'l' ? "l" : f->kind == 'x' ? "x" : "f"), 1); int rc = VU_OK;
    if (f->kind == 'l') sha_update(&s, (const uint8_t *)f->target, strlen(f->target));
    else { uint8_t *b = (uint8_t *)edit_xmalloc(1u << 20); for (uint64_t at = 0, got = 1; !rc && at < f->size && got; at += got) if (!(rc = vfs_read(l->v, path, at, b, 1u << 20, &got, err, errlen))) sha_update(&s, b, got); free(b); }
    sha_final(&s, h); lgx_hex(h, 16, out); return rc;
}
static int lgx_counts(const Lgx *l, const char *path, int strict) {
    if (strict || lgx_decides(path)) return 1;
    for (uint32_t k = 0; k < l->c.nlist; k++) if (!strcmp(l->c.list[k].file, path)) return 1;
    for (uint32_t k = 0; k < l->c.ntask; k++) for (uint32_t i = 0; i < l->c.task[k].nrun; i++) if (!strcmp(l->c.task[k].run[i], path)) { const int g = lgx_lang_file(path); if (g != LL_C && g != LL_CPP && g != LL_RUST && g != LL_GO) return 1; }      /* a script that a task runs; what is only compiled is the code itself */
    return 0;
}
static int lgx_sums(Lgx *l, int strict, LgxSums *s) {
    memset(s, 0, sizeof *s); GT_TRY(lgx_walk(l)); GT_TRY(lgx_config(l, 0)); Sha h; uint8_t d[32]; sha_init_big(&h); sha_update(&h, (const uint8_t *)(strict ? "strict\n" : "\n"), strict ? 7 : 1); int rc = VU_OK;
    for (uint32_t k = 0; !rc && k < l->now.n; k++) if (lgx_counts(l, l->now.p[k].path, strict)) { LgxSum x; memset(&x, 0, sizeof x); x.path = l->now.p[k].path; rc = lgx_sum_file(l, &l->now.p[k], x.sum); sha_update(&h, (const uint8_t *)x.sum, 32); sha_update(&h, (const uint8_t *)x.path, strlen(x.path) + 1); LGX_ADD(s->p, s->n, x); }
    sha_final(&h, d); lgx_hex(d, 32, s->state); if (rc) { free(s->p); memset(s, 0, sizeof *s); }
    return rc;
}
/* *yes: 1 trusted, 0 not, -1: it was, and `changed` (may be NULL) has the files that are different now */
static int lgx_trusted(Lgx *l, int *yes, int *strict, int *less, WJBuf *changed, LgxSums *now) {
    LX_E; char *at = NULL; uint8_t *p = NULL; uint64_t n = 0; *yes = *strict = *less = 0; memset(now, 0, sizeof *now); GT_TRY(lgx_ids(l)); pthread_mutex_lock(&lgx_list_mu); int rc = lgx_list_read(&at, &p, &n, 0, err, errlen); pthread_mutex_unlock(&lgx_list_mu); free(at); if (rc) { free(p); return rc; }
    WJDoc d; wj_init(&d); const int64_t x = n ? wj_parse(&d, p, n) : -1, e = x < 0 ? -1 : ov_get(&d, ov_get(&d, x, "trust"), l->tid), f = e < 0 ? -1 : ov_get(&d, e, "files"); free(p);
    if (f >= 0 && d.node[f].t == WJ_OBJ) { const int64_t s = ov_get(&d, e, "strict"), z = ov_get(&d, e, "less"); *strict = s >= 0 && d.node[s].t == WJ_TRUE; *less = z >= 0 && d.node[z].t == WJ_TRUE; *yes = 1; }
    if (!(rc = lgx_sums(l, *strict, now)) && *yes) {
        uint32_t same = 0; int any = 0; const uint32_t had = d.node[f].n / 2; uint8_t *seen = (uint8_t *)edit_xcalloc(now->n + 1ull);
        uint64_t c = (uint64_t)f + 1; for (uint32_t k = 0; k < had; k++) {      /* both are in the order of their names */
            char *path = NULL, no[100]; const uint64_t v = wj_next(&d, c); if (!port_text(d.text + d.node[c].v.s.a, d.node[c].v.s.b, &path, no, sizeof no)) {
                LgxSum key; memset(&key, 0, sizeof key); uint32_t a = 0, b = now->n; while (a < b) { const uint32_t m = (a + b) / 2; if (strcmp(now->p[m].path, path) < 0) a = m + 1; else b = m; }
                const int is = a < now->n && !strcmp(now->p[a].path, path) && d.node[v].t == WJ_STR && d.node[v].v.s.b == 32 && !memcmp(d.text + d.node[v].v.s.a, now->p[a].sum, 32); if (a < now->n && !strcmp(now->p[a].path, path)) seen[a] = 1;
                if (is) same++; else if (changed) { if (any++) vu_s(changed, ","); vu_q(changed, path); } }
            free(path); c = wj_next(&d, v);
        }
        for (uint32_t k = 0; k < now->n; k++) if (!seen[k] && changed) { if (any++) vu_s(changed, ","); vu_q(changed, now->p[k].path); }
        free(seen); if (same != now->n || same != had) *yes = -1;
    }
    wj_free(&d); return rc;
}
static int lgx_must_trust(Lgx *l) {
    LX_E; int yes, strict, less; WJBuf c = {NULL, 0, 0}; LgxSums s; const int rc = lgx_trusted(l, &yes, &strict, &less, &c, &s); free(s.p); wjb_put(&c, "", 1); char what[400]; snprintf(what, sizeof what, "%s", (const char *)c.p); free(c.p); if (rc) return rc;
    if (yes < 0) return vu_fail(err, errlen, VU_E_PERM, "%s was trusted, but files that decide what a build does have changed since: %s. Look at them, then 'trust' once more", l->folder, what);
    if (!yes) return vu_fail(err, errlen, VU_E_PERM, "%s is not trusted yet. Building code is running it: look at it, then say 'trust'", l->folder);
    if (less && l->far) return vu_fail(err, errlen, VU_E_PERM, "%s runs where locks are missing. That holds only for who sits at this computer, not over the network", l->folder);
    l->less = less; return VU_OK;
}
static int lgx_trust(Lgx *l, WJBuf *o) {
    LX_E; const char *state = lp_text(l->q, "state"); int yes, was, less; const int strict = lp_flag(l->q, "strict"), with = lp_flag(l->q, "less"); if (l->q->rc) return l->q->rc;
    if (!state) {
        WJBuf c = {NULL, 0, 0}; LgxSums s; GT_TRY(lgx_trusted(l, &yes, &was, &less, &c, &s)); if (strict != was) { free(s.p); GT_TRY(lgx_sums(l, strict, &s)); }
        vu_f(o, "{\"state\":\"%s\",\"trusted\":%s,\"strict\":%s,\"less\":%s,\"files\":[", s.state, yes == 1 ? "true" : "false", was ? "true" : "false", less ? "true" : "false"); for (uint32_t k = 0; k < s.n; k++) { if (k) vu_s(o, ","); vu_q(o, s.p[k].path); } vu_s(o, "],\"changed\":["); wjb_put(o, c.p, c.n); vu_s(o, "]}"); free(c.p); free(s.p); return VU_OK;
    }
    LgxSums s; GT_TRY(lgx_ids(l)); GT_TRY(lgx_sums(l, strict, &s)); if (strcmp(state, s.state)) { free(s.p); return vu_fail(err, errlen, VU_E_CONFLICT, "these are not the files that were looked at: something has changed since. Look once more"); }
    WJBuf v = {NULL, 0, 0}; vu_s(&v, "{"); char *real = mde_real(l->v->file); lgx_key(&v, "file", real ? real : l->v->file); free(real); lgx_key(&v, "folder", l->folder); vu_f(&v, ",\"strict\":%s,\"less\":%s,\"files\":{", strict ? "true" : "false", with ? "true" : "false");
    for (uint32_t k = 0; k < s.n; k++) { if (k) vu_s(&v, ","); vu_q(&v, s.p[k].path); vu_f(&v, ":\"%s\"", s.p[k].sum); } vu_s(&v, "}}"); free(s.p); const int rc = lgx_list_set("trust", l->tid, &v, err, errlen); free(v.p); if (!rc) vu_s(o, "{\"trusted\":true}"); return rc;
}
