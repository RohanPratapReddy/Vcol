/* libreoffice.c: see libreoffice.h. Part of vcol.c, which includes it behind ../../linker.c (lkc_id, lkn_end, lkw_: names) and in front of ../ffmpeg/ffmpeg.c, which uses extern.c as well */
#include "libreoffice.h"
#include "extern.c"

/* On Windows soffice.com waits for its end, soffice.exe does not */
static const char *const lof_files[] = {
#ifdef _WIN32
    "soffice.com",
#endif
    "soffice", "libreoffice", NULL};
static const XtnKind lof_kind = {"libreoffice", "LibreOffice", "https://www.libreoffice.org", lof_files, "LibreOffice", "Collabora"};

enum { LOF_TEXT, LOF_SHEET, LOF_SLIDES, LOF_DRAWING, LOF_FORMULA, LOF_FAMILIES };
static const char *const lof_family[] = {"text", "sheet", "slides", "drawing", "formula"};
static const char *const lof_reads[] = {
    "doc docx docm dot dotx dotm odt ott fodt sxw rtf wps wpd wri abw lwp hwp pages html htm xhtml",
    "xls xlsx xlsm xlsb xlt xltx xltm ods ots fods sxc csv tsv dbf dif slk wk1 wks 123 wb2 numbers",
    "ppt pptx pptm pps ppsx pot potx odp otp fodp sxi key",
    "odg otg fodg sxd vsd vsdx vsdm vdx pub cdr cgm dxf wmf emf svg pdf",
    "odf mml sxm"};
/* the names of its filters, which stay the same in every language; NULL: that family has none for this ending */
static const struct { const char *end, *by[LOF_FAMILIES]; } lof_writes[] = {
    {"pdf", {"writer_pdf_Export", "calc_pdf_Export", "impress_pdf_Export", "draw_pdf_Export", "math_pdf_Export"}},
    {"docx", {"MS Word 2007 XML", NULL, NULL, NULL, NULL}}, {"doc", {"MS Word 97", NULL, NULL, NULL, NULL}}, {"odt", {"writer8", NULL, NULL, NULL, NULL}}, {"rtf", {"Rich Text Format", NULL, NULL, NULL, NULL}},
    {"txt", {"Text (encoded):UTF8", NULL, NULL, NULL, NULL}}, {"epub", {"EPUB", NULL, NULL, NULL, NULL}},
    {"xlsx", {NULL, "Calc MS Excel 2007 XML", NULL, NULL, NULL}}, {"xls", {NULL, "MS Excel 97", NULL, NULL, NULL}}, {"ods", {NULL, "calc8", NULL, NULL, NULL}}, {"csv", {NULL, "Text - txt - csv (StarCalc)", NULL, NULL, NULL}}, {"dbf", {NULL, "dBase", NULL, NULL, NULL}},
    {"pptx", {NULL, NULL, "Impress MS PowerPoint 2007 XML", NULL, NULL}}, {"ppt", {NULL, NULL, "MS PowerPoint 97", NULL, NULL}}, {"odp", {NULL, NULL, "impress8", NULL, NULL}},
    {"odg", {NULL, NULL, NULL, "draw8", NULL}}, {"odf", {NULL, NULL, NULL, NULL, "math8"}}, {"mml", {NULL, NULL, NULL, NULL, "MathML XML (Math)"}},
    {"html", {"HTML (StarWriter)", "HTML (StarCalc)", "impress_html_Export", "draw_html_Export", NULL}},
    {"png", {"writer_png_Export", "calc_png_Export", "impress_png_Export", "draw_png_Export", NULL}}, {"jpg", {"writer_jpg_Export", NULL, "impress_jpg_Export", "draw_jpg_Export", NULL}}, {"svg", {NULL, NULL, "impress_svg_Export", "draw_svg_Export", NULL}}};
#define LOF_WRITES (sizeof lof_writes / sizeof *lof_writes)

static int lof_of(const char *name) { const char *e = lkn_end(name); for (int k = 0; *e && k < LOF_FAMILIES; k++) if (lkn_in(lof_reads[k], e)) return k; return -1; }
static const char *lof_filter(const char *to, int family, const char **end) { for (size_t k = 0; k < LOF_WRITES; k++) if (!strcasecmp(lof_writes[k].end, to)) { *end = lof_writes[k].end; return lof_writes[k].by[family]; } return NULL; }

/* its settings for this run: a profile that is made anew each time, so nothing a file did stays, and several can run at once */
static int lof_profile_in(char *dir, char **url, char *err, size_t errlen);
static int lof_profile(const XtnRoom *r, char **url, char *err, size_t errlen) { return lof_profile_in(xtn_at(r, "home", "profile"), url, err, errlen); }
/* dir: the profile (taken over and freed). Its settings are written anew each time, also into a profile that stays (utils/addons/hosts/office) */
static int lof_profile_in(char *dir, char **url, char *err, size_t errlen) {
    static const char head[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<oor:items xmlns:oor=\"http://openoffice.org/2001/registry\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">\n";
    static const struct { const char *path, *name, *value; } set[] = {
        {"Office.Common/Security/Scripting", "DisableMacrosExecution", "true"}, {"Office.Common/Security/Scripting", "MacroSecurityLevel", "3"}, {"Office.Common/Security/Scripting", "DisableActiveContent", "true"},
        {"Office.Common/Security/Scripting", "BlockUntrustedRefererLinks", "true"}, {"Office.Common/Security/Scripting", "DisablePythonRuntime", "true"}, {"Office.Java/VirtualMachine", "Enable", "false"},
        {"Office.Writer/Content/Update", "Link", "2"}, {"Office.Calc/Content/Update", "Link", "2"}, {"Office.Common/Misc", "FirstRun", "false"},
        {"Inet/Settings", "ooInetProxyType", "2"}, {"Inet/Settings", "ooInetHTTPProxyName", "127.0.0.1"}, {"Inet/Settings", "ooInetHTTPProxyPort", "9"}, {"Inet/Settings", "ooInetHTTPSProxyName", "127.0.0.1"}, {"Inet/Settings", "ooInetHTTPSProxyPort", "9"}, {"Inet/Settings", "ooInetNoProxy", ""}};
    WJBuf o = {NULL, 0, 0}, u = {NULL, 0, 0}; char *user = vu_path(dir, "user"), *file = vu_path(user, "registrymodifications.xcu"); int rc = VU_OK;
    vu_s(&o, head); for (size_t k = 0; k < sizeof set / sizeof *set; k++) vu_f(&o, "<item oor:path=\"/org.openoffice.%s\"><prop oor:name=\"%s\" oor:op=\"fuse\"><value>%s</value></prop></item>\n", set[k].path, set[k].name, set[k].value);
    vu_s(&o, "</oor:items>\n");
    if ((v9_mkdir_own(dir) && errno != EEXIST) || (v9_mkdir_own(user) && errno != EEXIST)) rc = VU_SYS(dir); else { unlink(file); rc = vu_put_file(file, o.p, o.n, VU_CREATE, 0, err, errlen); }
    const char *p = xtn_plain(dir); vu_s(&u, *p == '/' ? "file://" : "file:///");
    for (; *p; p++) { const uint8_t c = (uint8_t)*p; if (c == '\\') vu_s(&u, "/"); else if (isalnum(c) || strchr("/-_.~:", c)) wjb_put(&u, &c, 1); else vu_f(&u, "%%%02X", c); }
    wjb_put(&u, "", 1); *url = (char *)u.p; free(o.p); free(dir); free(user); free(file); return rc;
}
/* path -> *made in the folder of the run. It reads a copy: it would lay a lock beside the file, and look for what lies there */
static int lof_make(const char *path, const char *to, int64_t sheet, uint64_t limit_ms, XtnRoom *r, char **made, const char **end, char *err, size_t errlen) {
    char *prog = NULL, *real = NULL, *in = NULL, *url = NULL, *out = NULL, *dir = NULL, *way = NULL, *name = NULL; const char *f = NULL; int family = lof_of(path), rc, pdf = !strcasecmp(lkn_end(path), "pdf"); *made = NULL; memset(r, 0, sizeof *r);
    if ((rc = xtn_use(&lof_kind, &prog, err, errlen))) return rc;
    if (family < 0) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: LibreOffice is not asked for files with this ending (see 'kinds')", path);
    else if (!(f = lof_filter(to, family, end)) && pdf && (f = lof_filter(to, LOF_TEXT, end))) family = LOF_TEXT;      /* a PDF is a drawing for it, or a text */
    if (!rc && !f) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: LibreOffice makes no .%s out of this (see 'kinds')", path, to);
    if (!rc && !strcasecmp(lkn_end(path), *end)) rc = vu_fail(err, errlen, VU_E_ARG, "%s is a .%s already", path, *end);
    if (!rc && !(rc = xtn_source(path, &real, err, errlen)) && !(rc = xtn_enter(r, err, errlen))) {
        WJBuf w = {NULL, 0, 0}; vu_f(&w, "input.%s", lkn_end(path)); wjb_put(&w, "", 1); name = (char *)w.p; for (char *p = name; *p; p++) *p = (char)tolower((unsigned char)*p);
        in = xtn_at(r, "in", name); dir = xtn_at(r, "out", NULL); out = vu_join("input.", *end); *made = vu_path(dir, out);
        if (!(rc = vu_copy(real, in, VU_CREATE, err, errlen))) rc = lof_profile(r, &url, err, errlen);
    }
    if (!rc) {
        XtnArgs a; XtnRun w; WJBuf t = {NULL, 0, 0}; memset(&a, 0, sizeof a); memset(&w, 0, sizeof w); w.limit_ms = limit_ms;
        xtn_arg(&a, prog); xtn_mine(&a, vu_join("-env:UserInstallation=", url)); xtn_args(&a, (const char *const[]){"--headless", "--invisible", "--norestore", "--nologo", "--nodefault", "--nofirststartwizard", "--nolockcheck", NULL});
        if (pdf && family == LOF_TEXT) xtn_arg(&a, "--infilter=writer_pdf_import");
        else if (lkn_in("csv tsv", lkn_end(path))) xtn_arg(&a, !strcasecmp(lkn_end(path), "tsv") ? "--infilter=Text - txt - csv (StarCalc):9,34,76,1" : "--infilter=Text - txt - csv (StarCalc):44,34,76,1");      /* 76: UTF-8 */
        vu_f(&t, "%s:%s", *end, f); if (!strcmp(*end, "csv")) vu_f(&t, ":44,34,76,1,,0,false,true,false,false,false,%lld", (long long)sheet);
        wjb_put(&t, "", 1); way = (char *)t.p; xtn_args(&a, (const char *const[]){"--convert-to", way, "--outdir", xtn_plain(dir), xtn_plain(in), NULL});
        rc = xtn_run(r, "LibreOffice", a.v, &w, err, errlen); xtn_args_free(&a);
        if (!rc && vu_exists(*made) != 1 && !strcmp(*end, "csv")) {   /* with a number of a sheet its name comes into the one of the file */
            char **l = NULL; const int64_t n = sys_names(dir, &l); int64_t one = -1; for (int64_t k = 0; k < n; k++) if (!strcmp(lkn_end(l[k]), "csv")) one = one == -1 ? k : -2;
            if (one >= 0) { free(*made); *made = vu_path(dir, l[one]); }
            for (int64_t k = 0; k < n; k++) free(l[k]);
            free(l);
        }
        if (!rc && vu_exists(*made) != 1) {                           /* it often ends without an error although nothing came */
            char said[500]; xtn_said(r, said, sizeof said); rc = vu_fail(err, errlen, VU_E_DATA, "%s: LibreOffice made nothing out of it. Is the file damaged, or does it have a password?%s%s", path, *said ? " It says: " : "", said);
        }
    }
    free(prog); free(real); free(in); free(url); free(out); free(dir); free(way); free(name);
    if (rc) { xtn_leave(r); free(*made); *made = NULL; }
    return rc;
}

static int lofj_convert(LpOpt *q, WJBuf *o) {
    const char *path = lp_text(q, "path"), *to = lp_text(q, "to"), *out = lp_text(q, "out"), *end = NULL; const int replace = lp_flag(q, "replace"); const int64_t sheet = lp_in(q, q->x, "sheet", 1, 1, 100000), limit = lp_in(q, q->x, "limit_s", 300, 1, 86400); XtnRoom r; char *made = NULL; int rc = q->rc; if (rc) return rc;
    if (!path || !*path) return lp_bad(q, "path", "given");
    if (!out || !*out) return lp_bad(q, "out", "given: the name of the new file");
    if (!to) to = lkn_end(out);
    if (!*to) return lp_bad(q, "to", "given, and 'out' has no ending");
    if ((rc = xtn_target(out, replace, q->err, q->errlen)) || (rc = lof_make(path, to, sheet, (uint64_t)limit * 1000, &r, &made, &end, q->err, q->errlen))) return rc;
    if (!(rc = xtn_put(made, out, replace, q->err, q->errlen))) { vu_s(o, "{\"path\":"); vu_q(o, out); vu_f(o, ",\"to\":\"%s\"}", end); }
    xtn_leave(&r); free(made); return rc;
}
static int lofj_view(LpOpt *q, WJBuf *o) {
    static const char *const rest[] = {"in", "home", "tmp"}; const char *path = lp_text(q, "path"), *to = lp_text(q, "to"), *end = NULL; const int64_t limit = lp_in(q, q->x, "limit_s", 300, 1, 86400); XtnRoom r; char *made = NULL; int rc = q->rc; if (rc) return rc;
    if (!path || !*path) return lp_bad(q, "path", "given");
    if (!to) to = lof_of(path) == LOF_SHEET ? "xlsx" : "pdf";
    if ((rc = lof_make(path, to, 1, (uint64_t)limit * 1000, &r, &made, &end, q->err, q->errlen))) return rc;
    for (size_t k = 0; k < sizeof rest / sizeof *rest; k++) { char *p = xtn_at(&r, rest[k], NULL); xtn_clear(p, 0); free(p); }      /* only the result stays */
    vu_f(o, "{\"id\":\"%s\",\"path\":", r.id); vu_q(o, made); vu_f(o, ",\"to\":\"%s\"}", end); free(r.dir); free(made); return VU_OK;
}
static int lofj_kinds(WJBuf *o) {
    for (int f = 0; f < LOF_FAMILIES; f++) {
        int any = 0; vu_f(o, "%s\"%s\":{\"read\":[", f ? "," : "{", lof_family[f]);
        for (const char *p = lof_reads[f]; *p;) { const size_t l = strcspn(p, " "); vu_f(o, "%s\"%.*s\"", any++ ? "," : "", (int)l, p); p += l + (p[l] == ' '); }
        vu_s(o, "],\"write\":["); any = 0; for (size_t k = 0; k < LOF_WRITES; k++) if (lof_writes[k].by[f]) vu_f(o, "%s\"%s\"", any++ ? "," : "", lof_writes[k].end);
        vu_s(o, "]}");
    }
    vu_s(o, "}"); return VU_OK;
}
int vcol_office(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const struct { const char *name, *with; } job[] = {{"kinds", " do "}, {"convert", " do path out to replace sheet limit_s "}, {"view", " do path to limit_s "}, {"close", " do id "}};
    LpOpt q; const uint64_t had = out->n; int k = 0, did = 0, rc = lp_open(&q, ask, n, " do path out to replace sheet limit_s id ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        if (what) rc = xtn_switch(&lof_kind, &q, what, "--version", out, &did);
        if (!did) {
            while (what && k < 4 && strcmp(what, job[k].name)) k++;
            if (!what || k == 4) rc = lp_bad(&q, "do", "state, on, off, kinds, convert, view or close"); else if (!(rc = lp_known(&q, q.x, job[k].with))) rc = k == 0 ? lofj_kinds(out) : k == 1 ? lofj_convert(&q, out) : k == 2 ? lofj_view(&q, out) : xtn_close(&q, out);
        }
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
