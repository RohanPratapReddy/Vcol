/* config.c: "vcol config": what lies in the Config.vcol of a folder. utils/config does the work */

static int c_config(CArgs *a) {
    static const char *const cols[] = {"name", "kind", "bytes", "belongs to"}, *const right[] = {"name", "right", "why"};
    const char *what = a->n ? a->pos[0] : "list", *at = a->n > 1 ? c_path(a->pos[1]) : "."; char err[1024] = ""; WJBuf ask = {0}, out = {0}; WJDoc j; COut o; int r = CX_OK;
    static const char *const known[] = {"list", "check", "tidy", "out", "take", "drop", "rename"}; int k = 0; while (k < 7 && strcmp(known[k], what)) k++;
    if (k == 7) { if (a->n > 1) return c_say(VU_E_ARG, "config: %s is none of list, check, tidy, out, take, drop, rename", what); at = c_path(what); k = 0; }      /* a folder alone: list */
    if (k > 2 && a->n < 2) return c_say(VU_E_ARG, "config %s: which file?", known[k]);
    if (k == 6 && a->n < 3) return c_say(VU_E_ARG, "config rename: which new name?");
    if (a->n > 2 && k != 3 && k != 6) return c_say(VU_E_ARG, "config %s: one name", known[k]);
    c_put(&ask, "{\"do\":\""); c_put(&ask, known[k]); c_put(&ask, "\"");
    if (k > 2) {
        const char *n = at;
        for (const char *q = at; *q; q++) {
#ifdef _WIN32
            if (*q == '\\') n = q + 1;
#endif
            if (*q == '/') n = q + 1;
        }
        c_put(&ask, ",\"name\":"); wj_quote((const uint8_t *)n, strlen(n), 0, &ask);
    }
    if (a->n > 2) { const char *t = k == 6 ? a->pos[2] : c_path(a->pos[2]); c_put(&ask, ",\"to\":"); wj_quote((const uint8_t *)t, strlen(t), 0, &ask); }
    if (c_has(a, "replace")) c_put(&ask, ",\"replace\":true");
    if (c_has(a, "gone")) { if (k != 2) { free(ask.p); return c_usage("--gone goes with tidy"); } c_put(&ask, ",\"gone\":true"); }
    c_put(&ask, "}");
    if ((k == 5 && !c_sure("%s will be gone for good: nothing else has it", at)) || (c_has(a, "gone") && !c_sure("what belongs to data that are not in this folder any more will be gone for good"))) { free(ask.p); return CX_USAGE; }
    r = vcol_config(at, (const char *)ask.p, ask.n, &out, err, sizeof err); free(ask.p);
    if (r) { free(out.p); return c_say(r, "%s", err); }
    wj_init(&j); const int64_t top = wj_parse(&j, out.p, out.n);
    if (k > 1) { if (k == 2) { const int64_t b = c_member(&j, top, "before"), z = c_member(&j, top, "after"); WJBuf t = {0}; if (b >= 0 && z >= 0) { wj_dump(&j, (uint64_t)b, 0, &t); c_put(&t, " bytes before, now "); wj_dump(&j, (uint64_t)z, 0, &t); wjb_put(&t, "", 1); c_note("%s", (const char *)t.p); } free(t.p); } wj_free(&j); free(out.p); return CX_OK; }
    const int64_t l = c_member(&j, top, "files"), side = c_member(&j, top, "beside"); int wrong = 0;
    c_out_open(&o, c_form(a), k ? 3 : 4, k ? right : cols); uint64_t i = (uint64_t)l + 1;
    for (uint64_t z = 0, n = l < 0 ? 0 : j.node[l].n; z < n; z++, i = wj_next(&j, i)) {
        char *name = c_member_text(&j, (int64_t)i, "name"), *kind = c_member_text(&j, (int64_t)i, k ? "why" : "kind"), *of = k ? NULL : c_member_text(&j, (int64_t)i, "of"); WJBuf b = {0};
        c_out(&o, CT_TEXT, name, strlen(name));
        if (k) { const int64_t ok = c_member(&j, (int64_t)i, "ok"); const int yes = ok >= 0 && j.node[ok].t == WJ_TRUE; wrong |= !yes; c_out(&o, CT_TEXT, yes ? "yes" : "no", yes ? 3 : 2); c_out(&o, CT_TEXT, kind ? kind : "", kind ? strlen(kind) : 0); }
        else {
            const int64_t v = c_member(&j, (int64_t)i, "bytes"), x = c_member(&j, (int64_t)i, "alone"); if (v >= 0) wj_dump(&j, (uint64_t)v, 0, &b); const int lone = x >= 0 && j.node[x].t == WJ_TRUE;
            c_put(&b, ""); c_out(&o, CT_TEXT, kind, strlen(kind)); c_out(&o, CT_NUMBER, (const char *)b.p, b.n); WJBuf t = {0}; if (of) c_put(&t, of); if (lone) c_put(&t, " (not here)"); c_out(&o, CT_TEXT, t.n ? (const char *)t.p : "", t.n); free(t.p);
        }
        free(b.p); free(name); free(kind); free(of);
    }
    c_out_close(&o);
    if (!k && side >= 0 && j.node[side].n) c_note("%llu more beside the data, from earlier: each goes in with its next change, or with vcol config take NAME", (unsigned long long)j.node[side].n);
    wj_free(&j); free(out.p); return wrong ? CX_NONE : CX_OK;
}
