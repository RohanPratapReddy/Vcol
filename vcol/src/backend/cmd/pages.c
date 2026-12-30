/* pages.c: "vcol pages": the summaries, inputs, sheets and pages of a file, and what is wrong with them. utils/dataset/dataset.h does the work */

static int c_pages(CArgs *a) {
    static const char *const list[] = {"number", "kind", "name", "table"}, *const wrong[] = {"number", "kind", "name", "why"};
    const char *f = c_beside(c_path(a->pos[0])); const int check = c_has(a, "check"); WJBuf out = {0}; WJDoc j; COut o; char err[1024] = ""; int stops = 0;
    const int r = vcol_dataset(f, check ? "{\"do\":\"list\",\"check\":true}" : "{\"do\":\"list\"}", &out, err, sizeof err);
    if (r) { free(out.p); return c_say(r, "%s", err); }
    wj_init(&j); const int64_t top = wj_parse(&j, out.p, out.n), l = c_member(&j, top, check ? "problems" : "objects"), gone = c_member(&j, top, "missing");
    c_out_open(&o, c_form(a), 4, check ? wrong : list); uint64_t at = (uint64_t)l + 1;
    for (uint64_t k = 0, n = l < 0 ? 0 : j.node[l].n; k < n; k++, at = wj_next(&j, at)) {
        const int64_t s = c_member(&j, (int64_t)at, "stops"); stops |= s >= 0 && j.node[s].t == WJ_TRUE;
        for (int z = 0; z < 4; z++) {
            const int64_t v = c_member(&j, (int64_t)at, check ? wrong[z] : list[z]);
            if (v >= 0 && j.node[v].t == WJ_STR) c_out(&o, CT_TEXT, j.text + j.node[v].v.s.a, j.node[v].v.s.b);
            else { WJBuf t = {0}; if (v >= 0 && j.node[v].t != WJ_NULL) wj_dump(&j, (uint64_t)v, 0, &t); c_out(&o, t.n ? CT_NUMBER : CT_TEXT, t.n ? (const char *)t.p : "", t.n); free(t.p); }
        }
    }
    at = (uint64_t)gone + 1;
    for (uint64_t k = 0, n = !check || gone < 0 ? 0 : j.node[gone].n; k < n; k++, at = wj_next(&j, at)) {      /* what the data no longer has */
        static const char *const what[] = {"table", "column", "state", "to", "perhaps", "was", "is"}; char *t[7]; WJBuf w = {0}, no = {0}; for (int z = 0; z < 7; z++) t[z] = c_member_text(&j, (int64_t)at, what[z]);
        const char *state = t[2] ? t[2] : ""; const int64_t v = c_member(&j, (int64_t)at, "number"); if (v >= 0) wj_dump(&j, (uint64_t)v, 0, &no);
        if (!strcmp(state, "type")) { c_put(&w, "column '"); c_put(&w, t[1]); c_put(&w, "' was "); c_put(&w, t[5]); c_put(&w, " and is "); c_put(&w, t[6]); }
        else { c_put(&w, t[1] ? "column '" : "table '"); c_put(&w, t[1] ? t[1] : t[0]); c_put(&w, "' is not in the data"); if (t[3] || t[4]) { c_put(&w, t[3] ? ": it is called '" : ": perhaps it is called '"); c_put(&w, t[3] ? t[3] : t[4]); c_put(&w, "' now"); } stops = 1; }
        c_out(&o, CT_NUMBER, (const char *)no.p, no.n); c_out(&o, CT_TEXT, "table", 5); c_out(&o, CT_TEXT, t[0], strlen(t[0])); c_out(&o, CT_TEXT, (const char *)w.p, w.n);
        free(w.p); free(no.p); for (int z = 0; z < 7; z++) free(t[z]);
    }
    c_out_close(&o); { const int64_t x = c_member(&j, top, "other_file"); if (x >= 0) c_note("they were made for another data file"); }
    wj_free(&j); free(out.p); return stops ? CX_NONE : CX_OK;
}
