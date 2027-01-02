/* pc.c: the command vcol pc: the drives of this computer (utils/pc/pc.h). cmd/cmd.c includes it behind settings.c. Only copy changes something */
static const char c_pc_help[] =
    "Vcol asks the system and reads no drive by itself: every drive works that this computer can open.\n\n"
    "  vcol pc drives                      drives and known folders, with file system, size and what is free\n"
    "  vcol pc ls Documents                what is in a folder; -a: hidden names too, -l: everything about each\n"
    "  vcol pc ls --sort size ~/data       the largest first (name, size, time)\n"
    "  vcol pc info report.pdf             everything the system knows about it\n"
    "  vcol pc size ~/data --deep          how much is in a folder, and in each folder directly below it\n"
    "  vcol pc copy ~/papers /mnt/stick     copies a folder; each file is read again and compared\n"
    "  vcol pc copy --plan ~/papers E:/     only says what would happen, and writes nothing\n"
    "  vcol pc copy a.pdf b.pdf office.vcol --inside /papers      into an archive or a file system\n"
    "  vcol pc copy --from office.vcol /papers ~/back             and out of it\n\n"
    "What is there already stays as it is: --there both (a number is added), replace, or newer says otherwise.\n"
    "Links are named and not followed. size does not go into another drive that begins inside of a folder.";

/* one answer of vcol_pc, read. x: the object. free(*q) and wj_free */
static int c_pc_ask(WJBuf *q, WJBuf *out, WJDoc *j, int64_t *x) {
    char err[1000] = ""; out->n = 0; wj_init(j); const int rc = vcol_pc((const char *)q->p, q->n, out, err, sizeof err); if (rc) return c_say(rc, "%s", err);
    *x = wj_parse(j, out->p, out->n); return *x < 0 ? c_say(VU_E_OTHER, "the answer cannot be read") : CX_OK;
}
typedef struct { char *name, *kind, *may, *link; uint64_t size; int64_t mtime; int cloud; } CPcName;
static int c_pc_by;
static int c_pc_cmp(const void *a, const void *b) {
    const CPcName *x = (const CPcName *)a, *y = (const CPcName *)b; const int64_t p = c_pc_by == 1 ? (int64_t)x->size : x->mtime, q = c_pc_by == 1 ? (int64_t)y->size : y->mtime; return p != q ? p > q ? -1 : 1 : strcmp(x->name, y->name);
}
static int64_t c_pc_int(const WJDoc *j, int64_t o, const char *key) { const int64_t v = c_member(j, o, key); return v >= 0 && j->node[v].t == WJ_INT ? j->node[v].v.i : 0; }
static int c_pc_ls(const CArgs *a, const char *path) {
    static const char *const keys[] = {"name", "size", "changed", "kind", "may", "cloud", "link"}; const char *by = c_opt(a, "sort"); const int all = c_has(a, "long"), hidden = c_has(a, "all"); COut o; char *next = NULL, s[40]; CPcName *l = NULL; size_t n = 0, cap = 0; int rc = CX_OK;
    if (by && strcmp(by, "name") && strcmp(by, "size") && strcmp(by, "time")) return c_usage("--sort name, size or time");
    for (int first = 1; first || next; first = 0) {
        WJBuf q = {NULL, 0, 0}, b = {NULL, 0, 0}; WJDoc j; int64_t x = -1; c_put(&q, "{\"do\":\"list\",\"most\":5000,\"path\":"); wj_quote((const uint8_t *)path, strlen(path), 0, &q); if (hidden) c_put(&q, ",\"hidden\":true"); if (next) { c_put(&q, ",\"next\":"); wj_quote((const uint8_t *)next, strlen(next), 0, &q); } c_put(&q, "}");
        free(next); next = NULL; rc = c_pc_ask(&q, &b, &j, &x); const int64_t e = rc ? -1 : c_member(&j, x, "entries"); uint64_t at = (uint64_t)e + 1;
        for (uint64_t k = 0; e >= 0 && k < j.node[e].n; k++, at = wj_next(&j, at)) {
            if (n == cap) { CPcName *m = (CPcName *)realloc(l, (cap = cap ? 2 * cap : 1024) * sizeof *l); if (!m) abort(); l = m; }
            CPcName *t = &l[n++]; t->name = c_member_text(&j, (int64_t)at, "shown"); if (!t->name) t->name = c_member_text(&j, (int64_t)at, "name");
            t->kind = c_member_text(&j, (int64_t)at, "kind"); t->may = c_member_text(&j, (int64_t)at, "may"); t->link = c_member_text(&j, (int64_t)at, "link"); t->size = (uint64_t)c_pc_int(&j, (int64_t)at, "size"); t->mtime = c_pc_int(&j, (int64_t)at, "mtime_ms"); const int64_t c = c_member(&j, (int64_t)at, "cloud"); t->cloud = c >= 0 && j.node[c].t == WJ_TRUE;
        }
        if (!rc) next = c_member_text(&j, x, "next");
        wj_free(&j); free(q.p); free(b.p); if (rc) break;
    }
    if (!rc) {
        if (by && *by != 'n' && n) { c_pc_by = *by == 's' ? 1 : 2; qsort(l, n, sizeof *l, c_pc_cmp); }
        c_out_open(&o, c_form(a), all ? 7 : 4, keys);
        for (size_t k = 0; k < n; k++) {
            const CPcName *t = &l[k]; c_out(&o, CT_TEXT, t->name, strlen(t->name)); if (strcmp(t->kind, "file")) c_out(&o, CT_NULL, NULL, 0); else if (o.form == CP_TABLE) { c_size(t->size, s); c_out(&o, CT_TEXT, s, strlen(s)); } else c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)t->size);
            c_when(t->mtime, s); c_out(&o, CT_TEXT, s, strlen(s)); c_out(&o, CT_TEXT, t->kind, strlen(t->kind));
            if (all) { c_out(&o, CT_TEXT, t->may, strlen(t->may)); c_outf(&o, CT_BOOL, "%s", t->cloud ? "true" : "false"); if (t->link) c_out(&o, CT_TEXT, t->link, strlen(t->link)); else c_out(&o, CT_NULL, NULL, 0); }
        }
        c_out_close(&o);
    }
    for (size_t k = 0; k < n; k++) { free(l[k].name); free(l[k].kind); free(l[k].may); free(l[k].link); }
    free(l); free(next); return rc;
}
static int c_pc_copy(const CArgs *a) {
    const char *there = c_opt(a, "there"), *in = c_opt(a, "inside"), *from = c_opt(a, "from"); const int plan = c_has(a, "plan"); WJBuf q = {NULL, 0, 0}, b = {NULL, 0, 0}; WJDoc j; int64_t x = -1; char s[40]; if (a->n < 3) return c_usage("pc copy WHAT... WHERE");
    c_put(&q, plan ? "{\"do\":\"plan\",\"names\":[" : "{\"do\":\"copy\",\"names\":["); for (uint32_t k = 1; k + 1 < a->n; k++) { if (k > 1) c_put(&q, ","); wj_quote((const uint8_t *)a->pos[k], strlen(a->pos[k]), 0, &q); }
    c_put(&q, "],\"to\":"); wj_quote((const uint8_t *)a->pos[a->n - 1], strlen(a->pos[a->n - 1]), 0, &q);
    const char *const key[] = {"there", "inside", "from"}, *const v[] = {there, in, from}; for (int k = 0; k < 3; k++) if (v[k]) { c_put(&q, ",\""); c_put(&q, key[k]); c_put(&q, "\":"); wj_quote((const uint8_t *)v[k], strlen(v[k]), 0, &q); }
    c_put(&q, c_has(a, "no-compare") ? ",\"compare\":false}" : "}"); int rc = c_pc_ask(&q, &b, &j, &x);
    if (!rc) {
        if (c_form(a) == CP_JSON) { fwrite(b.p, 1, (size_t)b.n, c_file ? c_file : stdout); fputc('\n', c_file ? c_file : stdout); }
        else {
            FILE *o = c_file ? c_file : stdout; c_size((uint64_t)c_pc_int(&j, x, "bytes"), s); const long long files = (long long)c_pc_int(&j, x, "files"), left = (long long)c_pc_int(&j, x, "left");
            if (plan) { fprintf(o, "%lld files and %lld folders, %s", files, (long long)c_pc_int(&j, x, "folders"), s); c_size((uint64_t)c_pc_int(&j, x, "room"), s); fprintf(o, "; %s are free\n", s); } else fprintf(o, "%lld files copied, %s; %lld compared\n", files, s, (long long)c_pc_int(&j, x, "compared"));
            if (left) fprintf(o, "%lld stay as they are\n", left);
            static const char *const list[] = {"cannot", "notes"}, *const say[] = {"why", "error"}, *const more[] = {"cannot_more", "notes_more"};
            for (int z = 0; z < 2; z++) { const int64_t l = c_member(&j, x, list[z]); uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; l >= 0 && k < j.node[l].n; k++, at = wj_next(&j, at)) { char *p = c_member_text(&j, (int64_t)at, z ? "path" : "name"), *w = c_member_text(&j, (int64_t)at, say[z]); fprintf(o, "  not copied: %s: %s\n", p ? p : "", w ? w : ""); free(p); free(w); } if (c_pc_int(&j, x, more[z])) fprintf(o, "  and %lld more\n", (long long)c_pc_int(&j, x, more[z])); }
            if (plan) { const int64_t l = c_member(&j, x, "lost"); uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; l >= 0 && k < j.node[l].n; k++, at = wj_next(&j, at)) { const WJNode *w = &j.node[at]; if (w->t == WJ_STR) { WJBuf t = {NULL, 0, 0}; wj_dump(&j, at, 0, &t); fprintf(o, "  does not go along: %.*s\n", (int)t.n - 2, (const char *)t.p + 1); free(t.p); } } }
        }
        const int64_t l = c_member(&j, x, "notes"); if (l >= 0 && j.node[l].n) rc = CX_FAIL;
    }
    wj_free(&j); free(q.p); free(b.p); return rc;
}
static int c_pc(CArgs *a) {
    const char *what = a->pos[0], *path = a->n > 1 ? a->pos[1] : "."; WJBuf q = {NULL, 0, 0}, b = {NULL, 0, 0}; WJDoc j; int64_t x = -1; COut o; char s[40]; int rc; const int size = !strcmp(what, "size"), drives = !strcmp(what, "drives"), deep = size && c_has(a, "deep");
    if (!strcmp(what, "copy")) return c_pc_copy(a);
    if (a->n > 2) return c_usage("one PATH at a time");
    if (!strcmp(what, "ls")) return c_pc_ls(a, path);
    if (!size && !drives && strcmp(what, "info")) return c_usage("pc drives, ls, info, size or copy");
    if (drives ? a->n > 1 : !size && a->n < 2) return c_usage(drives ? "pc drives" : "pc info PATH");
    c_put(&q, "{\"do\":"); wj_quote((const uint8_t *)what, strlen(what), 0, &q); if (!drives) { c_put(&q, ",\"path\":"); wj_quote((const uint8_t *)path, strlen(path), 0, &q); } if (deep) c_put(&q, ",\"deep\":true"); c_put(&q, "}");
    if (!(rc = c_pc_ask(&q, &b, &j, &x))) {
        const int64_t l = drives ? c_member(&j, x, "places") : deep ? c_member(&j, x, "in") : -1;
        if (drives && l >= 0) {
            static const char *const keys[] = {"name", "kind", "system", "label", "size", "free", "state", "path"}; c_out_open(&o, c_form(a), 8, keys); uint64_t e = (uint64_t)l + 1;
            for (uint64_t k = 0; k < j.node[l].n; k++, e = wj_next(&j, e)) for (int z = 0; z < 8; z++) { if ((z == 4 || z == 5) && o.form == CP_TABLE) { const uint64_t v = (uint64_t)c_pc_int(&j, (int64_t)e, keys[z]); c_size(v, s); c_out(&o, CT_TEXT, s, v ? strlen(s) : 0); } else c_out_node(&o, &j, c_member(&j, (int64_t)e, keys[z])); }
            c_out_close(&o);
        } else if (deep && l >= 0) {
            static const char *const keys[] = {"name", "files", "bytes"}; c_out_open(&o, c_form(a), 3, keys); uint64_t e = (uint64_t)l + 1;
            for (uint64_t k = 0; k <= j.node[l].n; k++) { const int64_t at = k ? (int64_t)e : x; const uint64_t v = (uint64_t)c_pc_int(&j, at, "bytes"); if (k) c_out_node(&o, &j, c_member(&j, at, "name")); else c_out(&o, CT_TEXT, ".", 1); c_out_node(&o, &j, c_member(&j, at, "files")); if (o.form == CP_TABLE) { c_size(v, s); c_out(&o, CT_TEXT, s, strlen(s)); } else c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)v); if (k) e = wj_next(&j, e); }
            c_out_close(&o);
        } else if (c_form(a) == CP_JSON) { fwrite(b.p, 1, (size_t)b.n, c_file ? c_file : stdout); fputc('\n', c_file ? c_file : stdout); }
        else {
            static const char *const keys[] = {"what", "value"}; c_out_open(&o, c_form(a), 2, keys); uint64_t at = (uint64_t)x + 1;
            for (uint64_t k = 0; k + 1 < j.node[x].n; k += 2) {
                const uint64_t v = wj_next(&j, at); WJBuf t = {NULL, 0, 0}; wj_dump(&j, at, 0, &t); const char *key = (const char *)t.p + 1; size_t m = t.n - 2; const int ms = m > 3 && !memcmp(key + m - 3, "_ms", 3); c_out(&o, CT_TEXT, key, m - (ms ? 3 : 0));
                if (ms && j.node[v].t == WJ_INT) { c_when(j.node[v].v.i, s); c_out(&o, CT_TEXT, s, j.node[v].v.i ? strlen(s) : 0); } else c_out_node(&o, &j, (int64_t)v);
                free(t.p); at = wj_next(&j, v);
            }
            c_out_close(&o);
        }
        if (size) { const uint64_t no = (uint64_t)c_pc_int(&j, x, "not_read"), other = (uint64_t)c_pc_int(&j, x, "elsewhere"); if (no) c_note("%llu folders or files could not be read and are missing in this", (unsigned long long)no); if (other) c_note("%llu folders are other drives and are not counted", (unsigned long long)other); }
    }
    wj_free(&j); free(q.p); free(b.p); return rc;
}
