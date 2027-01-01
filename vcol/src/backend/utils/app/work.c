/* work.c: long work for the pages of `vcol app`: files into tables, tables and answers of queries into files, copies, checks. app.c includes it. It runs in a thread of its own for each open file, with a
 * handle of its own, so neither reading nor changing waits for it; one work after the other. What is to be read comes as pieces from the page (Take, Part), which has it from the person who chose the file:
 * no path is ever taken from there, only names, for the files of a folder. What is written goes into one of the folders of the service and appears under its name when it is whole. Stopped or failed: nothing has changed.
 * Text files are read in pieces (table/pieces.c) and their rows added piece by piece in one transaction, so their size is only a matter of the disk; a sheet of Excel is read whole. */

#define WAP_PIECES 100000                                             /* files of one folder that comes in */
#define WAP_MEM (4ull << 30)                                          /* for the answer of one query that is written to a file */
typedef struct { WapLane *l; WapWork *w; uint64_t at; const char *phase; int hush; const volatile int *stop; } WapTell;      /* stop: end it. hush: the engine counts something else right now */
static int wap_far_work(WapLane *l, const WapJob *job, WapTell *t, WapTake *k, const char *what, const char *json, const char *rel, uint64_t folder, WJBuf *out, WJBuf *faults, char *err, size_t errlen);

/* ---- the list of work */
static void wap_work_free(WapWork *w) { pthread_mutex_destroy(&w->mu); free(w->note); free(w->text); free(w->out.p); free(w->faults.p); free(w->o.p); free(w); }
static void wap_work_drop(Wap *a, WapWork *w) {
    pthread_mutex_lock(&a->wm);
    for (WapWork **p = &a->work; *p; p = &(*p)->next) if (*p == w) { *p = w->next; break; }
    pthread_mutex_unlock(&a->wm);
    wap_work_free(w);
}
static WapWork *wap_work_new(WapFile *f, uint64_t id, PbIn r) {
    WapWork *w = (WapWork *)edit_xcalloc(sizeof *w); Wap *a = f->a; char *what = NULL; int there = 0;
    while (pb_next(&r)) { if (r.f == 2) { free(what); what = wap_text(&r); } else if (r.f == 7 && r.v <= 4096) { free(w->note); w->note = wap_text(&r); } else if (r.f == 5) there = r.v != 0; }
    pthread_mutex_init(&w->mu, NULL); w->c = f->c; w->id = id; w->f = f; w->phase = ""; w->brief = !what || !strcmp(what, "look") || !strcmp(what, "leave") || (*f->who && ((!there && (!strcmp(what, "export") || !strcmp(what, "backup"))) || !strcmp(what, "verify"))); free(what);      /* over the network files go to who asked, and to nobody else */
    memcpy(w->who, f->who, sizeof w->who); w->user = f->user;
    pthread_mutex_lock(&a->wm);
    w->no = ++a->works; WapWork **p = &a->work; while (*p) p = &(*p)->next;
    *p = w;
    pthread_mutex_unlock(&a->wm);
    return w;
}
/* with w->mu. 1: it has been heard */
static int wap_work_tell(WapWork *w) {
    WapConn *c = w->c; if (!c) return 0;
    if (w->state == 2) return !(w->rc < 0 ? wap_fail_for(c, &w->o, w->id, w->rc, w->text, &w->faults) : wap_done(c, &w->o, w->id, w->rc, &w->out));
    if (!*w->phase) return 0;
    wap_new(&w->o, w->id); const uint64_t at = pb_open(&w->o, 20); pb_str(&w->o, 1, w->phase); if (w->done) pb_num(&w->o, 2, w->done); if (w->total) pb_num(&w->o, 3, w->total); pb_shut(&w->o, at);
    (void)wap_out(c, &w->o, 0); return 0;
}
/* its turn has come -> 1: nobody wants it any more. no: it has to end at once */
static int wap_work_begins(WapWork *w, volatile int *stop, int no) {
    pthread_mutex_lock(&w->mu);
    const int off = w->off || no;
    if (!off) { w->state = 1; __atomic_store_n(stop, 0, __ATOMIC_RELEASE); }
    pthread_mutex_unlock(&w->mu); return off;
}
static void wap_work_off(WapWork *w) { w->off = 1; if (w->state == 1) __atomic_store_n(&w->f->lane[2].stop, 1, __ATOMIC_RELEASE); }      /* with w->mu */
static char *wap_work_words(const WapWork *w) {                       /* with w->mu. What the person at the terminal hears when no page does */
    WJDoc j; WJBuf t = {NULL, 0, 0}; wj_init(&j); const int64_t top = w->note ? wj_parse(&j, (const uint8_t *)w->note, strlen(w->note)) : -1;
    char *name = top >= 0 && j.node[top].t == WJ_OBJ ? vj_dup(&j, ov_get(&j, top, "name")) : NULL;
    vu_s(&t, name && *name ? name : "work"); vu_s(&t, w->rc < 0 ? ": " : ": done"); if (w->rc < 0) vu_s(&t, w->text ? w->text : "failed");
    for (uint64_t k = 0; k < t.n; k++) if (t.p[k] < 32 || t.p[k] == 127 || (t.p[k] == 0xC2 && k + 1 < t.n && t.p[k + 1] < 0xA0)) t.p[k] = '?';      /* nothing that a terminal obeys */
    wjb_put(&t, "", 1); free(name); wj_free(&j); return (char *)t.p;
}
/* it is over. out, faults: taken over; NULL: none */
static void wap_work_over(WapWork *w, int64_t rc, char *text, WJBuf *out, WJBuf *faults) {
    Wap *a = w->f->a; int heard; char *words = NULL;
    wap_mute(a, text);
    if (w->f->note && !w->brief) {
        WJBuf o = {NULL, 0, 0}; pb_num(&o, 1, w->id); const uint64_t at = pb_open(&o, rc < 0 ? 9 : 10);
        if (rc < 0) { pb_int(&o, 1, rc); if (vk()->utf8((const uint8_t *)text, strlen(text))) pb_str(&o, 2, text); } else { if (rc) pb_int(&o, 1, rc); if (out && out->n) pb_raw(&o, 2, out->p, out->n); }
        pb_shut(&o, at); pb_num(&o, 2, 1); wap_note_end(w->f->note, w->id, 0, faults && faults->n, o.p, o.n); free(o.p);
    }
    pthread_mutex_lock(&w->mu);
    w->rc = rc; w->text = vu_dup(text, strlen(text)); if (out) { w->out = *out; memset(out, 0, sizeof *out); } if (faults) { w->faults = *faults; memset(faults, 0, sizeof *faults); }
    w->state = 2; w->f = NULL; w->over_at = sys_mono_ms(); heard = wap_work_tell(w); heard = w->told = (heard && !a->host_side) || w->brief;      /* over the network nobody knows what has arrived: it is kept for a while */
    if (!heard) { w->c = NULL; if (a->o->said) words = wap_work_words(w); }
    pthread_mutex_unlock(&w->mu);                                     /* not heard: whoever follows it now takes it from the list and frees it, so w is not touched any more */
    if (heard) wap_work_drop(a, w); else if (words) a->o->said(a->o->ctx, words);
    free(words);
}
static void wap_work_cancel(WapConn *c, uint64_t id) {
    pthread_mutex_lock(&c->a->wm);
    for (WapWork *w = c->a->work; w && id; w = w->next) { pthread_mutex_lock(&w->mu); if (w->c == c && w->id == id && w->state < 2) wap_work_off(w); pthread_mutex_unlock(&w->mu); }
    pthread_mutex_unlock(&c->a->wm);
}
static void wap_work_let_go(WapConn *c) {                             /* this page has gone */
    pthread_mutex_lock(&c->a->wm);
    for (WapWork *w = c->a->work; w; w = w->next) { pthread_mutex_lock(&w->mu); if (w->c == c) { w->c = NULL; if (w->brief && w->state < 2) wap_work_off(w); } pthread_mutex_unlock(&w->mu); }
    pthread_mutex_unlock(&c->a->wm);
}
static int wap_work_any(Wap *a) {
    int any = 0; pthread_mutex_lock(&a->wm);
    for (WapWork *w = a->work; w && !any; w = w->next) { pthread_mutex_lock(&w->mu); any = !w->c && !w->brief && !w->told; pthread_mutex_unlock(&w->mu); }
    pthread_mutex_unlock(&a->wm); return any;
}
static int wap_works(WapConn *c, WJBuf *o, uint64_t id) {
    wap_new(o, id); const uint64_t all = pb_open(o, 21);
    pthread_mutex_lock(&c->a->wm);
    for (WapWork *w = c->a->work; w; w = w->next) {
        pthread_mutex_lock(&w->mu);
        if (!w->brief && !w->told && w->user == c->user && !strcmp(w->who, c->who)) { const uint64_t at = pb_open(o, 1); pb_num(o, 1, w->no); if (w->note) pb_str(o, 2, w->note); if (w->c) pb_num(o, 3, 1); if (w->state) pb_num(o, 4, (uint64_t)w->state); pb_shut(o, at); }
        pthread_mutex_unlock(&w->mu);
    }
    pthread_mutex_unlock(&c->a->wm);
    pb_shut(o, all); return wap_out(c, o, 1);
}
/* from now on this question gets what the work says */
static int wap_follow(WapConn *c, uint64_t no, uint64_t id, char *err, size_t errlen) {
    int rc = vu_fail(err, errlen, VU_E_NOTFOUND, "this work is not there any more"), heard = 0; WapWork *w;
    pthread_mutex_lock(&c->a->wm);
    for (w = c->a->work; w && (w->no != no || w->brief || w->user != c->user || strcmp(w->who, c->who)); w = w->next) {}
    if (w) {
        pthread_mutex_lock(&w->mu);
        if (w->told) {} else if (w->c) rc = vu_fail(err, errlen, VU_E_BUSY, "another page listens to this work"); else { w->c = c; w->id = id; rc = VU_OK; heard = w->told = wap_work_tell(w) && !c->a->host_side; if (w->state == 2 && !heard) w->c = NULL; }
        pthread_mutex_unlock(&w->mu);
    }
    pthread_mutex_unlock(&c->a->wm);
    if (heard) wap_work_drop(c->a, w);
    return rc;
}

/* ---- files that come in */
static void wap_sweep(const char *dir, int deep) {                    /* only for folders that were made here */
    char **name = NULL; const int64_t n = sys_names(dir, &name);
    for (int64_t k = 0; k < n; k++) { char *p = vu_path(dir, name[k]); V9Stat st; if (!sys_is_link(p) && !v9_stat(p, &st) && V9_ISDIR(st.st_mode)) { if (deep) wap_sweep(p, deep - 1); } else v9_unlink(p); free(p); free(name[k]); }
    free(name); cv_rmdir(dir);
}
static void wap_take_free(WapTake *t) {
    if (t->f) fclose(t->f);
    vu_batch_free(&t->b); w5p_free(t->p);
    if (t->dir) wap_sweep(t->dir, 5);
    for (uint32_t k = 0; k < t->npiece; k++) free(t->piece[k].path);
    free(t->piece); free(t->dir); free(t->path); free(t->as); memset(t, 0, sizeof *t);
}
static WapTake *wap_take_of(WapFile *f, uint64_t no) { for (uint32_t k = 0; k < WAP_TAKES && no; k++) if (f->take[k].no == no) return &f->take[k]; return NULL; }
/* the next file of a take, until one is there that has bytes */
static int wap_take_on(WapTake *t, char *err, size_t errlen) {
    while (!t->f && t->at < t->npiece) {
        const WapPiece *p = &t->piece[t->at++]; int fd;
        if (t->folder) for (char *c = p->path + strlen(t->path) + 1; (c = strchr(c, '/')); c++) { *c = 0; const int bad = v9_mkdir_own(p->path) && errno != EEXIST; *c = '/'; if (bad) return VU_SYS(p->path); }
        if ((fd = v9_open(p->path, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600)) < 0) return VU_SYS(p->path);
        if (!p->size) { v9_close_fd(fd); continue; }
        if (!(t->f = fdopen(fd, "wb"))) { v9_close_fd(fd); return VU_SYS(p->path); }
        t->left = p->size;
    }
    return VU_OK;
}
static int wap_take_name(const char *s) {                             /* of a file in a folder: names with / between them, not too deep */
    int deep = 0;
    for (const char *p = s;; p++) { const char *e = strchr(p, '/'); const size_t n = e ? (size_t)(e - p) : strlen(p); if (!vso_part_ok(p, n) || ++deep > 4) return 0; if (!e) return 1; p = e; }
}
/* beside the database, where there is room. What is written under the name of a protected one would be encrypted, and the programs that read such files do not know of that: then under another name */
static char *wap_take_dir(const char *path) {
    if (!vfi_guarded(path)) return tmp_name(path, "take");
    char *d = vu_dir_of(path), *p = vu_path(d, "vcol"), *t = tmp_name(p, "take"); free(d); free(p); return t;
}
/* a new one -> its number */
static int64_t wap_take(WapFile *f, PbIn r, WJBuf *had, char *err, size_t errlen) {      /* had: {"have"}, the bytes of it that are here from before a break */
    const uint8_t *mark = NULL; char *name = NULL; uint64_t size = 0, sum = 0; int bad = 0; int64_t rc = VU_OK; WapTake *t = NULL; WapPiece *piece = NULL; uint32_t n = 0, room = 0;
    while (pb_next(&r)) {
        if (r.f == 2) { free(name); bad |= !(name = wap_text(&r)); } else if (r.f == 3) size = r.v; else if (r.f == 5 && r.w == 2 && r.v == 16 && *f->who) mark = r.s;
        else if (r.f == 4 && r.w == 2) {
            PbIn q = pb_in(r.s, r.v); WapPiece x = {NULL, 0};
            while (pb_next(&q)) { if (q.f == 1) { free(x.path); bad |= !(x.path = wap_text(&q)); } else if (q.f == 2) x.size = q.v; }
            bad |= q.bad || !x.path || x.size > UINT64_MAX - sum; sum += x.size;
            if (n == room) piece = (WapPiece *)conv_xrealloc(piece, (size_t)(room = room ? 2 * room : 16) * sizeof *piece);
            piece[n++] = x;
            if (!bad && !rc && !wap_take_name(x.path)) rc = vu_fail(err, errlen, VU_E_ARG, "%.200s: a file cannot have this name here", x.path);
            if (!rc && n > WAP_PIECES) rc = vu_fail(err, errlen, VU_E_LIMIT, "a folder of more than %u files", WAP_PIECES);
            if (bad || rc) break;
        }
    }
    const uint64_t have = cln_space(f->path);
    if (bad || r.bad || !name || (n && sum != size)) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else if (!rc && have != UINT64_MAX && (size > have || have - size < 16u << 20)) rc = vu_fail(err, errlen, VU_E_FULL, "there is not enough room on the disk of the database: the file has %llu MB, %llu MB are free", VU_U(size >> 20), VU_U(have >> 20));
    if (!rc && (!vso_part_ok(name, strlen(name)) || strlen(name) > 200)) {      /* tables of dumps are called like the file, so it keeps its name where that is one */
        const char *dot = n ? NULL : strrchr(name, '.'); char e[12] = ""; size_t z = 0; for (const char *p = dot ? dot + 1 : ""; *p && z < 10; p++) if (isalnum((unsigned char)*p)) e[z++] = *p;
        e[z] = 0; free(name); name = (char *)edit_xmalloc(20); sprintf(name, "file%s%s", z ? "." : "", e);
    }
    pthread_mutex_lock(&f->mu);
    for (uint32_t k = 0; k < WAP_TAKES && !t && !rc; k++) if (!f->take[k].no) t = &f->take[k];
    if (rc) {}
    else if (!t) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many files at once");
    else if (mark && wap_take_again(f, mark, name, size, t)) { vu_f(had, "{\"have\":%llu}", VU_U(t->got)); rc = (int64_t)(t->no = ++f->taken); }
    else if (!(t->dir = wap_take_dir(f->path)) || v9_mkdir_own(t->dir)) rc = t->dir ? VU_SYS(t->dir) : vu_fail(err, errlen, VU_E_IO, "no random bytes");
    else {
        wap_note_take(f->note, t->dir); t->path = vu_path(t->dir, name); t->size = size; t->folder = n != 0; if (mark) { memcpy(t->mark, mark, 16); t->marked = 1; }
        if (n && v9_mkdir_own(t->path)) rc = VU_SYS(t->path);
        if (!n) { piece = (WapPiece *)edit_xcalloc(sizeof *piece); piece->path = vu_dup(t->path, strlen(t->path)); piece->size = size; n = 1; }
        else for (uint32_t k = 0; k < n; k++) { char *q = vu_path(t->path, piece[k].path); free(piece[k].path); piece[k].path = q; }
        t->piece = piece; t->npiece = n; piece = NULL; n = 0;
        if (!rc) rc = wap_take_on(t, err, errlen);
        if (!rc) rc = (int64_t)(t->no = ++f->taken);
    }
    if (rc < 0 && t) wap_take_free(t);
    pthread_mutex_unlock(&f->mu);
    if (rc < 0) { char *d = vu_dir_of(f->path); vso_hide(err, d); free(d); }
    for (uint32_t k = 0; k < n; k++) free(piece[k].path);
    free(piece); free(name); return rc;
}
static int wap_part(WapFile *f, PbIn r, char *err, size_t errlen) {
    uint64_t no = 0, n = 0; const uint8_t *p = NULL; int rc = VU_OK, off = 0;
    while (pb_next(&r)) { if (r.f == 2 && !r.w) no = r.v; else if (r.f == 4 && !r.w) off = r.v != 0; else if (r.f == 3 && r.w == 2) { p = r.s; n = r.v; } }
    if (r.bad) return vu_fail(err, errlen, VU_E_ARG, "a broken question");
    pthread_mutex_lock(&f->mu);
    WapTake *t = wap_take_of(f, no);
    if (!t) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "this file is not being sent");
    else if (off && *f->who) { wap_take_free(t); n = 0; }              /* the rest will not come */
    else if (n > t->size - t->got) rc = vu_fail(err, errlen, VU_E_ARG, "more than was said");
    while (!rc && n) {                                                /* one piece may hold the end of a file and the beginning of the next */
        if (!t->f) { rc = vu_fail(err, errlen, VU_E_IO, "the file could not be written"); break; }
        const uint64_t m = n < t->left ? n : t->left;
        if (fwrite(p, 1, (size_t)m, t->f) != m) { rc = VU_SYS(t->path); t->marked = 0; break; }
        p += m; n -= m; t->got += m;
        if (!(t->left -= m)) { FILE *q = t->f; t->f = NULL; if (fclose(q)) rc = VU_SYS(t->path); else rc = wap_take_on(t, err, errlen); if (rc) t->marked = 0; }
    }
    pthread_mutex_unlock(&f->mu);
    return rc;
}

/* ---- how far it is */
static void wap_say(WapTell *t, uint64_t done, uint64_t total) {
    WapWork *w = t->w; pthread_mutex_lock(&w->mu); w->phase = t->phase; w->done = done; w->total = total; (void)wap_work_tell(w); pthread_mutex_unlock(&w->mu); t->at = sys_mono_ms();
}
static void wap_told(void *ctx, uint64_t done, uint64_t total) { WapTell *t = (WapTell *)ctx; if (done && !t->hush && sys_mono_ms() - t->at >= 100) wap_say(t, done, total); }
static int wap_next(WapTell *t, const char *phase, uint64_t total, char *err, size_t errlen) {      /* the next part of the work begins, unless it was stopped */
    if (v9_told(t->stop)) return vu_fail(err, errlen, VU_E_OTHER, "stopped");
    t->phase = phase; wap_say(t, 0, total); return VU_OK;
}

/* ---- in */
static const char *const wap_dumps[] = {"dump", "postgres", "mysql", "sqlite", "mongo", "redis"};      /* VDB_AUTO .. */
static int wap_dump_kind(const char *s) { for (int k = 0; s && k < 6; k++) if (!strcmp(s, wap_dumps[k])) return k; return -1; }
static int wap_flag(const WJDoc *j, int64_t o, const char *key) { const int64_t x = ov_get(j, o, key); return x >= 0 && j->node[x].t == WJ_TRUE; }
static int wap_ends(const char *s, const char *end) { const size_t n = strlen(s), m = strlen(end); return n >= m && !strcasecmp(s + n - m, end); }
static const char *wap_guess(const char *path) {                      /* from the name */
    return wap_ends(path, ".csv") || wap_ends(path, ".txt") ? "csv" : wap_ends(path, ".jsonl") || wap_ends(path, ".ndjson") || wap_ends(path, ".json") ? "jsonl" : wap_ends(path, ".xlsx") || wap_ends(path, ".xlsm") ? "xlsx" : "dump";
}
static void wap_forget(WapTake *t) { free(t->as); t->as = NULL; vu_batch_free(&t->b); memset(&t->b, 0, sizeof t->b); w5p_free(t->p); t->p = NULL; }
/* what is in the file: a sheet whole, of others the columns and the number of rows */
static int wap_load(WapTake *t, const char *as, const char *sheet, int no_names, char *err, size_t errlen) {
    char *key = (char *)edit_xmalloc(strlen(as) + (sheet ? strlen(sheet) : 0) + 8); sprintf(key, "%s%c%s", as, no_names ? '1' : '0', sheet ? sheet : "");
    if (t->as && !strcmp(t->as, key)) { free(key); return VU_OK; }    /* it was just looked at */
    wap_forget(t);
    W5XlsxRead how; memset(&how, 0, sizeof how); how.sheet = sheet; how.no_names = no_names; VuBatch *b = &t->b;
    if (t->folder) { free(key); return vu_fail(err, errlen, VU_E_ARG, "a folder can only be a dump of MongoDB"); }
    const int r = strcmp(as, "xlsx") ? (t->p = w5p_open(t->path, !strcmp(as, "jsonl"), 0, err, errlen)) ? 0 : -1 : w5_read_xlsx(t->path, &how, &b->in, &b->n, &b->keep, err, errlen);
    if (r < 0) { free(key); wap_forget(t); const int c = vu_classify(0, err); return c == VU_E_OTHER ? VU_E_DATA : c; }
    b->rows = b->n ? b->in[0].rows : 0; t->as = key; t->errors = how.errors;
    return VU_OK;
}
static void wap_cell(const W5In *c, uint64_t r, WJBuf *o) {           /* a value to be shown: at most about 200 characters */
    WJBuf v = {NULL, 0, 0};
    if (vu_cell_json(c, r, &v)) vu_s(o, "null");
    else if (v.n <= 300) wjb_put(o, v.p, v.n);
    else { WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, v.p, v.n); uint64_t n = 200; const uint8_t *p = v.p; if (x >= 0 && d.node[x].t == WJ_STR) p = d.text + d.node[x].v.s.a; while (n && (p[n] & 0xC0) == 0x80) n--; wj_quote(p, n, 0, o); wj_free(&d); }
    free(v.p);
}
/* what is in the file, nothing changes: {"format","rows","errors","sheets","columns":[{"name","type","first","text"}]}, first: of the first row that has one, text: how it stands in a CSV when it is no text (01234); of a dump {"format":"dump","databases":[{"name","tables":[vdb_tables]}],"report","other": the first 64 KB of the commands that are no tables} */
static int wap_look(WapTell *t, WapTake *k, const char *as, const char *sheet, int no_names, WJBuf *o, char *err, size_t errlen) {
    const int kind = wap_dump_kind(as); int rc = wap_next(t, kind < 0 && strcmp(as, "xlsx") ? "look" : "read", 0, err, errlen);
    if (rc) return rc;
    if (kind >= 0) {                                                  /* it is taken over into a file that nobody sees, and that one is looked at */
        char *to = vu_path(k->dir, "trial.vcol"); VdbConvert c; WJBuf rep = {NULL, 0, 0}, l = {NULL, 0, 0}; Vdb *d = NULL; VdbOpt ro; WJDoc j; memset(&c, 0, sizeof c); memset(&ro, 0, sizeof ro); ro.read_only = 1; c.kind = kind; wj_init(&j); char e[300];
        rc = vdb_import(k->path, to, &c, &rep, err, errlen);
        if (!rc && !(rc = vdb_open(to, &ro, &d, err, errlen))) rc = vdb_db_list(d, &l, err, errlen);
        const int64_t a = rc ? -1 : wj_parse(&j, l.p, l.n); vu_s(o, "{\"format\":\"dump\",\"databases\":[");
        for (uint64_t z = 0, x = (uint64_t)a + 1; a >= 0 && !rc && z < j.node[a].n; z++, x = wj_next(&j, x)) {
            char *name = vj_dup(&j, ov_get(&j, (int64_t)x, "name")); if (z) vu_s(o, ",");
            vu_s(o, "{\"name\":"); vu_q(o, name ? name : ""); vu_s(o, ",\"tables\":"); if (!(rc = vdb_use(d, name, err, errlen))) rc = vdb_tables(d, o, err, errlen);
            vu_s(o, "}"); free(name);
        }
        vu_s(o, "],\"report\":"); if (rep.n) wjb_put(o, rep.p, rep.n); else vu_s(o, "null");
        { char *p = vu_join(to, ".import/other.sql"); FILE *f = v9_fopen(p, "rb"); if (f) { char *b = (char *)edit_xmalloc((1 << 16) + 1); size_t n = fread(b, 1, 1 << 16, f); if (n == 1 << 16) while (n && b[n - 1] != '\n') n--; b[n] = 0; vu_s(o, ",\"other\":"); vu_q(o, b); free(b); fclose(f); } free(p); }
        vu_s(o, "}");
        if (d) vdb_close(d, e, sizeof e);
        static const char *const more[] = {"", ".db", ".db.lock", ".lock", ".readers", ".wal"};
        for (size_t z = 0; z < sizeof more / sizeof *more; z++) { char *p = vu_join(to, more[z]); v9_unlink(p); free(p); }
        { char *p = vu_join(to, ".import"); wap_sweep(p, 0); free(p); }
        wj_free(&j); free(l.p); free(rep.p); free(to); return rc;
    }
    if ((rc = wap_load(k, as, sheet, no_names, err, errlen))) return rc;
    const uint32_t n = k->p ? k->p->n : k->b.n; W5Keep keep = {0}; W5In *in = k->b.in, *own = NULL;
    if (k->p) { in = own = (W5In *)edit_xcalloc(((size_t)n + 1) * sizeof *own); w5p_like(k->p, 1, own, &keep); }
    vu_f(o, "{\"format\":\"%s\",\"rows\":%llu,\"errors\":%llu,\"sheets\":", as, VU_U(k->p ? k->p->rows : k->b.rows), VU_U(k->errors));
    if (strcmp(as, "xlsx")) vu_s(o, "null"); else if (w5_xlsx_sheets(k->path, o, err, errlen)) return VU_E_DATA;
    VuSchema s; memset(&s, 0, sizeof s); vt_schema_in(in, n, &s); vu_s(o, ",\"columns\":[");
    for (uint32_t c = 0; c < s.n; c++) {
        const W5In *x = &in[c]; uint64_t r = 0; while (r < x->rows && vu_null(x, r)) r++;
        vu_s(o, c ? ",{\"name\":" : "{\"name\":"); vu_q(o, s.f[c].name); vu_f(o, ",\"type\":\"%s\"", s.f[c].type); if (!strcmp(s.f[c].type, "datetime")) vu_f(o, ",\"unit\":\"%s\"", vu_units[s.f[c].unit]);
        vu_s(o, ",\"first\":");
        if (r < x->rows) wap_cell(x, r, o); else vu_s(o, "null");
        const Cells *raw = k->p && !k->p->jsonl && strcmp(s.f[c].type, "text") ? &k->p->first[c] : NULL;
        if (raw && raw->rows && raw->bytes.n < 100) { char *w = vu_dup((const char *)raw->bytes.p, raw->bytes.n); vu_s(o, ",\"text\":"); vu_q(o, w); free(w); }
        vu_s(o, "}");
    }
    vu_s(o, "]}"); vu_schema_free(&s); free(own); w5b_keep_free(&keep);
    return VU_OK;
}
/* a value that does not fit into the column: which one it was, as vdb_faults says such things. err: "row 1: the value of column 'price' does not fit", rows from 0; in: as they came, the first one is base */
static void wap_misfit(const W5In *in, uint32_t n, const char *table, uint64_t base, const char *err, WJBuf *o) {
    unsigned long long row; const char *a = strstr(err, "column '"), *e = a ? strrchr(a, '\'') : NULL;
    if (sscanf(err, "row %llu:", &row) != 1 || !e || e < a + 8 || row < base) return;
    const int c = is_named(in, n, (const uint8_t *)a + 8, (uint32_t)(e - a - 8)); if (c < 0 || row - base >= in[c].rows) return;
    char *to = vu_dup(a + 8, (size_t)(e - a - 8));
    vu_s(o, "{\"faults\":[{\"table\":"); vu_q(o, table); vu_f(o, ",\"kind\":\"type\",\"text\":\"the value does not fit\",\"given\":%llu,\"columns\":[", row); vu_q(o, to); vu_s(o, "],\"values\":{"); vu_q(o, to); vu_s(o, ":");
    wap_cell(&in[c], row - base, o); vu_s(o, "}}],\"total\":1,\"more\":true}");
    free(to);
}
/* where the columns of the file go: col: which of them, to: into which column, type: as which type (SQL), "": as it is */
typedef struct { uint32_t n; uint32_t *col; uint8_t *as; VNames to; char **type; int typed; } WapWays;
static void wap_ways_free(WapWays *w) { free(w->col); free(w->as); vnames_free(&w->to); for (uint32_t k = 0; k < w->n; k++) free(w->type[k]); free(w->type); }
static int wap_type_ok(const char *s) {                               /* INT, DECIMAL(10,2), TIMESTAMP WITH TIME ZONE: one type and nothing behind it */
    int in = 0; if (strlen(s) > 60) return 0;
    for (; *s; s++) { if (*s == '(' ? in++ : *s == ')' ? !in-- : *s == ',' ? !in : !isalnum((unsigned char)*s) && *s != ' ' && *s != '_') return 0; }
    return !in;
}
static int wap_choose(const W5In *in, uint32_t nin, const WJDoc *j, int64_t cols, int new, WapWays *w, char *err, size_t errlen) {
    if (cols < 0 || j->node[cols].t != WJ_ARR || !j->node[cols].n) return vu_fail(err, errlen, VU_E_ARG, "no column is chosen");
    w->col = (uint32_t *)edit_xcalloc(((size_t)j->node[cols].n + 1) * 4); w->type = (char **)edit_xcalloc(((size_t)j->node[cols].n + 1) * sizeof *w->type); w->as = (uint8_t *)edit_xmalloc((size_t)nin + 1); memset(w->as, CONV_SKIP, nin); int rc = VU_OK;
    for (uint64_t z = 0, x = (uint64_t)cols + 1; z < j->node[cols].n && !rc; z++, x = wj_next(j, x)) {
        char *from = vj_dup(j, ov_get(j, (int64_t)x, "from")), *to = vj_dup(j, ov_get(j, (int64_t)x, "to")), *type = vj_dup(j, ov_get(j, (int64_t)x, "type")); uint32_t c = 0;
        while (from && c < nin && (in[c].name_len != strlen(from) || memcmp(in[c].name, from, in[c].name_len))) c++;
        if (!from || !to || !*to || c == nin) rc = vu_fail(err, errlen, VU_E_ARG, "there is no column '%s' in the file", from ? from : "");
        else if (type && *type && (!new || !wap_type_ok(type))) rc = vu_fail(err, errlen, VU_E_ARG, new ? "'%.60s' is no type" : "a table that is there has its types already", type);
        for (uint32_t q = 0; q < w->n && !rc; q++) if (!strcmp(w->to.c[q], to)) rc = vu_fail(err, errlen, VU_E_ARG, "two columns of the file go into '%s'", to);
        if (!rc) { w->typed |= type && *type; w->type[w->n] = type ? type : vu_dup("", 0); type = NULL; w->col[w->n++] = c; vn_add(&w->to, to); }
        free(from); free(to); free(type);
    }
    return rc;
}
/* the columns of a table, as the transaction sees them, its key, and whether rows of it point to other rows of it */
static int wap_fields(Vdb *d, const char *table, VuSchema *s, int *own, char *err, size_t errlen) {
    VrDb *b; VrTab *t; VRules *r; const VSnap *was = vt_snap; memset(s, 0, sizeof *s);
    vt_snap = &d->snap;
    int rc = vd_tab(d, d->was, table, &b, &t, err, errlen);
    if (!rc) rc = vt_fields(d->file, d->was, b, t, s, err, errlen);
    if (!rc && !(rc = vt_rules(d->was, t, &r, err, errlen))) for (uint32_t k = 0; k < r->nfk; k++) *own |= r->fk[k].table == vt_root(t);
    vt_snap = was; vt_code = 0; return rc < 0 && rc > -2 ? vu_classify(0, err) : rc;
}
/* how a column has to come so that it fits this field without losing anything: "007" for a text is not the number 7 */
static uint8_t wap_comes(const W5Pieces *p, uint32_t c, const W5In *like, const VuField *f) {
    VuField have; vu_in_field(like, &have); const int same = vu_same_type(&have, f); vu_field_done(&have);
    if (same) return p->as[c];
    const int text = !strcmp(f->type, "text");
    return p->jsonl && !text && (!strcmp(f->type, "json") || (p->as[c] == CONV_DOCS && vu_width(f) < 0)) ? CONV_DOCS : CONV_TEXT;
}
/* the words of a refused row say which one of this piece it was: base, and pick when some were left out, make it one of the file */
static void wap_given(WJBuf *o, uint64_t base, const uint64_t *pick, uint64_t npick) {
    static const char word[] = "\"given\":"; const size_t m = sizeof word - 1; WJBuf t = {NULL, 0, 0};
    for (uint64_t k = 0; k < o->n;) {
        if (o->n - k > m && !memcmp(o->p + k, word, m) && isdigit(o->p[k + m])) {      /* the values of a row are texts, so a column of this name is not meant */
            uint64_t x = 0; for (k += m; k < o->n && isdigit(o->p[k]); k++) x = 10 * x + (uint64_t)(o->p[k] - '0');
            if (pick && x < npick) x = pick[x];
            vu_s(&t, word); vu_f(&t, "%llu", VU_U(base + x));
        } else wjb_put(&t, o->p + k++, 1);
    }
    free(o->p); *o = t;
}
/* the rows of table (or of one partition) with one of these keys */
static int wap_same_key(Vdb *d, const char *table, const VNames *key, const W5Map *keys, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0; *err = 0; W5Many *s = vdb_table(d, table, err, errlen);
    if (!s) return *err ? vu_classify(0, err) : VU_OK;
    uint32_t *cols = vt_cols(s, key, err, errlen); int rc = cols ? VU_OK : VU_E_SCHEMA; uint64_t room = 0; WJBuf b = {NULL, 0, 0}; const W5In **in = (const W5In **)edit_xcalloc(((size_t)key->n + 1) * sizeof *in);
    for (uint64_t at = 0; at < s->rows && !rc; at += KEY_BATCH) {
        VRows v; const uint64_t m = s->rows - at < KEY_BATCH ? s->rows - at : KEY_BATCH;
        if (vt_rows_get(s, cols, key->n, NULL, at, m, &v, err, errlen)) { rc = vu_classify(0, err); break; }
        for (uint32_t k = 0; k < key->n; k++) in[k] = &v.in[k];
        for (uint64_t r = 0; r < m; r++) if (vk_of(in, key->n, r, &b) == 1 && w5map_get(keys, b.p, b.n) >= 0) { if (*n == room) *rows = (uint64_t *)conv_xrealloc(*rows, (size_t)(room = room ? 2 * room : 1024) * 8); (*rows)[(*n)++] = at + r; }
        vt_rows_free(&v);
        if (v9_step(0, 0)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped");
    }
    free(in); free(cols); free(b.p); w5set_close(s); return rc;
}
/* rows into the table. key: rows with the same values of it are replaced; of several new ones the last one stays. pick: which of the new ones stayed, NULL: all */
static int wap_put(Vdb *d, const char *table, W5In *in, uint32_t n, const VNames *key, int parts, uint64_t **pick, uint64_t *npick, W5Keep *keep, char *err, size_t errlen) {
    W5Op op[2]; memset(op, 0, sizeof op); const uint64_t rows = in[0].rows;
    if (!key->n || (key->n == 1 && !parts)) { op->op = key->n ? W5OP_UPSERT : W5OP_APPEND; op->in = in; op->ncols = n; op->key = key->n ? key->c[0] : NULL; return vdb_change(d, table, op, 1, err, errlen); }
    const W5In **k = (const W5In **)edit_xcalloc(((size_t)key->n + 1) * sizeof *k); W5Map keys; w5map_init(&keys); WJBuf b = {NULL, 0, 0}, l = {NULL, 0, 0}; uint64_t m = 0, *stay = (uint64_t *)kalloc(keep, (size_t)rows * 8 + 8);
    int rc = vt_in_cols(in, n, key, k, err, errlen); W5In *q = in;
    for (uint64_t r = rows; r-- > 0 && !rc;) {
        int added = 1; const int got = vk_of(k, key->n, r, &b);
        if (got < 0) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "a column of this type cannot be part of a key");
        else if (got) (void)w5map_put(&keys, b.p, b.n, &added);
        if (added) stay[rows - ++m] = r;
    }
    if (!rc && m < rows) {
        stay += rows - m; *pick = stay; *npick = m; q = (W5In *)kalloc(keep, ((size_t)n + 1) * sizeof *q);
        for (uint32_t c = 0; c < n && !rc; c++) if (in_pick(&in[c], stay, m, &q[c], keep, err, errlen)) rc = vu_classify(0, err);
    }
    op[1].op = W5OP_APPEND; op[1].in = q; op[1].ncols = n;
    if (!rc && !parts) {
        uint64_t *old, nold; rc = wap_same_key(d, table, key, &keys, &old, &nold, err, errlen);
        op[0].op = W5OP_DELETE; op[0].rows = old; op[0].nrows = nold;
        if (!rc) rc = nold ? vdb_change(d, table, op, 2, err, errlen) : vdb_change(d, table, op + 1, 1, err, errlen);
        free(old);
    } else if (!rc && !(rc = vdb_parts(d, table, &l, err, errlen))) {      /* rows of a table in partitions are deleted in the partition where they are */
        WJDoc j; wj_init(&j); const int64_t a = l.n ? wj_parse(&j, l.p, l.n) : -1;
        for (uint64_t z = 0, x = (uint64_t)a + 1; a >= 0 && !rc && j.node[a].t == WJ_ARR && z < j.node[a].n; z++, x = wj_next(&j, x)) {
            char *name = vj_dup(&j, ov_get(&j, (int64_t)x, "name")); uint64_t *old = NULL, nold = 0;
            if (name) rc = wap_same_key(d, name, key, &keys, &old, &nold, err, errlen);
            op[0].op = W5OP_DELETE; op[0].rows = old; op[0].nrows = nold;
            if (!rc && nold) rc = vdb_change(d, name, op, 1, err, errlen);
            free(old); free(name);
        }
        wj_free(&j); if (!rc) rc = vdb_change(d, table, op + 1, 1, err, errlen);
    }
    w5map_free(&keys); free(b.p); free(l.p); free(k); return rc;
}
static void wap_name(WJBuf *o, const char *s) { vu_s(o, "\""); for (; *s; s++) { if (*s == '"') vu_s(o, "\""); wjb_put(o, s, 1); } vu_s(o, "\""); }
static int wap_run(Vdb *d, WJBuf *sql, char *err, size_t errlen) { VdbResult *s = NULL; wjb_put(sql, "", 1); const int rc = vdb_exec(d, (const char *)sql->p, NULL, 0, NULL, &s, err, errlen); vdb_result_free(s); return rc; }
/* a new table without rows. The types that are not chosen are those of the file */
static int wap_make(Vdb *d, const char *table, W5In *in, const WapWays *w, char *err, size_t errlen) {
    if (!w->typed) {
        VdbTable x; memset(&x, 0, sizeof x); x.name = table; x.cols = in; x.ncols = w->n; x.block.form = VDB_SQL; x.block.outer = VDB_TABLE; x.block.inner = VDB_BOTH;
        return vdb_create(d, &x, err, errlen);
    }
    WJBuf q = {NULL, 0, 0}; vu_s(&q, "CREATE TABLE "); wap_name(&q, table); vu_s(&q, " (");
    for (uint32_t k = 0; k < w->n; k++) {
        VuField f; vu_in_field(&in[k], &f); if (k) vu_s(&q, ", ");
        wap_name(&q, w->to.c[k]); vu_s(&q, " "); vu_s(&q, *w->type[k] ? w->type[k] : qd_type(&f, NULL)); vu_field_done(&f);
    }
    vu_s(&q, ")"); const int rc = wap_run(d, &q, err, errlen); free(q.p); return rc;
}
/* {"format","sheet","no_names","database","table","new":bool,"columns":[{"from","to","type": of a new table}],"key": a column or a list: rows with the same values of it replace the old ones};
 * of a dump: {"format","database": how its database is to be called,"strict"} -> {"rows"}. All of it or nothing */
static int64_t wap_import(WapTell *t, WapTake *k, const WJDoc *j, int64_t top, const char *as, const char *sheet, int no_names, WJBuf *o, WJBuf *faults, char *err, size_t errlen) {
    Vdb *d = t->l->d; int64_t rc; const int kind = wap_dump_kind(as), new = wap_flag(j, top, "new"); char *db = vj_dup(j, ov_get(j, top, "database")), *table = vj_dup(j, ov_get(j, top, "table"));
    if (kind >= 0) {
        VdbConvert c; memset(&c, 0, sizeof c); c.kind = kind; c.strict = wap_flag(j, top, "strict"); c.target = db && *db ? db : NULL;
        if (!(rc = rg_need(d, NULL, NULL, RG_ALL | RG_GRANT, err, errlen)) && !(rc = wap_next(t, "add", 0, err, errlen))) rc = vdb_import(k->path, d->file, &c, o, err, errlen);
        free(db); free(table); return rc;
    }
    WapWays w; memset(&w, 0, sizeof w); VNames key; memset(&key, 0, sizeof key); const int64_t ks = ov_get(j, top, "key"); W5Keep keep = {0}; W5In *like = NULL, *in = NULL; uint32_t nin = 0; uint64_t rows = 0, base = 0;
    VuSchema s, q; memset(&s, 0, sizeof s); memset(&q, 0, sizeof q); int self = 0, parts = 0, begun = 0, made = !new;
    if (ks >= 0 && j->node[ks].t == WJ_ARR) for (uint64_t z = 0, x = (uint64_t)ks + 1; z < j->node[ks].n; z++, x = wj_next(j, x)) { char *c = vj_dup(j, (int64_t)x); if (c) vn_add(&key, c); free(c); }
    else if (ks >= 0) { char *c = vj_dup(j, ks); if (c) vn_add(&key, c); free(c); }
    if (!table || !*table || !db) rc = vu_fail(err, errlen, VU_E_ARG, "into which table?");
    else if (!(rc = vdb_use(d, db, err, errlen)) && !(rc = wap_next(t, strcmp(as, "xlsx") ? "look" : "read", 0, err, errlen))) rc = wap_load(k, as, sheet, no_names, err, errlen);
    if (!rc) {
        nin = k->p ? k->p->n : k->b.n; rows = k->p ? k->p->rows : k->b.rows; like = (W5In *)edit_xcalloc(((size_t)nin + 1) * sizeof *like); in = (W5In *)edit_xcalloc(((size_t)nin + 1) * sizeof *in);
        if (k->p) w5p_like(k->p, 0, like, &keep); else { if (nin) memcpy(like, k->b.in, nin * sizeof *like); for (uint32_t c = 0; c < nin; c++) like[c].rows = 0; }
        rc = wap_choose(like, nin, j, ov_get(j, top, "columns"), new, &w, err, errlen);
    }
    if (!rc && !(rc = wap_next(t, "add", rows, err, errlen))) { rc = vdb_begin(d, 0, err, errlen); begun = !rc; }
    if (!rc && !new && !(rc = rg_need(d, db, table, RG_INSERT, err, errlen)) && !(rc = wap_fields(d, table, &s, &self, err, errlen))) {
        WJBuf l = {NULL, 0, 0}; VrDb *b; VrTab *u; parts = !vd_tab(d, d->was, table, &b, &u, err, errlen) && u->parent == VR_NONE && vt_parted(u); free(l.p);
    }
    for (uint32_t c = 0; c < w.n && !rc; c++) {                       /* how each column has to come: its own type, or as it stands in the file when it becomes another one */
        const uint32_t x = w.col[c]; const int64_t at = vu_schema_find(&s, w.to.c[c], strlen(w.to.c[c]));
        if (k->p) w.as[x] = new ? !*w.type[c] ? k->p->as[x] : k->p->jsonl && !strncasecmp(w.type[c], "json", 4) ? CONV_DOCS : CONV_TEXT : at >= 0 ? wap_comes(k->p, x, &like[x], &s.f[at]) : k->p->as[x];
        if (!new && s.n && at < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "table '%s' has no column '%s'", table, w.to.c[c]);
    }
    if (!rc && k->p) { w5p_again(k->p); if (self) k->p->step = UINT64_MAX; }      /* rows may point to rows that come later in the file: then all of them have to come at once */
    if (!rc) t->hush = 1;
    for (int go = 1, first = 1; go && !rc; first = 0) {
        W5Keep mem = {0}; uint64_t n = 0, *pick = NULL, npick = 0; int got = first; char e[600] = "";
        if (k->p) got = w5p_next(k->p, w.as, in, &n, &mem, err, errlen); else { memcpy(in, k->b.in, nin * sizeof *in); n = k->b.rows; go = 0; }
        if (got < 0) { rc = vu_classify(0, err); if (rc == VU_E_OTHER) rc = VU_E_DATA; }
        if (!got) go = 0;
        W5In *mine = (W5In *)edit_xcalloc(((size_t)w.n + 1) * sizeof *mine);
        for (uint32_t c = 0; c < w.n; c++) { mine[c] = (got > 0 ? in : like)[w.col[c]]; mine[c].name = (const uint8_t *)w.to.c[c]; mine[c].name_len = (uint32_t)strlen(w.to.c[c]); }
        if (!rc && first) {                                           /* until here others could still write */
            if (!made) {
                W5In *none = (W5In *)edit_xcalloc(((size_t)w.n + 1) * sizeof *none);
                for (uint32_t c = 0; c < w.n; c++) { none[c] = like[w.col[c]]; none[c].name = mine[c].name; none[c].name_len = mine[c].name_len; }
                if (!(rc = wap_make(d, table, none, &w, err, errlen))) rc = wap_fields(d, table, &s, &self, err, errlen);
                free(none);
            } else if (rows) rc = vd_go_live(d, err, errlen);
            q.f = (VuField *)edit_xcalloc(((size_t)s.n + 1) * sizeof *q.f);      /* the types of the table; a column that the file has not gets its default later */
            for (uint32_t c = 0; c < s.n; c++) if (is_named(mine, w.n, (const uint8_t *)s.f[c].name, s.f[c].name_len) >= 0) { q.f[q.n] = s.f[c]; q.f[q.n++].nullable = 1; }
        }
        if (!rc && got > 0 && n) {
            VuBatch b; memset(&b, 0, sizeof b); b.in = mine; b.n = w.n; b.rows = n; b.first = base; b.keep = mem;
            if (q.n) rc = vu_coerce(&b, &q, 1, VU_BAD_FAIL, NULL, NULL, err, errlen);
            mem = b.keep;                                             /* the memory has grown */
            if (rc) wap_misfit(mine, w.n, table, base, err, faults);
            else {
                VFaults *const had = vf_begin(d); rc = wap_put(d, table, b.in, b.n, &key, parts, &pick, &npick, &mem, err, errlen); vf_leave(d, had, (int)rc, err);
                if (rc) { if (!vdb_faults(d, faults)) faults->n = 0; else wap_given(faults, base, pick, npick); }
                else { base += n; if (v9_told(t->stop)) rc = vu_fail(e, sizeof e, VU_E_OTHER, "stopped"); else if (sys_mono_ms() - t->at >= 100) wap_say(t, base, rows); }
                if (*e) snprintf(err, errlen, "%s", e);
            }
        }
        free(mine); w5b_keep_free(&mem);
    }
    t->hush = 0;
    if (begun && !rc) { VFaults *const had = vf_begin(d); rc = vdb_commit(d, err, errlen); vf_leave(d, had, (int)rc, err); if (rc && !vdb_faults(d, faults)) faults->n = 0; }
    if (begun && d->in) { char e[300]; vdb_rollback(d, NULL, e, sizeof e); }
    if (!rc) vu_f(o, "{\"rows\":%llu}", VU_U(rows));
    if (nin) { if (k->p && self) wap_forget(k); }
    vu_schema_free(&s); free(q.f); free(like); free(in); w5b_keep_free(&keep); wap_ways_free(&w); vnames_free(&key); free(db); free(table); return rc;
}

/* ---- out */
static int wap_xl_none(void *arg, uint64_t row, uint32_t col, W5XlCell *o) { (void)arg; (void)row; (void)col; (void)o; return 0; }
/* s NULL: a table without rows, of which d and table say the columns */
static int wap_write(const char *to, const char *format, const char *name, W5Many *s, Vdb *d, const char *table, const char *const *cols, uint32_t ncols, int escape, char *err, size_t errlen) {
    int rc = VU_OK, r = 0; VdbResult *q = NULL; const char **nm = NULL; uint32_t n = 0;
    if (!s) {
        WJBuf sql = {NULL, 0, 0}; vu_s(&sql, "SELECT "); for (uint32_t c = 0; c < ncols; c++) { if (c) vu_s(&sql, ","); wap_name(&sql, cols[c]); } if (!ncols) vu_s(&sql, "*"); vu_s(&sql, " FROM "); wap_name(&sql, table); vu_s(&sql, " LIMIT 0"); wjb_put(&sql, "", 1);
        rc = vdb_query(d, (const char *)sql.p, NULL, 0, &q, err, errlen); free(sql.p); if (rc) return rc;
        n = vdb_result_cols(q); nm = (const char **)edit_xcalloc((n + 1ull) * sizeof *nm); for (uint32_t c = 0; c < n; c++) nm[c] = vdb_result_name(q, c);
    }
    if (!strcmp(format, "xlsx")) {
        W5Xlsx *x = w5_xlsx_new(to, NULL, 0, err, errlen);
        r = !x ? -1 : s ? w5_xlsx_sheet(x, name, s, ncols ? cols : NULL, ncols, NULL, 0, -1, err, errlen) : w5_xlsx_cells(x, name, nm, n, 0, wap_xl_none, NULL, err, errlen);
        if (x) { char e[300]; const int z = w5_xlsx_end(x, !r, r ? e : err, r ? sizeof e : errlen); if (!r) r = z; }
    } else {
        FILE *f = v9_fopen(to, "wb"); if (!f) rc = VU_SYS(to);
        else {
            if (s) r = w5_dump(s, ncols ? cols : NULL, ncols, NULL, 0, -1, !strcmp(format, "jsonl"), 0, escape, f, err, errlen);
            else if (!strcmp(format, "csv")) { WJBuf h = {NULL, 0, 0}; for (uint32_t c = 0; c < n; c++) { if (c) vu_s(&h, ","); csv_cell(&h, (const uint8_t *)nm[c], strlen(nm[c]), escape); } vu_s(&h, "\n"); fwrite(h.p, 1, (size_t)h.n, f); free(h.p); }
            const int bad = ferror(f); if ((fclose(f) || bad) && r >= 0) rc = VU_SYS(to);
        }
    }
    if (r < 0) rc = vu_classify(0, err);
    vdb_result_free(q); free((void *)nm); return rc;
}
/* {"format": csv, jsonl, xlsx, vcol, postgres, mysql, sqlite, mongo, redis; "database"; "table","columns","where" or "sql","name"; or "all"; "escape","replace"} -> {"rows"}. path: whole, checked */
static int wap_export_go(WapTell *t, const char *path, const char *shown, const WJDoc *j, int64_t top, WJBuf *o, char *err, size_t errlen) {
    Vdb *d = t->l->d, *from = d; char *as = vj_dup(j, ov_get(j, top, "format")), *db = vj_dup(j, ov_get(j, top, "database")), *table = vj_dup(j, ov_get(j, top, "table")), *where = vj_dup(j, ov_get(j, top, "where")), *sql = vj_dup(j, ov_get(j, top, "sql")), *name = vj_dup(j, ov_get(j, top, "name"));
    const int all = wap_flag(j, top, "all"), over = wap_flag(j, top, "replace"), escape = wap_flag(j, top, "escape"), kind = as && strcmp(as, "dump") ? wap_dump_kind(as) : -1; int rc = VU_OK, temp = 0, staged = 0; const int64_t list = ov_get(j, top, "columns");
    static const struct { const char *as, *end; } ends[] = {{"csv", ".csv"}, {"jsonl", ".jsonl"}, {"xlsx", ".xlsx"}, {"vcol", ".vcol"}, {"postgres", ".sql"}, {"mysql", ".sql"}, {"sqlite", ".sql"}, {"redis", ".redis"}, {"mongo", ""}};
    size_t e = 0; VNames cols; memset(&cols, 0, sizeof cols); W5Many *s = NULL; uint64_t rows = 0; VuStage g; const char *of = table; V9Stat st; char x[600];
    while (as && e < sizeof ends / sizeof *ends && strcmp(ends[e].as, as)) e++;
    if (!as || e == sizeof ends / sizeof *ends) rc = vu_fail(err, errlen, VU_E_ARG, "as what?");
    else if (!wap_ends(path, ends[e].end) || (kind == VDB_MONGO && strchr(v9_base(path), '.'))) rc = vu_fail(err, errlen, VU_E_ARG, kind == VDB_MONGO ? "this becomes a folder: a name without a dot" : "the name has to end with %s", ends[e].end);
    else if (!v9_stat(path, &st) && (!over || !V9_ISREG(st.st_mode) || !strcmp(as, "vcol") || kind == VDB_MONGO)) rc = vu_fail(err, errlen, V9_ISREG(st.st_mode) && strcmp(as, "vcol") ? VU_E_EXISTS : VU_E_PERM, strcmp(as, "vcol") ? "%s: it exists already" : "%s: it exists already, and a .vcol file is never replaced here", shown);
    else if (!all && !table && !sql) rc = vu_fail(err, errlen, VU_E_ARG, "which table?");
    else if (db) rc = vdb_use(d, db, err, errlen);
    for (uint64_t z = 0, y = (uint64_t)list + 1; !rc && list >= 0 && j->node[list].t == WJ_ARR && z < j->node[list].n; z++, y = wj_next(j, y)) { char *c = vj_dup(j, (int64_t)y); if (c) vn_add(&cols, c); free(c); }
    if (!rc) rc = wap_next(t, sql || (where && *where) ? "read" : "write", 0, err, errlen);
    if (!rc && all) {
        if (!strcmp(as, "vcol")) rc = rg_need(d, NULL, NULL, RG_SELECT, err, errlen) ? VU_E_PERM : vdb_backup(d->file, path, err, errlen);
        else if ((rc = rg_need(d, db, NULL, RG_SELECT, err, errlen))) {}
        else if (kind > 0) { VdbConvert c; WJBuf r = {NULL, 0, 0}; memset(&c, 0, sizeof c); c.kind = kind; c.database = db; c.replace = over; rc = vdb_export(d->file, path, &c, &r, err, errlen); if (!rc) { vu_s(o, "{\"report\":"); wjb_put(o, r.p, r.n); vu_s(o, "}"); } free(r.p); }
        else if (!strcmp(as, "xlsx")) { VdbExcel b; WJBuf r = {NULL, 0, 0}; memset(&b, 0, sizeof b); b.database = db; b.replace = over; rc = vdb_excel_out(d->file, path, &b, &r, err, errlen); if (!rc) { vu_s(o, "{\"report\":"); wjb_put(o, r.p, r.n); vu_s(o, "}"); } free(r.p); }
        else rc = vu_fail(err, errlen, VU_E_ARG, "such a file holds one table");
    } else if (!rc) {
        const int part = sql || (where && *where) || ((kind > 0 || !strcmp(as, "vcol")) && cols.n);
        if (!part) { *err = 0; s = vdb_table(d, table, err, errlen); }
        if (part || (!s && *err)) {                                   /* what a query says, also a view or a table in partitions: as a table for a moment, so the types stay */
            WJBuf q = {NULL, 0, 0}; const char *as_name = name && *name ? name : table ? table : "result"; *err = 0; of = as_name;
            vu_s(&q, "DROP TABLE IF EXISTS temp."); wap_name(&q, of); if (d->temp) (void)wap_run(d, &q, x, sizeof x);
            q.n = 0; vu_s(&q, "CREATE TEMP TABLE "); wap_name(&q, of); vu_s(&q, " AS ");
            if (sql) vu_s(&q, sql);
            else {
                vu_s(&q, "SELECT "); for (uint32_t c = 0; c < cols.n; c++) { if (c) vu_s(&q, ","); wap_name(&q, cols.c[c]); }
                vu_s(&q, cols.n ? " FROM " : "* FROM "); if (db) { wap_name(&q, db); vu_s(&q, "."); } wap_name(&q, table); if (where && *where) { vu_s(&q, " WHERE (\n"); vu_s(&q, where); vu_s(&q, "\n)"); }
            }
            vdb_limits(d, WAP_MEM, &t->l->stop); rc = wap_run(d, &q, err, errlen); vdb_limits(d, 0, &t->l->stop); free(q.p);
            if (!rc) { temp = 1; from = d->temp; vnames_free(&cols); memset(&cols, 0, sizeof cols); s = vdb_table(from, of, err, errlen); if (!s && *err) rc = vu_classify(0, err); }
        }
        if (!rc) { rows = s ? w5set_rows(s) : 0; rc = wap_next(t, "write", rows, err, errlen); }
        if (!rc && kind > 0) {
            const char *one[1] = {of}; VdbConvert c; memset(&c, 0, sizeof c); c.kind = kind; c.tables = one; c.ntables = 1; c.database = temp ? NULL : db; c.replace = over;
            if (s) { w5set_close(s); s = NULL; }
            rc = vdb_export(from->file, path, &c, NULL, err, errlen);
        } else if (!rc && !strcmp(as, "vcol")) { if (s) { w5set_close(s); s = NULL; } rc = vdb_to_plain(from, of, path, err, errlen); }
        else if (!rc && !(rc = vu_stage_open(path, &g, err, errlen))) {
            staged = 1; rc = wap_write(g.tmp, as, of, s, from, of, (const char *const *)cols.c, cols.n, escape, err, errlen);
            if (!rc && v9_told(&t->l->stop)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped");
        }
        if (s) w5set_close(s);
        if (staged) { if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, over ? VU_REPLACE : VU_CREATE, NULL, err, errlen); }
        if (temp) { WJBuf q = {NULL, 0, 0}; vu_s(&q, "DROP TABLE temp."); wap_name(&q, of); (void)wap_run(d, &q, x, sizeof x); free(q.p); }
        if (!rc) vu_f(o, "{\"rows\":%llu}", VU_U(rows));
    }
    vnames_free(&cols); free(as); free(db); free(table); free(where); free(sql); free(name); return rc;
}
static int wap_export(WapTell *t, const char *path, const char *shown, const WJDoc *j, int64_t top, WJBuf *o, char *err, size_t errlen) {
    char *lock = vu_join(path, ".lock"); const int had = vu_exists(lock), rc = wap_export_go(t, path, shown, j, top, o, err, errlen);
    if (!had) v9_unlink(lock);                                        /* of the moment in which a file was replaced: nothing for the folder of a person */
    free(lock); return rc;
}

/* ---- files that go to who asked for them: exports and copies. One after the other, each with its name first */
typedef struct { WapWork *w; volatile int *stop; WJBuf o; uint8_t *b; } WapGive;
static int wap_give_bytes(WapGive *g, const char *name, uint64_t size, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    int rc = VU_OK;
    if (v9_told(g->stop)) return vu_fail(err, errlen, VU_E_OTHER, "stopped");
    pthread_mutex_lock(&g->w->mu);
    if (!g->w->c) rc = vu_fail(err, errlen, VU_E_IO, "nobody listens any more");
    else {
        wap_new(&g->o, g->w->id); const uint64_t at = pb_open(&g->o, 23);
        if (name) { pb_str(&g->o, 1, name); pb_num(&g->o, 2, size); }
        if (n) pb_raw(&g->o, 3, p, n);
        pb_shut(&g->o, at);
        if (wap_out(g->w->c, &g->o, 0)) rc = vu_fail(err, errlen, VU_E_IO, "the connection broke");
    }
    pthread_mutex_unlock(&g->w->mu); return rc;
}
static int wap_give_files(WapGive *g, const char *path, const char *name, int deep, char *err, size_t errlen) {
    V9Stat st; int rc = VU_OK;
    if (sys_is_link(path) || v9_stat(path, &st)) return VU_SYS(path);
    if (V9_ISDIR(st.st_mode)) {
        char **in = NULL; const int64_t n = deep ? sys_names(path, &in) : 0;
        for (int64_t k = 0; k < n; k++) {
            if (!rc) { char *p = vu_path(path, in[k]), *q = vu_path(name, in[k]); rc = wap_give_files(g, p, q, deep - 1, err, errlen); free(p); free(q); }
            free(in[k]);
        }
        free(in); return rc;
    }
    if (!V9_ISREG(st.st_mode)) return VU_OK;
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY); if (fd < 0) return VU_SYS(path);
    const uint64_t size = (uint64_t)st.st_size;
    rc = wap_give_bytes(g, name, size, NULL, 0, err, errlen);
    for (uint64_t at = 0; at < size && !rc;) {
        const uint64_t n = size - at < 256 << 10 ? size - at : 256 << 10;
        if (read_full(fd, g->b, (size_t)n, at) != (int64_t)n) rc = VU_SYS(path); else rc = wap_give_bytes(g, NULL, 0, g->b, n, err, errlen);
        at += n;
    }
    v9_close_fd(fd); return rc;
}
/* a folder for what is made only to be given away: beside the file, where there is room, or among those for such things when that folder cannot be written */
static char *wap_aside(const char *beside, char *err, size_t errlen) {
    char *d = tmp_name(beside, "take"), *t; if (d && !v9_mkdir_own(d)) return d;
    free(d); if (vos_dir(VOS_TMP, 1, &t, err, errlen)) return NULL;
    char *p = vu_path(t, "vcol"); free(t); d = tmp_name(p, "take"); free(p);
    if (d && !v9_mkdir_own(d)) return d;
    vu_fail(err, errlen, VU_E_IO, "there is no place for a file on the way"); free(d); return NULL;
}

/* ---- one work */
static void wap_work(WapLane *l, const WapJob *job) {
    PbIn r = pb_in(job->p, job->n); char *what = NULL, *json = NULL, *rel = NULL, *path = NULL, err[1024] = ""; uint64_t no = 0, folder = 0; int bad = 0; int64_t rc = VU_OK; WJBuf out = {NULL, 0, 0}, faults = {NULL, 0, 0};
    while (pb_next(&r)) {
        if (r.f == 2) { free(what); bad |= !(what = wap_text(&r)); } else if (r.f == 3) no = r.v; else if (r.f == 4) { free(json); bad |= !(json = wap_text(&r)); } else if (r.f == 5) folder = r.v; else if (r.f == 6) { free(rel); bad |= !(rel = wap_text(&r)); }
    }
    WJDoc j; wj_init(&j); const int64_t top = json ? wj_parse(&j, (const uint8_t *)json, strlen(json)) : -1;
    WapTell t; memset(&t, 0, sizeof t); t.l = l; t.stop = &l->stop; t.w = job->w; t.phase = "read"; V9Work w = {&l->stop, wap_told, &t};
    pthread_mutex_lock(&l->f->mu); WapTake *k = wap_take_of(l->f, no); const int whole = k && !k->f && k->got == k->size && k->at == k->npiece; pthread_mutex_unlock(&l->f->mu);
    const Wap *a = l->f->a;
    if (bad || r.bad || !what || (json && (top < 0 || j.node[top].t != WJ_OBJ))) rc = vu_fail(err, sizeof err, VU_E_ARG, "a broken question");
    else if (!strcmp(what, "leave")) { if (k) { pthread_mutex_lock(&l->f->mu); wap_take_free(k); pthread_mutex_unlock(&l->f->mu); } }
    else if (!l->f->line && (rc = wap_open(l, err, sizeof err))) {}
    else {
        HST_ENTER(l->d, NULL, !strcmp(what, "import") ? 'I' : !strcmp(what, "vacuum") ? 'C' : 'B');
        v9_work = &w; if (l->f->note && (!strcmp(what, "import") || !strcmp(what, "vacuum"))) wap_note_begin(l->f->note, job->id, 1, 1, l->f->path, NULL);
        if (k && !strcmp(what, "import")) k->marked = 0;              /* it is needed only once */
        const int in = !strcmp(what, "look") || !strcmp(what, "import"), to = !strcmp(what, "export") || !strcmp(what, "backup"), far = l->f->line && strcmp(what, "look"), whose = *l->f->who != 0, stays = whose && to && folder == 1, host = whose && !stays;      /* stays: into the folder here, though it was asked from afar */
        if (in && !whole) rc = vu_fail(err, sizeof err, VU_E_NOTFOUND, k ? "the file has not come in whole" : "this file is not here any more: choose it again");
        else if (far) rc = wap_far_work(l, job, &t, k, what, json, rel, folder, &out, &faults, err, sizeof err);
        else if (in) {
            char *f = vj_dup(&j, ov_get(&j, top, "format")), *sheet = vj_dup(&j, ov_get(&j, top, "sheet")); const char *as = f && *f ? f : k->folder ? "mongo" : wap_guess(k->path); const int nn = wap_flag(&j, top, "no_names");
            if (wap_dump_kind(as) < 0 && strcmp(as, "csv") && strcmp(as, "jsonl") && strcmp(as, "xlsx")) rc = vu_fail(err, sizeof err, VU_E_ARG, "there is no format '%s'", as);
            else rc = *what == 'l' ? wap_look(&t, k, as, sheet, nn, &out, err, sizeof err) : wap_import(&t, k, &j, top, as, sheet, nn, &out, &faults, err, sizeof err);
            free(f); free(sheet);
            { char *p = vu_join(k->dir, "/"); vso_hide(err, p); free(p); }
        } else if (to) {
            char *aside = NULL; const int whole = *what == 'b' || (wap_flag(&j, top, "all") && ov_get(&j, top, "format") >= 0 && ov_is(&j, ov_get(&j, top, "format"), "vcol"));
            if (!rel || !*rel || (host ? !vso_part_ok(rel, strlen(rel)) : !stays && folder >= a->nfolder && !(wap_is_pc(folder) && wap_root_of(a, folder, rel)))) rc = vu_fail(err, sizeof err, VU_E_ARG, "under which name?");
            else if (whose && whole && (rc = vdb_whole_file(l->f->path, l->f->who, err, sizeof err))) {}      /* it would be all of the file, byte by byte */
            else if (host && !(aside = wap_aside(l->f->path, err, sizeof err))) rc = VU_E_IO;
            else if (aside && (wap_note_take(l->f->note, aside), 0)) {}
            else if (!(rc = wap_below(stays || host ? 0 : folder, stays ? l->f->root : host ? aside : wap_root_of(a, folder, rel), rel, 1, &path, err, sizeof err)) && !(rc = wap_pc_change(a, stays || host ? 0 : folder, path, err, sizeof err))) {
                if (stays && l->f->note) wap_note_begin(l->f->note, job->id, 1, 1, l->f->path, path);
                if (*what == 'e') rc = wap_export(&t, path, rel, &j, top, &out, err, sizeof err);
                else if (!wap_ends(path, ".vcol")) rc = vu_fail(err, sizeof err, VU_E_ARG, "the name has to end with .vcol");
                else if (vu_exists(path)) rc = vu_fail(err, sizeof err, VU_E_EXISTS, "%s: it exists already", rel);
                else if (!(rc = rg_need(l->d, NULL, NULL, RG_SELECT, err, sizeof err)) && !(rc = wap_next(&t, "write", 0, err, sizeof err))) rc = vdb_backup(l->d->file, path, err, sizeof err);
                V9Stat st;
                if (!rc && !v9_stat(path, &st) && V9_ISREG(st.st_mode)) { if (out.n) out.n--; else vu_s(&out, "{"); vu_f(&out, "%s\"bytes\":%llu}", out.n > 1 ? "," : "", (unsigned long long)st.st_size); }
                if (!rc && host) { WapGive g = {job->w, &l->stop, {NULL, 0, 0}, (uint8_t *)edit_xmalloc(256 << 10)}; rc = wap_give_files(&g, path, rel, 5, err, sizeof err); free(g.b); free(g.o.p); }
            }
            if (aside) { if (rc < 0) { char *p = vu_join(aside, "/"); vso_hide(err, p); free(p); } wap_sweep(aside, 5); free(aside); }
        } else if (!strcmp(what, "verify")) { if (!(rc = whose ? vdb_whole_file(l->f->path, l->f->who, err, sizeof err) : VU_OK) && !(rc = wap_next(&t, "read", 0, err, sizeof err))) rc = vdb_verify(l->d, NULL, &out, err, sizeof err); }
        else if (!strcmp(what, "vacuum")) { if (!(rc = wap_next(&t, "write", 0, err, sizeof err))) rc = vdb_vacuum(l->d, NULL, err, sizeof err); }
        else rc = vu_fail(err, sizeof err, VU_E_UNSUPPORTED, "there is no such work");
        v9_work = NULL; HST_LEAVE();
    }
    if (rc < 0 && v9_told(&l->stop) && !(l->f->line && rc == VU_E_IO)) { snprintf(err, sizeof err, "stopped"); rc = VU_E_OTHER; faults.n = 0; }
    wap_work_over(job->w, rc, err, &out, &faults);
    wj_free(&j); free(what); free(json); free(rel); free(path); free(out.p); free(faults.p);
}
