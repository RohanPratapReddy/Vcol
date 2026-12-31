/* outside.c: part of view.c. Extern (35): the LibreOffice, the ffmpeg and the git of this computer, for the page, through utils/viewers/external and utils/versioning/external. See app.proto.
 *
 * Four threads of a connection: one for what is short, one for `look` and `convert`, which may take hours, one for git, one for compilers. The page never says where a program lies: it can switch on only one that is found in the usual places, else whoever
 * gets hold of a page could have any program started. No whole path goes to it. Copies that are made to be looked at belong to the connection and go with it. */
enum { WAPX_STATE = 1, WAPX_ON, WAPX_OFF, WAPX_CAN, WAPX_INFO, WAPX_WAVE, WAPX_FRAME, WAPX_LOOK, WAPX_CONVERT, WAPX_READ, WAPX_CLOSE, WAPX_GIT, WAPX_BUILD };
enum { WAPX_LIBREOFFICE = 1, WAPX_FFMPEG, WAPX_CODE };                /* program */
#define WAPX_MOST (1u << 20)                                          /* bytes of one read */
typedef int (*WapxAsk)(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
typedef struct { uint64_t program, what, folder, to_folder, at, most; char *rel, *to, *json, *copy; } WapxLooks;
typedef struct { WapConn *c; uint64_t id, last, done; WJBuf o; } WapxFar;

static int wapx_read(PbIn r, WapxLooks *q) {
    int bad = 0; memset(q, 0, sizeof *q);
    while (pb_next(&r)) {
        char **s = r.f == 4 ? &q->rel : r.f == 6 ? &q->to : r.f == 7 ? &q->json : r.f == 8 ? &q->copy : NULL; uint64_t *v = r.f == 1 ? &q->program : r.f == 2 ? &q->what : r.f == 3 ? &q->folder : r.f == 5 ? &q->to_folder : r.f == 9 ? &q->at : r.f == 10 ? &q->most : NULL;
        if (s) { free(*s); bad |= !(*s = wap_text(&r)); } else if (v && !r.w) *v = r.v;
    }
    return bad || r.bad;
}
static void wapx_free(WapxLooks *q) { free(q->rel); free(q->to); free(q->json); free(q->copy); }
static uint64_t wapx_what(PbIn r) { uint64_t what = 0; while (pb_next(&r)) if (r.f == 2 && !r.w) what = r.v; return what; }
static int wapx_side(PbIn r) { const uint64_t what = wapx_what(r); return what == WAPX_BUILD ? 8 : what == WAPX_GIT ? 4 : what == WAPX_LOOK || what == WAPX_CONVERT ? 3 : 2; }
static void wapx_far(void *ctx, uint64_t done, uint64_t total) {      /* how far it is: at most four times a second, and only when there is something new */
    WapxFar *f = (WapxFar *)ctx; const uint64_t now = sys_mono_ms(); if (!total || done == f->done || now - f->last < 250) return;
    f->last = now; f->done = done; wap_new(&f->o, f->id); const uint64_t at = pb_open(&f->o, 20); pb_str(&f->o, 1, "convert"); pb_num(&f->o, 2, done); pb_num(&f->o, 3, total); pb_shut(&f->o, at); (void)wap_out(f->c, &f->o, 0);
}
/* {"do":what, and what the page wants besides, but no names of files. *replace: it wants that. Without the last brace */
static int wapx_words(WJBuf *q, const char *what, const char *json, int *replace, char *err, size_t errlen) {
    static const char *const no[] = {"do", "path", "out", "id"}; WJDoc d; int rc = VU_OK;
    vu_f(q, "{\"do\":\"%s\"", what); if (!json || !*json) return VU_OK;
    wj_init(&d); const int64_t x = wj_parse(&d, (const uint8_t *)json, strlen(json));
    if (x < 0 || d.node[x].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "json has to be an object");
    for (size_t k = 0; k < sizeof no / sizeof *no && !rc; k++) if (ov_get(&d, x, no[k]) >= 0) rc = vu_fail(err, errlen, VU_E_PERM, "'%s' does not belong into json: files are said with folder and path", no[k]);
    if (!rc) {
        const int64_t r = ov_get(&d, x, "replace"); if (replace) *replace = r >= 0 && d.node[r].t == WJ_TRUE;
        uint64_t at = (uint64_t)x + 1; for (uint32_t k = 0; k < d.node[x].n; k += 2) { const uint64_t v = wj_next(&d, at); vu_s(q, ","); wj_dump(&d, at, 0, q); vu_s(q, ":"); wj_dump(&d, v, 0, q); at = wj_next(&d, v); }
    }
    wj_free(&d); return rc;
}
static void wapx_name(WJBuf *q, const char *key, const char *path) { vu_f(q, ",\"%s\":", key); wj_quote((const uint8_t *)path, strlen(path), 0, q); }
/* the answer to state, on and off, without the path: found says whether there is one */
static int wapx_say(const WJBuf *s, WJBuf *out, char *err, size_t errlen) {
    static const char *const key[] = {"name", "on", "version", "site"}; WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, s->p, s->n); if (x < 0) { wj_free(&d); return vu_fail(err, errlen, VU_E_OTHER, "an answer is broken"); }
    const int64_t p = ov_get(&d, x, "path"); vu_f(out, "{\"found\":%s", p >= 0 && d.node[p].t == WJ_STR ? "true" : "false");
    for (size_t k = 0; k < sizeof key / sizeof *key; k++) { const int64_t v = ov_get(&d, x, key[k]); if (v >= 0) { vu_f(out, ",\"%s\":", key[k]); wj_dump(&d, (uint64_t)v, 0, out); } }
    vu_s(out, "}"); wj_free(&d); return VU_OK;
}

/* ---- the copies. They are made by two threads and opened by a third: cmu */
static WapCopy *wap_copy_of(WapViews *w, const char *id) { for (int k = 0; k < WAP_COPIES && id; k++) if (w->copy[k].path && !strcmp(w->copy[k].id, id)) return &w->copy[k]; return NULL; }
static int wap_copy_drop(const char *id, char *err, size_t errlen) { char q[60]; WJBuf o = {NULL, 0, 0}; const int n = snprintf(q, sizeof q, "{\"do\":\"close\",\"id\":\"%s\"}", id), rc = vcol_office(q, (uint64_t)n, &o, err, errlen); free(o.p); return rc; }      /* both programs have theirs in one place */
/* where the copy is, and of which file it was made: the rights on that one count for it, too */
static int wap_copy_find(WapViews *w, const char *id, uint64_t *folder, char **rel, char **path, char *err, size_t errlen) {
    pthread_mutex_lock(&w->cmu); const WapCopy *y = wap_copy_of(w, id); if (y) { *folder = y->folder; *rel = vu_dup(y->rel, strlen(y->rel)); *path = vu_dup(y->path, strlen(y->path)); } pthread_mutex_unlock(&w->cmu);
    return y ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "there is no such copy");
}
static int wap_copy_new(WapViews *w, const WapxLooks *q, const WJBuf *s, WJBuf *out, char *err, size_t errlen) {
    WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, s->p, s->n); char *id = x < 0 ? NULL : vj_dup(&d, ov_get(&d, x, "id")), *path = x < 0 ? NULL : vj_dup(&d, ov_get(&d, x, "path")), *to = x < 0 ? NULL : vj_dup(&d, ov_get(&d, x, "to")); V9Stat st; int rc = VU_OK, k = 0; wj_free(&d);
    if (!id || strlen(id) != 16 || !path || !to || v9_stat(path, &st)) rc = vu_fail(err, errlen, VU_E_OTHER, "the copy is not there");
    else {
        pthread_mutex_lock(&w->cmu); while (k < WAP_COPIES && w->copy[k].path) k++;
        if (k == WAP_COPIES) rc = vu_fail(err, errlen, VU_E_LIMIT, "%d copies are there already: close one first", WAP_COPIES);
        else { WapCopy *y = &w->copy[k]; memcpy(y->id, id, 17); y->folder = q->folder; y->rel = vu_dup(q->rel, strlen(q->rel)); y->path = path; path = NULL; }
        pthread_mutex_unlock(&w->cmu);
    }
    if (!rc) vu_f(out, "{\"copy\":\"%s\",\"to\":\"%s\",\"bytes\":%llu}", id, to, VU_U(st.st_size)); else if (id) { char no[200]; (void)wap_copy_drop(id, no, sizeof no); }
    free(id); free(path); free(to); return rc;
}
static int wap_copy_shut(WapViews *w, const char *id, char *err, size_t errlen) {
    char *had = NULL, *rel = NULL; pthread_mutex_lock(&w->cmu); WapCopy *y = wap_copy_of(w, id); int rc = y ? wap_copy_drop(id, err, errlen) : vu_fail(err, errlen, VU_E_NOTFOUND, "there is no such copy");
    if (y && !rc) { had = y->path; rel = y->rel; memset(y, 0, sizeof *y); }
    pthread_mutex_unlock(&w->cmu); free(had); free(rel); return rc;
}
static void wap_copies_end(WapViews *w) { char no[200]; for (int k = 0; k < WAP_COPIES; k++) if (w->copy[k].path) { (void)wap_copy_drop(w->copy[k].id, no, sizeof no); free(w->copy[k].path); free(w->copy[k].rel); } }      /* its threads have ended */
/* a piece of a copy goes as Bytes, in front of Done, whose value is how many there were. The page asks for the next one when it wants it */
static int wap_copy_give(WapConn *c, uint64_t id, const char *text, const WapxLooks *q, int64_t *value, char *err, size_t errlen) {
    uint64_t folder = 0; char *rel = NULL, *path = NULL, *from = NULL; V9Stat st; int fd = -1, rc = wap_copy_find(c->views, q->copy, &folder, &rel, &path, err, errlen);
    if (!rc) rc = wap_view_file(c->a, text, folder, rel, RG_SELECT, 0, &from, err, errlen);
    if (!rc && ((fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0 || v9_fstat(fd, &st))) rc = vu_fail(err, errlen, VU_E_IO, "the copy cannot be read");
    if (!rc) {
        const uint64_t size = (uint64_t)st.st_size, left = q->at < size ? size - q->at : 0, most = q->most && q->most < WAPX_MOST ? q->most : WAPX_MOST, n = left < most ? left : most; uint8_t *b = (uint8_t *)edit_xmalloc((size_t)n + 1);
        if (n && read_full(fd, b, n, q->at) != (int64_t)n) rc = vu_fail(err, errlen, VU_E_IO, "the copy cannot be read");
        else { WJBuf o = {NULL, 0, 0}; wap_new(&o, id); const uint64_t at = pb_open(&o, 23); pb_num(&o, 2, size); if (n) pb_raw(&o, 3, b, n); pb_shut(&o, at); if (wap_out(c, &o, 0)) rc = vu_fail(err, errlen, VU_E_IO, "the connection broke"); *value = (int64_t)n; free(o.p); }
        free(b);
    }
    if (fd >= 0) v9_close_fd(fd);
    free(rel); free(path); free(from); return rc;
}

/* ---- code in a file system, with git. json is a question of utils/versioning/external/git/git.h; files of this computer are not said there but with to_folder and to_path (take: it is read, give: it is written).
 * With users the page does not say who it is: it is who has signed in, in the file system as the principal with that `signin`. One who has none there needs every right on the whole file, and is its administrator then */
typedef struct { uint64_t signin, id; int n; } WapxWho;
static int wapx_who_is(void *ctx, const VfsPrincipal *p) { WapxWho *w = (WapxWho *)ctx; if (p->signin == w->signin && p->kind == VFS_USER) { w->id = p->id; w->n++; } return 0; }
static int wapx_who(Wap *a, const WapAsked *j, Vfs *v, uint64_t folder, const char *rel, uint64_t *id, char *err, size_t errlen) {      /* id 0: the administrator */
    WapxWho who = {(uint64_t)j->user, 0, 0}; char *same = NULL; int rc = vfs_principals(v, wapx_who_is, &who, err, errlen); *id = 0;
    if (!rc && who.n > 1) return vu_fail(err, errlen, VU_E_PERM, "several users of this file system belong to this sign-in");
    if (rc || who.n) { *id = who.id; return rc; }
    rc = wap_view_file(a, j->text, folder, rel, RG_ALL, 0, &same, err, errlen); free(same); return rc ? vu_fail(err, errlen, VU_E_PERM, "this user is not known in this file system") : VU_OK;
}
static int wapx_git(Wap *a, const WapAsked *j, const WapxLooks *q, WJBuf *out, char *err, size_t errlen) {
    static const char reads[] = " info log show diff changed files read blame find blob give talks talk "; WJBuf w = {NULL, 0, 0}, s = {NULL, 0, 0}; char *what = NULL, *path = NULL, *other = NULL; int rc = VU_OK, replace = 0, by = 0; WJDoc d;
    wj_init(&d); const int64_t x = q->json ? wj_parse(&d, (const uint8_t *)q->json, strlen(q->json)) : -1; if (x < 0 || d.node[x].t != WJ_OBJ) { wj_free(&d); return vu_fail(err, errlen, VU_E_ARG, "json has to be an object"); }
    what = vj_dup(&d, ov_get(&d, x, "do")); const int take = what && !strcmp(what, "take"), give = what && !strcmp(what, "give"); int once = 0; vu_s(&w, "{");
    if (!what || strchr(what, ' ') || !strcmp(what, "on") || !strcmp(what, "off") || !strcmp(what, "state")) rc = vu_fail(err, errlen, VU_E_ARG, "json: do is one of the words in git.h that have a folder");
    uint64_t at = (uint64_t)x + 1; for (uint32_t k = 0; k < d.node[x].n && !rc; k += 2) {
        const uint64_t v = wj_next(&d, at); char *key = vj_dup(&d, (int64_t)at);
        if (!strcmp(key, "do") && once++) rc = vu_fail(err, errlen, VU_E_ARG, "'do' is there twice");
        else if ((take && !strcmp(key, "from")) || (give && !strcmp(key, "to"))) rc = vu_fail(err, errlen, VU_E_PERM, "'%s' does not belong into json: files are said with to_folder and to_path", key);
        else if (give && !strcmp(key, "replace")) replace = d.node[v].t == WJ_TRUE;
        else if (j->user && !strcmp(key, "by")) by = 1;               /* it is said below */
        else { if (w.n > 1) vu_s(&w, ","); wj_dump(&d, at, 0, &w); vu_s(&w, ":"); wj_dump(&d, v, 0, &w); }
        free(key); at = wj_next(&d, v);
    }
    wj_free(&d); char seek[40]; snprintf(seek, sizeof seek, " %.30s ", what ? what : ""); const int change = !strstr(reads, seek);
    if (!rc) rc = wap_view_file(a, j->text, q->folder, q->rel, change ? RG_SELECT | RG_INSERT | RG_UPDATE | RG_DELETE : RG_SELECT, 0, &path, err, errlen);
    if (!rc && (take || give) && !(rc = wap_view_file(a, j->text, q->to_folder, q->to, give ? RG_CREATE : RG_SELECT, give ? 1 + replace : 0, &other, err, errlen))) { wapx_name(&w, take ? "from" : "to", other); if (replace) vu_s(&w, ",\"replace\":true"); }
    if (!rc && j->user && by) { vu_s(&w, ",\"by\":{\"name\":"); vu_q(&w, j->name); vu_s(&w, ",\"mail\":\"\"}"); }
    vu_s(&w, "}"); Vfs *v = NULL; VfsOpt o; memset(&o, 0, sizeof o); o.read_only = !change;
    if (!rc && !(rc = vfs_open(path, &o, &v, err, errlen)) && j->user) { uint64_t id = 0; if (!(rc = wapx_who(a, j, v, q->folder, q->rel, &id, err, errlen)) && id) rc = vfs_as(v, id, err, errlen); }
    if (!rc) rc = vcol_git(v, (const char *)w.p, w.n, &s, err, errlen);
    if (v) { char no[300]; const int r = vfs_close(v, no, sizeof no); if (r && !rc) rc = vu_fail(err, errlen, r, "%s", no); }
    if (!rc && give) { V9Stat st; vu_f(out, "{\"bytes\":%llu}", v9_stat(other, &st) ? 0ull : VU_U(st.st_size)); } else if (!rc) wjb_put(out, s.p, s.n);
    free(w.p); free(s.p); free(what); free(path); free(other); return rc;
}

/* ---- code in a file system, with compilers. json is a question of utils/versioning/external/code/code.h. Who has signed in builds as that name, only when `vcol dev allow NAME` was said on this computer, only in a file which that person may also change, and never with less than all locks. Without users
 * the page is that of who sits here, as with the terminal. Where a program lies is not said by a page, and locks are not left out by one */
static int wapx_build(Wap *a, const WapAsked *j, const WapxLooks *q, WJBuf *out, char *err, size_t errlen) {
    static const char *const no[] = {"far", "user", "less"}; WJBuf w = {NULL, 0, 0}; char *what = NULL, *path = NULL; Vfs *v = NULL; int rc = VU_OK; WJDoc d; wj_init(&d); const int64_t x = q->json ? wj_parse(&d, (const uint8_t *)q->json, strlen(q->json)) : -1; if (x < 0 || d.node[x].t != WJ_OBJ) { wj_free(&d); return vu_fail(err, errlen, VU_E_ARG, "json has to be an object"); }
    what = vj_dup(&d, ov_get(&d, x, "do")); const int tools = what && (!strcmp(what, "tools") || !strcmp(what, "on") || !strcmp(what, "off")), change = what && (!strcmp(what, "keep") || !strcmp(what, "lock")), looks = what && (!strcmp(what, "languages") || !strcmp(what, "config") || !strcmp(what, "plan") || !strcmp(what, "look"));
    if (!what) rc = vu_fail(err, errlen, VU_E_ARG, "json: do is one of the words in code.h"); else if (!strcmp(what, "builders") || !strcmp(what, "allow") || !strcmp(what, "forbid")) rc = vu_fail(err, errlen, VU_E_PERM, "who may build here is said on the computer of this service: vcol dev %s", what);
    else if (tools && a->o->users && (!j->manage || strcmp(what, "tools"))) rc = vu_fail(err, errlen, VU_E_PERM, !j->manage ? "only who may manage the users sees the compilers of this computer" : "compilers are switched on the computer of this service: vcol dev %s NAME", what);
    for (size_t k = 0; k < sizeof no / sizeof *no && !rc; k++) if (ov_get(&d, x, no[k]) >= 0) rc = vu_fail(err, errlen, VU_E_PERM, "'%s' does not belong into json", no[k]);
    if (!rc && tools && ov_get(&d, x, "path") >= 0) rc = vu_fail(err, errlen, VU_E_PERM, "where a program lies is said on the computer of this service: vcol dev on NAME PATH");
    if (!rc) { wj_dump(&d, (uint64_t)x, 0, &w); if (j->user && !tools) { w.n--; vu_s(&w, ",\"far\":true,\"user\":"); vu_q(&w, j->name); vu_s(&w, "}"); } }
    wj_free(&d); VfsOpt o; memset(&o, 0, sizeof o); o.read_only = !change;
    if (!rc && !tools && !(rc = wap_view_file(a, j->text, q->folder, q->rel, !looks ? RG_SELECT | RG_INSERT | RG_UPDATE | RG_DELETE : RG_SELECT, 0, &path, err, errlen)) && !(rc = vfs_open(path, &o, &v, err, errlen)) && j->user) { uint64_t id = 0; if (!(rc = wapx_who(a, j, v, q->folder, q->rel, &id, err, errlen)) && id) rc = vfs_as(v, id, err, errlen); }
    if (!rc) rc = vcol_code(v, (const char *)w.p, w.n, out, err, errlen);
    if (v) { char e[300]; const int r = vfs_close(v, e, sizeof e); if (r && !rc) rc = vu_fail(err, errlen, r, "%s", e); }
    char *dir = NULL, e[200]; const char *home = getenv("HOME"); if (!rc) { wjb_put(out, "", 1); if (!vos_dir(VOS_CACHE, 0, &dir, e, sizeof e)) vso_hide((char *)out->p, dir); if (home && home[0] == '/' && home[1]) vso_hide((char *)out->p, home); out->n = strlen((const char *)out->p); }      /* what compilers say has whole paths in it */
    free(dir); free(w.p); free(what); free(path); return rc;
}

/* ---- one question */
static int wapx_git_self(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) { return vcol_git(NULL, ask, n, out, err, errlen); }      /* state, on, off */
static int wapx_does(WapConn *c, uint64_t id, const char *text, const WapxLooks *q, int64_t *value, WJBuf *out, char *err, size_t errlen) {
    static const WapxAsk ask[] = {vcol_office, vcol_ffmpeg, wapx_git_self}; static const char *const name[] = {"LibreOffice", "FFmpeg", "Git"}, *const link[] = {"libreoffice", "ffmpeg", "git"}; Wap *a = c->a; WJBuf w = {NULL, 0, 0}, s = {NULL, 0, 0}; char *path = NULL, *to = NULL; const char *what = NULL; const int film = q->program == WAPX_FFMPEG, code = q->program == WAPX_CODE, file = q->what >= WAPX_INFO && q->what <= WAPX_CONVERT; int replace = 0, rc = VU_OK;
    if (q->what == WAPX_READ) return wap_copy_give(c, id, text, q, value, err, errlen);
    if (q->what == WAPX_CLOSE) return wap_copy_shut(c->views, q->copy, err, errlen);
    if (q->what == WAPX_STATE) {
        vu_s(out, "["); for (int k = 0; k < 3 && !rc; k++) { s.n = 0; if (k) vu_s(out, ","); if (!(rc = ask[k]("{\"do\":\"state\"}", 14, &s, err, errlen))) rc = wapx_say(&s, out, err, errlen); }
        vu_s(out, "]"); free(s.p); return rc;
    }
    if (q->program < 1 || q->program > 3) return vu_fail(err, errlen, VU_E_ARG, "program: 1 is LibreOffice, 2 is ffmpeg, 3 is git");
    if (code && q->what != WAPX_ON && q->what != WAPX_OFF) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "git is not asked for that");
    switch (q->what) {
    case WAPX_ON: what = "on"; break;
    case WAPX_OFF: what = "off"; break;
    case WAPX_CAN: what = film ? "codecs" : "kinds"; break;
    case WAPX_INFO: what = film ? "info" : NULL; break;
    case WAPX_WAVE: what = film ? "wave" : NULL; break;
    case WAPX_FRAME: what = film ? "frame" : NULL; break;
    case WAPX_LOOK: what = "view"; break;
    case WAPX_CONVERT: what = "convert"; break;
    default: return vu_fail(err, errlen, VU_E_ARG, "a broken question");
    }
    if (!what) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "only ffmpeg is asked for that");
    if (file) {
        if (q->rel && wap_of_vcol(wap_tail(q->rel))) return vu_fail(err, errlen, VU_E_PERM, "%s: files of Vcol are not given to other programs", q->rel);
        rc = wap_view_file(a, text, q->folder, q->rel, RG_SELECT, 0, &path, err, errlen);
    }
    if (!rc) rc = wapx_words(&w, what, file ? q->json : NULL, &replace, err, errlen);
    if (!rc && file) wapx_name(&w, "path", path);
    if (!rc && q->what == WAPX_CONVERT && !(rc = wap_view_file(a, text, q->to_folder, q->to, RG_CREATE, replace ? 2 : 1, &to, err, errlen))) wapx_name(&w, "out", to);
    if (!rc) { vu_s(&w, "}"); rc = ask[q->program - 1]((const char *)w.p, w.n, &s, err, errlen); }
    if (rc == VU_E_NOTFOUND && q->what == WAPX_ON) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s was not found on this computer. Vcol does not come with it. If it lies in an unusual place, type there: vcol external link %s PATH", name[q->program - 1], link[q->program - 1]);
    if (!rc) {
        if (q->what == WAPX_ON || q->what == WAPX_OFF) rc = wapx_say(&s, out, err, errlen);
        else if (q->what == WAPX_FRAME || q->what == WAPX_LOOK) rc = wap_copy_new(c->views, q, &s, out, err, errlen);
        else { if (q->what == WAPX_CONVERT) rc = wap_view_say(a, q->to, 0, &s, err, errlen); if (!rc) wjb_put(out, s.p, s.n); }
    }
    free(w.p); free(s.p); free(path); free(to); return rc;
}
static int wapx_run(WapConn *c, const WapAsked *j, const volatile int *stop, int64_t *value, WJBuf *out, char *err, size_t errlen) {
    WapxLooks q; WapxFar f; char no[200], *d = NULL; memset(&f, 0, sizeof f); f.c = c; f.id = j->id; int rc;
    if (wapx_read(pb_in(j->p, j->n), &q)) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else { vcol_external_watch(stop, wapx_far, &f); rc = q.what == WAPX_GIT ? wapx_git(c->a, j, &q, out, err, errlen) : q.what == WAPX_BUILD ? wapx_build(c->a, j, &q, out, err, errlen) : wapx_does(c, j->id, j->text, &q, value, out, err, errlen); vcol_external_watch(NULL, NULL, NULL); }
    if (rc && !vos_dir(VOS_CACHE, 0, &d, no, sizeof no)) vso_hide(err, d);      /* the folders of this service go in wap_fail */
    free(d); free(f.o.p); wapx_free(&q); return rc;
}
