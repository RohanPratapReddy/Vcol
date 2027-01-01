/* clean.c: clean, complete, purge, verify, rebuild (design: .dmp/.versions/05, section 10). Part of vcol.c, behind merge.c and setver.c; compiled by itself it is empty.
 *
 * A file goes last: first the record that nobody needs it, flushed, then the file. A crash between leaves a file without a name, never a name without a file. */
#ifndef VCOL_UTILS_INSIDE
typedef int vvc_clean_part_of_vcol_c;
#else

/* takes versions out: gone[k] for row k. In the open record r: their rows, and the files that no other version needs, whose names go to *names; free them. bytes: of these files */
static void vvc_take_out(Vvr *v, VvrRec *r, const uint8_t *gone, char ***names, uint32_t *n, uint64_t *bytes) {
    uint64_t nf, nv;
    const PlkFile *f = vvl_files(v->p, &nf);
    const VvlVersion *x = vvl_versions(v->p, &nv);
    uint8_t *used = (uint8_t *)box_xcalloc((size_t)nf + 1);
    uint32_t *over = (uint32_t *)box_xcalloc((size_t)(nf + 1) * 4);
    for (uint64_t k = 0; k < nv; k++) {
        if (gone && gone[k] && !(x[k].flags & VVL_V_REMOVED)) { VvlVersion y = x[k]; y.flags |= VVL_V_REMOVED; vvl_log_put(&r->l, VVL_SEC_VERSIONS, k, &y, sizeof y); }
        if ((gone && gone[k]) || x[k].flags & VVL_V_REMOVED) continue;
        for (uint64_t q = x[k].file; !used[q]; q = f[q].current) { used[q] = 1; if (!(f[q].flags & VVL_F_DIFF)) break; }
    }
    for (uint64_t k = 0; k < nf; k++) if (used[k] && f[k].flags & VVL_F_DIFF) over[f[k].current]++;
    for (uint64_t k = 0; k < nf; k++) {
        if (f[k].flags & (VVL_F_WORK | VVL_F_REMOVED | VVL_F_COPY)) continue;
        PlkFile y = f[k];
        y.tiles = over[k];
        if (!used[k]) {
            y.flags |= VVL_F_REMOVED;
            *names = (char **)conv_xrealloc(*names, ((size_t)*n + 1) * sizeof **names);
            (*names)[(*n)++] = vu_dup(vvl_text(v->p, y.name_off), y.name_len);
            *bytes += y.size;
        }
        if (y.tiles != f[k].tiles || y.flags != f[k].flags) { y.state = vvl_head(v->p)->state + 1; vvl_log_put(&r->l, VVL_SEC_FILES, k, &y, sizeof y); }
    }
    free(used); free(over);
}
static void vvc_unlink(const Vvr *v, char **names, uint32_t n, int now) {      /* now 0: only frees the names */
    if (v->kind == VVR_FILE) now = 0;                                 /* their names are no files (filever.c) */
    for (uint32_t k = 0; k < n; k++) {
        if (now) {
            char *p = vvr_full(v, names[k]);
            vvr_drop_file(p);
            if (vvr_ends(p, ".vcol")) { char *a = vu_dup(p, strlen(p) - 5), *b = vvr_cat(a, ".about", ""); v9_unlink(b); free(a); free(b); }
            free(p);
        }
        free(names[k]);
    }
    free(names);
}
/* one operation on all branches: nobody commits meanwhile */
typedef struct { W5Lock *l; uint32_t n; } VvcLocks;
static void vvc_unlock(VvcLocks *k) { while (k->n) w5box_unlock(&k->l[--k->n]); free(k->l); k->l = NULL; }
static int vvc_lock(Vvr *v, VvcLocks *k, char *err, size_t errlen) {
    uint64_t nb;
    (void)vvl_branches(v->p, &nb);
    memset(k, 0, sizeof *k);
    k->l = (W5Lock *)box_xcalloc((size_t)(nb + 1) * sizeof *k->l);
    for (uint64_t q = 0; q < nb; q++) {                               /* always in this order */
        int rc = vvr_branch_lock(v, (uint32_t)q, &k->l[k->n], err, errlen);
        if (!rc) k->n++;
        if (!rc && vvm_waits(v, (uint32_t)q)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "a merge waits for decisions: finish or stop it first");
        if (rc) { vvc_unlock(k); return rc; }
    }
    return VU_OK;
}

/* a complete file for a version. The caller has the locks */
static int vvc_complete(Vvr *v, uint64_t version, char *err, size_t errlen) {
    int rc = vvr_ver_ok(v, version, err, errlen);
    if (rc || vvr_ver(v, version)->flags & VVL_V_COMPLETE) return rc;
    char *tmp = vvr_tmp(v, "complete"), nm[64], *name = NULL, *final = NULL, **gone = NULL;
    uint32_t ngone = 0;
    uint64_t bytes = 0;
    PlkFile f;
    VvrRec r = {0};
    VvdVer w;
    memset(&f, 0, sizeof f); memset(&w, 0, sizeof w);
    if (!tmp) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if ((rc = vvr_export(v, version, tmp, VU_CREATE, err, errlen)) || (rc = vvd_plain(tmp, err, errlen)) || (rc = hdr_perms_put(tmp, VCOL_MAY_FROZEN, err, errlen)) || (rc = vvr_facts(v->kind, tmp, &f, err, errlen)) || (rc = vu_sync(tmp, err, errlen))) goto out;
    for (int k = 0;; k++) {
        if (k) snprintf(nm, sizeof nm, "/%llu-complete-%d.vcol", VVD_U(version), k); else snprintf(nm, sizeof nm, "/%llu-complete.vcol", VVD_U(version));
        free(name); name = vvr_cat(v->sub, nm, "");
        free(final); final = vvr_full(v, name);
        if (vu_exists(final) != 1) break;
    }
    if (v9_rename_replace(tmp, final)) { rc = VU_SYS(final); goto out; }
    { char *d = vu_dir_of(final); v9_fsync_dir(d); free(d); }
    if ((rc = vvr_rec_begin(v, &r, err, errlen))) goto out;
    {
        VvlVersion x = *vvr_ver(v, version);
        const uint64_t was = x.file;
        VvlId id;
        memset(&id, 0, sizeof id);
        id.number = version; memcpy(id.family, vvl_head(v->p)->family, 16); id.kind = (uint8_t)v->kind; id.form = 1;
        vvl_id_put(&id, f.id);
        w.flags = VVL_V_COMPLETE | (x.flags & VVL_V_MERGE); w.number = version; w.parent = x.parent; w.second = x.second; w.time = x.time;
        w.branch = vu_dup(vvl_text(v->p, vvl_branches(v->p, NULL)[x.branch].name_off), vvl_branches(v->p, NULL)[x.branch].name_len);
        w.note = vu_dup(vvl_text(v->p, x.note_off), x.note_len); w.author = vu_dup(vvl_text(v->p, x.note_off + x.note_len), x.author_len);
        if ((rc = vvr_about_put(v, version, &id, &w, &f, err, errlen))) goto out;
        f.flags |= VVL_F_PLAIN; f.state = vvl_head(v->p)->state + 1; f.time = vu_now_ms(); f.current = VVL_NONE; f.tiles = 0; f.name_len = (uint32_t)strlen(name); f.name_off = vvr_rec_text(&r, name);
        x.file = vvr_rec_file(&r, &f); x.base = version; x.steps = 0; x.bytes = f.size; x.flags = (x.flags & ~(uint32_t)VVL_V_DIFF) | VVL_V_COMPLETE;
        vvl_log_put(&r.l, VVL_SEC_VERSIONS, (uint64_t)vvl_find_version(v->p, version), &x, sizeof x);
        PlkFile o = vvl_files(v->p, NULL)[was];
        if (!o.tiles) {                                               /* no diff stands on the old file */
            PlkFile u = vvl_files(v->p, NULL)[o.current];
            o.flags |= VVL_F_REMOVED; u.tiles--;
            vvl_log_put(&r.l, VVL_SEC_FILES, was, &o, sizeof o); vvl_log_put(&r.l, VVL_SEC_FILES, o.current, &u, sizeof u);
            gone = (char **)box_xcalloc(sizeof *gone); gone[ngone++] = vu_dup(vvl_text(v->p, o.name_off), o.name_len);
        }
    }
    rc = vvr_rec_end(&r, VU_OK, err, errlen);
    if (!rc) { char *p = ngone ? vvr_full(v, gone[0]) : NULL; if (p) vvr_drop_file(p); free(p); }      /* not its .about: that speaks of the version */
out:
    if (rc && r.open) rc = vvr_rec_end(&r, rc, err, errlen);
    if (rc && final) v9_unlink(final);
    vvr_drop_file(tmp);
    vvc_unlink(v, gone, ngone, 0);
    (void)bytes;
    vvd_ver_free(&w);
    free(tmp); free(name); free(final);
    return rc;
}
int vvr_complete(Vvr *v, uint64_t version, char *err, size_t errlen) {
    VVR_BEGIN(v);
    if (v->kind == VVR_FILE) return vvr_ver_ok(v, version, err, errlen);      /* they always are */
    VvcLocks l;
    int rc = vvc_lock(v, &l, err, errlen);
    if (!rc) { rc = vvc_complete(v, version, err, errlen); vvc_unlock(&l); }
    return rc;
}
int vvr_clean(Vvr *v, const VvrClean *o, VvrResult *r, char *err, size_t errlen) {
    VVR_BEGIN(v);
    static const VvrClean none = {.days = UINT32_MAX};
    if (!o) o = &none;
    if (r) { memset(r, 0, sizeof *r); r->version = VVR_NONE; }
    if (v->kind == VVR_FILE) return vvf_clean(v, o, r, err, errlen);
    VvcLocks lk;
    int rc = vvc_lock(v, &lk, err, errlen);
    if (rc) return rc;
    uint64_t nv, nb, nl, nf;
    const VvlVersion *x = vvl_versions(v->p, &nv);
    const VvlBranch *b = vvl_branches(v->p, &nb);
    const VvlLabel *l = vvl_labels(v->p, &nl);
    const int64_t old = vu_now_ms() - (int64_t)(o->days == UINT32_MAX ? 30 : o->days) * 86400000;
    uint8_t *keep = (uint8_t *)box_xcalloc((size_t)nv + 1), *gone = (uint8_t *)box_xcalloc((size_t)nv + 1);
    char **names = NULL;
    uint32_t n = 0;
    uint64_t bytes = 0;
    WJBuf j = {0};
#define VVC_MARK(num) do { const int64_t q_ = vvl_find_version(v->p, (num)); if (q_ >= 0) keep[q_] = 1; } while (0)
    for (uint64_t k = 0; k < nb; k++) if (!(b[k].flags & VVL_B_REMOVED)) VVC_MARK(b[k].newest);
    for (uint64_t k = 0; k < nl; k++) if (l[k].version != VVL_NONE) VVC_MARK(l[k].version);
    for (uint64_t k = nv; k-- > 0;) {                                 /* parents are older: one pass */
        if (x[k].flags & VVL_V_KEEP || x[k].time > old) keep[k] = 1;
        if (!keep[k]) continue;
        if (x[k].parent != VVL_NONE) VVC_MARK(x[k].parent);
        if (x[k].second != VVL_NONE) VVC_MARK(x[k].second);
    }
#undef VVC_MARK
    if (o->deep && v->kind != VVR_SET) {                              /* versions that stay and read through one that could go get a file of their own */
        for (uint64_t k = 0; k < nv && !rc; k++) {
            if (!keep[k] || vvl_versions(v->p, NULL)[k].flags & (VVL_V_REMOVED | VVL_V_COMPLETE)) continue;
            const PlkFile *f = vvl_files(v->p, &nf);
            int over = 0;
            for (uint64_t q = vvl_versions(v->p, NULL)[k].file; f[q].flags & VVL_F_DIFF && !over;) { q = f[q].current; for (uint64_t z = 0; z < nv; z++) over |= !keep[z] && vvl_versions(v->p, NULL)[z].file == q; }
            if (!over) continue;
            if (o->dry) vu_f(&j, "%s%llu", j.n ? "," : "", VVD_U(vvl_versions(v->p, NULL)[k].number));
            else { const uint64_t num = vvl_versions(v->p, NULL)[k].number; rc = vvc_complete(v, num, err, errlen); if (!rc) vu_f(&j, "%s%llu", j.n ? "," : "", VVD_U(num)); }
        }
    }
    x = vvl_versions(v->p, &nv);
    if (!rc) {                                                        /* a file under a diff that stays, stays, and so does its version */
        const PlkFile *f = vvl_files(v->p, &nf);
        uint8_t *need = (uint8_t *)box_xcalloc((size_t)nf + 1);
        for (uint64_t k = 0; k < nv; k++) if (keep[k] && !(x[k].flags & VVL_V_REMOVED)) for (uint64_t q = x[k].file; !need[q]; q = f[q].current) { need[q] = 1; if (!(f[q].flags & VVL_F_DIFF)) break; }
        for (uint64_t k = 0; k < nv; k++) gone[k] = !keep[k] && !(x[k].flags & VVL_V_REMOVED) && !need[x[k].file];
        free(need);
    }
    if (!rc) {
        VvrRec w;
        uint32_t cnt = 0, put = 0;
        WJBuf t = {0};
        vu_s(&t, "{\"versions\":[");
        for (uint64_t k = 0; k < nv; k++) if (gone[k]) vu_f(&t, "%s%llu", cnt++ ? "," : "", VVD_U(x[k].number));
        vu_s(&t, "],\"completed\":["); if (j.n) wjb_put(&t, j.p, j.n);
        if (!(rc = vvr_rec_begin(v, &w, err, errlen))) {
            vvc_take_out(v, &w, gone, &names, &n, &bytes);
            if (o->dry) { plk_log_free(&w.l); plk_log_init(&w.l); }
            rc = vvr_rec_end(&w, VU_OK, err, errlen);
        }
        vu_s(&t, "],\"files\":[");
        for (uint32_t k = 0; k < n; k++) { vu_s(&t, put++ ? "," : ""); vu_q(&t, names[k]); }
        if (!rc && v->kind == VVR_SET && !o->dry) rc = vvs_sweep(v, 0, &t, &put, err, errlen);
        vu_f(&t, "],\"bytes\":%llu}", VVD_U(bytes));
        if (r) { r->versions = cnt; r->json = t; } else free(t.p);
    }
    vvc_unlink(v, names, n, !rc && !o->dry);
    free(keep); free(gone); free(j.p);
    vvc_unlock(&lk);
    return rc;
}

/* ================================================================ purge */

static int vvc_rows(W5Many *s, const VuTest *t, uint32_t nt, int any, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    W5Pred *p = (W5Pred *)box_xcalloc(((size_t)nt + 1) * sizeof *p);
    int rc = VU_OK;
    *rows = NULL; *n = 0;
    for (uint32_t k = 0; k < nt && !rc; k++) {
        const int64_t c = t[k].col ? w5set_find_name(s, (const uint8_t *)t[k].col, (uint32_t)strlen(t[k].col)) : -1;
        const int none = t[k].op == W5_OP_IS_NULL || t[k].op == W5_OP_IS_NOT_NULL;
        if (c < 0) rc = 1;                                            /* this version has no such column */
        else if ((!none && !t[k].val) || (t[k].op == W5_OP_BETWEEN && !t[k].val2)) rc = vu_fail(err, errlen, VU_E_ARG, "a condition without a value");
        else {
            p[k].col = (uint32_t)c; p[k].op = (uint8_t)t[k].op;
            if (t[k].val) { p[k].val = (const uint8_t *)t[k].val; p[k].val_len = strlen(t[k].val); }
            if (t[k].val2) { p[k].val2 = (const uint8_t *)t[k].val2; p[k].val2_len = strlen(t[k].val2); }
        }
    }
    if (rc == 1) { free(p); return vu_fail(err, errlen, VU_E_SCHEMA, "a version has no column of the condition: it cannot be said which of its rows are meant"); }
    if (!rc && w5set_filter(s, p, nt, !any, rows, n, err, errlen)) rc = vpt_w5(err, VU_E_DATA);
    free(p);
    return rc;
}
static int vvc_is_table(const VvdTab *t, const char *db, const char *table) {
    if (!table || !*table) return 1;
    const size_t n = strlen(table);
    return (!db || !*db || !strcmp(t->db, db)) && !strncmp(t->name, table, n) && (!t->name[n] || t->name[n] == '#');
}
/* rows that are meant, in all tables of a chain. pos NULL: only counted, the first one ends it */
static int vvc_hits(const VvdChain *c, const char *db, const char *table, const VuTest *t, uint32_t nt, int any, uint64_t *hits, char *err, size_t errlen) {
    const VvdState *s = vvd_top(c);
    int rc = VU_OK;
    *hits = 0;
    for (uint32_t k = 0; k < s->n && !rc && !*hits; k++) {
        if (!s->t[k].rows || s->t[k].parts || !vvc_is_table(&s->t[k], db, table)) continue;
        W5Many *m = NULL;
        uint64_t *rows = NULL, n = 0;
        if (!(rc = vvd_open_table(c, k, NULL, &m, NULL, err, errlen)) && m) rc = vvc_rows(m, t, nt, any, &rows, &n, err, errlen);
        *hits += n;
        free(rows); w5set_close(m);
    }
    return rc;
}
static int vvc_delete(int kind, const char *path, const char *db, const char *table, const VuTest *t, uint32_t nt, int any, uint64_t *rows_gone, char *err, size_t errlen) {      /* in a complete file */
    VvdChain c;
    int rc = vvd_chain_open(&path, 1, NULL, &c, err, errlen);
    if (rc) return rc;
    for (uint32_t k = 0; k < c.st.n && !rc; k++) {
        const VvdTab *x = &c.st.t[k];
        if (!x->rows || x->parts || !vvc_is_table(x, db, table)) continue;
        W5Many *m = NULL;
        uint64_t *rows = NULL, n = 0;
        if (!(rc = vvd_open_table(&c, k, NULL, &m, NULL, err, errlen)) && m) rc = vvc_rows(m, t, nt, any, &rows, &n, err, errlen);
        w5set_close(m);
        if (!rc && n) {
            *rows_gone += n;
            if (kind == VVR_DATABASE && !strchr(x->name, '#')) {
                Vdb *d = NULL;
                const VdbOpt o = {.purge_now = 1};
                const W5Op op = {.op = W5OP_DELETE, .rows = rows, .nrows = n};
                char e[300] = "";
                if (!(rc = vdb_open(path, &o, &d, err, errlen)) && !(rc = vdb_use(d, x->db, err, errlen))) rc = vdb_change(d, x->name, &op, 1, err, errlen);
                if (d) { const int q = vdb_close(d, e, sizeof e); if (q && !rc) rc = vu_fail(err, errlen, q, "%s", e); }
            } else {
                W5Write w; w5_write_defaults(&w);
                w.purge = W5_PURGE_NOW;
                char *a = kind == VVR_DATABASE ? vdb_address(path, x->db, x->name) : v9_strdup(path);
                if (n == x->rows && kind == VVR_TABLE) rc = vu_fail(err, errlen, VU_E_ARG, "all rows of a version are meant: a file of one table cannot be empty");
                else if (w5_delete_rows(a, rows, n, &w, err, errlen)) rc = vpt_w5(err, VU_E_IO);
                free(a);
            }
        }
        free(rows);
    }
    vvd_chain_free(&c);
    if (!rc) rc = vvd_plain(path, err, errlen);                       /* versions inside the file have the values too */
    return rc;
}
int vvr_purge(Vvr *v, const char *database, const char *table, const VuTest *t, uint32_t nt, int any, VvrResult *r, char *err, size_t errlen) {
    VVR_BEGIN(v);
    if (r) { memset(r, 0, sizeof *r); r->version = VVR_NONE; }
    VVF_NOT(v);
    if (v->kind == VVR_SET) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "not for sets of partition files: delete the rows in the set, commit, and clean the older versions");
    if (!t || !nt) return vu_fail(err, errlen, VU_E_ARG, "which rows? A condition is needed");
    VvcLocks lk;
    int rc = vvc_lock(v, &lk, err, errlen);
    if (rc) return rc;
    uint64_t nv, nb, rows = 0;
    (void)vvl_versions(v->p, &nv);
    const uint64_t first = nv;                                        /* those behind are the new ones */
    uint64_t *map = (uint64_t *)box_xmalloc((size_t)(nv + 1) * 8);
    uint32_t made = 0;
    char *tmp = NULL;
#define VVC_NEW(num) ((num) == VVL_NONE || vvl_find_version(v->p, (num)) < 0 || map[vvl_find_version(v->p, (num))] == VVL_NONE ? (num) : map[vvl_find_version(v->p, (num))])
    for (uint64_t k = 0; k < first; k++) map[k] = VVL_NONE;
    for (uint64_t k = 0; k < first && !rc; k++) {                     /* parents first */
        const VvlVersion x = vvl_versions(v->p, NULL)[k];
        if (x.flags & VVL_V_REMOVED) continue;
        const uint64_t parent = VVC_NEW(x.parent), second = VVC_NEW(x.second);
        uint64_t hits = 0;
        if (parent == x.parent && second == x.second) {
            VvdChain c;
            if ((rc = vvr_chain(v, x.number, &c, err, errlen))) break;
            rc = vvc_hits(&c, database, table, t, nt, any, &hits, err, errlen);
            vvd_chain_free(&c);
            if (rc || !hits) continue;
        }
        if (!(tmp = vvr_tmp(v, "purge"))) { rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); break; }
        if (!(rc = vvr_export(v, x.number, tmp, VU_CREATE, err, errlen)) && !(rc = vvc_delete(v->kind, tmp, database, table, t, nt, any, &rows, err, errlen))) {
            char *n0 = vu_dup(vvl_text(v->p, x.note_off), x.note_len), *note = vvr_cat(n0, *n0 ? " " : "", "(rows were taken out later)"), *who = vu_dup(vvl_text(v->p, x.note_off + x.note_len), x.author_len);
            const int again = strstr(n0, "(rows were taken out later)") != NULL, pgone = x.parent != VVL_NONE && vvr_ver(v, parent)->flags & VVL_V_REMOVED;
            const VvrSave s = {.branch = x.branch, .content = tmp, .parent = pgone ? VVL_NONE : parent, .root = x.parent == VVL_NONE || pgone, .second = pgone ? VVL_NONE : second, .again = x.number, .note = again ? n0 : note, .author = who,
                               .flags = x.flags & VVL_V_CHECKPOINT ? VVR_CHECKPOINT : 0, .force = 1, .loose = 1};
            rc = vvr_save(v, &s, &map[k], err, errlen);
            if (!rc) made++;
            free(n0); free(note); free(who);
        }
        vvr_drop_file(tmp);
        free(tmp); tmp = NULL;
    }
    /* the working files */
    (void)vvl_branches(v->p, &nb);
    PlkFile *now = (PlkFile *)box_xcalloc((size_t)(nb + 1) * sizeof *now);
    uint8_t *clean = (uint8_t *)box_xcalloc((size_t)nb + 1);
    for (uint64_t k = 0; k < nb && !rc; k++) {
        char *path = NULL;
        int ch = 0;
        uint64_t n = 0;
        if (vvl_branches(v->p, NULL)[k].flags & VVL_B_REMOVED || (rc = vvr_work_state(v, (uint32_t)k, &path, &now[k], &ch, err, errlen)) || !path) { free(path); continue; }
        const char *one = path;
        VvdChain c;
        if (!(rc = vvd_chain_open(&one, 1, NULL, &c, err, errlen))) { rc = vvc_hits(&c, database, table, t, nt, any, &n, err, errlen); vvd_chain_free(&c); }
        if (!rc && n) rc = vvc_delete(v->kind, path, database, table, t, nt, any, &rows, err, errlen);
        if (!rc && n && !ch) { rc = vvr_facts(v->kind, path, &now[k], err, errlen); clean[k] = !rc; }      /* as committed before, and so it is now */
        free(path);
    }
    /* one record: branches and labels go to the new versions, the old ones are out */
    char **names = NULL;
    uint32_t n = 0;
    uint64_t bytes = 0;
    if (!rc && made) {
        VvrRec w;
        if (!(rc = vvr_rec_begin(v, &w, err, errlen))) {
            uint64_t nl, all;
            const VvlBranch *b = vvl_branches(v->p, &nb);
            const VvlLabel *l = vvl_labels(v->p, &nl);
            (void)vvl_versions(v->p, &all);
            uint8_t *gone = (uint8_t *)box_xcalloc((size_t)all + 1);
            for (uint64_t k = 0; k < first; k++) gone[k] = map[k] != VVL_NONE;
            vvc_take_out(v, &w, gone, &names, &n, &bytes);
            for (uint64_t k = 0; k < nb; k++) {
                VvlBranch y = b[k];
                y.newest = VVC_NEW(y.newest); y.stands = VVC_NEW(y.stands);
                if (y.newest != b[k].newest || y.stands != b[k].stands) vvl_log_put(&w.l, VVL_SEC_BRANCHES, k, &y, sizeof y);
                if (clean[k]) {
                    PlkFile f = vvl_files(v->p, NULL)[y.work];
                    f.size = now[k].size; f.end = now[k].end; f.gen = now[k].gen; f.tail_crc = now[k].tail_crc; memcpy(f.hash, now[k].hash, 32); memcpy(f.uid, now[k].uid, VCOL_UID_LEN); memcpy(f.end_hash, now[k].end_hash, 32); f.flags = (f.flags & ~3u) | (now[k].flags & 3u);
                    vvl_log_put(&w.l, VVL_SEC_FILES, y.work, &f, sizeof f);
                }
            }
            for (uint64_t k = 0; k < nl; k++) { VvlLabel y = l[k]; if (y.version == VVL_NONE) continue; y.version = VVC_NEW(y.version); if (y.version != l[k].version) vvl_log_put(&w.l, VVL_SEC_LABELS, k, &y, sizeof y); }
            free(gone);
            rc = vvr_rec_end(&w, VU_OK, err, errlen);
        }
    }
#undef VVC_NEW
    if (!rc && r) { r->versions = made; vu_f(&r->json, "{\"versions\":%u,\"rows\":%llu,\"files\":%u,\"bytes\":%llu}", made, VVD_U(rows), n, VVD_U(bytes)); }
    vvc_unlink(v, names, n, !rc);
    free(map); free(now); free(clean);
    vvc_unlock(&lk);
    return rc;
}

/* ================================================================ verify */

static int vvc_file_ok(int kind, const char *path, char *err, size_t errlen) {      /* every byte of every table in it */
    if (kind == VVR_TABLE) {
        W5Many *s = w5set_open(path, 2, err, errlen);
        const int rc = !s || w5set_verify(s, err, errlen) ? vpt_w5(err, VU_E_CORRUPT) : VU_OK;
        w5set_close(s);
        return rc;
    }
    VvdChain c;
    int rc = vvd_chain_open(&path, 1, NULL, &c, err, errlen);
    if (rc) return rc;
    for (uint32_t k = 0; k < c.st.n && !rc; k++) {
        W5Many *s = NULL;
        if (!(rc = vvd_open_table(&c, k, NULL, &s, NULL, err, errlen)) && s && w5set_verify(s, err, errlen)) rc = vpt_w5(err, VU_E_CORRUPT);
        w5set_close(s);
    }
    vvd_chain_free(&c);
    return rc;
}
int vvr_verify(Vvr *v, uint64_t version, WJBuf *out, uint64_t *bad, char *err, size_t errlen) {
    VVR_BEGIN(v);
    if (v->kind == VVR_FILE) return vvf_verify(v, version, out, bad, err, errlen);
    uint64_t nf, nv, n = 0;
    uint32_t put = 0;
    const PlkFile *f = vvl_files(v->p, &nf);
    const VvlVersion *x = vvl_versions(v->p, &nv);
    if (version != VVR_NONE) { const int rc = vvr_ver_ok(v, version, err, errlen); if (rc) return rc; }
    else { const int rc = vvl_counts_verify(v->p, err, errlen); if (rc) return rc; }      /* the branch table: forward, backward */
    uint8_t *want = (uint8_t *)box_xcalloc((size_t)nf + 1);
    for (uint64_t k = 0; k < nv; k++) if (!(x[k].flags & VVL_V_REMOVED) && (version == VVR_NONE || x[k].number == version)) for (uint64_t q = x[k].file; !want[q]; q = f[q].current) { want[q] = 1; if (!(f[q].flags & VVL_F_DIFF)) break; }
    char e[512];
#define VVC_BAD(num, text) do { vu_f(out, "%s{\"version\":%llu,\"text\":", put++ ? "," : "", VVD_U(num)); vu_q(out, (text)); vu_s(out, "}"); n++; } while (0)
    vu_s(out, "[");
    for (uint64_t k = 0; k < nf; k++) {                               /* each file once */
        if (!want[k]) continue;
        char *path = NULL;
        PlkFile now;
        memset(&now, 0, sizeof now);
        e[0] = 0;
        const int diff = !!(f[k].flags & VVL_F_DIFF);
        int rc = vvr_file(v, k, &path, e, sizeof e);
        if (!rc) rc = vvr_facts(diff ? VVR_DATABASE : v->kind, path, &now, e, sizeof e);
        if (!rc && (!vvr_same_state(&now, &f[k]) || memcmp(now.hash, f[k].hash, 32))) rc = vu_fail(e, sizeof e, VU_E_CORRUPT, "%s: it is not the file that was committed", path);
        if (!rc && v->kind == VVR_SET) {
            VptSet *s = NULL;
            const VptOpen o = {0};
            if (!(rc = vpt_open(path, &o, &s, e, sizeof e))) for (uint64_t q = 0; q < vpt_files(s) && !rc; q++) { const int st = vpt_file_state(s, q); if (st != VPT_F_GOOD && st != VPT_F_REMOVED && st != VPT_F_COPY) rc = vu_fail(e, sizeof e, VU_E_CORRUPT, "%s: partition file %llu is missing or damaged", path, VVD_U(q)); }
            vpt_close(s);
        } else if (!rc) rc = vvc_file_ok(diff ? VVR_DATABASE : v->kind, path, e, sizeof e);
        if (rc) VVC_BAD(plk_number_of(&f[k]) & ~VVL_WORK_NUMBER, e[0] ? e : "it cannot be read");
        free(path);
    }
    for (uint64_t k = 0; k < nv && v->kind != VVR_SET; k++) {         /* every chain fits together, every table of it opens */
        if (x[k].flags & VVL_V_REMOVED || (version != VVR_NONE && x[k].number != version)) continue;
        VvdChain c;
        e[0] = 0;
        int rc = vvr_chain(v, x[k].number, &c, e, sizeof e);
        if (!rc) {
            for (uint32_t q = 0; q < vvd_top(&c)->n && !rc; q++) { W5Many *s = NULL; rc = vvd_open_table(&c, q, NULL, &s, NULL, e, sizeof e); if (!rc && (s ? w5set_rows(s) : 0) != vvd_top(&c)->t[q].rows) rc = vu_fail(e, sizeof e, VU_E_CORRUPT, "table '%s' has another number of rows", vvd_top(&c)->t[q].name); w5set_close(s); }
            vvd_chain_free(&c);
        }
        if (rc) VVC_BAD(x[k].number, e[0] ? e : "it cannot be read");
    }
#undef VVC_BAD
    vu_s(out, "]");
    free(want);
    if (bad) *bad = n;
    return VU_OK;
}

/* ================================================================ rebuild */

typedef struct { VvlId id; VvdVer ver; PlkFile f; char *name; int diff; int64_t row, frow; uint64_t rows; uint32_t tables, columns; } VvcFound;
static int vvc_cmp_found(const void *x, const void *y) {
    const VvcFound *a = (const VvcFound *)x, *b = (const VvcFound *)y;
    return a->id.number != b->id.number ? (a->id.number < b->id.number ? -1 : 1) : a->diff - b->diff;      /* of a version with two files the complete one comes first */
}
int vvr_rebuild(const char *path, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !*path) return vu_fail(err, errlen, VU_E_ARG, "which dataset?");
    Vvr v;
    memset(&v, 0, sizeof v);
    v.lku = vvl_is_name(path) ? v9_strdup(path) : vvr_lku_of(path);
    if (!vvr_ends(path, ".vcol") && !vvl_is_name(path) && !vvr_ends(v.lku, VVF_END VVF_LIST)) {      /* the file is gone too: its folder says what it was */
        char *k = vvr_cat(path, VVF_END, "");
        V9Stat st;
        if (!v9_stat(k, &st) && V9_ISDIR(st.st_mode)) { free(v.lku); v.lku = vvr_cat(path, VVF_END, VVF_LIST); }
        free(k);
    }
    if (vvr_ends(v.lku, VVF_END VVF_LIST)) { const int c = vvf_rebuild(v.lku, out, err, errlen); free(v.lku); return c; }
    if (vu_exists(v.lku) == 1) { const int rc = vu_fail(err, errlen, VU_E_EXISTS, "%s is there: put a damaged one aside first", v.lku); free(v.lku); return rc; }
    const char *s = v9_base(v.lku);
    v.dir = vu_dup(v.lku, (size_t)(s - v.lku)); v.stem = vu_dup(s, strlen(s) - strlen(VVL_EXT)); v.sub = vvr_cat(v.stem, ".versions", "");
    char *sub = vvr_full(&v, v.sub), e[512];
    VuFile *l = NULL; uint32_t nl = 0, nx = 0, skipped = 0;
    VvcFound *x = NULL;
    VptBuf txt = {0};
    PlkFile *f = NULL; VvlVersion *w = NULL; VvlBranch *b = NULL;
    uint64_t nf = 0, nw = 0, nb = 0, next = 1;
    const int64_t now = vu_now_ms();
    VptBuf bad = {0};
#define VVC_TEXT(str) (vpt_buf_add(&txt, (str), strlen(str)), txt.n - strlen(str))
#define VVC_SKIP(what, why) do { if (skipped++) vpt_buf_add(&bad, "\n", 1); vpt_buf_add(&bad, (what), strlen(what)); vpt_buf_add(&bad, ": ", 2); vpt_buf_add(&bad, (why), strlen(why)); } while (0)
    int rc = vu_list(sub, "*", &l, &nl, err, errlen);
    for (uint32_t k = 0; k < nl && !rc; k++) {                        /* what each file says about itself */
        const char *p = l[k].path, *q = strrchr(p, '/');
        q = q ? q + 1 : p;
        const int about = vvr_ends(p, ".about");
        uint8_t st[VCOL_STAMP_LEN], end[32];
        VvcFound y;
        memset(&y, 0, sizeof y);
        e[0] = 0;
        if (about) {
            if (vvr_about_get(p, &y.id, end, &y.ver, e, sizeof e)) { VVC_SKIP(q, e); vvd_ver_free(&y.ver); continue; }
            /* its file: the one with that end hash */
            char num[24];
            const int m = snprintf(num, sizeof num, "%llu", VVD_U(y.id.number));
            for (uint32_t z = 0; z < nl && !y.name; z++) {
                const char *a = strrchr(l[z].path, '/');
                a = a ? a + 1 : l[z].path;
                if (strncmp(a, num, (size_t)m) || (a[m] != '.' && a[m] != '-') || vvr_ends(a, ".about") || !(vvr_ends(a, ".vcol") || vvr_ends(a, ".ptn.lku"))) continue;
                PlkFile g;
                memset(&g, 0, sizeof g);
                if (!vvr_facts(y.id.kind, l[z].path, &g, e, sizeof e) && !memcmp(g.end_hash, end, 32)) { y.f = g; y.name = vvr_cat(v.sub, "/", a); }
            }
            if (!y.name) { VVC_SKIP(q, "its file is not there"); vvd_ver_free(&y.ver); continue; }
        } else if (vvr_ends(p, ".vcol") && hdr_version(p) > 0 && stamp_of(p, st) > 0) {
            if (vvl_id_get(st + 32, &y.id, e, sizeof e) || vvd_ver_read(p, &y.ver, e, sizeof e) || vvr_facts(VVR_DATABASE, p, &y.f, e, sizeof e)) { VVC_SKIP(q, e); vvd_ver_free(&y.ver); continue; }
            y.diff = 1; y.name = vvr_cat(v.sub, "/", q);
            VvdDiff g;
            if (!vvd_diff_read(p, 65535, &g, e, sizeof e)) { for (uint32_t z = 0; z < g.st.n; z++) { y.rows += g.st.t[z].rows; if (!strchr(g.st.t[z].name, '#')) { y.tables++; y.columns += g.st.t[z].ncol; } } }
            free(g.path); vvd_ver_free(&g.ver); vvd_state_free(&g.st); vvd_list_free(&g.list);
        } else continue;
        if (nx && memcmp(x[0].id.family, y.id.family, 16)) { VVC_SKIP(q, "of another family"); vvd_ver_free(&y.ver); free(y.name); continue; }
        x = (VvcFound *)conv_xrealloc(x, ((size_t)nx + 1) * sizeof *x);
        x[nx++] = y;
    }
    if (!rc && !nx) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: no version files", sub);
    if (!rc) {
        qsort(x, nx, sizeof *x, vvc_cmp_found);
        v.kind = x[0].id.kind;
        f = (PlkFile *)box_xcalloc((size_t)(2 * nx + 2) * sizeof *f); w = (VvlVersion *)box_xcalloc((size_t)(nx + 1) * sizeof *w); b = (VvlBranch *)box_xcalloc((size_t)(nx + 1) * sizeof *b);
    }
    for (uint32_t k = 0; k < nx && !rc; k++) {
        VvcFound *y = &x[k];
        int64_t below = -1, parent = -1, second = -1;
        y->row = y->frow = -1;
        for (uint32_t z = 0; z < k; z++) if (y->diff && x[z].frow >= 0 && !memcmp(x[z].f.hash, y->ver.below, 32) && !memcmp(f[x[z].frow].id, y->ver.below + 32, 32)) below = x[z].frow;
        if (y->diff && below < 0) { VVC_SKIP(y->name, "the file it is laid over is missing"); continue; }
        PlkFile *g = &f[nf];
        *g = y->f;
        vvl_id_put(&y->id, g->id);
        g->flags |= v.kind == VVR_SET ? VVL_F_SET : y->diff ? VVL_F_DIFF : VVL_F_PLAIN; g->state = 1; g->time = now; g->current = y->diff ? (uint64_t)below : VVL_NONE; g->tiles = 0; g->name_len = (uint32_t)strlen(y->name); g->name_off = VVC_TEXT(y->name);
        if (y->diff) f[below].tiles++;
        y->frow = (int64_t)nf++;
        if (y->id.number >= next) next = y->id.number + 1;
        if (nw && w[nw - 1].number == y->id.number) continue;         /* the diff file of a version that was made complete: others may stand on it */
        for (uint64_t z = 0; z < nw; z++) { if (w[z].number == y->ver.parent) parent = (int64_t)z; if (w[z].number == y->ver.second) second = (int64_t)z; }
        uint64_t bi = 0;
        for (; bi < nb; bi++) if (b[bi].name_len == strlen(y->ver.branch) && !memcmp(txt.p + b[bi].name_off, y->ver.branch, b[bi].name_len)) break;
        if (bi == nb) {
            if (!vvl_name_ok(y->ver.branch, strlen(y->ver.branch))) { free(y->ver.branch); y->ver.branch = v9_strdup("found"); }
            VvlBranch *c = &b[nb++];
            c->id = (uint32_t)bi; c->prime = bi ? parent >= 0 ? w[parent].branch : 0 : VVL_NONE32; c->stands = !bi ? VVL_NONE : parent >= 0 ? w[parent].number : w[0].number; c->work = VVL_NONE; c->time = c->made = y->ver.time; c->flags = bi ? 0 : VVL_B_OPEN;
            c->name_len = (uint32_t)strlen(y->ver.branch); c->name_off = VVC_TEXT(y->ver.branch);
        }
        b[bi].newest = y->id.number;
        VvlVersion *c = &w[nw];
        y->row = (int64_t)nw++;
        c->number = y->id.number; c->file = (uint64_t)y->frow; c->parent = parent < 0 ? VVL_NONE : w[parent].number; c->second = second < 0 || parent < 0 ? VVL_NONE : w[second].number; c->again = VVL_NONE; c->time = y->ver.time; c->branch = (uint32_t)bi;
        c->flags = (y->diff ? VVL_V_DIFF : VVL_V_COMPLETE) | (c->second != VVL_NONE ? VVL_V_MERGE : 0);
        uint64_t q = c->file, steps = 0, bytes = f[q].size;
        for (; f[q].flags & VVL_F_DIFF; steps++) { q = f[q].current; bytes += f[q].size; }
        c->base = plk_number_of(&f[q]); c->steps = steps; c->bytes = bytes;
        if (!y->diff) {
            char *full = vvr_full(&v, y->name);
            VvdState t;
            VvdChain h;
            const char *one = full;
            memset(&t, 0, sizeof t);
            if (v.kind == VVR_SET) rc = vvs_state(full, &t, err, errlen); else if (!(rc = vvd_chain_open(&one, 1, NULL, &h, err, errlen))) { t = h.st; memset(&h.st, 0, sizeof h.st); vvd_chain_free(&h); }
            for (uint32_t z = 0; z < t.n && !rc; z++) { y->rows += t.t[z].rows; if (!strchr(t.t[z].name, '#')) { y->tables++; y->columns += t.t[z].ncol; } }
            vvd_state_free(&t); free(full);
        }
        c->rows = y->rows; c->tables = y->tables; c->columns = y->columns;
        c->note_len = (uint32_t)strlen(y->ver.note); c->author_len = (uint32_t)strlen(y->ver.author); c->note_off = VVC_TEXT(y->ver.note); (void)VVC_TEXT(y->ver.author);
    }
    for (uint64_t k = 0; k < nb && !rc; k++) {                        /* working files. What they hold is compared at the next status or commit */
        char *nm;
        if (k) { char safe[80], *n = vu_dup(txt.p + b[k].name_off, b[k].name_len); vpt_safe(n, safe, sizeof safe); char *a = vvr_cat(v.sub, "/", safe); nm = vvr_cat(a, v.kind == VVR_SET ? ".work/set.ptn.lku" : ".work.vcol", ""); free(a); free(n); }
        else nm = vvr_cat(v.stem, v.kind == VVR_SET ? ".ptn.lku" : ".vcol", "");
        char *full = vvr_full(&v, nm);
        if (vu_exists(full) == 1) {
            VvlId id = x[0].id;
            id.number = VVL_WORK_NUMBER + k; id.kind = (uint8_t)v.kind;
            vvl_id_put(&id, f[nf].id);
            f[nf].flags = VVL_F_WORK | (v.kind == VVR_SET ? VVL_F_SET : VVL_F_PLAIN); f[nf].state = 1; f[nf].time = now; f[nf].current = VVL_NONE; f[nf].name_len = (uint32_t)strlen(nm); f[nf].name_off = VVC_TEXT(nm);
            b[k].work = nf++; b[k].flags |= VVL_B_COMPLETE;
        }
        free(nm); free(full);
    }
    if (!rc) {
        VvlBase z;
        memset(&z, 0, sizeof z);
        memcpy(z.family, x[0].id.family, 16);
        z.next_version = next + 1024; z.most_diffs = 16; z.most_percent = 50; z.ecc = 50; z.files = f; z.nfiles = nf; z.versions = w; z.nversions = nw; z.branches = b; z.nbranches = nb; z.texts = txt.p; z.ntexts = txt.n;
        rc = nw ? vvl_write(v.lku, &z, err, errlen) : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: no version can be read whole", sub);      /* numbers of lost files are not given again */
    }
    if (!rc && out) {
        vu_f(out, "{\"versions\":%llu,\"branches\":%llu,\"skipped\":", VVD_U(nw), VVD_U(nb));
        vvr_qn(out, bad.p ? (const char *)bad.p : "", bad.n);
        vu_s(out, ",\"lost\":\"labels, limits, protection of branches, and which rows changed in which version\"}");
    }
#undef VVC_TEXT
#undef VVC_SKIP
    vu_files_free(l, nl);
    for (uint32_t k = 0; k < nx; k++) { vvd_ver_free(&x[k].ver); free(x[k].name); }
    free(x); free(f); free(w); free(b); free(txt.p); free(bad.p); free(sub); free(v.lku); free(v.dir); free(v.stem); free(v.sub);
    return rc;
}
#endif
