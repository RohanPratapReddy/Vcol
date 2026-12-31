/* beside.c: "vcol id", "vcol filelog", "vcol describe": which file it is, what was done with it, and what people say about it. utils/identity, utils/filelog and utils/notes do the work */

static int c_id(CArgs *a) {
    static const char *const cols[] = {"what", "value"}, *const key[] = {"path", "kind", "uid", "of", "member"}; const int new = a->n > 1; WJBuf q = {0}, out = {0}; WJDoc j; COut o; char err[1024] = "";
    if (new && strcmp(a->pos[0], "new")) return c_usage("%s: only 'new' can stand before the file", a->pos[0]);
    c_put(&q, new ? "{\"do\":\"new\"" : "{\"do\":\"show\""); c_set_text(&q, "path", c_path(a->pos[new])); c_put(&q, "}");
    const int rc = vcol_identity((const char *)q.p, q.n, &out, err, sizeof err); free(q.p); if (rc) { free(out.p); return c_say(rc, "%s", err); }
    wj_init(&j); const int64_t x = wj_parse(&j, out.p, out.n); c_out_open(&o, c_form(a), 2, cols);
    for (int k = 0; k < 5; k++) { const int64_t v = c_member(&j, x, key[k]); if (v < 0 || j.node[v].t == WJ_NULL) { if (k == 2) c_note("a file from before there were uids. It gets one when all of it is written anew: vcol compact"); continue; } c_out(&o, CT_TEXT, key[k], strlen(key[k])); c_out_node(&o, &j, v); }
    c_out_close(&o); wj_free(&j); free(out.p); return CX_OK;
}
static int c_filelog(CArgs *a) {
    static const char *const word[] = {"list", "on", "off", "state", "discard"}, *const cols[] = {"time", "level", "event", "call", "error", "ms", "rows"}, *const says[] = {"what", "value"}, *const keys[] = {"on", "exists", "records", "bytes", "first", "last", "whole"};
    const char *what = a->n > 1 ? a->pos[1] : "list"; int k = 0; WJBuf q = {0}, out = {0}; WJDoc j; COut o; char err[1024] = ""; while (k < 5 && strcmp(what, word[k])) k++;
    if (k == 5) return c_usage("%s: on, off, state, list or discard", what);
    if (k == 4 && !c_sure("the log of %s will be gone for good", a->pos[0])) return CX_USAGE;
    c_put(&q, "{\"do\":\""); c_put(&q, what); c_put(&q, "\""); c_set_text(&q, "path", c_path(a->pos[0])); if (!k) { c_set_text(&q, "level", c_opt(a, "level")); c_set_num(a, &q, "limit", "limit"); } c_put(&q, "}");
    const int rc = vcol_filelog((const char *)q.p, q.n, &out, err, sizeof err); free(q.p);
    if (rc) { free(out.p); return rc == VU_E_NOTFOUND && !k && vu_exists(a->pos[0]) == 1 ? c_say(rc, "%s (switch it on with: vcol filelog %s on)", err, a->pos[0]) : c_say(rc, "%s", err); }
    wj_init(&j); const int64_t x = wj_parse(&j, out.p, out.n), whole = c_member(&j, x, "whole");
    if (!k) {
        const int64_t l = c_member(&j, x, "records"); c_out_open(&o, c_form(a), 7, cols); uint64_t at = (uint64_t)l + 1;
        for (uint64_t z = 0, n = l < 0 ? 0 : j.node[l].n; z < n; z++, at = wj_next(&j, at)) {
            const time_t t = (time_t)(c_member_num(&j, (int64_t)at, "time") / 1000); struct tm tm; char s[40];
#ifdef _WIN32
            gmtime_s(&tm, &t);
#else
            gmtime_r(&t, &tm);
#endif
            strftime(s, sizeof s, "%Y-%m-%d %H:%M:%S", &tm); c_out(&o, CT_TEXT, s, strlen(s)); for (int y = 1; y < 7; y++) c_out_node(&o, &j, c_member(&j, (int64_t)at, cols[y]));
        }
    } else { c_out_open(&o, c_form(a), 2, says); for (int y = 0; y < 7; y++) { const int64_t v = c_member(&j, x, keys[y]); if (v < 0 || j.node[v].t == WJ_NULL) continue; c_out(&o, CT_TEXT, keys[y], strlen(keys[y])); c_out_node(&o, &j, v); } }
    c_out_close(&o); if (whole >= 0 && j.node[whole].t == WJ_FALSE) c_note("it is damaged: what stands behind the damage cannot be read. The next event goes on with what is good");
    wj_free(&j); free(out.p); return CX_OK;
}
static int c_describe(CArgs *a) {
    static const char *const list[] = {"number", "kind", "name", NULL}, *const word[] = {"list", "get", "set", "drop"}; const char *f = c_path(a->pos[0]), *what = a->n > 1 ? a->pos[1] : "list", *of = c_opt(a, "of"); char err[1024] = ""; WJBuf q = {0}, out = {0}; int k = 0, rc; while (k < 4 && strcmp(what, word[k])) k++;
    if (k == 4) return c_usage("%s: list, get, set or drop", what);
    if (a->n != (k == 0 ? a->n > 1 ? 2 : 1 : k == 2 ? 5 : 3)) return c_usage(k == 2 ? "describe FILE set KIND NAME JSON" : k ? "describe FILE %s NUMBER" : "describe FILE", what);
    char *end; const unsigned long long no = k == 1 || k == 3 ? strtoull(a->pos[2], &end, 10) : 0; if ((k == 1 || k == 3) && (*end || !no)) return c_usage("%s is no number of an object", a->pos[2]);
    c_put(&q, k == 1 ? "{\"do\":\"get\"" : "{\"do\":\"list\""); c_set_text(&q, "path", f); c_set_text(&q, "of", of); if (k == 1) c_putf(&q, ",\"number\":%llu", no); if (!k && c_has(a, "check")) c_put(&q, ",\"check\":true"); c_put(&q, "}");
    rc = vcol_notes((const char *)q.p, q.n, &out, err, sizeof err); free(q.p); memset(&q, 0, sizeof q); if (rc) { free(out.p); return c_say(rc, "%s", err); }
    if (k == 1) c_json_line(&out);
    else if (!k) { (void)c_list(c_form(a), &out, c_has(a, "check") ? "missing" : "objects", list); if (c_has(a, "check")) { WJDoc j; wj_init(&j); const int64_t m = c_member(&j, wj_parse(&j, out.p, out.n), "missing"); rc = m >= 0 && j.node[m].n; wj_free(&j); free(out.p); return rc ? CX_NONE : CX_OK; } }
    else {                                                            /* one that is there already gets the new text */
        WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, out.p, out.n), l = c_member(&j, x, "objects"); uint64_t is = 0, at = (uint64_t)l + 1;
        for (uint64_t z = 0, n = l < 0 || k == 3 ? 0 : j.node[l].n; z < n; z++, at = wj_next(&j, at)) { char *kd = c_member_text(&j, (int64_t)at, "kind"), *nm = c_member_text(&j, (int64_t)at, "name"); if (kd && nm && !strcmp(kd, a->pos[2]) && !strcmp(nm, a->pos[3])) is = c_member_num(&j, (int64_t)at, "number"); free(kd); free(nm); }
        c_put(&q, k == 2 ? "{\"do\":\"save\"" : "{\"do\":\"drop\""); c_set_text(&q, "path", f); c_set_text(&q, "of", of); c_putf(&q, ",\"revision\":%llu", (unsigned long long)c_member_num(&j, x, "revision")); wj_free(&j);
        if (k == 3) c_putf(&q, ",\"numbers\":[%llu]}", no);
        else { WJDoc t; wj_init(&t); const int64_t v = wj_parse(&t, (const uint8_t *)a->pos[4], strlen(a->pos[4])); const int ok = v >= 0 && t.node[v].t == WJ_OBJ; c_putf(&q, ",\"objects\":[{\"number\":%llu", (unsigned long long)is); c_set_text(&q, "kind", a->pos[2]); c_set_text(&q, "name", a->pos[3]); c_put(&q, ",\"text\":"); if (ok) wj_dump(&t, (uint64_t)v, 0, &q); c_put(&q, "}]}"); wj_free(&t); if (!ok) { free(q.p); free(out.p); return c_usage("the text has to be a JSON object, like '{\"title\":\"Backup\"}'"); } }
        out.n = 0; rc = vcol_notes((const char *)q.p, q.n, &out, err, sizeof err); free(q.p); if (rc) { free(out.p); return c_say(rc, "%s", err); }
    }
    free(out.p); return CX_OK;
}
