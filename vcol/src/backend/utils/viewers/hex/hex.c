/* hex.c: see hex.h. Part of vcol.c, which includes it behind utils/viewers/md/md.c: characters, names of characters and the care for files are those of the Markdown part */
#include "hex.h"
#include "viewer/viewer.h"
#include "viewer/ascii.c"
#include "viewer/utf8.c"
#include "viewer/utf16.c"
#include "viewer/utf32.c"
#include "viewer/base64.c"
#include "viewer/exotic/binary.c"
#include "viewer/exotic/cdatatypes.c"
#include "viewer/exotic/others.c"
#include "viewer/exotic/base/base32.c"
#include "viewer/exotic/base/base58.c"
#include "viewer/exotic/base/base85.c"
#include "viewer/exotic/base/ascii85.c"
#include "viewer/exotic/structured/hash.c"
#include "viewer/exotic/structured/entropy.c"
#include "viewer/exotic/structured/timestamp.c"
#include "viewer/exotic/text/tables.c"
#include "viewer/exotic/text/iso_8859_1.c"
#include "viewer/exotic/text/win_1252.c"
#include "viewer/exotic/text/ebcdic.c"
#include "viewer/exotic/text/shift_jis.c"
#include "viewer/exotic/text/euc_kr.c"
#include "viewer/exotic/text/big5.c"
#include "viewer/exotic/text/gb18030.c"
#include "viewer/exotic/text/cesu8.c"
#include "viewer/exotic/text/mutf8.c"
#include "viewer/exotic/text/utf7.c"
#include "viewer/exotic/text/percent_encoding.c"
#include "viewer/exotic/text/html.c"
#include "viewer/viewer.c"
#include "viewer/find.c"
#include "viewer/guess.c"
#include "editor/editor.h"
#include "editor/editor.c"

int vcol_bytes_open(const char *path, int change, VcolBytes **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    char *real = mde_real(path); *out = NULL;
    if (!real) return VU_SYS(path);
    VcolBytes *v = (VcolBytes *)edit_xcalloc(sizeof *v); v->path = real; v->fd = -1; v->change = change != 0;
    const int rc = hxe_open(v, err, errlen);
    if (rc) { vcol_bytes_close(v); return rc; }
    *out = v; return VU_OK;
}
void vcol_bytes_close(VcolBytes *v) {
    if (!v) return;
    hx_sum_end(&v->sum); free(v->even); hxe_forget(v); if (v->fd >= 0) v9_close_fd(v->fd);
    free(v->step); free(v->piece); free(v->added.p); free(v->path); free(v);
}
int vcol_bytes_tables(const char *path, char *err, size_t errlen) {
    VU_ERR; if (!path) { __atomic_store_n(&hxt_now, &hxt_own, __ATOMIC_RELEASE); return VU_OK; }
    V9Stat st; const uint16_t one = 1; const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    int rc = v9_fstat(fd, &st) ? VU_SYS(path) : !V9_ISREG(st.st_mode) || st.st_size < 64 || st.st_size > 1 << 30 ? vu_fail(err, errlen, VU_E_DATA, "%s: this is no VTAB file", path) : VU_OK;
    if (!rc) {
        const uint64_t n = (uint64_t)st.st_size; void *p = v9_mmap_ro(fd, 0, n);
        if (!p) rc = VU_SYS(path);
        else {
            const HxtImage t = {(const uint16_t *)p, *(const uint8_t *)&one == 0}; const char *why = hxt_wrong(&t, n, (uint32_t)crc32(crc32(0, NULL, 0), (const Bytef *)p + 64, (uInt)(n - 64)));
            if (why) { v9_munmap(p, n); rc = vu_fail(err, errlen, VU_E_DATA, "%s: %s", path, why); }
            else { HxtImage *keep = (HxtImage *)edit_xmalloc(sizeof *keep); *keep = t; __atomic_store_n(&hxt_now, (const HxtImage *)keep, __ATOMIC_RELEASE); }      /* never freed: another thread may be reading in the one before */
        }
    }
    v9_close_fd(fd); return rc;
}

/* ================================================================ the jobs */

static const HxEnc *hxj_enc(LpOpt *q, const char *none, int column) {      /* column: only those with one character per byte */
    const char *as = lp_text(q, "as"); const HxEnc *e = q->rc || (!as && !none) ? NULL : hx_enc_find(as ? as : none);
    if (!q->rc && as && (!e || (column && !e->column))) { lp_bad(q, "as", column ? "ascii, iso-8859-1, windows-1252, ebcdic-037 or ebcdic-1047" : "an encoding that 'views' names"); return NULL; }
    return e;
}
/* the stretch that is asked for, cut off at the end of the file; `before` and `behind` more bytes around it, if there are any. free(*p) */
typedef struct { uint8_t *p; uint64_t at, n, before, all; } HxjPart;      /* p + before is the byte at `at`; all: bytes in p */
static int hxj_part(VcolBytes *v, LpOpt *q, int64_t none, uint64_t before, uint64_t behind, HxjPart *t) {
    const int64_t at = lp_in(q, q->x, "at", 0, 0, INT64_MAX), n = lp_in(q, q->x, "length", none, 0, VCOL_BYTES_WINDOW);
    memset(t, 0, sizeof *t);
    if (q->rc) return q->rc;
    if ((uint64_t)at > v->size) return vu_fail(q->err, q->errlen, VU_E_ARG, "at: the file ends at %llu", VU_U(v->size));
    t->at = (uint64_t)at; t->n = v->size - t->at < (uint64_t)n ? v->size - t->at : (uint64_t)n; t->before = t->at < before ? t->at : before;
    const uint64_t rest = v->size - t->at - t->n; t->all = t->before + t->n + (rest < behind ? rest : behind); t->p = (uint8_t *)edit_xmalloc((size_t)t->all + 1);
    const int rc = hxe_read(v, t->at - t->before, t->p, t->all, q->err, q->errlen);
    if (rc) { free(t->p); t->p = NULL; }
    return rc;
}
static int hxj_find(VcolBytes *v, LpOpt *q, WJBuf *o) {
    HxWant w; WJBuf b = {NULL, 0, 0}; uint64_t np = 0; const uint8_t *pat = mde_given(q, q->x, "pattern", &np); const int back = lp_flag(q, "back"); const int64_t most = lp_in(q, q->x, "most", 64 << 20, 1, INT64_MAX), from = lp_in(q, q->x, "at", back ? INT64_MAX : 0, 0, INT64_MAX); const char *why = NULL;
    memset(&w, 0, sizeof w);
    const int said = hx_given(q, q->x, &b);
    if (!q->rc && !said == !pat) q->rc = vu_fail(q->err, q->errlen, VU_E_ARG, "what is searched for? One of pattern, hex, text and value");
    if (q->rc) { free(b.p); return q->rc; }
    if (pat) why = hx_want(pat, np, &w);
    else if (!b.n || b.n > HX_FIND) why = b.n ? "at most 256 bytes can be searched for" : "nothing to search for";
    else { memcpy(w.v, b.p, (size_t)b.n); memset(w.m, 255, (size_t)b.n); w.n = (uint32_t)b.n; hx_want_done(&w); }
    free(b.p);
    if (why) return vu_fail(q->err, q->errlen, VU_E_ARG, "%s", why);
    /* places where it can begin: at..last. In blocks that overlap by its length less one */
    uint64_t at = (uint64_t)from, left = (uint64_t)most, found = UINT64_MAX; const int none = v->size < w.n; const uint64_t last = none ? 0 : v->size - w.n; uint8_t *p = (uint8_t *)edit_xmalloc(HXE_BLOCK + HX_FIND); int rc = VU_OK, end = none || (!back && at > last) || (back && !at);
    if (back && at > last + 1) at = last + 1;                         /* it begins before `at` */
    while (!rc && !end && left && found == UINT64_MAX) {
        const uint64_t can = back ? at : last - at + 1, take = can < HXE_BLOCK ? can : HXE_BLOCK, step = take < left ? take : left, start = back ? at - step : at;
        if ((rc = hxe_read(v, start, p, step + w.n - 1, q->err, q->errlen))) break;
        const uint64_t k = hx_find(&w, p, step + w.n - 1, back);
        if (k != UINT64_MAX) found = start + k;
        left -= step; at = back ? start : at + step; end = step == can;
    }
    free(p);
    if (rc) return rc;
    if (found != UINT64_MAX) vu_f(o, "{\"at\":%llu,\"next\":%llu}", VU_U(found), VU_U(back ? found : found + 1)); else if (end) vu_s(o, "{\"at\":null,\"next\":null}"); else vu_f(o, "{\"at\":null,\"next\":%llu}", VU_U(at));
    return VU_OK;
}
static int hxj_sum(VcolBytes *v, LpOpt *q, WJBuf *o) {
    const int64_t at = lp_in(q, q->x, "at", 0, 0, INT64_MAX), n = lp_in(q, q->x, "length", -1, 0, INT64_MAX), most = lp_in(q, q->x, "most", 64 << 20, 1, INT64_MAX); const int again = lp_flag(q, "again"); HxSum *s = &v->sum;
    if (q->rc) return q->rc;
    if ((uint64_t)at > v->size) return vu_fail(q->err, q->errlen, VU_E_ARG, "at: the file ends at %llu", VU_U(v->size));
    const uint64_t rest = v->size - (uint64_t)at, all = n < 0 || (uint64_t)n > rest ? rest : (uint64_t)n; uint64_t left = (uint64_t)most; int rc = VU_OK;
    if (again || !s->on || s->at != (uint64_t)at || s->n != all) hx_sum_begin(s, (uint64_t)at, all);
    uint8_t *p = (uint8_t *)edit_xmalloc(HXE_BLOCK);
    do {
        uint64_t k = s->n - s->done; if (k > HXE_BLOCK) k = HXE_BLOCK; if (k > left) k = left;
        if (!(rc = hxe_read(v, s->at + s->done, p, k, q->err, q->errlen))) hx_sum_more(s, p, k);
        left -= k;
    } while (!rc && left && !s->ready);
    free(p);
    if (rc) hx_sum_end(s); else hx_sum_json(s, o);
    return rc;
}
static int hxj_entropy(VcolBytes *v, LpOpt *q, WJBuf *o) {
    const int64_t at = lp_in(q, q->x, "at", 0, 0, INT64_MAX), n = lp_in(q, q->x, "length", -1, 0, INT64_MAX), most = lp_in(q, q->x, "most", 64 << 20, 1, INT64_MAX); const int again = lp_flag(q, "again");
    if (q->rc) return q->rc;
    if ((uint64_t)at > v->size) return vu_fail(q->err, q->errlen, VU_E_ARG, "at: the file ends at %llu", VU_U(v->size));
    const uint64_t rest = v->size - (uint64_t)at, all = n < 0 || (uint64_t)n > rest ? rest : (uint64_t)n; uint64_t left = (uint64_t)most; int rc = VU_OK;
    if (again || !v->even || v->even->at != (uint64_t)at || v->even->n != all) { free(v->even); v->even = hxn_begin((uint64_t)at, all); }
    HxEntropy *s = v->even; uint8_t *p = (uint8_t *)edit_xmalloc(HXE_BLOCK);
    while (!rc && left && s->done < s->n) {
        uint64_t k = s->n - s->done; if (k > HXE_BLOCK) k = HXE_BLOCK; if (k > left) k = left;
        if (!(rc = hxe_read(v, s->at + s->done, p, k, q->err, q->errlen))) hxn_more(s, p, k);
        left -= k;
    }
    free(p);
    if (rc) { free(v->even); v->even = NULL; } else hxn_json(s, v->size, o);
    return rc;
}
static void hxj_names(WJBuf *o) {
    vu_s(o, "{\"encodings\":["); for (size_t k = 0; k < HX_ENCS; k++) { vu_s(o, k ? "," : ""); vu_q(o, hx_enc[k].name); }
    vu_s(o, "],\"notations\":["); for (size_t k = 0; k < HX_FORMS; k++) { vu_s(o, k ? "," : ""); vu_q(o, hx_form[k].name); }
    vu_s(o, "],\"numbers\":["); for (size_t k = 0; k < HX_NUMS; k++) { vu_s(o, k ? "," : ""); vu_q(o, hx_num[k].name); }
    vu_s(o, ",\"leb128\",\"uleb128\",\"bits\"],\"times\":["); for (size_t k = 0; k < HX_TIMES; k++) { vu_s(o, k ? "," : ""); vu_q(o, hx_time[k].type); }
    vu_s(o, "]}");
}
enum { HXJ_VIEWS, HXJ_MAKE, HXJ_INSPECT, HXJ_TEXTS, HXJ_WRITE, HXJ_STATE, HXJ_ROWS, HXJ_CHARS, HXJ_SHOW, HXJ_FIND, HXJ_SUM, HXJ_ENTROPY, HXJ_CHANGE, HXJ_UNDO, HXJ_REDO, HXJ_CHECK, HXJ_SAVE, HXJ_ALL };
/* inspect, texts, write: p, n come from the file, or were given. as: a notation or an encoding */
static int hxj_told(LpOpt *q, int k, const uint8_t *p, uint64_t n, uint64_t at, uint64_t size, const char *as, WJBuf *o) {      /* at, size: where in the file; size UINT64_MAX: in none */
    if (k == HXJ_INSPECT) { hx_inspect(p, n, at, size, o); return VU_OK; }
    if (k == HXJ_TEXTS) { const HxEnc *e = as ? hx_enc_find(as) : NULL; if (as && !e) return lp_bad(q, "as", "an encoding that 'views' names"); hx_texts(e, p, n, o); return VU_OK; }
    const HxForm *f = as ? hx_form_find(as) : &hx_form[0]; WJBuf t = {NULL, 0, 0};
    if (!f) return lp_bad(q, "as", "a notation that 'views' names");
    const char *why = f->put(p, n, &t);
    if (!why) { vu_s(o, "{\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_s(o, "}"); }
    free(t.p); return why ? vu_fail(q->err, q->errlen, VU_E_DATA, "%s: %s", f->name, why) : VU_OK;
}
static int hxj_run(VcolBytes *v, LpOpt *q, int k, WJBuf *o) {
    char *err = q->err; const size_t errlen = q->errlen; HxjPart t; const HxEnc *e; int rc, sure = 1;
    switch (k) {
    case HXJ_VIEWS: hxj_names(o); return VU_OK;
    case HXJ_MAKE: {
        WJBuf b = {NULL, 0, 0}; const int said = hx_given(q, q->x, &b);
        if (!said && !q->rc) q->rc = vu_fail(err, errlen, VU_E_ARG, "one of hex, text and value");
        if (!q->rc) { vu_f(o, "{\"n\":%llu,\"hex\":\"", VU_U(b.n)); hx_hex(b.p, b.n, "", "", 0, o); vu_s(o, "\"}"); }
        free(b.p); return q->rc;
    }
    case HXJ_INSPECT: case HXJ_TEXTS: case HXJ_WRITE: {
        const char *as = lp_text(q, "as");
        if (q->rc) return q->rc;
        if (v) {                                                      /* the inspector needs 10 bytes, a character of the text up to 6 */
            if ((rc = hxj_part(v, q, k == HXJ_INSPECT ? 10 : 64, 0, 0, &t))) return rc;
            if (k == HXJ_INSPECT) vu_f(o, "{\"at\":%llu,", VU_U(t.at));
            rc = hxj_told(q, k, t.p, t.n, t.at, v->size, as, o); free(t.p);
        } else {                                                      /* "as" says how the bytes are shown, so they are given in hexadecimal */
            uint64_t n = 0; const uint8_t *h = mde_given(q, q->x, "hex", &n); WJBuf b = {NULL, 0, 0}; const char *why = h ? hx_hex_get(h, n, &b) : "it is missing, and no file is open";
            rc = q->rc ? q->rc : why ? vu_fail(err, errlen, VU_E_ARG, "hex: %s", why) : VU_OK;
            if (!rc) { if (k == HXJ_INSPECT) vu_s(o, "{\"at\":0,"); rc = hxj_told(q, k, b.p ? b.p : (const uint8_t *)"", b.n, 0, UINT64_MAX, as, o); }
            free(b.p);
        }
        if (!rc && k == HXJ_INSPECT) vu_s(o, "}");
        return rc;
    }
    case HXJ_STATE: hxe_state(v, o); return VU_OK;
    case HXJ_ROWS:
        if (!(e = hxj_enc(q, "ascii", 1)) || (rc = hxj_part(v, q, 4096, 0, 0, &t))) return e ? rc : q->rc;
        vu_f(o, "{\"at\":%llu,\"n\":%llu,\"size\":%llu,", VU_U(t.at), VU_U(t.n), VU_U(v->size)); hx_rows(e, t.p, t.n, o); vu_s(o, ",\"new\":"); hxe_new(v, t.at, t.n, o); vu_s(o, "}"); free(t.p); return VU_OK;
    case HXJ_CHARS: {
        if (!(e = hxj_enc(q, "utf-8", 0))) return q->rc;
        if (!e->get) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a byte means something only together with all before it; 'texts' shows a selection", e->name);
        if ((rc = hxj_part(v, q, 4096, e->back == 'd' ? HX_BACK : 8, 8, &t))) return rc;
        const uint64_t from = hx_start(e, t.p, t.before, t.all, t.at == t.before, &sure);
        WJBuf c = {NULL, 0, 0}; const uint64_t to = hx_chars(e, t.p, from, t.before + t.n, t.all, &c);
        vu_f(o, "{\"at\":%llu,\"n\":%llu,\"sure\":%s,\"aligned\":%s,\"chars\":", VU_U(t.at - t.before + from), VU_U(to - from), sure ? "true" : "false", (t.at - t.before + from) % e->unit ? "false" : "true"); wjb_put(o, c.p, c.n); vu_s(o, "}"); free(c.p); free(t.p); return VU_OK;
    }
    case HXJ_SHOW: {
        const int64_t row = lp_in(q, q->x, "row", 16, 8, 32); const int colour = lp_flag(q, "colour"); WJBuf c = {NULL, 0, 0}; int digits = 8;
        if (!q->rc && row != 8 && row != 16 && row != 32) lp_bad(q, "row", "8, 16 or 32");
        if (!(e = hxj_enc(q, "ascii", 1)) || (rc = hxj_part(v, q, 256, 0, 0, &t))) return e ? rc : q->rc;
        while (digits < 16 && v->size >> (4 * digits)) digits++;
        hx_show(e, t.p, t.n, t.at, (uint32_t)row, digits, colour, &c); free(t.p); vu_s(o, "{\"text\":"); wj_quote(c.p ? c.p : (const uint8_t *)"", c.n, 0, o); vu_s(o, "}"); free(c.p); return VU_OK;
    }
    case HXJ_FIND: return hxj_find(v, q, o);
    case HXJ_SUM: return hxj_sum(v, q, o);
    case HXJ_ENTROPY: return hxj_entropy(v, q, o);
    case HXJ_CHECK: return hxe_check(v, o, err, errlen);
    case HXJ_UNDO: case HXJ_REDO: {
        uint64_t at = 0, n = 0;
        if ((rc = hxe_may(v, err, errlen))) return rc;
        if (!hxe_back(v, k == HXJ_REDO, &at, &n)) return vu_fail(err, errlen, VU_E_NOTFOUND, k == HXJ_REDO ? "nothing was taken back" : "there is nothing to take back");
        vu_f(o, "{\"at\":%llu,\"n\":%llu}", VU_U(at), VU_U(n)); return VU_OK;
    }
    default: if (!(rc = k == HXJ_SAVE ? hxe_save(v, q) : hxe_change(v, q))) hxe_state(v, o); return rc;
    }
}
int vcol_bytes(VcolBytes *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!out || !ask) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const struct { const char *name, *with; } job[HXJ_ALL] = {{"views", " do "}, {"make", " do hex text as value type "}, {"inspect", " do at hex "}, {"texts", " do at length as hex "}, {"write", " do at length as hex "}, {"state", " do "}, {"rows", " do at length as "}, {"chars", " do at length as "},
        {"show", " do at length as row colour "}, {"find", " do at back most pattern hex text as value type "}, {"sum", " do at length most again "}, {"entropy", " do at length most again "}, {"change", " do changes insert typed "}, {"undo", " do "}, {"redo", " do "}, {"check", " do "}, {"save", " do path backup replace links anyway "}};
    LpOpt q; const uint64_t had = out->n; int k = 0, rc = lp_open(&q, ask, n, " do hex text as value type at length row colour back most pattern again changes insert typed path backup replace links anyway ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        while (what && k < HXJ_ALL && strcmp(what, job[k].name)) k++;
        if (!what || k == HXJ_ALL) rc = lp_bad(&q, "do", "views, make, inspect, texts, write, state, rows, chars, show, find, sum, entropy, change, undo, redo, check or save");
        else if (!(rc = lp_known(&q, q.x, job[k].with))) {
            if (k >= HXJ_STATE && !v) rc = vu_fail(err, errlen, VU_E_ARG, "%s: no file is open", what);
            else if (k >= HXJ_INSPECT && k <= HXJ_WRITE && (v ? lp_get(&q, q.x, "hex") != NULL : lp_get(&q, q.x, "at") || lp_get(&q, q.x, "length"))) rc = vu_fail(err, errlen, VU_E_ARG, v ? "%s: bytes and an open file; one of them" : "%s: a place, but no file is open", what);
            else rc = hxj_run(v, &q, k, out);
        }
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
