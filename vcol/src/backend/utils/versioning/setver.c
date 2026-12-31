/* setver.c: versions of a set of partition files (utils/partitions). Part of vcol.c, behind versioning.c; compiled by itself it is empty.
 *
 * A version of a set is a lookup file of its own, "<name>.versions/<number>.ptn.lku", an ordinary one that every reader of sets opens. The partition files it names stand in
 * "<name>.versions/parts/", each content ONCE, under the hash of its key and its end hash: a version costs only the partition files that changed since the one before.
 * So there are no diffs and no single rows here: branches, labels, history, reset, export and moving a branch forward work, merging rows does not (vvr_merge says so). */
#ifndef VCOL_UTILS_INSIDE
typedef int vvs_setver_part_of_vcol_c;
#else

static int vvs_save_facts(const char *path, PlkFile *f, char *err, size_t errlen) {
    Plk *p = NULL;
    int rc = plk_open(path, 0, &p, err, errlen);
    if (rc) return rc;
    const PlkHead *h = plk_head(p);
    uint8_t chain[32], b[8];
    Sha s;
    plk_chain_now(p, chain);
    f->size = f->end = plk_size(p); f->gen = h->state; f->flags = 0;
    memcpy(f->hash, h->sha, 32); memcpy(f->uid, h->uid, VCOL_UID_LEN);
    pgen_put64(b, h->state);
    sha_init_big(&s); sha_update(&s, h->sha, 32); sha_update(&s, chain, 32); sha_update(&s, b, 8); sha_final(&s, f->end_hash);
    f->tail_crc = v5_crc(0, f->end_hash, 32);
    plk_close(p);
    return VU_OK;
}
static char *vvs_text(const Plk *p, uint64_t off, uint64_t len) { const uint8_t *t; return plk_text(p, off, len, &t) ? v9_strdup("") : vu_dup(t, (size_t)len); }
static int vvs_state(const char *ptn, VvdState *s, char *err, size_t errlen) {
    Plk *p = NULL;
    memset(s, 0, sizeof *s);
    int rc = plk_open(ptn, 0, &p, err, errlen);
    if (rc) return rc;
    uint64_t nt, nc;
    const PlkTable *t = (const PlkTable *)plk_rows(p, PLK_SEC_TABLES, &nt);
    const PlkColumn *c = (const PlkColumn *)plk_rows(p, PLK_SEC_COLUMNS, &nc);
    for (uint64_t k = 0; k < nt; k++) {
        VvdTab *x = vvd_tab_add(s);
        x->name = vvs_text(p, t[k].name_off, t[k].name_len); x->db = vvs_text(p, t[k].name_off + t[k].name_len, t[k].db_name_len);
        if (t[k].rule_len) x->rules = vvs_text(p, t[k].name_off + t[k].name_len + t[k].db_name_len, t[k].rule_len);
        x->rows = t[k].rows;
        for (uint64_t q = 0; q < t[k].columns && t[k].first_column + q < nc; q++) { const PlkColumn *y = &c[t[k].first_column + q]; char *n = vvs_text(p, y->name_off, y->name_len); vvd_col_add(x, (const uint8_t *)n, y->name_len, y->dtype, VVL_NONE32); free(n); }
    }
    plk_close(p);
    return VU_OK;
}
/* what changed, as far as the two lookup files say it: more or fewer rows, columns, tables */
static int vvs_changes(Vvr *v, uint64_t file, VvdState *to, char *err, size_t errlen) {
    char *path = NULL;
    VvdState was;
    int rc = vvr_file(v, file, &path, err, errlen);
    if (!rc && !(rc = vvs_state(path, &was, err, errlen))) {
        for (uint32_t k = 0; k < to->n; k++) {
            VvdTab *t = &to->t[k];
            const int64_t w = vvd_tab_find(&was, t->db, t->name);
            if (w < 0) { t->how = VVD_NEW; t->flags |= VVL_C_NEW; t->rows_in = t->rows; continue; }
            const VvdTab *x = &was.t[w];
            t->was_db = v9_strdup(x->db); t->was_name = v9_strdup(x->name);
            t->how = VVD_CHANGED;                                     /* values may have changed without that */
            if (t->rows > x->rows) t->rows_in = t->rows - x->rows; else t->rows_out = x->rows - t->rows;
            for (uint32_t c = 0; c < t->ncol; c++) t->cols_in += vvd_col_find(x, t->col[c].name) < 0;
            for (uint32_t c = 0; c < x->ncol; c++) t->cols_out += vvd_col_find(t, x->col[c].name) < 0;
        }
        vvd_state_free(&was);
    }
    free(path);
    return rc;
}
static void vvs_name(const PlkFile *f, char out[48]) {                /* "parts/<32 hex digits>.vcol" */
    uint8_t h[32];
    Sha s;
    sha_init_big(&s); sha_update(&s, f->hash, 32); sha_update(&s, f->id, 32); sha_update(&s, f->end_hash, 32); sha_final(&s, h);
    char *o = out + sprintf(out, "parts/");
    for (int k = 0; k < 16; k++) o += sprintf(o, "%02x", h[k]);
    sprintf(o, ".vcol");
}
/* the state of p with other names for its files, as a new lookup file. names[k] NULL: as it was */
static int vvs_write(const Plk *p, char *const *names, uint64_t state, const char *to, char *err, size_t errlen) {
    PlkBase b;
    plk_base_of(p, &b);
    PlkFile *f = (PlkFile *)box_xmalloc((size_t)(b.nfiles + 1) * sizeof *f);
    VptBuf t = {0};
    if (b.nfiles) memcpy(f, b.files, (size_t)b.nfiles * sizeof *f);
    vpt_buf_add(&t, b.texts, b.ntexts);
    for (uint64_t k = 0; k < b.nfiles; k++) if (names[k]) { f[k].name_off = t.n; f[k].name_len = (uint32_t)strlen(names[k]); vpt_buf_add(&t, names[k], f[k].name_len); }
    b.files = f; b.texts = t.p; b.ntexts = t.n;
    if (state) b.state = state;
    const int rc = plk_write(to, &b, err, errlen);
    free(f); free(t.p);
    return rc;
}
/* the set at ptn as it is now becomes a version: its files into the store, its lookup file at `to` (in the folder of the versions) */
static int vvs_store(Vvr *v, const char *ptn, const char *to, char *err, size_t errlen) {
    W5Lock l;
    if (lock_name(ptn, &l, err, errlen)) { const int c = vu_classify(errno, err); return c ? c : VU_E_BUSY; }      /* no writer meanwhile */
    VptSet *s = NULL;
    const VptOpen o = {0};
    char *sub = vvr_full(v, v->sub), *parts = vvr_cat(sub, "/parts", ""), **names = NULL;
    uint64_t n = 0;
    int rc = vu_mkdirs(parts, err, errlen);
    if (!rc) rc = vpt_open(ptn, &o, &s, err, errlen);
    if (!rc) {
        const PlkFile *f = (const PlkFile *)plk_rows(vpt_lookup(s), PLK_SEC_FILES, &n);
        names = (char **)box_xcalloc((size_t)(n + 1) * sizeof *names);
        for (uint64_t k = 0; k < n && !rc; k++) {
            if (f[k].flags & (PLK_FILE_REMOVED | PLK_FILE_COPY)) continue;
            const int st = vpt_file_state(s, k);
            if (st != VPT_F_GOOD) { rc = vu_fail(err, errlen, st == VPT_F_MISSING ? VU_E_NOTFOUND : VU_E_CONFLICT, "%s: partition file %llu is %s: a version needs all of them as the lookup file knows them", ptn, VVD_U(k), st == VPT_F_MISSING ? "missing" : "in another state"); break; }
            char name[48];
            vvs_name(&f[k], name);
            names[k] = v9_strdup(name);
            char *at = vvr_cat(sub, "/", name);
            uint64_t size, end; uint32_t crc;
            if (vu_exists(at) == 1 && vpt_how(at, &f[k], &size, &end, &crc) != VPT_HOW_EXACT) v9_unlink(at);      /* half a copy cannot be there (it appears whole), a damaged one can */
            if (vu_exists(at) != 1 && !(rc = vu_copy_as(vpt_file_path(s, k), at, VU_CREATE, 1, err, errlen)) && !(rc = hdr_perms_put(at, VCOL_MAY_FROZEN, err, errlen)) && vpt_how(at, &f[k], &size, &end, &crc) != VPT_HOW_EXACT)
                rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s changed while it was copied", vpt_file_path(s, k));
            free(at);
        }
        if (!rc) rc = vvs_write(vpt_lookup(s), names, 0, to, err, errlen);
    }
    for (uint64_t k = 0; k < n; k++) free(names[k]);
    free(names); free(sub); free(parts);
    vpt_close(s);
    w5box_unlock(&l);
    return rc;
}
/* a version as an ordinary set. path: a folder that is not there yet or is empty, or the name of a lookup file (*.ptn.lku): with VU_REPLACE that set gets this state, and files it has already stay */
static int vvs_out(Vvr *v, uint64_t version, const char *path, int mode, char *err, size_t errlen) {
    char *from = NULL, *lku = NULL, *dir = NULL, **names = NULL, tail[64];
    VptSet *s = NULL, *old = NULL;
    const VptOpen o = {0};
    W5Lock l;
    uint64_t n = 0, no = 0;
    uint8_t *kept = NULL;
    int locked = 0, rc = vvr_ver_ok(v, version, err, errlen);
    if (rc || (rc = vvr_file(v, vvr_ver(v, version)->file, &from, err, errlen))) return rc;
    if (vvr_ends(path, ".ptn.lku")) { lku = v9_strdup(path); dir = vu_dir_of(path); }
    else {
        VuFile *in = NULL; uint32_t ni = 0;
        dir = v9_strdup(path); lku = vvr_cat(path, "/", v->stem);
        { char *x = vvr_cat(lku, ".ptn.lku", ""); free(lku); lku = x; }
        if (!(rc = vu_mkdirs(dir, err, errlen)) && !(rc = vu_list(dir, "*", &in, &ni, err, errlen))) { if (ni) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s is not empty", dir); vu_files_free(in, ni); }
    }
    if (!rc && mode != VU_REPLACE && vu_exists(lku) == 1) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", lku);
    if (!rc) { if (lock_name(lku, &l, err, errlen)) { rc = vu_classify(errno, err); if (!rc) rc = VU_E_BUSY; } else locked = 1; }
    if (!rc) rc = vpt_open(from, &o, &s, err, errlen);
    if (!rc && vu_exists(lku) == 1) { char e[300]; if (vpt_open(lku, &o, &old, e, sizeof e)) old = NULL; }
    if (!rc) {
        const PlkFile *f = (const PlkFile *)plk_rows(vpt_lookup(s), PLK_SEC_FILES, &n), *g = old ? (const PlkFile *)plk_rows(vpt_lookup(old), PLK_SEC_FILES, &no) : NULL;
        names = (char **)box_xcalloc((size_t)(n + 1) * sizeof *names); kept = (uint8_t *)box_xcalloc((size_t)no + 1);
        for (uint64_t k = 0; k < n && !rc; k++) {
            if (f[k].flags & (PLK_FILE_REMOVED | PLK_FILE_COPY)) continue;
            if (vpt_file_state(s, k) != VPT_F_GOOD) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "version %llu: one of its partition files is missing or damaged", VVD_U(version)); break; }
            for (uint64_t q = 0; q < no && !names[k]; q++)
                if (!kept[q] && !memcmp(g[q].hash, f[k].hash, 32) && !memcmp(g[q].id, f[k].id, 32) && !memcmp(g[q].end_hash, f[k].end_hash, 32) && vpt_file_state(old, q) == VPT_F_GOOD) { names[k] = vvs_text(vpt_lookup(old), g[q].name_off, g[q].name_len); kept[q] = 1; }
            for (int t = 0; !names[k] && !rc; t++) {
                if (t) snprintf(tail, sizeof tail, "-%llu-%llu-%d.vcol", VVD_U(version), VVD_U(k), t); else snprintf(tail, sizeof tail, "-%llu-%llu.vcol", VVD_U(version), VVD_U(k));
                char *nm = vvr_cat(v->stem, tail, ""), *full = vvr_cat(dir, "/", nm);
                if (vu_exists(full) != 1) { if (!(rc = vu_copy_as(vpt_file_path(s, k), full, VU_CREATE, 1, err, errlen))) rc = hdr_perms_put(full, VCOL_MAY_ALL, err, errlen); names[k] = nm; } else free(nm);
                free(full);
            }
        }
        const uint64_t was = old ? plk_head(vpt_lookup(old))->state + 1 : 0;
        if (!rc) rc = vvs_write(vpt_lookup(s), names, was > plk_head(vpt_lookup(s))->state ? was : 0, lku, err, errlen);
        for (uint64_t q = 0; q < no && !rc; q++) if (!kept[q] && !(g[q].flags & PLK_FILE_REMOVED) && vpt_file_path(old, q)) vpt_unlink(vpt_file_path(old, q));      /* its state was committed, or was to be thrown away */
    }
    for (uint64_t k = 0; k < n; k++) free(names[k]);
    free(names); free(kept);
    vpt_close(s); vpt_close(old);
    if (locked) w5box_unlock(&l);
    free(from); free(lku); free(dir);
    return rc;
}
/* files of the store that no version names any more. dry: only listed. out: names, as items of a JSON list; *put: how many stand in it */
static int vvs_sweep(Vvr *v, int dry, WJBuf *out, uint32_t *put, char *err, size_t errlen) {
    char *sub = vvr_full(v, v->sub), *parts = vvr_cat(sub, "/parts", "");
    VuFile *l = NULL; uint32_t n = 0;
    int rc = vu_list(parts, "*.vcol", &l, &n, err, errlen);
    if (rc == VU_E_NOTFOUND) { rc = VU_OK; n = 0; }
    uint8_t *used = (uint8_t *)box_xcalloc((size_t)n + 1);
    uint64_t nv;
    (void)vvl_versions(v->p, &nv);
    for (uint64_t k = 0; k < nv && !rc && n; k++) {
        const VvlVersion *x = &vvl_versions(v->p, NULL)[k];
        if (x->flags & VVL_V_REMOVED) continue;
        char *path = NULL;
        Plk *p = NULL;
        if (!(rc = vvr_file(v, x->file, &path, err, errlen)) && !(rc = plk_open(path, 0, &p, err, errlen))) {
            uint64_t nf;
            const PlkFile *f = (const PlkFile *)plk_rows(p, PLK_SEC_FILES, &nf);
            for (uint64_t q = 0; q < nf; q++) { char nm[48]; vvs_name(&f[q], nm); for (uint32_t z = 0; z < n; z++) if (vvr_ends(l[z].path, nm + 5)) used[z] = 1; }
        }
        plk_close(p); free(path);
    }
    for (uint32_t z = 0; z < n && !rc; z++) if (!used[z]) { vu_s(out, (*put)++ ? "," : ""); vu_q(out, l[z].path); if (!dry) vvr_drop_file(l[z].path); }
    vu_files_free(l, n);
    free(used); free(sub); free(parts);
    return rc;
}
#endif
