/* autosave.c: "vcol autosave": when waiting changes are saved. utils/autosave does the work */

static int c_ms(const char *s, uint64_t *out) {                      /* 5s, 2m, 1h, 1500ms, a number alone: seconds; off: 0 */
    static const struct { const char *end; uint64_t ms; } unit[] = {{"", 1000}, {"s", 1000}, {"ms", 1}, {"m", 60000}, {"min", 60000}, {"h", 3600000}};
    char *end; if (!strcmp(s, "off")) { *out = 0; return 0; }
    if (*s < '0' || *s > '9') return -1;
    errno = 0; const unsigned long long n = strtoull(s, &end, 10); if (errno || n > 86400000) return -1;
    for (size_t k = 0; k < sizeof unit / sizeof *unit; k++) if (!strcmp(end, unit[k].end)) { *out = n * unit[k].ms; return 0; }
    return -1;
}
static void c_ms_say(uint64_t ms, char out[40]) {
    if (!ms) snprintf(out, 40, "off"); else if (ms % 3600000 == 0) snprintf(out, 40, "%lluh", (unsigned long long)(ms / 3600000)); else if (ms % 60000 == 0) snprintf(out, 40, "%llum", (unsigned long long)(ms / 60000));
    else if (ms % 1000 == 0) snprintf(out, 40, "%llus", (unsigned long long)(ms / 1000)); else snprintf(out, 40, "%llums", (unsigned long long)ms);
}
static int c_autosave(CArgs *a) {
    static const char *const says[] = {"what", "value"}, *const key[] = {"after", "every"}, *const json[] = {"after_ms", "every_ms"}, *const word[] = {"on", "off", "reset", "show"};
    const char *f = NULL, *what = NULL; uint64_t t[2]; int given = 0, rc; char err[1024] = "", x[40]; WJBuf q = {0}, out = {0}; WJDoc j; COut o;
    for (uint32_t k = 0; k < a->n; k++) {
        int w = 0; while (w < 4 && strcmp(a->pos[k], word[w])) w++;
        if (w < 4 && (k || a->n == 1) && !what) what = word[w]; else if (!f) f = c_path(a->pos[k]); else return c_usage("%s: on, off, reset or show", a->pos[k]);
    }
    c_put(&q, "{\"do\":\"");
    for (int k = 0; k < 2; k++) { const char *s = c_opt(a, key[k]); if (!s) continue; if (c_ms(s, &t[k])) { free(q.p); return c_usage("--%s %s: a time like 5s, 2m or 1h, or off", key[k], s); } given |= 1 << k; }
    if (given && what && strcmp(what, "on")) { free(q.p); return c_usage("times go with on, or without a word"); }
    c_put(&q, what ? what : given ? "set" : "show"); c_put(&q, "\"");
    if (f) c_set_text(&q, "path", f);
    for (int k = 0; k < 2; k++) if (given & 1 << k) { snprintf(err, sizeof err, ",\"%s\":%llu", json[k], (unsigned long long)t[k]); c_put(&q, err); }
    c_put(&q, "}"); err[0] = 0;
    rc = vcol_autosave((const char *)q.p, q.n, &out, err, sizeof err); free(q.p);
    if (rc) { free(out.p); return c_say(rc, "%s", err); }
    wj_init(&j); const int64_t top = wj_parse(&j, out.p, out.n), on = c_member(&j, top, "on"), own = c_member(&j, top, "kept");
    c_out_open(&o, c_form(a), 2, says);
    c_out(&o, CT_TEXT, "autosave", 8); snprintf(x, sizeof x, "%s", on >= 0 && j.node[on].t == WJ_TRUE ? "on" : "off"); c_out(&o, CT_TEXT, x, strlen(x));
    for (int k = 0; k < 2; k++) { const int64_t v = c_member(&j, top, json[k]); WJBuf n = {0}; if (v >= 0) wj_dump(&j, (uint64_t)v, 0, &n); wjb_put(&n, "", 1); c_ms_say(strtoull((const char *)n.p, NULL, 10), x); free(n.p); c_out(&o, CT_TEXT, k ? "every" : "after the last change", k ? 5 : 21); c_out(&o, CT_TEXT, x, strlen(x)); }
    WJBuf w = {0}; if (own >= 0) wj_dump(&j, (uint64_t)own, 0, &w); wjb_put(&w, "", 1);
    snprintf(x, sizeof x, "%s", !strcmp((const char *)w.p, "\"file\"") ? "this file" : !strcmp((const char *)w.p, "\"account\"") ? "this file, here only" : "default"); free(w.p); c_out(&o, CT_TEXT, "set for", 7); c_out(&o, CT_TEXT, x, strlen(x));
    c_out_close(&o); wj_free(&j); free(out.p); return CX_OK;
}
