/* pc.c: part of use.c. Use of "pc": the drives of this computer (utils/pc, .dmp/design/this-computer.md) for the pages.
 *
 * Whole drives are only in the program with a window (desk.c): wap_pc_ok. In a browser the same questions are answered about the folders of the service, with their old rules. What writes to a drive needs "Change", which
 * is kept here and not in the page, and is off when a window opens */
typedef struct { const WuAsk *q; const char *dir; } WpcLets;
static int wpc_lets(void *ctx, const char *name, int folder) {        /* only what this user has a right on */
    const WpcLets *l = (const WpcLets *)ctx; if (!folder && (!wap_viewable(name))) return 0;
    if (!l->q->text) return 1;
    char *p = vu_path(l->dir, name); const int yes = rg_text_on(l->q->text, p, folder, NULL) != 0; free(p); return yes;
}
static void wpc_places(const WuAsk *q, WJBuf *out) {
    vu_s(out, "{\"whole\":false,\"places\":[");
    for (uint32_t k = 0; k < q->a->nfolder; k++) { vu_f(out, "%s{\"no\":%u,\"kind\":\"folder\",\"as\":\"\",\"name\":", k ? "," : "", k); vu_q(out, q->a->folder[k].name); vu_s(out, ",\"label\":\"\",\"system\":\"\",\"size\":0,\"free\":0,\"read_only\":false,\"state\":\"here\"}"); }
    vu_s(out, "]}");
}
static void wpc_at(const char *root, const char *rel, WJBuf *out) {   /* where a link leads */
    char *at; const uint32_t no = pc_real(root, rel, &at, NULL); if (!no) return;
    vu_f(out, ",\"at\":{\"folder\":%u,\"path\":", no); vu_q(out, at); vu_s(out, "}"); free(at);
}
/* plan and copy (utils/pc/copy.c): folder and path are where the names lie, to_folder and to_path where they go; inside: that is an archive or a file system, and this the folder in it; out: folder and path are one, and the
 * names whole paths in it. Only in the window, as everything about drives */
static int wpc_side(WuAsk *q, int to, int file, int write, CpySide *s, char **held) {
    const uint64_t folder = to ? q->to_folder : q->folder; const char *rel = to ? q->to ? q->to : "" : q->rel; int closed = 0, rc; memset(s, 0, sizeof *s); *held = NULL;
    if (file) {
        if ((rc = wu_file(q, folder, rel, write ? WU_CHANGE : RG_SELECT, WU_THERE, held))) return rc;
        const int kind = wu_kind(*held, &closed); s->file = *held; if (kind == WU_ARCHIVE) { VacOpen o; memset(&o, 0, sizeof o); o.flags = write ? VAC_WRITE : 0; s->kind = CPY_ARC; return vac_open(*held, &o, &s->a, WU_ERR(q)); }
        if (kind != WU_FS && kind != WU_FS0) return vu_fail(WU_ERR(q), VU_E_ARG, "%s: this is no archive and no file system", rel);
        const WuAsk was = *q; q->folder = folder; q->rel = (char *)(uintptr_t)rel; s->kind = CPY_FS; rc = wu_vfs(q, *held, write, &s->v); q->folder = was.folder; q->rel = was.rel; return rc;      /* who it is there hangs on the file */
    }
    if ((rc = wu_file(q, folder, rel, write ? RG_SELECT | RG_CREATE : RG_SELECT, WU_DIR, held))) return rc;
    s->kind = CPY_DRIVE; if (!wap_is_pc(folder)) { s->root = *held; s->base = vu_dup("", 0); return VU_OK; }
    if (!(s->root = pc_root_of(folder))) return vu_fail(WU_ERR(q), VU_E_NOTFOUND, "this drive is not there any more");
    return pc_rel(rel, &s->base, WU_ERR(q));
}
static int wpc_copy(WuAsk *q, WJBuf *out) {
    const int plan = wu_is(q, "plan"); CpySide a, b; CpyWant w; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); memset(&w, 0, sizeof w); char *ha = NULL, *hb = NULL, *there = wu_text(q, "there"), *in = wu_text(q, "inside"), **name = NULL; uint64_t n = 0; const int64_t l = ov_get(&q->d, q->x, "names");
    w.d = &q->d; w.each = ov_get(&q->d, q->x, "each"); w.there = cpy_there(there); w.plan = plan; w.compare = !wu_has(q, "compare") || wu_yes(q, "compare"); w.tell = wu_tell; w.ctx = q; w.stop = q->stop; int rc = VU_OK; { char *s = wu_text(q, "cloud"); w.no_cloud = s && !strcmp(s, "leave"); free(s); }
    if (l < 0 || q->d.node[l].t != WJ_ARR || !q->d.node[l].n) rc = vu_fail(WU_ERR(q), VU_E_ARG, "which files?");
    else if (w.there < 0) rc = vu_fail(WU_ERR(q), VU_E_ARG, "there: leave, both, replace or newer");
    else {
        name = (char **)edit_xcalloc((size_t)q->d.node[l].n * sizeof *name); uint64_t z = (uint64_t)l + 1;
        for (uint64_t k = 0; k < q->d.node[l].n && !rc; k++, z = wj_next(&q->d, z)) { if ((name[n] = vj_dup(&q->d, (int64_t)z))) n++; else rc = vu_fail(WU_ERR(q), VU_E_ARG, "which files?"); }
    }
    if (!rc && !(rc = wpc_side(q, 0, wu_yes(q, "out"), 0, &a, &ha)) && a.kind != CPY_DRIVE) a.base = vu_dup("", 0);
    if (!rc && !(rc = wpc_side(q, 1, in != NULL, !plan, &b, &hb)) && b.kind != CPY_DRIVE) b.base = pc_inside(b.kind, in);
    if (!rc) rc = cpy_go(&w, &a, &b, name, n, out, WU_ERR(q));
    pc_side_end(&a, &rc, WU_ERR(q)); pc_side_end(&b, &rc, WU_ERR(q)); if (rc && ha) vso_hide(q->err, ha);
    if (rc && hb) vso_hide(q->err, hb);
    for (uint64_t k = 0; k < n; k++) free(name[k]);
    free(name); free(ha); free(hb); free(there); free(in); return rc;
}
static int wu_pc(WuAsk *q, WJBuf *out) {
    const int whole = wap_pc_ok(q->a) && (!q->a->o->users || q->manage), place = q->folder >= PC_FIRST && q->folder <= PC_LAST; char *dir = NULL, *w = NULL, *next = NULL; const char *root = NULL, *rel = q->rel; int rc = VU_OK;
    if (!wu_in(" drives list info size may plan copy ", q->what)) return wu_unknown(q);
    if (wu_is(q, "drives")) {
        if (whole) pc_places(out, wu_yes(q, "again"), 250, 0); else wpc_places(q, out);
        out->n--; vu_s(out, whole ? ",\"can\":[\"drives\",\"list\",\"info\",\"size\",\"may\",\"plan\",\"copy\"]}" : ",\"can\":[\"drives\",\"list\",\"info\",\"size\",\"may\"]}"); return VU_OK;
    }
    if (wu_is(q, "may")) {
        if (!whole) return vu_fail(WU_ERR(q), VU_E_PERM, "drives are only shown in the window of Vcol");
        const int64_t c = ov_get(&q->d, q->x, "change"); if (c >= 0) { if (q->d.node[c].t != WJ_TRUE && q->d.node[c].t != WJ_FALSE) return vu_fail(WU_ERR(q), VU_E_ARG, "'change' is true or false"); __atomic_store_n(&q->a->pc_change, q->d.node[c].t == WJ_TRUE, __ATOMIC_RELEASE); }
        vu_f(out, "{\"change\":%s}", __atomic_load_n(&q->a->pc_change, __ATOMIC_ACQUIRE) ? "true" : "false"); return VU_OK;
    }
    if (wu_is(q, "plan") || wu_is(q, "copy")) return whole ? wpc_copy(q, out) : vu_fail(WU_ERR(q), VU_E_PERM, "drives are only shown in the window of Vcol");
    if (place) {
        if (!whole) return vu_fail(WU_ERR(q), VU_E_PERM, "drives are only shown in the window of Vcol");
        if (!(root = pc_root_of(q->folder))) return vu_fail(WU_ERR(q), VU_E_NOTFOUND, "this drive is not there any more");
    } else {
        const int about = wu_is(q, "info"); rc = wu_own(q, RG_SELECT, about && *rel ? WU_THERE : wu_is(q, "size") ? WU_DIR : WU_DIR_SOME, &dir);
        if (rc && about && *rel) { *q->err = 0; rc = wu_own(q, RG_SELECT, WU_DIR_SOME, &dir); }
        if (rc) return rc;
        root = dir; rel = "";
        if (about && *q->rel) { char *cut = strrchr(dir, '/'); *cut = 0; w = vu_dup(cut + 1, strlen(cut + 1)); rel = w; }
    }
    if (wu_is(q, "list")) {
        WpcLets l = {q, root}; PcWant t; memset(&t, 0, sizeof t); const int64_t most = wu_int(q, "most", 1000); t.most = most > 0 ? (uint64_t)most : 1000; t.hidden = place && wu_yes(q, "hidden"); t.plain = !place; t.next = next = wu_text(q, "next"); t.stop = q->stop;
        if (!place) { t.lets = wpc_lets; t.ctx = &l; }
        rc = pc_list(root, rel, &t, out, WU_ERR(q));
        if (rc && place) {                                            /* through a link: the same from where it leads to */
            char *raw, *at, e[300]; int link = 0; if (!pc_path(root, rel, &raw, &link, e, sizeof e)) free(raw);
            const uint32_t no = link ? pc_real(root, rel, &at, NULL) : 0; const char *r = no ? pc_root_of(no) : NULL;
            if (r) { out->n = 0; if (!(rc = pc_list(r, at, &t, out, WU_ERR(q)))) { vu_f(out, ",\"at\":{\"folder\":%u,\"path\":", no); vu_q(out, at); vu_s(out, "}"); } }
            if (no) free(at);
        }
        if (!rc) vu_s(out, "}");
    } else if (wu_is(q, "info")) { if (!(rc = pc_about(root, rel, !place, out, WU_ERR(q)))) { if (place && *rel) { char *raw; int link = 0; char e[300]; if (!pc_path(root, rel, &raw, &link, e, sizeof e)) free(raw); if (link) wpc_at(root, rel, out); } vu_s(out, "}"); } }
    else { PcSum s; if (!(rc = pc_sum(root, rel, wu_tell, q, q->stop, &s, NULL, NULL, WU_ERR(q)))) pc_sum_json(&s, out); }
    if (rc && dir) vso_hide(q->err, dir);
    free(dir); free(w); free(next); return rc;
}
