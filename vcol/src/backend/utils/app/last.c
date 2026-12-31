/* last.c: what was open the last time (app.proto, Last). The page cannot keep it itself: cookies are read by every program on 127.0.0.1, and other storage belongs to a port, which is another one each time.
 * It lies among the state of this account, closed to all others: app-last/HASH.json, one file for the same folders and the same user of the service. Only names stand in it, no value of a table and no text of a
 * command. What it says is the page's own, and gives no right to anything: the page asks for each file as for any other. */
#define WAP_LAST_MOST (32u << 10)
static char *wap_last_path(const WapConn *c, int make) {
    const Wap *a = c->a; char *d, *p, e[300], name[80]; uint8_t h[32]; WJBuf b = {NULL, 0, 0};
    if (vos_dir(VOS_STATE, make, &d, e, sizeof e)) return NULL;
    p = vu_path(d, "app-last"); free(d); if (make && v9_mkdir_own(p) && errno != EEXIST) { free(p); return NULL; }
    if (a->desk) wjb_put(&b, "desk", 5);                               /* its folders are others every time (desk.c) */
    else for (uint32_t k = 0; k < a->nfolder; k++) wjb_put(&b, a->folder[k].root, strlen(a->folder[k].root) + 1);
    if (a->o->users) { const int m = snprintf(name, sizeof name, "user %lld", (long long)c->user); wjb_put(&b, name, (size_t)m); }
    SHA256(b.p, (size_t)b.n, h); free(b.p);
    for (int k = 0; k < 16; k++) sprintf(name + 2 * k, "%02x", h[k]);
    strcpy(name + 32, ".json"); d = vu_path(p, name); free(p); return d;
}
/* The desktop program (desk.c): its folders have other numbers when one is gone. So behind the text of the page stands a line for each folder with its path, and on reading the page gets "now" as well: where each
 * number is now, -1: not there any more. b has room for one more byte */
static void wap_last_now(const Wap *a, char *b, size_t n, WJBuf *out) {
    char *q = (char *)memchr(b, '\n', n), t[24]; const uint32_t have = __atomic_load_n(&a->nfolder, __ATOMIC_ACQUIRE); b[n] = 0;
    if (!q || q == b || q[-1] != '}' || q - b < 3) return;
    wjb_put(out, b, (uint64_t)(q - 1 - b)); wjb_put(out, ",\"now\":[", 8); int first = 1;
    for (char *p = q + 1, *e; *p && (e = strchr(p, '\n')); p = e + 1) {
        long at = -1; *e = 0; for (uint32_t k = 0; at < 0 && k < have; k++) if (!strcmp(a->folder[k].root, p)) at = (long)k;
        const int m = snprintf(t, sizeof t, "%s%ld", first ? "" : ",", at); wjb_put(out, t, (uint64_t)m); first = 0;
    }
    wjb_put(out, "]}", 2);
}
static int wap_last(WapConn *c, PbIn r, WJBuf *out, char *err, size_t errlen) {
    char *text = NULL, *p; int have = 0, rc = VU_OK;
    while (pb_next(&r)) if (r.f == 1) { free(text); have = 1; text = wap_text(&r); }
    if (r.bad || (have && !text)) { free(text); return vu_fail(err, errlen, VU_E_ARG, "a broken question"); }
    if (have && strlen(text) > WAP_LAST_MOST) { free(text); return vu_fail(err, errlen, VU_E_LIMIT, "too much was open to keep it for the next time"); }
    if (!(p = wap_last_path(c, have))) { free(text); return have ? vu_fail(err, errlen, VU_E_IO, "there is no place to keep what is open") : VU_OK; }
    if (have) {                                                       /* first beside it: whoever reads finds the old or the new one, never a half */
        WJBuf w = {NULL, 0, 0}; wjb_put(&w, text, strlen(text));
        if (c->a->desk && !strchr(text, '\n')) { wjb_put(&w, "\n", 1); for (uint32_t k = 0; k < c->a->nfolder; k++) { const char *f = c->a->folder[k].root; if (!strchr(f, '\n')) wjb_put(&w, f, strlen(f)); wjb_put(&w, "\n", 1); } }
        char *t = tmp_name(p, "last"); const int fd = t ? v9_open(t, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600) : -1; int bad = fd < 0 || wall(fd, w.p, w.n, 0);
        if (fd >= 0) v9_close_fd(fd);
        if (!bad) bad = v9_rename_replace(t, p) != 0;
        if (bad && t) v9_unlink(t);
        if (bad) rc = vu_fail(err, errlen, VU_E_IO, "what is open could not be kept for the next time");
        free(t); free(w.p);
    } else {
        FILE *f = v9_fopen(p, "rb"); const size_t most = c->a->desk ? WAP_LAST_MOST + (4u << 20) : WAP_LAST_MOST; char *b = f ? (char *)edit_xmalloc(most + 2) : NULL; const size_t n = f ? fread(b, 1, most + 1, f) : 0;
        if (f) fclose(f);
        if (n && n <= most && vk()->utf8((const uint8_t *)b, n)) { if (c->a->desk) wap_last_now(c->a, b, n, out); else wjb_put(out, b, n); }
        free(b);
    }
    free(p); free(text); return rc;
}
