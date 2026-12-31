/* text.c: see text.h. Part of vcol.c, which includes it behind utils/viewers/hex/hex.c */
#include "text.h"
#include "viewer/viewer.h"
#include "viewer/lines.c"
#include "viewer/viewer.c"
#include "editor/find.c"
#include "editor/editor.c"

static int vtx_name_ends(const char *path, const char *with) { const size_t a = strlen(path), b = strlen(with); if (a < b) return 0; for (size_t k = 0; k < b; k++) { const char c = path[a - b + k]; if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != with[k]) return 0; } return 1; }
static int vtx_kind(const char *path, WJBuf *o, char *err, size_t errlen) {
    VcolBytes *b = NULL; int rc = vcol_bytes_open(path, 0, &b, err, errlen);
    if (rc) return rc;
    const uint64_t n = b->size < 256u << 10 ? b->size : 256u << 10; uint8_t *p = (uint8_t *)edit_xmalloc((size_t)n + 1); HxGuess g; const char *kind = "text"; memset(&g, 0, sizeof g);
    if (!(rc = hxe_read(b, 0, p, n, err, errlen))) {
        hx_guess(p, n, n == b->size, &g); int pdf = 0;
        for (uint64_t k = 0; k + 5 <= n && k < 1024 && !pdf; k++) pdf = !memcmp(p + k, "%PDF-", 5);      /* readers accept something before it */
        if (b->own) kind = "vcol"; else if (pdf) kind = "pdf";
        else if (n > 4 && !memcmp(p, "PK\3\4", 4)) kind = vtx_name_ends(path, ".docx") || vtx_name_ends(path, ".docm") || vtx_name_ends(path, ".dotx") ? "docx" : "binary";
        else if (!g.text) kind = "binary"; else if (vtx_name_ends(path, ".md") || vtx_name_ends(path, ".markdown")) kind = "markdown";
        const int text = !strcmp(kind, "text") || !strcmp(kind, "markdown");
        vu_f(o, "{\"kind\":\"%s\",\"as\":", kind); if (text) vu_q(o, g.as); else vu_s(o, "null"); vu_f(o, ",\"sure\":%s}", !text || g.sure ? "true" : "false");
    }
    free(p); vcol_bytes_close(b); return rc;
}
static VcolText *vtx_new(VcolBytes *b) { VcolText *v = (VcolText *)edit_xcalloc(sizeof *v); v->b = b; b->moved = vtx_moved; b->who = v; return v; }
void vcol_text_close(VcolText *v) { if (!v) return; vcol_bytes_close(v->b); free(v->m); free(v); }
int vcol_text_open(const char *path, int change, const char *as, VcolText **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VcolBytes *b; const char *name = as ? hx_name(as) : NULL; *out = NULL;
    if (as && !name) return vu_fail(err, errlen, VU_E_ARG, "%s: no encoding for whole files is called so", as);
    int rc = vcol_bytes_open(path, change, &b, err, errlen);
    if (rc) return rc;
    VcolText *v = vtx_new(b);
    if ((rc = vtx_begin(v, name, err, errlen))) { vcol_text_close(v); return rc; }
    *out = v; return VU_OK;
}
int vcol_text_new(const char *path, const char *as, VcolText **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    V9Stat st; const char *name = hx_name(as ? as : "utf-8"); *out = NULL;
    if (!name) return vu_fail(err, errlen, VU_E_ARG, "%s: no encoding for whole files is called so", as);
    if (!v9_stat(path, &st)) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", path);
    if (errno != ENOENT) return VU_SYS(path);
    VcolBytes *b = (VcolBytes *)edit_xcalloc(sizeof *b); b->path = vu_dup(path, strlen(path)); b->fd = -1; b->change = b->fresh = 1;
    VcolText *v = vtx_new(b); const int rc = vtx_begin(v, name, err, errlen);
    if (rc) { vcol_text_close(v); return rc; }
    *out = v; return VU_OK;
}
enum { VTJ_KIND, VTJ_STATE, VTJ_LINES, VTJ_COUNT, VTJ_TEXT, VTJ_MEASURE, VTJ_SHOW, VTJ_FIND, VTJ_AS, VTJ_CHANGE, VTJ_REPLACE, VTJ_UNDO, VTJ_REDO, VTJ_SAVE, VTJ_ALL };
static int vtx_run(VcolText *v, LpOpt *q, int k, WJBuf *o) {
    char *err = q->err; const size_t errlen = q->errlen; uint64_t a = 0, z = 0; int rc = VU_OK;
    switch (k) {
    case VTJ_KIND: { const char *path = lp_text(q, "path"); return q->rc ? q->rc : !path || !*path ? lp_bad(q, "path", "a name") : vtx_kind(path, o, err, errlen); }
    case VTJ_LINES: return vtx_lines(v, q, o);
    case VTJ_SHOW: return vtx_show(v, q, o);
    case VTJ_FIND: return vtx_find(v, q, o);
    case VTJ_COUNT: { const int64_t most = lp_in(q, q->x, "most", 64 << 20, 1, INT64_MAX); if (q->rc || (rc = vtx_reach(v, UINT64_MAX, 0, (uint64_t)most, err, errlen))) return q->rc ? q->rc : rc; vu_s(o, "{"); vtx_counted(v, o); vu_s(o, "}"); return VU_OK; }
    case VTJ_TEXT: {
        WJBuf t = {NULL, 0, 0};
        if ((rc = vtx_range(v, q, &a, &z))) return rc;
        if (z - a > VTX_TAKEN) return vu_fail(err, errlen, VU_E_LIMIT, "at most %u MB at once", VTX_TAKEN >> 20);
        if (!(rc = vtx_slice(v, a, z, &t, NULL, err, errlen))) { vu_s(o, "{\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_s(o, "}"); }
        free(t.p); return rc;
    }
    case VTJ_MEASURE: {
        VtxSum s = {0, 0, 0};
        if ((rc = vtx_range(v, q, &a, &z))) return rc;
        if (z - a > 256u << 20) return vu_fail(err, errlen, VU_E_LIMIT, "at most 256 MB at once");
        if ((rc = vtx_slice(v, a, z, NULL, &s, err, errlen))) return rc;
        vu_f(o, "{\"chars\":%llu,\"words\":%llu,\"lines\":%llu,\"bytes\":%llu}", VU_U(s.chars), VU_U(s.words), VU_U(s.lines + 1), VU_U(z - a)); return VU_OK;
    }
    default: break;
    }
    vu_s(o, "{");                                                     /* from here on the answer has the state in it */
    switch (k) {
    case VTJ_AS: { const char *as = lp_text(q, "as"), *name = as ? hx_name(as) : NULL; rc = q->rc ? q->rc : !name ? lp_bad(q, "as", "an encoding for whole files") : vtx_begin(v, name, err, errlen); break; }
    case VTJ_CHANGE: if (!(rc = vtx_change(v, q, o))) vu_s(o, ","); break;
    case VTJ_REPLACE: if (!(rc = vtx_replace(v, q, o))) vu_s(o, ","); break;
    case VTJ_SAVE: rc = vtx_save(v, q); break;
    case VTJ_UNDO: case VTJ_REDO: {
        uint64_t at = 0, n = 0;
        if ((rc = hxe_may(v->b, err, errlen))) break;
        if (!hxe_back(v->b, k == VTJ_REDO, &at, &n)) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, k == VTJ_REDO ? "nothing was taken back" : "there is nothing to take back"); break; }
        vtx_times(v); if (!(rc = vtx_say(v, "from", at, o, err, errlen))) { vu_s(o, ","); rc = vtx_say(v, "to", at + n, o, err, errlen); vu_s(o, ","); }
        break;
    }
    default: break;
    }
    if (!rc) { vtx_state(v, o); vu_s(o, "}"); }
    return rc;
}
int vcol_text(VcolText *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!out || !ask) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const struct { const char *name, *with; } job[VTJ_ALL] = {{"kind", " do path "}, {"state", " do "}, {"lines", " do line count col wide "}, {"count", " do most "}, {"text", " do from to "}, {"measure", " do from to "}, {"show", " do line count wide colour "}, {"find", " do find from back case word regex most "},
        {"as", " do as "}, {"change", " do changes typed "}, {"replace", " do find with from to case word regex "}, {"undo", " do "}, {"redo", " do "}, {"save", " do path backup replace links anyway as ends mark trim last "}};
    LpOpt q; const uint64_t had = out->n; int k = 0, rc = lp_open(&q, ask, n, " do path line count col wide most from to colour find back case word regex as changes typed with backup replace links anyway ends mark trim last ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        while (what && k < VTJ_ALL && strcmp(what, job[k].name)) k++;
        if (!what || k == VTJ_ALL) rc = lp_bad(&q, "do", "kind, state, lines, count, text, measure, show, find, as, change, replace, undo, redo or save");
        else if (!(rc = lp_known(&q, q.x, job[k].with))) rc = k && !v ? vu_fail(err, errlen, VU_E_ARG, "%s: no file is open", what) : vtx_run(v, &q, k, out);
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
