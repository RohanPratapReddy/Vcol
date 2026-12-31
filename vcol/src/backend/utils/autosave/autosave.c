/* autosave.c: see autosave.h. Part of vcol.c
 *
 * The file: {"default":{"on":true,"after_ms":1000,"every_ms":5000},"files":{"/data/a.vcol":{..}}}. What this version does not know in it stays as it is */
#define ASV_ROOM (4u << 20)
static const VcolAutosave asv_first = {1, 0, 1000, 5000};

static char *asv_file(int make, char *err, size_t errlen) { char *d = NULL, *p; if (vos_dir(VOS_CONFIG, make, &d, err, errlen)) return NULL; p = vu_path(d, "autosave.json"); free(d); return p; }
static char *asv_real(const char *path) {                             /* one file, one name */
#ifdef _WIN32
    char *p = _fullpath(NULL, path, 0);
#else
    char *p = realpath(path, NULL);
#endif
    return p ? p : v9_strdup(path);
}
static void asv_get(const WJDoc *j, int64_t x, VcolAutosave *o) {
    static const char *const key[] = {"after_ms", "every_ms"};
    if (x < 0 || j->node[x].t != WJ_OBJ) return;
    const int64_t on = ov_get(j, x, "on");
    if (on >= 0 && (j->node[on].t == WJ_TRUE || j->node[on].t == WJ_FALSE)) o->on = j->node[on].t == WJ_TRUE;
    for (int k = 0; k < 2; k++) {
        const int64_t v = ov_get(j, x, key[k]); WJBuf t = {NULL, 0, 0};
        if (v < 0) continue;
        wj_dump(j, (uint64_t)v, 0, &t); wjb_put(&t, "", 1);
        char *end; const unsigned long long n = strtoull((const char *)t.p, &end, 10);
        if (!*end && t.p[0] != '-' && end != (char *)t.p && (!n || (n >= VCOL_AUTOSAVE_LEAST && n <= VCOL_AUTOSAVE_MOST))) *(k ? &o->every_ms : &o->after_ms) = (uint32_t)n;
        free(t.p);
    }
}
/* the file as a tree -> its top, -1: there is none, -2: it cannot be read */
static int64_t asv_read(const char *p, WJDoc *j, uint8_t **text, char *err, size_t errlen) {
    V9Stat st; uint64_t n = 0;
    *text = NULL; wj_init(j);
    if (v9_stat(p, &st)) return errno == ENOENT ? -1 : (VU_SYS(p), -2);
    if (!(*text = vd_slurp(p, ASV_ROOM, &n, err, errlen))) return -2;
    const int64_t x = wj_parse(j, *text, n);
    if (x < 0 || j->node[x].t != WJ_OBJ) { vu_fail(err, errlen, VU_E_CORRUPT, "%s: this is no JSON object. Repair or delete it", p); return -2; }
    return x;
}
/* what settings.json says goes before a default that an older version wrote into autosave.json */
static void asv_said(VcolAutosave *o) {
    const int64_t a = sys_setting_num("autosave.afterMs", o->after_ms), e = sys_setting_num("autosave.everyMs", o->every_ms);
    o->on = sys_setting_on("autosave.on", o->on); o->after_ms = a && a < VCOL_AUTOSAVE_LEAST ? VCOL_AUTOSAVE_LEAST : (uint32_t)a; o->every_ms = e && e < VCOL_AUTOSAVE_LEAST ? VCOL_AUTOSAVE_LEAST : (uint32_t)e;
}
static void asv_look(const WJDoc *j, int64_t x, const char *real, VcolAutosave *o) {
    *o = asv_first;
    if (x >= 0) asv_get(j, ov_get(j, x, "default"), o);
    asv_said(o);
    if (x < 0) return;
    const int64_t f = real ? ov_get(j, x, "files") : -1, mine = f >= 0 && j->node[f].t == WJ_OBJ ? ov_get(j, f, real) : -1;
    if (mine >= 0) { asv_get(j, mine, o); o->own = 1; }
}
static void asv_say(WJBuf *o, const VcolAutosave *a) { vu_f(o, "{\"on\":%s,\"after_ms\":%u,\"every_ms\":%u}", a->on ? "true" : "false", a->after_ms, a->every_ms); }
static void asv_members(const WJDoc *j, int64_t x, const char *skip, const char *skip2, WJBuf *o, int *any) {      /* all others, as they are */
    if (x < 0 || j->node[x].t != WJ_OBJ) return;
    uint64_t *k = NULL, *v = NULL; const uint32_t m = wj_items(j, (uint64_t)x, &k, &v);
    for (uint32_t i = 0; i < m; i++) {
        const uint8_t *t = j->text + j->node[k[i]].v.s.a; const uint64_t l = j->node[k[i]].v.s.b;
        if ((l == strlen(skip) && !memcmp(t, skip, l)) || (skip2 && l == strlen(skip2) && !memcmp(t, skip2, l))) continue;
        vu_s(o, (*any)++ ? "," : ""); wj_quote(t, l, 0, o); vu_s(o, ":"); wj_dump(j, v[i], 0, o);
    }
    free(k); free(v);
}
static int asv_out(const char *p, const WJBuf *o, int mode, char *err, size_t errlen) {      /* whole, in the place of the old one */
    VuStage g; int rc = o->n > ASV_ROOM ? vu_fail(err, errlen, VU_E_LIMIT, "%s: too many files have times of their own", p) : vu_stage_open(p, &g, err, errlen);
    if (!rc) {
        const int fd = v9_open(g.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, mode);
        if (fd < 0 || wall(fd, o->p, o->n, 0)) rc = VU_SYS(g.tmp);
        if (fd >= 0) v9_close_fd(fd);
        if (rc) vu_stage_abort(&g); else rc = vu_commit(&g, VU_REPLACE, NULL, 1, err, errlen);
    }
    return rc;
}
/* a: what it is from now on, NULL: no times of its own. from: the entry of this file goes (NULL: of none) */
static int asv_write(const char *p, const WJDoc *j, int64_t x, const char *real, const char *from, const VcolAutosave *a, char *err, size_t errlen) {
    WJBuf o = {NULL, 0, 0}; int top = 0, any = 0; const int64_t f = x < 0 ? -1 : ov_get(j, x, "files"), d = x < 0 ? -1 : ov_get(j, x, "default");
    vu_s(&o, "{"); if (!real && a) { vu_s(&o, "\"default\":"); asv_say(&o, a); vu_s(&o, ","); } else if (real && d >= 0) { vu_s(&o, "\"default\":"); wj_dump(j, (uint64_t)d, 0, &o); vu_s(&o, ","); }
    vu_s(&o, "\"files\":{"); asv_members(j, f, real ? real : "", from, &o, &any);
    if (real && a) { vu_s(&o, any ? "," : ""); wj_quote((const uint8_t *)real, strlen(real), 0, &o); vu_s(&o, ":"); asv_say(&o, a); }
    vu_s(&o, "}"); top = 1; asv_members(j, x, "files", "default", &o, &top); vu_s(&o, "}\n");
    const int rc = asv_out(p, &o, 0600, err, errlen);
    free(o.p); return rc;
}
/* ---- the times of a file go with it: NAME.vcol.save, which lies in the Config.vcol of its folder like its pages and programs, and so in packages, backups and copies as well. {"autosave":{..}}, and what
 * later versions add stays. Where that cannot be (another ending than .vcol, a folder or a file that this account may not write to), they are kept for this account in autosave.json. An entry
 * there counts first: it is about this computer. Setting the times in the file takes it away */
static char *asv_own(const char *real) { const size_t n = strlen(real); return n > 5 && !strcmp(real + n - 5, ".vcol") && !vt_is(real) ? vu_join(real, ".save") : NULL; }
static int64_t asv_in(const char *own, WJDoc *j, uint8_t **t, VcolAutosave *o, char *err, size_t errlen) {      /* -> as asv_read; o: what it says */
    const int64_t x = asv_read(own, j, t, err, errlen), a = x >= 0 ? ov_get(j, x, "autosave") : -1;
    if (a >= 0 && j->node[a].t == WJ_OBJ) { asv_get(j, a, o); o->own = 1; }
    return x;
}
static int asv_put(const char *own, const VcolAutosave *a, char *err, size_t errlen) {      /* a NULL: none of its own */
    WJDoc j; uint8_t *t = NULL; VcolAutosave was = asv_first; W5Lock l = {-1, -1}; WJBuf o = {NULL, 0, 0}; int any = 0, rc = VU_OK;
    if (lock_name(own, &l, err, errlen)) return vu_classify(0, err);
    const int64_t x = asv_in(own, &j, &t, &was, err, errlen);
    if (x == -2 && err && errlen) err[0] = 0;                        /* broken: written anew */
    vu_s(&o, "{"); if (a) { any = 1; vu_s(&o, "\"autosave\":"); asv_say(&o, a); } asv_members(&j, x < 0 ? -1 : x, "autosave", NULL, &o, &any); vu_s(&o, "}\n");
    if (!any) { if (x != -1 && v9_unlink(own) && errno != ENOENT) rc = VU_SYS(own); } else rc = asv_out(own, &o, 0644, err, errlen);
    free(o.p); wj_free(&j); free(t); w5box_unlock(&l); return rc;
}
static int asv_here(const char *real, const char *from, const VcolAutosave *a, int make, char *err, size_t errlen) {      /* the entry of this account. a NULL: it goes; make 0: only when there is one */
    char *p = asv_file(make, err, errlen); V9Stat st; WJDoc j; uint8_t *t = NULL; W5Lock l = {-1, -1}; VcolAutosave was; int rc = VU_OK;
    if (!p || (!make && v9_stat(p, &st))) { if (p || !make) { free(p); return VU_OK; } return vu_classify(0, err); }
    if (lock_name(p, &l, err, errlen)) rc = vu_classify(0, err);
    else {
        const int64_t x = asv_read(p, &j, &t, err, errlen); asv_look(&j, x, from ? from : real, &was);
        if (x == -2) rc = vu_classify(0, err); else if (a || !real || was.own) rc = asv_write(p, &j, x, real, from, a, err, errlen);
        wj_free(&j); free(t); w5box_unlock(&l);
    }
    free(p); return rc;
}
/* how it is, and where that is said: 0 the default, 1 the file, 2 this account */
static int asv_where(const char *real, VcolAutosave *o) {
    char e[300] = "", *p = asv_file(0, e, sizeof e), *own = real ? asv_own(real) : NULL; WJDoc j; uint8_t *t = NULL; int at = 0;
    *o = asv_first; asv_said(o);
    if (p) { const int64_t x = asv_read(p, &j, &t, e, sizeof e); asv_look(&j, x, real, o); at = o->own ? 2 : 0; wj_free(&j); free(t); }
    if (own && !at) { t = NULL; asv_in(own, &j, &t, o, e, sizeof e); at = o->own; wj_free(&j); free(t); }
    free(p); free(own); return at;
}
void vcol_autosave_of(const char *path, VcolAutosave *out) { char *real = path ? asv_real(path) : NULL; asv_where(real, out); free(real); }
static int asv_set(const char *real, const VcolAutosave *a, char *err, size_t errlen) {      /* -> as asv_where, < 0: an error */
    char *own = asv_own(real), e[400] = ""; V9Stat st; int at = 0, rc;
    if (own && a && !may_go(real, VCOL_MAY_WRITE, e, sizeof e) && !asv_put(own, a, e, sizeof e)) at = 1;
    if (own && !a && !v9_stat(own, &st) && ((rc = may_go(real, VCOL_MAY_WRITE, err, errlen) ? VU_E_PERM : asv_put(own, NULL, err, errlen)))) { free(own); return rc; }
    free(own);
    rc = at == 1 || !a ? asv_here(real, NULL, NULL, 0, err, errlen) : asv_here(real, NULL, a, 1, err, errlen);
    return rc ? rc : at ? at : a ? 2 : 0;
}
/* a file was copied, or (gone) has another name: its times go along. from: its whole name. What goes wrong here is no reason to undo that */
static void asv_along(const char *from, const char *to, int gone) {
    char e[400] = "", *was = gone ? v9_strdup(from) : asv_real(from), *real = asv_real(to), *own = asv_own(was); VcolAutosave a; const int at = asv_where(was, &a);
    if (at == 1 || (at == 2 && gone)) {
        int rc = asv_set(real, &a, e, sizeof e); rc = rc < 0 ? rc : VU_OK;
        if (!rc && at == 2) rc = asv_here(was, NULL, NULL, 0, e, sizeof e);
        if (!rc && at == 1 && gone && own && strcmp(was, real)) rc = asv_put(own, NULL, e, sizeof e);
        if (rc) VCOL_LOG_WARN(VCOL_SUB_DB, "autosave: %s", e);
    }
    free(was); free(real); free(own);
}
int vcol_autosave(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const char *const word[] = {"show", "on", "off", "set", "reset"}, *const kept[] = {"default", "file", "account"};
    LpOpt q; int rc = lp_open(&q, options, n, " do path after_ms every_ms ", err, errlen), k = 0, at = 0; char *real = NULL; VcolAutosave a = asv_first;
    if (!rc) {
        const char *what = lp_text(&q, "do"), *path = lp_text(&q, "path"); const int64_t after = lp_in(&q, q.x, "after_ms", -1, 0, VCOL_AUTOSAVE_MOST), every = lp_in(&q, q.x, "every_ms", -1, 0, VCOL_AUTOSAVE_MOST);
        while (what && k < 5 && strcmp(what, word[k])) k++;
        if (!q.rc && k == 5) lp_bad(&q, "do", "show, on, off, set or reset");
        if (!q.rc && ((after > 0 && after < (int64_t)VCOL_AUTOSAVE_LEAST) || (every > 0 && every < (int64_t)VCOL_AUTOSAVE_LEAST))) q.rc = vu_fail(err, errlen, VU_E_ARG, "one second is the least; 0 switches this time off");
        if (!q.rc && k != 1 && k != 3 && (after >= 0 || every >= 0)) q.rc = vu_fail(err, errlen, VU_E_ARG, "times go with on or set");
        if (!q.rc && k == 3 && after < 0 && every < 0) q.rc = vu_fail(err, errlen, VU_E_ARG, "set: which time? after_ms or every_ms");
        rc = q.rc;
        if (!rc && path) { if (vu_exists(path) != 1 && k != 4) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no such file", path); else real = asv_real(path); }
        if (!rc && k) {                                               /* a default that cannot be read is not written over */
            char *p = asv_file(1, err, errlen); WJDoc j; uint8_t *t = NULL;
            if (!p) rc = vu_classify(0, err); else { if (asv_read(p, &j, &t, err, errlen) == -2) rc = vu_classify(0, err); wj_free(&j); free(t); free(p); }
        }
        if (!rc) {
            at = asv_where(real, &a);
            if (k == 1 || k == 2) a.on = k == 1;
            if (after >= 0) a.after_ms = (uint32_t)after;
            if (every >= 0) a.every_ms = (uint32_t)every;
            if (k == 1 && !a.after_ms && !a.every_ms) { a.after_ms = asv_first.after_ms; a.every_ms = asv_first.every_ms; }      /* on, and nothing would ever be saved */
            if (k && real) { at = asv_set(real, k == 4 ? NULL : &a, err, errlen); if (at < 0) rc = at; else if (k == 4) at = asv_where(real, &a); }
            else if (k && vcol_settings_loaded()) {                 /* a program with settings.json: the default stands there */
                char n[2][24]; if (k == 4) a = asv_first;
                snprintf(n[0], sizeof n[0], "%u", a.after_ms); snprintf(n[1], sizeof n[1], "%u", a.every_ms);
                const char *const w[] = {"autosave.on", a.on ? "true" : "false", "autosave.afterMs", n[0], "autosave.everyMs", n[1]}; int changed;
                if (!(rc = vcol_settings_put(1, 6, w, &changed, err, errlen)) && !(rc = asv_here(NULL, NULL, NULL, 0, err, errlen))) at = asv_where(NULL, &a);
            }
            else if (k && !(rc = asv_here(NULL, NULL, k == 4 ? NULL : &a, 1, err, errlen))) at = asv_where(NULL, &a);
        }
    }
    if (!rc) {
        if (err && errlen) err[0] = 0;
        vu_f(out, "{\"on\":%s,\"after_ms\":%u,\"every_ms\":%u,\"own\":%s,\"kept\":\"%s\",\"path\":", a.on ? "true" : "false", a.after_ms, a.every_ms, at ? "true" : "false", kept[at]);
        if (real) wj_quote((const uint8_t *)real, strlen(real), 0, out); else vu_s(out, "null");
        vu_s(out, "}");
    }
    lp_close(&q); free(real); return rc;
}
