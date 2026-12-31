/* hist.c: "vcol history": what was done to a file. utils/history/history.h does the work */

static int c_hist(CArgs *a) {
    static const char *const word[] = {"on", "off", "state", "list", "discard"}, *const names[] = {"time", "what", "table", "rows", "columns", "who", "how", "size"}, *const says[] = {"what", "value"},
        *const keys[] = {"on", "most", "index_bytes", "held", "ever", "first", "last", "backup", "changed_since_backup"};
    const char *f = c_path(a->pos[0]), *what = a->n > 1 ? a->pos[1] : "list"; WJBuf q = {0}, out = {0}; WJDoc j; COut o; char err[1024] = ""; int k = 0;
    while (k < 5 && strcmp(what, word[k])) k++;
    if (k == 5) return c_usage("%s: on, off, state, list or discard", what);
    if (k == 4 && !c_sure("the history of %s will be gone for good", f)) return CX_USAGE;
    c_put(&q, "{\"do\":"); wj_quote((const uint8_t *)what, strlen(what), 0, &q); c_set_text(&q, "path", f);
    if (!k) c_set_num(a, &q, "most", "most");
    if (k == 3) { static const char *const t[] = {"table", "kind", "who", "from", "to"}; for (int z = 0; z < 5; z++) c_set_text(&q, t[z], c_opt(a, t[z])); c_set_num(a, &q, "limit", "limit"); c_set_num(a, &q, "skip", "skip"); }
    c_put(&q, "}");
    int rc = vcol_history((const char *)q.p, q.n, &out, err, sizeof err);
    if (rc) { rc = rc == VU_E_NOTFOUND && k == 3 && vu_exists(f) == 1 ? c_say(rc, "%s (switch it on with: vcol history %s on)", err, a->pos[0]) : c_say(rc, "%s", err); free(q.p); free(out.p); return rc; }
    wj_init(&j); const int64_t x = wj_parse(&j, out.p, out.n);
    if (k == 4) { const int64_t v = c_member(&j, x, "freed"); if (v >= 0 && j.node[v].t != WJ_TRUE) c_note("gone. Somebody still reads the Config.vcol beside it, so its bytes stay in there until the next: vcol config tidy"); }
    else if (k < 3) {
        c_out_open(&o, c_form(a), 2, says);
        for (int z = 0; x >= 0 && z < 9; z++) { const int64_t v = c_member(&j, x, keys[z]); if (v < 0) continue; WJBuf t = {0}; wj_dump(&j, (uint64_t)v, 0, &t); c_out(&o, CT_TEXT, keys[z], strlen(keys[z])); c_out(&o, CT_TEXT, (const char *)t.p, t.n); free(t.p); }
        c_out_close(&o);
    } else {
        const int64_t e = c_member(&j, x, "entries"); c_out_open(&o, c_form(a), 8, names);
        uint64_t at = (uint64_t)e + 1;
        for (uint64_t i = 0, all = e < 0 ? 0 : j.node[e].n; i < all; i++, at = wj_next(&j, at)) {
            const int64_t z = (int64_t)at, ch = c_member(&j, z, "changes"); uint64_t left = ch < 0 ? 0 : j.node[ch].n; int64_t y = left ? ch + 1 : -1;
            do {                                                     /* a line for each thing that it touched */
                const int64_t cell[8] = {c_member(&j, z, "at"), c_member(&j, y >= 0 ? y : z, "ops"), y >= 0 ? c_member(&j, y, "table") : -1, y >= 0 ? c_member(&j, y, "rows") : -1, y >= 0 ? c_member(&j, y, "columns") : -1, c_member(&j, z, "who"), c_member(&j, z, "how"), c_member(&j, z, "after")};
                for (int p = 0; p < 8; p++) {
                    WJBuf t = {0}; if (cell[p] >= 0) wj_dump(&j, (uint64_t)cell[p], 0, &t);
                    uint64_t n = 0; const uint64_t tn = t.n; for (uint64_t b = 0; b < tn; b++) { const uint8_t ch1 = t.p[b]; if (p != 1 ? !(ch1 == '"' && (!b || b + 1 == tn)) : ch1 != '"' && ch1 != '[' && ch1 != ']') t.p[n++] = ch1; }
                    if (cell[p] < 0 || (n == 4 && !memcmp(t.p, "null", 4))) c_out(&o, CT_TEXT, "", 0); else c_out(&o, p == 7 ? CT_NUMBER : CT_TEXT, (const char *)t.p, n);
                    free(t.p);
                }
                if (left && --left) y = (int64_t)wj_next(&j, (uint64_t)y);
            } while (left);
        }
        c_out_close(&o);
    }
    wj_free(&j); free(q.p); free(out.p); return CX_OK;
}
