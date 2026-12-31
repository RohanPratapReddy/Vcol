/* office.c: functions of the user's LibreOffice Calc in formulas and SQL: =OFFICE.EUROCONVERT([price], "DEM", "EUR"), SELECT office.euroconvert(price, 'DEM', 'EUR') FROM sales
 * (.dmp/design/addon-office-ffmpeg.md section 3). vcol.c includes it behind utils/viewers/external, whose ways to start LibreOffice it takes; db/sql/query.c calls vho_call.
 *
 * A block of rows becomes one sheet in memory: the values in A, B, .. and the formula in the column behind them. LibreOffice works it out behind the locks of utils/addons/work.c,
 * with macros, links and the network off, and gives it back as a document of its own. One process per block, a new profile each time: nothing is kept from one block to the next.
 * Only the name of the function comes from the formula, checked in Rust (programs.rs); the values are written as values, never as text of a formula */

/* a value as a cell of a flat document (.fods) */
static void vho_cell(WJBuf *o, XCtx *c, const XVal *v) {
    XVal t; char num[64];
    if (v->t == XV_NULL) { vu_s(o, "<table:table-cell/>"); return; }
    if (v->t == XV_BOOL) { vu_f(o, "<table:table-cell office:value-type=\"boolean\" office:boolean-value=\"%s\"/>", v->v.i ? "true" : "false"); return; }
    if (v->t == XV_INT || v->t == XV_FLOAT || v->t == XV_DEC) { XVal f; if (!x_cast(c, v, XV_FLOAT, 0, &f) && isfinite(f.v.f)) { snprintf(num, sizeof num, "%.17g", f.v.f); vu_f(o, "<table:table-cell office:value-type=\"float\" office:value=\"%s\"/>", num); return; } }
    if (v->t == XV_DATE) { XVal d; if (!x_cast(c, v, XV_DATE, 3, &d) && !x_text(c, &d, &t)) { vu_f(o, "<table:table-cell office:value-type=\"date\" office:date-value=\"%.*s\"/>", (int)t.n, (const char *)t.v.p); return; } }
    if (x_text(c, v, &t)) { vu_s(o, "<table:table-cell/>"); return; }
    vu_s(o, "<table:table-cell office:value-type=\"string\" office:string-value=\"");      /* not in <text:p>: there Calc loses the tabs of a text with several lines */
    for (uint64_t k = 0; k < t.n; k++) {
        const char ch = (char)t.v.p[k];
        if (ch == '<') vu_s(o, "&lt;"); else if (ch == '>') vu_s(o, "&gt;"); else if (ch == '&') vu_s(o, "&amp;"); else if (ch == '"') vu_s(o, "&quot;"); else if (ch == '\t' || ch == '\n' || ch == '\r') vu_f(o, "&#x%02x;", (unsigned)ch); else if ((uint8_t)ch >= 32) wjb_put(o, &ch, 1);
    }
    vu_s(o, "\"/>");
}
/* ---- reading the document that comes back (.fods): its cells say the type of each result, which CSV does not ("005" is a text, a date is a date). Numbers have the 15 digits that Calc writes */
static uint64_t vho_find(const uint8_t *p, uint64_t n, uint64_t at, const char *t) { const size_t l = strlen(t); for (; at + l <= n; at++) { const uint8_t *q = (const uint8_t *)memchr(p + at, t[0], (size_t)(n - at - l + 1)); if (!q) break; at = (uint64_t)(q - p); if (!memcmp(q, t, l)) return at; } return n; }
static void vho_plain(const uint8_t *p, uint64_t n, WJBuf *o) {       /* &lt; &#x0a; and the like undone */
    for (uint64_t k = 0; k < n; k++) {
        if (p[k] != '&') { wjb_put(o, &p[k], 1); continue; }
        uint64_t e = k + 1; while (e < n && e - k < 12 && p[e] != ';') e++;
        if (e >= n || p[e] != ';') { wjb_put(o, &p[k], 1); continue; }
        char w[14] = ""; memcpy(w, p + k + 1, (size_t)(e - k - 1)); k = e;
        if (!strcmp(w, "lt")) wjb_put(o, "<", 1); else if (!strcmp(w, "gt")) wjb_put(o, ">", 1); else if (!strcmp(w, "amp")) wjb_put(o, "&", 1); else if (!strcmp(w, "quot")) wjb_put(o, "\"", 1); else if (!strcmp(w, "apos")) wjb_put(o, "'", 1);
        else if (*w == '#') {
            const unsigned long u = w[1] == 'x' ? strtoul(w + 2, NULL, 16) : strtoul(w + 1, NULL, 10); uint8_t b[4]; int l = 0; if (!u || u > 0x10FFFF || (u >= 0xD800 && u < 0xE000)) continue;
            if (u < 0x80) b[l++] = (uint8_t)u; else if (u < 0x800) { b[l++] = (uint8_t)(0xC0 | u >> 6); b[l++] = (uint8_t)(0x80 | (u & 63)); } else if (u < 0x10000) { b[l++] = (uint8_t)(0xE0 | u >> 12); b[l++] = (uint8_t)(0x80 | (u >> 6 & 63)); b[l++] = (uint8_t)(0x80 | (u & 63)); } else { b[l++] = (uint8_t)(0xF0 | u >> 18); b[l++] = (uint8_t)(0x80 | (u >> 12 & 63)); b[l++] = (uint8_t)(0x80 | (u >> 6 & 63)); b[l++] = (uint8_t)(0x80 | (u & 63)); }
            wjb_put(o, b, (uint64_t)l);
        }
    }
}
/* the attribute `name` of the tag that begins at `at`, whose end is *end (behind its >). 1: there, its value in o, with a zero behind it */
static int vho_attr(const uint8_t *p, uint64_t n, uint64_t at, const char *name, WJBuf *o, uint64_t *end) {
    int is = 0; const size_t l = strlen(name); o->n = 0; while (at < n && p[at] != ' ' && p[at] != '>' && p[at] != '/' && p[at] != '\n') at++;
    while (at < n && p[at] != '>') {
        while (at < n && (p[at] == ' ' || p[at] == '\n' || p[at] == '\r' || p[at] == '\t' || p[at] == '/')) at++;
        const uint64_t a = at; while (at < n && p[at] != '=' && p[at] != '>') at++;
        if (at >= n || p[at] == '>') break;
        const uint64_t ae = at++; if (at >= n || (p[at] != '"' && p[at] != '\'')) break;
        const uint8_t q = p[at++]; const uint64_t v = at; while (at < n && p[at] != q) at++;
        if (at >= n) break;
        if (ae - a == l && !memcmp(p + a, name, l)) { vho_plain(p + v, at - v, o); is = 1; }
        at++;
    }
    if (end) *end = at < n ? at + 1 : n;
    wjb_put(o, "", 1); o->n--; return is;
}
/* the result in the cell whose tag begins at `at`. 0, or -1; *why: Calc says that it is an error */
static int vho_result(XCtx *c, XMem *m, const uint8_t *p, uint64_t n, uint64_t at, XVal *out, const char **why, int *unknown) {
    WJBuf t = {0}, v = {0}; uint64_t end = at; int rc = 0; const char *ty; *unknown = 0; *out = xv_null();
    const int bad = vho_attr(p, n, at, "calcext:value-type", &v, &end) && !strcmp((const char *)v.p, "error");
    if (bad) {                                                        /* its name stands in the cell: #N/A, Err:502 */
        const uint64_t stop = vho_find(p, n, end, "</table:table-cell>"); uint64_t a = vho_find(p, stop, end, "<text:p"); v.n = 0; if (a < stop) { a = vho_find(p, stop, a, ">") + 1; if (a <= stop) vho_plain(p + a, vho_find(p, stop, a, "<") - a, &v); }
        wjb_put(&v, "", 1); const char *w = (const char *)v.p; *unknown = !strcmp(w, "#NAME?") || !strncmp(w, "Err:5", 5);
        char *z = (char *)xm_get(m, v.n); if (z) { memcpy(z, w, (size_t)v.n); *why = *z ? z : "an error"; } else *why = "an error";
    } else if (!vho_attr(p, n, at, "office:value-type", &t, NULL)) *out = xv_bytes(XV_TEXT, "", 0);      /* the empty text */
    else {
        ty = (const char *)t.p; const char *key = !strcmp(ty, "string") ? "office:string-value" : !strcmp(ty, "boolean") ? "office:boolean-value" : !strcmp(ty, "date") ? "office:date-value" : !strcmp(ty, "time") ? "office:time-value" : "office:value";
        if (!vho_attr(p, n, at, key, &v, NULL)) rc = x_no(c, VU_E_DATA, "LibreOffice gave a result that cannot be read");
        else if (*ty == 's') { uint8_t *z = (uint8_t *)xm_get(m, v.n + 1); if (!z) rc = x_no(c, VU_E_LIMIT, "the command needs more memory than it may use"); else { memcpy(z, v.p, (size_t)v.n + 1); *out = xv_bytes(XV_TEXT, z, v.n); } }
        else if (*ty == 'b') *out = xv_bool(v.p[0] == 't');
        else if (!strcmp(ty, "date")) { const XVal x = xv_bytes(XV_TEXT, v.p, v.n); rc = x_cast(c, &x, XV_DATE, memchr(v.p, 'T', (size_t)v.n) ? 8 : 3, out); }
        else if (!strcmp(ty, "time")) { unsigned long h = 0, mi = 0; double s = 0; const char *g = (const char *)v.p; const int neg = *g == '-'; if (sscanf(g + neg, "PT%luH%luM%lfS", &h, &mi, &s) != 3) rc = x_no(c, VU_E_DATA, "LibreOffice gave a time that cannot be read"); else *out = xv_float((neg ? -1 : 1) * ((double)h * 3600 + (double)mi * 60 + s) / 86400); }      /* a part of a day, as Calc counts */
        else { char *e = NULL; const double d = strtod((const char *)v.p, &e); if (!v.n || *e || !isfinite(d)) rc = x_no(c, VU_E_DATA, "LibreOffice gave a number that cannot be read"); else *out = xv_float(d); }
    }
    free(t.p); free(v.p); return rc ? -1 : 0;
}
static uint64_t vho_time(const VhoMay *m) { return m->seconds && m->seconds < 300 ? (uint64_t)m->seconds * 1000 : 300000; }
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
static int vho_office(XCtx *c, const VhoMay *may, const char *fn, uint32_t na, const XVal *args, const uint8_t *use, uint64_t rows, XMem *m, XVal *res, const char **why) {
    const char *prog = may->prog; char *url = NULL, *in = NULL, *out = NULL, *dir = NULL, *keep = NULL; XtnRoom r; int rc, lock = -1; memset(&r, 0, sizeof r);
    if (na > 26) return x_no(c, VU_E_ARG, "OFFICE.%s: at most 26 values", fn);
    if ((rc = xtn_enter(&r, c->err, c->errlen)) || (rc = vho_profile(&url, &keep, &lock, c->err, c->errlen))) { free(url); free(keep); vho_unlock(lock); xtn_leave(&r); c->code = rc; return -1; }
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
    in = xtn_at(&r, "in", "block.fods"); dir = xtn_at(&r, "out", NULL); out = xtn_at(&r, "out", "block.fods");
    if (ns && !(rc = vu_put_file(in, d.p, d.n, VU_CREATE, 0, c->err, c->errlen))) {
        XtnArgs a; XtnRun w; memset(&a, 0, sizeof a); memset(&w, 0, sizeof w); w.limit_ms = vho_time(may); w.memory = may->memory; w.formula = 1; w.writes[0] = keep; w.nwrites = 1;
        xtn_arg(&a, prog); xtn_mine(&a, vu_join("-env:UserInstallation=", url)); xtn_args(&a, (const char *const[]){"--headless", "--invisible", "--norestore", "--nologo", "--nodefault", "--nofirststartwizard", "--nolockcheck", NULL});
        xtn_args(&a, (const char *const[]){"--convert-to", "fods", "--outdir", xtn_plain(dir), xtn_plain(in), NULL});
        rc = xtn_run(&r, "LibreOffice", a.v, &w, c->err, c->errlen); xtn_args_free(&a);
    }
    uint8_t *p = NULL; uint64_t n = 0;
    if (ns && !rc) rc = vu_get_file(out, 256u << 20, &p, &n, c->err, c->errlen);
    uint64_t line = 0, k = ns && !rc ? vho_find(p, n, 0, "<office:spreadsheet") : 0, again = 1; WJBuf f = {0};
    while (ns && !rc && line < ns && (k = vho_find(p, n, k, "<table:table-")) < n) {      /* one cell with a formula in each row; equal rows may stand there once, with their number */
        uint64_t end = k;
        if (n - k > 16 && !memcmp(p + k, "<table:table-row", 16)) { again = vho_attr(p, n, k, "table:number-rows-repeated", &f, &end) ? strtoull((const char *)f.p, NULL, 10) : 1; k = end; continue; }
        if (n - k > 17 && !memcmp(p + k, "<table:table-cell", 17) && vho_attr(p, n, k, "table:formula", &f, &end)) {
            XVal v; const char *w = NULL; int unknown = 0; if (vho_result(c, m, p, n, k, &v, &w, &unknown)) { rc = c->code ? c->code : VU_E_DATA; break; }
            if (unknown) { rc = x_no(c, VU_E_ARG, "LibreOffice Calc has no function %s, or not with %u values", fn, na); break; }
            for (uint64_t z = 0; z < again && line < ns; z++, line++) { res[at[line]] = v; why[at[line]] = w; }
            k = end; continue;
        }
        k++;
    }
    free(f.p);
    if (ns && !rc && line < ns) rc = x_no(c, VU_E_DATA, "OFFICE.%s: LibreOffice gave fewer rows than it was given", fn);
    free(p); free(d.p); free(at); free(url); free(in); free(out); free(dir); free(keep); vho_unlock(lock); xtn_leave(&r);
    if (rc && !c->code) c->code = rc;
    return rc ? -1 : 0;
}
