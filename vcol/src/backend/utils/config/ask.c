/* ask.c: vcol_config, see config.h: what is in the Config.vcol of a folder, and bringing single files in and out. Part of vcol.c, behind all modules whose files lie in there */
#define VCA_NAMES " do name to replace gone "

/* the data a file belongs to: the one with the uid that stands in the list, whatever it is called now; else by the name, without the ending that says what it is */
static char *vca_data(const char *dir, const VcfEnt *e, int *there) {
    if (!vcf_no_uid(e->uid)) {
        char *cfg = vu_join(dir, VCF_NAME), *first = NULL, *p; uint8_t is[VCOL_UID_LEN];
        if (!(p = vcf_data(cfg, e->name, is)) || memcmp(is, e->uid, VCOL_UID_LEN)) { free(p); p = NULL; if (vcf_uid_here(cfg, e->uid, NULL, &first)) p = vu_join(dir, first); }
        free(cfg); free(first);
        if (p) { *there = 1; return p; }
    }
    static const char *const other[] = {".vcol", ".ptn.lku", ".vcolx", ""};
    size_t cut = strlen(e->name); char *p = NULL; *there = 0;
    if (e->kind == VCF_PLK) { *there = 1; return NULL; }              /* a set says itself where its files are */
    if (e->kind == VCF_OTHER && !vcf_save(e->name)) { *there = 1; return NULL; }
    if (VCF_WHOLE(e->kind)) { cut -= strlen(strrchr(e->name, '.')); char *n = vu_dup(e->name, cut); p = vu_join(dir, n); free(n); *there = vu_exists(p) != 0; return p; }
    cut -= e->kind == VCF_VVL ? 8 : 6;
    char *stem = vu_dup(e->name, cut), *at = vu_join(dir, stem);
    for (size_t k = 0; k < sizeof other / sizeof *other && !*there; k++) { free(p); p = vu_join(at, other[k]); *there = vu_exists(p) != 0; }
    if (!*there) { free(p); p = vu_join(at, ".vcol"); }
    free(stem); free(at); return p;
}
static const char *vca_kind(int k) { static const char *const t[] = {"other", "partitions", "versions", "programs", "pages", "history", "signature", "notes", "archive", "branches", "files", "log"}; return k >= 1 && k <= 11 ? t[k] : t[0]; }
/* the path under which it is found now: like its data are called */
static char *vca_path(const char *dir, const VcfEnt *e) {
    int there; char *d = vcf_no_uid(e->uid) ? NULL : vca_data(dir, e, &there), *p = NULL;
    if (d && there) {
        const size_t n = strlen(d); const char *end = vcf_end(e->kind); const int whole = VCF_WHOLE(e->kind), cut = !whole && n > 5 && !strcmp(d + n - 5, ".vcol") ? 5 : 0;
        p = (char *)edit_xmalloc(n + 16); memcpy(p, d, n - (size_t)cut); strcpy(p + n - (size_t)cut, whole ? end + 5 : end);
    }
    free(d); return p ? p : vu_join(dir, e->name);
}
/* what the readers of its kind say of it */
static int vca_right(const char *path, const VcfEnt *e, char *err, size_t errlen) {
    int rc = VU_OK; uint64_t n = 0;
    if (e->kind == VCF_PLK) { Plk *p = NULL; rc = plk_open(path, 0, &p, err, errlen); plk_close(p); return rc; }
    if (e->kind == VCF_VVL) { Vvl *p = NULL; rc = vvl_open(path, 0, &p, err, errlen); vvl_close(p); return rc; }
    if (vfi_protected(path, NULL) == 1 && !vfi_guarded(path)) return VU_OK;      /* encrypted with its database: nobody can say more without the users file. Its digest was compared when it was opened */
    if (e->kind == VCF_HIST) {
        VdbOpt o; Vdb *d = NULL; char no[300]; memset(&o, 0, sizeof o); o.read_only = 1; o.idle_ms = UINT32_MAX; uint8_t h[HDR_READ];
        if ((rc = hst_head(path, h, err, errlen)) || (rc = vdb_open(path, &o, &d, err, errlen))) return rc;
        static const char *const t[] = {"files", "changes", "seen"};
        for (int k = 0; k < 3 && !rc; k++) { W5Many *m = vdb_table(d, t[k], err, errlen); if (!m || w5set_verify(m, err, errlen)) rc = vu_classify(0, err); w5set_close(m); }      /* every byte of it */
        vdb_close(d, no, sizeof no); return rc;
    }
    if (e->kind == VCF_LOG) return flg_check(path, err, errlen);
    uint8_t *b = vd_slurp(path, 512ull << 20, &n, err, errlen), sha[32]; char why[400] = "";
    if (!b) return vu_classify(0, err);
    const int same = e->own || vfi_protected(path, NULL) == 1 || (v9_sha256(b, (size_t)n, sha), !memcmp(sha, e->sha, 32));
    if (!same) rc = vu_fail(err, errlen, VU_E_CORRUPT, "bytes of it have changed since it was written. When only a few did, it is mended the next time it is saved");
    else if (e->kind == VCF_QV && vcol_safe_programs(b, (size_t)n, sha, why, sizeof why)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s", why);
    else if (e->kind != VCF_QV && vcf_lists(e->kind) && vcol_safe_dataset(b, (size_t)n, sha, why, sizeof why) < 0) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s", why);
    else if (e->kind == VCF_DB) { WJDoc j; wj_init(&j); if (wj_parse(&j, b, n) < 0) rc = vu_fail(err, errlen, VU_E_CORRUPT, "it is no JSON"); wj_free(&j); }
    free(b); return rc;
}
static int vca_do(LpOpt *o, const char *cfg, const char *dir, WJBuf *out, char *err, size_t errlen) {
    const char *what = lp_text(o, "do"), *name = lp_text(o, "name"), *to = lp_text(o, "to"); const int over = lp_flag(o, "replace");
    int rc = o->rc; VcfState *s = NULL; V9Stat st; char why[600];
    if (rc) return rc;
    if (!what) what = "list";
    if (strcmp(what, "list") && strcmp(what, "check") && strcmp(what, "out") && (rc = ro_is("Config.vcol", err, errlen))) return rc;
    const int one = !strcmp(what, "out") || !strcmp(what, "take") || !strcmp(what, "drop") || !strcmp(what, "rename");
    if (one && (!name || !*name || strcmp(vcf_last(name), name))) return vu_fail(err, errlen, VU_E_ARG, "'name' is the name of a file in this folder, like sales.qvcol");
    if (!strcmp(what, "take")) {
        char *p = vu_join(dir, name), *c = NULL; W5Lock l = {-1, -1};
        if (!vcf_is(p)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: only .qvcol, .dvcol, .avcol, .vvcol, .fvcol, .vcol.log, .ptn.lku, .ver.lku, .vcol.hist, .vcol.sig and .vcol.db go into Config.vcol", name);
        else if (!vcol_safe_here()) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "this library was built without the checker in Rust, so it writes no Config.vcol");
        else if (vfi_disk_stat(p, &st)) rc = VU_SYS(p);
        else if (lock_name(p, &l, err, errlen)) rc = vu_classify(0, err);
        else if (!vt_alone(p)) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: somebody reads it", p);
        else if (over) {
            const int fd = vfi_disk_open(p, O_RDONLY);
            if (fd < 0 || vcf_put(cfg, name, fd, 0)) rc = VU_SYS(p);
            if (fd >= 0) v9_close_fd(fd);
            if (!rc && vfi_disk_unlink(p)) rc = VU_SYS(p);
        } else if (vcf_take(p)) rc = VU_SYS(p);
        w5box_unlock(&l); free(p); free(c);
        if (!rc) { vu_s(out, "{\"taken\":"); vu_q(out, name); vu_s(out, "}"); }
        return rc;
    }
    const int is = vcf_get(cfg, &s, NULL, &st);
    if (is < 0) return VU_SYS(cfg);
    const VcfEnt *e = one ? vcf_find(s, name) : NULL;
    if (one && !e) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s in %s", name, cfg);
    else if (!strcmp(what, "out")) {
        char *p = to ? v9_strdup(to) : vu_join(dir, name); VuStage g;      /* beside: the same bytes. A changed copy has to be taken in again */
        Vcw *w = vcw_whole(cfg, name); const int fd = w ? vcf_hand(w, 0) : -1;
        if (fd < 0) rc = VU_SYS(name);
        else if (!vfi_disk_stat(p, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", p);
        else if (!(rc = vu_stage_open(p, &g, err, errlen))) {
            const int t = v9_open(g.tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644); V9Stat m;
            if (t < 0 || vgd_st(fd, &m) || vcf_bytes(fd, 0, t, 0, (uint64_t)m.st_size, NULL) || sys_flush(t)) rc = VU_SYS(g.tmp);
            if (t >= 0) v9_close_fd(t);
            if (!rc && vfi_disk_rename(g.tmp, p)) rc = VU_SYS(p);
            vu_stage_abort(&g);
        }
        if (fd >= 0) vfi_close(fd);
        if (!rc) { vu_s(out, "{\"out\":"); vu_q(out, p); vu_s(out, "}"); }
        free(p);
    } else if (!strcmp(what, "rename")) {                             /* it belongs from now on to the data that the new name stands for, or to none */
        if (!to || !*to || strcmp(vcf_last(to), to)) rc = vu_fail(err, errlen, VU_E_ARG, "'to' is a name in the same folder, like sales.dvcol");
        else {
            char *p = vca_path(dir, e), *q = vu_join(dir, to); W5Lock l = {-1, -1}, l2 = {-1, -1}; VcfOp m; memset(&m, 0, sizeof m); m.op = VCF_MOVE; m.no = e->no; m.to = to; m.excl = 1;
            const int swap = strcmp(p, q) > 0;                        /* two locks, always in the same order */
            if (!vcf_is(q) || vcf_kind(to, NULL) != e->kind || (e->kind == VCF_OTHER && !vcf_save(to) != !vcf_save(name))) rc = vu_fail(err, errlen, VU_E_ARG, "%s: the ending says what it is, and stays: %s", to, name);
            else if (!vfi_disk_stat(q, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already, beside the data", to);
            else {
                if (e->kind == VCF_HIST) { char *f = vu_dup(p, strlen(p) - 5); hst_close(f); free(f); }
                if (lock_name(swap ? q : p, &l, err, errlen) || (strcmp(p, q) && lock_name(swap ? p : q, &l2, err, errlen))) rc = vu_classify(0, err);
                else if (vcf_commit(cfg, &m, 1)) rc = errno == EEXIST ? vu_fail(err, errlen, VU_E_EXISTS, "%s: there is one already", to) : VU_SYS(q);
                w5box_unlock(&l2); w5box_unlock(&l);
            }
            free(p); free(q);
        }
        if (!rc) { vu_s(out, "{\"renamed\":"); vu_q(out, name); vu_s(out, ",\"to\":"); vu_q(out, to); vu_s(out, "}"); }
    } else if (!strcmp(what, "drop")) {
        int there = 1; char *p = vca_path(dir, e), *of = vca_data(dir, e, &there); W5Lock l = {-1, -1}; VcfOp d; memset(&d, 0, sizeof d); d.op = VCF_DROP; d.no = e->no;
        for (uint32_t k = 0; k < s->n && there; k++) {                /* the same bytes under another name: nothing is lost */
            const VcfEnt *x = &s->e[k]; if (x == e || x->kind != e->kind || x->len != e->len) continue;
            const int f1 = vcf_entry_fd(cfg, e->name), f2 = vcf_entry_fd(cfg, x->name); if (f1 >= 0 && f2 >= 0 && vcf_equal(f1, f2)) there = 0;
            if (f1 >= 0) vfi_close(f1);
            if (f2 >= 0) vfi_close(f2);
        }
        if (e->kind != VCF_HIST && e->kind != VCF_LOG && there) {                           /* user, 2026-12-30: only histories and logs can be thrown away */
            rc = of ? vu_fail(err, errlen, VU_E_PERM, "%s belongs to %s and cannot be thrown away. It goes together with it", name, vcf_last(of)) : vu_fail(err, errlen, VU_E_PERM, "%s belongs to the data of this folder and cannot be thrown away", name);
            free(p); free(of); vcf_let(s); return rc;
        }
        free(of);
        if (e->kind == VCF_HIST) { char *f = vu_dup(p, strlen(p) - 5); hst_close(f); free(f); }
        if (lock_name(p, &l, err, errlen)) rc = vu_classify(0, err); else if (vcf_commit(cfg, &d, 1)) rc = VU_SYS(p);
        w5box_unlock(&l); free(p);
        if (!rc) { vu_s(out, "{\"dropped\":"); vu_q(out, name); vu_s(out, "}"); }
    } else if (!strcmp(what, "tidy") && lp_flag(o, "gone")) {         /* what belongs to data that are not in this folder any more */
        VcfOp *d = (VcfOp *)edit_xcalloc(((s ? s->n : 0) + 1ull) * sizeof *d); uint32_t m = 0; vu_s(out, "{\"gone\":[");
        for (uint32_t k = 0; s && k < s->n; k++) {
            int there; char *of = vca_data(dir, &s->e[k], &there); free(of); if (there) continue;
            if (s->e[k].kind == VCF_HIST) { char *p = vu_join(dir, s->e[k].name), *f = vu_dup(p, strlen(p) - 5); hst_close(f); free(f); free(p); }
            if (m) vu_s(out, ",");
            vu_q(out, s->e[k].name); d[m].op = VCF_DROP; d[m++].no = s->e[k].no;
        }
        if (m && vcf_commit(cfg, d, m)) rc = VU_SYS(cfg);
        free(d); vu_s(out, "]}");
    } else if (!strcmp(what, "tidy")) {
        int lk = -1, did = 0; const uint64_t was = is ? (uint64_t)st.st_size : 0;
        if (is) { const int no = lock_writers(cfg, LOCK_MS, &lk); if (no) rc = no == LK_SYS ? VU_SYS(cfg) : vu_fail(err, errlen, VU_E_BUSY, "%s: somebody is writing it", cfg); else { did = vcf_tidy(cfg, 1); if (did < 0) rc = VU_SYS(cfg); lock_drop(lk); } }
        if (!rc) { if (!is || vfi_disk_stat(cfg, &st)) st.st_size = 0; vu_f(out, "{\"tidied\":%s,\"before\":%llu,\"after\":%llu}", did ? "true" : "false", VU_U(was), VU_U(st.st_size)); }
    } else if (!strcmp(what, "check")) {
        uint32_t wrong = 0; vu_s(out, "{\"files\":[");
        for (uint32_t k = 0; s && k < s->n; k++) {
            char *p = vca_path(dir, &s->e[k]); const int bad = vca_right(p, &s->e[k], why, sizeof why); wrong += bad != 0;
            vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, s->e[k].name); vu_f(out, ",\"ok\":%s", bad ? "false" : "true"); if (bad) { vu_s(out, ",\"why\":"); vu_q(out, why); } vu_s(out, "}"); free(p);
        }
        vu_f(out, "],\"wrong\":%u}", wrong);
    } else if (!strcmp(what, "list")) {
        vu_s(out, "{\"path\":"); vu_q(out, cfg); vu_f(out, ",\"exists\":%s,\"bytes\":%llu,\"generation\":%llu,\"files\":[", is ? "true" : "false", VU_U(is ? st.st_size : 0), VU_U(s ? s->gen : 0));
        for (uint32_t k = 0; s && k < s->n; k++) {
            const VcfEnt *x = &s->e[k]; int there; char *of = vca_data(dir, x, &there);
            vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, x->name); vu_f(out, ",\"kind\":\"%s\",\"bytes\":%llu,\"changed\":%llu,\"alone\":%s,\"of\":", vcf_save(x->name) ? "autosave" : vca_kind(x->kind), VU_U(x->len), VU_U(x->ms), there ? "false" : "true");
            if (of) vu_q(out, vcf_last(of)); else vu_s(out, "null");
            vu_s(out, "}"); free(of);
        }
        vu_s(out, "],\"beside\":[");
        char **in = NULL; const int64_t n = sys_names(*dir ? dir : ".", &in); int some = 0;
        for (int64_t k = 0; k < n; k++) { char *p = vu_join(dir, in[k]); V9Stat f; if (vcf_is(p) && !vfi_disk_stat(p, &f) && V9_ISREG(f.st_mode)) { if (some++) vu_s(out, ","); vu_q(out, in[k]); } free(p); free(in[k]); }
        if (n >= 0) free(in);
        vu_s(out, "]}");
    } else rc = lp_bad(o, "do", "list, check, out, take, rename, drop or tidy");
    vcf_let(s);
    return rc;
}
int vcol_config(const char *where, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; V9Stat st; if (!where || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    char *in = !*where ? v9_strdup("") : !v9_stat(where, &st) && V9_ISDIR(st.st_mode) ? vu_join(where, "/") : v9_strdup(where), *cfg = vcf_of(in), *dir = vu_dup(cfg, strlen(cfg) - (sizeof VCF_NAME - 1));
    const uint64_t at = out->n; LpOpt o; int rc = lp_open(&o, ask && n ? ask : "{}", ask && n ? n : 2, VCA_NAMES, err, errlen);
    if (!rc && !(rc = vca_do(&o, cfg, dir, out, err, errlen))) rc = o.rc;
    if (rc) out->n = at;
    lp_close(&o); free(in); free(cfg); free(dir); return rc;
}
