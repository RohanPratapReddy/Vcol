/* search.c: part of view.c. Search (38): vcol_search of utils/viewers/regex for the page. It is told who has signed in (VcolSearchMay); the file and what may stand in json are looked at here. See app.proto */
#define WAPS_BYTES (64ull << 20)                                      /* one question looks at so much when nothing is said */
#define WAPS_MOST (256ull << 20)                                      /* and at most at this: nobody waits for one that was given up */

/* "path" and "error" of an answer have the whole name of the file, whose folder the page is not told. In the texts of hits a quote is written \", so the keys are found by their letters */
static void waps_say(WJBuf *t, const char *path, const char *rel) {
    WJBuf o = {NULL, 0, 0}, full = {NULL, 0, 0}, name = {NULL, 0, 0}; uint64_t at = 0, had = 0; wj_quote((const uint8_t *)path, strlen(path), 0, &full); wj_quote((const uint8_t *)rel, strlen(rel), 0, &name);
    const uint8_t *f = full.p + 1; const uint64_t nf = full.n - 2;      /* without the quotes */
    while (at + 8 < t->n) {
        const int p = !memcmp(t->p + at, "\"path\":\"", 8), e = !p && at + 9 < t->n && !memcmp(t->p + at, "\"error\":\"", 9); if (!p && !e) { at++; continue; }
        uint64_t z = at += p ? 8 : 9; while (z < t->n && t->p[z] != '"') z += t->p[z] == '\\' ? 2 : 1;
        if (z > t->n) z = t->n;
        while (at + nf <= z) { if (memcmp(t->p + at, f, (size_t)nf)) { at++; continue; } wjb_put(&o, t->p + had, at - had); wjb_put(&o, name.p + 1, name.n - 2); had = at += nf; }
        at = z;
    }
    if (had) { wjb_put(&o, t->p + had, t->n - had); free(t->p); *t = o; } else free(o.p);
    free(full.p); free(name.p);
}
static int waps_does(Wap *a, const WapAsked *j, WJBuf *out, char *err, size_t errlen) {
    static const char *const place[] = {NULL, "path", "archive", "disk", "table"}; uint64_t of = 0, folder = 0, bytes = WAPS_BYTES, user = 0; char *rel = NULL, *json = NULL, *path = NULL; int bad = 0, rc = VU_OK; WJBuf q = {NULL, 0, 0}; WJDoc d;
    PbIn r = pb_in(j->p, j->n); while (pb_next(&r)) { char **s = r.f == 3 ? &rel : r.f == 4 ? &json : NULL; if (s) { free(*s); bad |= !(*s = wap_text(&r)); } else if (r.f == 1 && !r.w) of = r.v; else if (r.f == 2 && !r.w) folder = r.v; }
    wj_init(&d); const int64_t x = bad || r.bad || !json || of > 4 ? -1 : wj_parse(&d, (const uint8_t *)json, strlen(json));
    if (x < 0 || d.node[x].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    vu_s(&q, "{");
    uint64_t at = (uint64_t)x + 1; for (uint32_t k = 0; !rc && k < d.node[x].n; k += 2) {
        const uint64_t v = wj_next(&d, at); char *key = vj_dup(&d, (int64_t)at);
        if (!strcmp(key, "path") || !strcmp(key, "archive") || !strcmp(key, "disk") || !strcmp(key, "table") || (of && !strcmp(key, "on"))) rc = vu_fail(err, errlen, VU_E_PERM, "'%s' does not belong into json: a file is said with of, folder and path", key);
        else if (!strcmp(key, "bytes")) { if (d.node[v].t != WJ_INT || d.node[v].v.i < 1) rc = vu_fail(err, errlen, VU_E_ARG, "'bytes' is a number, 1 or more"); else bytes = (uint64_t)d.node[v].v.i < WAPS_MOST ? (uint64_t)d.node[v].v.i : WAPS_MOST; }
        else if (!strcmp(key, "program") || !strcmp(key, "threads") || (j->text && !strcmp(key, "user"))) {}      /* it is said below, or is not the page's to say */
        else { if (q.n > 1) vu_s(&q, ","); wj_dump(&d, at, 0, &q); vu_s(&q, ":"); wj_dump(&d, v, 0, &q); }
        free(key); at = wj_next(&d, v);
    }
    wj_free(&d);
    /* tables: whoever may select anything in the file may ask, and gets what is theirs; the rest is not even named */
    if (!rc && of) rc = wap_view_file(a, j->text, folder, rel, of == 4 ? 0 : RG_SELECT, 0, &path, err, errlen);
    if (!rc && of == 4 && j->text) { uint32_t whole = 0; if (!(rg_text_on(j->text, path, 0, &whole) & RG_SELECT)) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no right for that"); }
    if (!rc && of == 3 && j->user) {
        Vfs *v = NULL; VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1; char no[300];
        if (!(rc = vfs_open(path, &o, &v, err, errlen))) { rc = wapx_who(a, j, v, folder, rel, &user, err, errlen); (void)vfs_close(v, no, sizeof no); }
    }
    if (!rc) {
        VcolSearchMay may; memset(&may, 0, sizeof may); may.permissions = j->text; may.user = user; may.all_files = !user;      /* user 0 has every right on the file (wapx_who), or there are no users */
        if (q.n > 1) vu_s(&q, ",");
        vu_f(&q, "\"bytes\":%llu,\"program\":\"none\"", VU_U(bytes));
        if (of) { vu_f(&q, ",\"%s\":", place[of]); wj_quote((const uint8_t *)path, strlen(path), 0, &q); }
        vu_s(&q, "}"); if (!(rc = vcol_search_as(j->text ? &may : NULL, (const char *)q.p, q.n, out, err, errlen)) && of) waps_say(out, path, rel);
    }
    free(q.p); free(rel); free(json); free(path); return rc;
}
