/* viewer.c: what is shown of a text. Part of vcol.c, through ../text.c */

static void vtx_ends_of(VcolText *v, const uint8_t *p, uint64_t n) {      /* from the beginning of the file: what most lines have */
    uint64_t kind[3] = {0, 0, 0}, tab = 0, blank = 0; const uint32_t u = v->unit; int first = 1;
    for (uint64_t k = 0; k + u <= n; k += u) {
        const int end = vtx_end_at(v, p + k, n - k);
        if (first && u == 1) { tab += p[k] == '\t'; blank += p[k] == ' ' && k + 1 < n && p[k + 1] == ' '; }
        if (end) { if (!memcmp(p + k, v->cr, u)) kind[2]++; else if (k >= u && !memcmp(p + k - u, v->cr, u)) kind[1]++; else kind[0]++; }
        first = end;
    }
    v->ends = kind[1] > kind[0] && kind[1] >= kind[2] ? 1 : kind[2] > kind[0] ? 2 : 0; v->tabs = tab > blank;
}
/* the encoding, and everything that follows from it. as NULL: it is found. Not for a file that is no text, unless as is given or the file is new */
static int vtx_begin(VcolText *v, const char *as, char *err, size_t errlen) {
    const uint64_t n = v->b->size < 1u << 20 ? v->b->size : 1u << 20; uint8_t *p = (uint8_t *)edit_xmalloc((size_t)n + 1); uint32_t mark = 0; HxGuess g; int rc = hxe_read(v->b, 0, p, n, err, errlen);
    if (!rc) {
        const char *says = hx_mark(p, n, &mark); hx_guess(p, n, n == v->b->size, &g);
        if (!as && !g.text) rc = vu_fail(err, errlen, VU_E_DATA, "%s: this is no text. The hex view shows what is in it", v->b->path);
        else if (!as && v->b->own) rc = vu_fail(err, errlen, VU_E_DATA, "%s: this is a file of Vcol, no text", v->b->path);
        if (!rc) {
            v->g = g; v->asked = as != NULL; v->e = hx_enc_find(as ? as : g.as); v->mark = says && !strcmp(says, v->e->name) ? mark : 0; v->unit = v->e->unit;
            memset(v->nl, 0, 4); memset(v->cr, 0, 4); v->e->put('\n', v->nl); v->e->put('\r', v->cr);
            if (!strncmp(v->e->name, "ebcdic", 6)) { uint64_t nel = 0, lf = 0; for (uint64_t k = 0; k < n; k++) { nel += p[k] == 0x15; lf += p[k] == 0x25; } if (nel > lf || !lf) v->nl[0] = 0x15; }      /* there a line mostly ends with NEL */
            vtx_ends_of(v, p + v->mark, n - v->mark); v->nm = 0; vtx_push(v, v->mark, 0); v->last.line = 0;
        }
    }
    free(p); return rc;
}
static int vtx_all(const VcolText *v) { return v->m[v->nm - 1].at >= v->b->size; }
static void vtx_counted(const VcolText *v, WJBuf *o) { vu_f(o, "\"lines\":%llu,\"all\":%s", VU_U(v->m[v->nm - 1].ends + 1), vtx_all(v) ? "true" : "false"); }
static void vtx_state(VcolText *v, WJBuf *o) {                        /* without the brackets around it */
    static const char *const end[] = {"lf", "crlf", "cr"}; VcolBytes *b = v->b; V9Stat st; int outside = !b->fresh; const int changed = b->saved != (int64_t)b->done; const int64_t now = (int64_t)sys_mono_ms();
    if (!b->fresh && !v9_stat(b->path, &st)) { const MdeFile f = mde_file(&st); outside = mde_other(&f, &b->file); }
    vu_s(o, "\"path\":"); wj_quote((const uint8_t *)b->path, strlen(b->path), 0, o);
    vu_f(o, ",\"size\":%llu,\"as\":", VU_U(b->size)); vu_q(o, v->e->name); vu_f(o, ",\"sure\":%s,\"also\":[", v->asked || v->g.sure ? "true" : "false");
    for (uint32_t k = 0, any = 0; !v->asked && k < v->g.nalso; k++) { vu_s(o, any++ ? "," : ""); vu_q(o, v->g.also[k]); }
    vu_f(o, "],\"mark\":%s,\"ends\":\"%s\",\"tabs\":%s,", v->mark ? "true" : "false", end[v->ends], v->tabs ? "true" : "false"); vtx_counted(v, o);
    vu_f(o, ",\"change\":%s,\"own\":%s,\"changed\":%s,\"undo\":%s,\"redo\":%s,\"outside\":%s,\"new\":%s", b->change && !b->own ? "true" : "false", b->own ? "true" : "false", changed ? "true" : "false", b->done ? "true" : "false", b->done < b->nstep ? "true" : "false", outside ? "true" : "false", b->fresh ? "true" : "false");
    vu_f(o, ",\"since_ms\":%lld,\"open_ms\":%lld", (long long)(changed && v->last_ms ? now - v->last_ms : 0), (long long)(changed && v->first_ms ? now - v->first_ms : 0));
}
/* the next line. *at: where it begins, then where the next one does. *over 1: there is none behind it */
static int vtx_row(VcolText *v, uint64_t line, uint64_t *at, uint64_t col, uint64_t wide, WJBuf *t, uint32_t *wrong, int *more, int *over, char *err, size_t errlen) {
    VtxPos p = {line, 0, *at}; int rc, end = 0; uint64_t got = 0, where = v->b->size;
    t->n = 0; *wrong = 0; *more = 0;
    if (col && (rc = vtx_walk(v, &p, col, UINT64_MAX, NULL, NULL, &end, err, errlen))) return rc;
    if (!end) { if ((rc = vtx_walk(v, &p, p.col + wide, UINT64_MAX, t, wrong, &end, err, errlen))) return rc; if (!end) { int here; if ((rc = vtx_walk(v, &p, p.col + 1, UINT64_MAX, NULL, NULL, &here, err, errlen))) return rc; *more = !here; } }
    if ((rc = vtx_count(v, p.at, v->b->size, 1, &where, &got, err, errlen))) return rc;
    *over = !got; *at = where; return VU_OK;
}
static int vtx_lines(VcolText *v, LpOpt *q, WJBuf *o) {
    const uint64_t line = (uint64_t)lp_in(q, q->x, "line", 1, 1, INT64_MAX), count = (uint64_t)lp_in(q, q->x, "count", 50, 1, 100000), col = (uint64_t)lp_in(q, q->x, "col", 0, 0, INT64_MAX / 2), wide = (uint64_t)lp_in(q, q->x, "wide", 4000, 1, 1 << 20);
    uint64_t at = 0; int rc = q->rc ? q->rc : vtx_line_at(v, line, &at, q->err, q->errlen), over = 0; WJBuf t = {NULL, 0, 0}, w = {NULL, 0, 0};
    for (uint64_t k = 0; k < count && !rc && !over && w.n < VTX_SHOWN; k++) {
        uint32_t wrong; int more;
        if ((rc = vtx_row(v, line + k, &at, col, wide, &t, &wrong, &more, &over, q->err, q->errlen))) break;
        vu_s(&w, k ? ",{\"text\":" : "{\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, &w); if (more) vu_s(&w, ",\"more\":true"); if (wrong) vu_f(&w, ",\"wrong\":%u", wrong); vu_s(&w, "}");
    }
    if (!rc) { vu_f(o, "{\"line\":%llu,\"rows\":[", VU_U(line)); if (w.n) wjb_put(o, w.p, w.n); vu_s(o, "],"); vtx_counted(v, o); vu_s(o, "}"); }
    free(t.p); free(w.p); return rc;
}
static int vtx_show(VcolText *v, LpOpt *q, WJBuf *o) {
    const uint64_t line = (uint64_t)lp_in(q, q->x, "line", 1, 1, INT64_MAX), count = (uint64_t)lp_in(q, q->x, "count", 50, 1, 100000), wide = (uint64_t)lp_in(q, q->x, "wide", 4000, 1, 1 << 20); const int colour = lp_flag(q, "colour");
    uint64_t at = 0; int rc = q->rc ? q->rc : vtx_line_at(v, line, &at, q->err, q->errlen), over = 0, digits = 1; WJBuf t = {NULL, 0, 0}, w = {NULL, 0, 0};
    for (uint64_t k = line + count - 1; k > 9; k /= 10) digits++;
    for (uint64_t k = 0; k < count && !rc && !over && w.n < VTX_SHOWN; k++) {
        uint32_t wrong; int more; uint64_t place = 0;
        if ((rc = vtx_row(v, line + k, &at, 0, wide, &t, &wrong, &more, &over, q->err, q->errlen))) break;
        vu_f(&w, colour ? "\x1b[2m%*llu\x1b[0m " : "%*llu ", digits, VU_U(line + k));
        for (uint64_t i = 0; i < t.n;) {
            uint32_t c = 0; i += mdv_cp(t.p + i, t.n - i, &c);
            if (c == '\t') { do vu_s(&w, " "); while (++place % 4); }
            else if (c < 32 || c == 127) { const char s[3] = {'^', (char)(c ^ 64), 0}; vu_s(&w, s); place += 2; }
            else if ((c >= 128 && c < 160) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069)) { vu_f(&w, "<%04X>", c); place += 6; }      /* signs that turn the direction could show another text than there is */
            else { mdv_put(&w, c); place += (uint64_t)mdv_cols(c); }
        }
        vu_s(&w, more ? " ..\n" : "\n");
    }
    if (!rc) { vu_s(o, "{\"text\":"); wj_quote(w.p ? w.p : (const uint8_t *)"", w.n, 0, o); vu_s(o, "}"); }
    free(t.p); free(w.p); return rc;
}
/* bytes a..z, both the beginnings of characters, as UTF-8 with LF: into o, or only counted */
typedef struct { uint64_t chars, words, lines; } VtxSum;
static int vtx_slice(VcolText *v, uint64_t a, uint64_t z, WJBuf *o, VtxSum *s, char *err, size_t errlen) {
    uint8_t *b = (uint8_t *)edit_xmalloc(VTX_STEP + 8); int rc = VU_OK, in = 0;
    while (a < z) {
        const uint64_t l = z - a < VTX_STEP ? z - a : VTX_STEP, rest = v->b->size - a - l, all = l + (rest < 8 ? rest : 8); uint64_t k = 0;
        if ((rc = hxe_read(v->b, a, b, all, err, errlen))) break;
        while (k < l) {
            const int end = vtx_end_at(v, b + k, all - k); HxChar c = hx_next(v->e, b + k, all - k); const int half = !end && all - k >= v->unit && !memcmp(b + k, v->cr, v->unit);      /* the \r of a \r\n */
            if (half) { k += v->unit; continue; }
            if (end) { c.cp = '\n'; c.cp2 = 0; c.n = v->unit; }
            if (o) { mdv_put(o, c.cp); if (c.cp2) mdv_put(o, c.cp2); }
            if (s) { const int blank = mdv_wspace(c.cp); s->chars++; s->lines += (uint64_t)end; s->words += !blank && !in; in = !blank; }
            k += c.n;
        }
        a += k;
    }
    free(b); return rc;
}
