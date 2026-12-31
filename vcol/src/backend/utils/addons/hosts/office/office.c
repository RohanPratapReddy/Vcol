/* office.c: functions of the user's LibreOffice Calc in formulas and SQL: =OFFICE.EUROCONVERT([price], "DEM", "EUR"), SELECT office.euroconvert(price, 'DEM', 'EUR') FROM sales
 * (.dmp/design/addon-office-ffmpeg.md section 3). vcol.c includes it behind utils/viewers/external, whose ways to start LibreOffice it takes; db/sql/query.c calls vho_call.
 *
 * A block of rows becomes one sheet in memory: the values in A, B, .. and the formula in the column behind them. LibreOffice works it out behind the locks of utils/addons/work.c,
 * with macros, links and the network off, and gives it back as CSV. One process per block, a new profile each time: nothing is kept from one block to the next.
 * Only the name of the function comes from the formula, checked in Rust (programs.rs); the values are written as values, never as text of a formula */

/* a value as a cell of a flat document (.fods) */
static void vho_cell(WJBuf *o, XCtx *c, const XVal *v) {
    XVal t; char num[64];
    if (v->t == XV_NULL) { vu_s(o, "<table:table-cell/>"); return; }
    if (v->t == XV_BOOL) { vu_f(o, "<table:table-cell office:value-type=\"boolean\" office:boolean-value=\"%s\"/>", v->v.i ? "true" : "false"); return; }
    if (v->t == XV_INT || v->t == XV_FLOAT || v->t == XV_DEC) { XVal f; if (!x_cast(c, v, XV_FLOAT, 0, &f) && isfinite(f.v.f)) { snprintf(num, sizeof num, "%.17g", f.v.f); vu_f(o, "<table:table-cell office:value-type=\"float\" office:value=\"%s\"/>", num); return; } }
    if (v->t == XV_DATE) { XVal d; if (!x_cast(c, v, XV_DATE, 3, &d) && !x_text(c, &d, &t)) { vu_f(o, "<table:table-cell office:value-type=\"date\" office:date-value=\"%.*s\"/>", (int)t.n, (const char *)t.v.p); return; } }
    if (x_text(c, v, &t)) { vu_s(o, "<table:table-cell/>"); return; }
    vu_s(o, "<table:table-cell office:value-type=\"string\"><text:p>");
    for (uint64_t k = 0; k < t.n; k++) { const char ch = (char)t.v.p[k]; if (ch == '<') vu_s(o, "&lt;"); else if (ch == '>') vu_s(o, "&gt;"); else if (ch == '&') vu_s(o, "&amp;"); else if (ch == '"') vu_s(o, "&quot;"); else if ((uint8_t)ch >= 32 || ch == '\t' || ch == '\n') wjb_put(o, &ch, 1); }
    vu_s(o, "</text:p></table:table-cell>");
}
/* one field of a line of CSV; *at moves behind it. 1: there was one */
static int vho_field(const uint8_t *p, uint64_t n, uint64_t *at, WJBuf *f) {
    f->n = 0; if (*at > n) return 0;
    if (*at < n && p[*at] == '"') { for ((*at)++; *at < n; (*at)++) { if (p[*at] == '"') { if (*at + 1 < n && p[*at + 1] == '"') { wjb_put(f, "\"", 1); (*at)++; continue; } (*at)++; break; } wjb_put(f, &p[*at], 1); } }
    else while (*at < n && p[*at] != ',' && p[*at] != '\n' && p[*at] != '\r') wjb_put(f, &p[(*at)++], 1);
    if (*at < n && p[*at] == ',') { (*at)++; return 1; }
    return 2;                                                         /* the last one of its line */
}
/* One profile that stays, for all OFFICE.. calls of this account: a new one costs LibreOffice its first start and a second start, a minute and more. It lies in the private settings folder,
 * gets the hardened settings of lof_profile anew before each call, and only LibreOffice behind the locks changes it, with the values Vcol wrote. Calls take turns (a lock file beside it).
 * *lock: the open lock file, closed by vho_unlock. The viewers keep a new profile for each run */
static int vho_profile(char **url, char **keep, int *lock, char *err, size_t errlen) {
    char *set = NULL; int rc = xtn_settings(&set, err, errlen); *url = *keep = NULL; *lock = -1;
    if (rc) return rc;
    char *hosts = vu_path(set, "hosts"), *mine = vu_path(hosts, "office"), *lk = vu_path(mine, "lock"); free(set);
    if ((v9_mkdir_own(hosts) && errno != EEXIST) || (v9_mkdir_own(mine) && errno != EEXIST)) rc = VU_SYS(mine);
#ifndef _WIN32
    if (!rc) { *lock = open(lk, O_RDWR | O_CREAT | O_CLOEXEC, 0600); if (*lock < 0) rc = VU_SYS(lk); else while (flock(*lock, LOCK_EX) && errno == EINTR) {} }
#endif
    if (!rc) { *keep = vu_path(mine, "profile"); rc = lof_profile_in(vu_dup(*keep, strlen(*keep)), url, err, errlen); }
    free(hosts); free(mine); free(lk);
    return rc;
}
static void vho_unlock(int lock) {
#ifndef _WIN32
    if (lock >= 0) close(lock);
#else
    (void)lock;
#endif
}
static int vho_office(XCtx *c, const char *fn, uint32_t na, const XVal *args, const uint8_t *use, uint64_t rows, XMem *m, XVal *res, const char **why) {
    char *prog = NULL, *url = NULL, *in = NULL, *out = NULL, *dir = NULL, *keep = NULL; XtnRoom r; int rc, lock = -1; memset(&r, 0, sizeof r);
    if (na > 26) return x_no(c, VU_E_ARG, "OFFICE.%s: at most 26 values", fn);
    if ((rc = xtn_use(&lof_kind, &prog, c->err, c->errlen)) || (rc = xtn_enter(&r, c->err, c->errlen)) || (rc = vho_profile(&url, &keep, &lock, c->err, c->errlen))) { free(prog); free(url); free(keep); vho_unlock(lock); xtn_leave(&r); c->code = rc; return -1; }
    WJBuf d = {0}; uint64_t *at = (uint64_t *)edit_xmalloc((size_t)rows * 8 + 8); uint64_t ns = 0;
    vu_s(&d, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
             "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" xmlns:of=\"urn:oasis:names:tc:opendocument:xmlns:of:1.2\" office:version=\"1.2\" office:mimetype=\"application/vnd.oasis.opendocument.spreadsheet\">"
             "<office:body><office:spreadsheet><table:table table:name=\"S\">\n");
    for (uint64_t k = 0; k < rows; k++) {
        res[k] = xv_null(); why[k] = NULL; if (!use[k]) continue;
        at[ns++] = k; vu_s(&d, "<table:table-row>");
        for (uint32_t z = 0; z < na; z++) vho_cell(&d, c, &args[k * na + z]);
        vu_f(&d, "<table:table-cell table:formula=\"of:=%s(", fn);
        for (uint32_t z = 0; z < na; z++) vu_f(&d, "%s[.%c%llu]", z ? ";" : "", 'A' + (int)z, VU_U(ns));
        vu_s(&d, ")\"/></table:table-row>\n");
    }
    vu_s(&d, "</table:table></office:spreadsheet></office:body></office:document>\n");
    in = xtn_at(&r, "in", "block.fods"); dir = xtn_at(&r, "out", NULL); out = xtn_at(&r, "out", "block.csv");
    if (ns && !(rc = vu_put_file(in, d.p, d.n, VU_CREATE, 0, c->err, c->errlen))) {
        XtnArgs a; XtnRun w; memset(&a, 0, sizeof a); memset(&w, 0, sizeof w); w.limit_ms = 300000; w.writes[0] = keep; w.nwrites = 1;
        xtn_arg(&a, prog); xtn_mine(&a, vu_join("-env:UserInstallation=", url)); xtn_args(&a, (const char *const[]){"--headless", "--invisible", "--norestore", "--nologo", "--nodefault", "--nofirststartwizard", "--nolockcheck", NULL});
        xtn_args(&a, (const char *const[]){"--convert-to", "csv:Text - txt - csv (StarCalc):44,34,76,1", "--outdir", xtn_plain(dir), xtn_plain(in), NULL});
        rc = xtn_run(&r, "LibreOffice", a.v, &w, c->err, c->errlen); xtn_args_free(&a);
    }
    uint8_t *p = NULL; uint64_t n = 0;
    if (ns && !rc) rc = vu_get_file(out, 256u << 20, &p, &n, c->err, c->errlen);
    for (uint64_t line = 0, k = 0; ns && !rc && line < ns; line++) {            /* the last field of each line is the result */
        WJBuf f = {0}, last = {0}; int e;
        while ((e = vho_field(p, n, &k, &f)) == 1) {}
        if (!e) { rc = x_no(c, VU_E_DATA, "OFFICE.%s: LibreOffice gave fewer rows than it was given", fn); free(f.p); break; }
        last = f; while (k < n && (p[k] == '\r' || p[k] == '\n')) { if (p[k++] == '\n') break; }
        const uint64_t row = at[line]; char *t = (char *)edit_xmalloc((size_t)last.n + 1); if (last.n) memcpy(t, last.p, (size_t)last.n); t[last.n] = 0; free(last.p);
        if (!strcmp(t, "#NAME?") || !strncmp(t, "Err:5", 5)) { rc = x_no(c, VU_E_ARG, "LibreOffice Calc has no function %s, or not with %u values", fn, na); free(t); break; }
        if (*t == '#' || !strncmp(t, "Err:", 4)) { char *w2 = (char *)xm_get(m, strlen(t) + 1); if (w2) { strcpy(w2, t); why[row] = w2; } free(t); continue; }
        char *end = NULL; const double v = strtod(t, &end);
        if (!*t) res[row] = xv_null();
        else if (end && !*end && isfinite(v)) res[row] = xv_float(v);
        else if (!strcmp(t, "TRUE") || !strcmp(t, "FALSE")) res[row] = xv_bool(*t == 'T');
        else { const size_t l = strlen(t); char *z = (char *)xm_get(m, l + 1); if (!z) { free(t); rc = x_no(c, VU_E_LIMIT, "the command needs more memory than it may use"); break; } memcpy(z, t, l + 1); res[row] = xv_bytes(XV_TEXT, z, l); }
        free(t);
    }
    free(p); free(d.p); free(at); free(prog); free(url); free(in); free(out); free(dir); free(keep); vho_unlock(lock); xtn_leave(&r);
    if (rc && !c->code) c->code = rc;
    return rc ? -1 : 0;
}
