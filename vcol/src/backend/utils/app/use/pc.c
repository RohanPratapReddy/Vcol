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
static int wu_pc(WuAsk *q, WJBuf *out) {
    const int whole = wap_pc_ok(q->a) && (!q->a->o->users || q->manage), place = q->folder >= PC_FIRST && q->folder <= PC_LAST; char *dir = NULL, *w = NULL, *next = NULL; const char *root = NULL, *rel = q->rel; int rc = VU_OK;
    if (!wu_in(" drives list info size may ", q->what)) return wu_unknown(q);
    if (wu_is(q, "drives")) {
        if (whole) pc_places(out, wu_yes(q, "again"), 250, 0); else wpc_places(q, out);
        out->n--; vu_s(out, ",\"can\":[\"drives\",\"list\",\"info\",\"size\",\"may\"]}"); return VU_OK;
    }
    if (wu_is(q, "may")) {
        if (!whole) return vu_fail(WU_ERR(q), VU_E_PERM, "drives are only shown in the window of Vcol");
        const int64_t c = ov_get(&q->d, q->x, "change"); if (c >= 0) { if (q->d.node[c].t != WJ_TRUE && q->d.node[c].t != WJ_FALSE) return vu_fail(WU_ERR(q), VU_E_ARG, "'change' is true or false"); __atomic_store_n(&q->a->pc_change, q->d.node[c].t == WJ_TRUE, __ATOMIC_RELEASE); }
        vu_f(out, "{\"change\":%s}", __atomic_load_n(&q->a->pc_change, __ATOMIC_ACQUIRE) ? "true" : "false"); return VU_OK;
    }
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
