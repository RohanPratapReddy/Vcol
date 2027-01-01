/* disk.c: part of use.c. File systems: porting/tools/fs/fs.h does most of what is asked, here is who asks, what pages want at once, and what goes between a file system and the disk.
 *
 * WHO. Without users it is the administrator of the file system, or whom the page has chosen with `as`: that is only a view, as the account of this computer may do all with the file. With users it is the user of the file system
 * that has this `signin`; one who has none needs every right on the file and is its administrator, and only that one may choose somebody else.
 * The administrator of a file system need not have a right in its folders. So who is that and has chosen nobody sees the files as their owner does, the one of "/", and does what is the administrator's as such. */
#define WU_ASMANY 16
#define WU_TAKE (4u << 20)                                            /* bytes of one step from or to the disk */
typedef struct { uint64_t folder, user; char *rel; } WuAs;
typedef struct WuState WuState;
struct WuState { pthread_mutex_t mu; WuAs as[WU_ASMANY]; uint32_t next; char *sums_of; uint64_t sums_at, sums[5];
    struct WhbKnown *known; uint32_t nknown; struct WhbHeld *held; uint64_t holds;
    pthread_mutex_t dmu; char *drops; struct WdrOne *drop; uint32_t ndrop; struct WdrFile *coming; };      /* places.c */
static void whb_state_free(WuState *s); static void wdr_state_free(WuState *s); static void whb_lend(const WuAsk *q, const char *path);      /* of one connection; its two threads share it */
static WuState *wu_state_new(void) { WuState *s = (WuState *)edit_xcalloc(sizeof *s); pthread_mutex_init(&s->mu, NULL); pthread_mutex_init(&s->dmu, NULL); return s; }
static void wu_state_free(WuState *s) { if (!s) return; for (int k = 0; k < WU_ASMANY; k++) free(s->as[k].rel); free(s->sums_of); whb_state_free(s); wdr_state_free(s); pthread_mutex_destroy(&s->mu); pthread_mutex_destroy(&s->dmu); free(s); }
static uint64_t wu_as(const WuAsk *q, int set, uint64_t user) {       /* set: 1 it becomes user, 0: who is it */
    WuState *s = q->state; uint64_t was = 0; int at = -1; pthread_mutex_lock(&s->mu);
    for (int k = 0; k < WU_ASMANY; k++) if (s->as[k].rel && s->as[k].folder == q->folder && !strcmp(s->as[k].rel, q->rel)) { at = k; was = s->as[k].user; }
    if (set) {
        if (at < 0 && user) { at = (int)(s->next++ % WU_ASMANY); free(s->as[at].rel); s->as[at].rel = vu_dup(q->rel, strlen(q->rel)); s->as[at].folder = q->folder; }
        if (at >= 0) { s->as[at].user = user; if (!user) { free(s->as[at].rel); s->as[at].rel = NULL; } }
    }
    pthread_mutex_unlock(&s->mu); return was;
}
/* *own: who it is by signing in (0: the administrator), *user: whose rights count, 0: the administrator, both: nobody was chosen, so the work of the administrator is done too */
static int wu_vfs_who(const WuAsk *q, const char *path, int change, Vfs **v, uint64_t *own, uint64_t *user, int *both) {
    VfsOpt o; char e[300]; int log; *both = 0; *own = *user = 0; *v = NULL; memset(&o, 0, sizeof o); o.read_only = !change; int rc = vfs_open(path, &o, v, WU_ERR(q)); if (rc) { *v = NULL; return rc; }
    if (q->user) { WapAsked j; memset(&j, 0, sizeof j); j.user = q->user; j.text = (char *)(uintptr_t)q->text; rc = wapx_who(q->a, &j, *v, q->folder, q->rel, own, WU_ERR(q)); }
    *user = *own ? *own : wu_as(q, 0, 0);
    if (!rc && !*user && !(rc = vfs_logged(*v, &log, WU_ERR(q)))) { *both = 1; *user = (*v)->st.s[FSS_OWNER]; }      /* with it the state is known */
    if (*user == VFS_ADMIN) *user = 0;
    if (!rc && *user) rc = vfs_as(*v, *user, WU_ERR(q));
    if (rc) { vfs_close(*v, e, sizeof e); *v = NULL; }
    return rc;
}
static int wu_vfs(const WuAsk *q, const char *path, int change, Vfs **v) { uint64_t own, user; int both; return wu_vfs_who(q, path, change, v, &own, &user, &both); }

/* ---- everything below a folder, one folder after the other: `see` may ask v again. What somebody may not look into is left out. see: 1 ends it */
typedef struct { char *name, *path; int kind, mode; uint64_t id, size, perm, owner, group; int64_t mtime; uint16_t right; } WuEntry;
typedef struct { WuEntry *p; uint64_t n, cap; const char *in; } WuEntries;
static int wu_collect(void *who, const VfsEntry *e) {
    WuEntries *l = (WuEntries *)who; if (l->n == l->cap) { l->cap = l->cap * 2 + 32; l->p = (WuEntry *)conv_xrealloc(l->p, (size_t)l->cap * sizeof *l->p); }
    WuEntry *x = &l->p[l->n++]; memset(x, 0, sizeof *x); x->name = vu_dup(e->name, e->name_len); const size_t z = strlen(l->in) + e->name_len + 2; x->path = (char *)edit_xmalloc(z); snprintf(x->path, z, "%s/%s", strcmp(l->in, "/") ? l->in : "", x->name);
    x->kind = e->kind; x->mode = e->mode; x->id = e->id; x->size = e->size; x->perm = e->perm; x->owner = e->owner; x->group = e->group; x->mtime = e->mtime; x->right = e->right; if (!e->unicode) { free(x->name); x->name = NULL; } return 0;
}
static void wu_entries_free(WuEntries *l) { for (uint64_t k = 0; k < l->n; k++) { free(l->p[k].name); free(l->p[k].path); } free(l->p); memset(l, 0, sizeof *l); }
static int wu_walk(const WuAsk *q, Vfs *v, const char *path, uint32_t deep, int (*see)(void *who, const WuEntry *e), void *who) {
    WuEntries l = {NULL, 0, 0, path}; char e[400]; int rc = wu_left(q); if (rc) return rc;
    if (deep > VFS_DEEP_MOST) return vu_fail(WU_ERR(q), VU_E_LIMIT, "too many folders in each other");
    if ((rc = vfs_list(v, path, NULL, wu_collect, &l, e, sizeof e))) { wu_entries_free(&l); return deep && rc == VU_E_PERM ? VU_OK : deep && rc == VU_E_NOTFOUND ? VU_OK : vu_fail(WU_ERR(q), rc, "%s", e); }
    for (uint64_t k = 0; k < l.n && !rc; k++) { rc = see(who, &l.p[k]); if (!rc && l.p[k].kind == VFS_FOLDER) rc = wu_walk(q, v, l.p[k].path, deep + 1, see, who); }
    wu_entries_free(&l); return rc;
}
typedef struct { WJBuf *b; uint64_t n, most, owner, files, seen; const char *text; int folders; } WuSeen;
static int wu_count_it(void *who, const WuEntry *e) { WuSeen *s = (WuSeen *)who; s->seen++; if (e->kind != VFS_FOLDER && (!s->owner || e->owner == s->owner)) s->files++; return s->most && s->seen >= s->most; }
static int wu_walk_it(void *who, const WuEntry *e) {
    WuSeen *s = (WuSeen *)who; if (!e->name || (e->kind == VFS_FOLDER && !s->folders)) return 0;
    vu_s(s->b, s->n++ ? ",{" : "{"); wu_q(s->b, "path", e->path); wu_q(s->b, "kind", pf_kind[e->kind & 3]); wu_n(s->b, "size", e->size); wu_i(s->b, "mtime_ms", e->mtime / 1000000); wu_n(s->b, "id", e->id); wu_q(s->b, "mode", pf_mode[e->mode]);
    wu_n(s->b, "perm", e->perm); wu_n(s->b, "owner", e->owner); wu_n(s->b, "group", e->group); vu_s(s->b, "}"); return s->n >= s->most;
}
static int wu_within(const char *s, const char *t) {                  /* is t in s? capital and small letters of ASCII are the same */
    const size_t n = strlen(t); for (; *s; s++) { size_t k = 0; while (k < n && s[k] && tolower((unsigned char)s[k]) == tolower((unsigned char)t[k])) k++; if (k == n) return 1; } return !n;
}
static int wu_find_it(void *who, const WuEntry *e) {
    WuSeen *s = (WuSeen *)who; if (e->kind != VFS_FOLDER) s->seen++;
    if (!e->name || !wu_within(e->name, s->text)) return 0;
    if (s->n >= s->most) return 1;
    vu_s(s->b, s->n++ ? ",{" : "{"); wu_q(s->b, "path", e->path); wu_q(s->b, "kind", pf_kind[e->kind & 3]); vu_s(s->b, "}"); return 0;
}
static int wu_fs_find(const WuAsk *q, Vfs *v, const char *path, uint64_t user, const char *in, WJBuf *out) {      /* names first, then lines of texts */
    char *text = wu_text(q, "text"); const int64_t m = wu_int(q, "most", 1000); WuSeen s; memset(&s, 0, sizeof s); s.b = out; s.most = m > 0 && m < 100000 ? (uint64_t)m : 100000; s.text = text; int rc, more = 0;
    if (!text || !*text) { free(text); return vu_fail(WU_ERR(q), VU_E_ARG, "which text?"); }
    vu_s(out, "{\"hits\":["); if ((rc = wu_walk(q, v, in, 0, wu_find_it, &s)) > 0) { rc = 0; more = 1; }
    if (!rc && !more && wu_yes(q, "inside") && s.n < s.most) {
        WJBuf w = {NULL, 0, 0}, r = {NULL, 0, 0}; WJDoc d; VcolSearchMay may; memset(&may, 0, sizeof may); may.user = user; may.all_files = !user; vu_s(&w, "{\"do\":\"find\",\"regex\":false,\"program\":\"none\""); wu_q(&w, "pattern", text); wu_q(&w, "disk", path);
        if (strcmp(in, "/")) wu_q(&w, "in", in);
        wu_n(&w, "most", s.most - s.n); wu_n(&w, "bytes", WAPS_MOST); vu_s(&w, "}"); wj_init(&d);
        if (!(rc = vcol_search_as(&may, (const char *)w.p, w.n, &r, WU_ERR(q)))) {
            const int64_t x = wj_parse(&d, r.p, r.n), l = x < 0 ? -1 : ov_get(&d, x, "hits"), nx = x < 0 ? -1 : ov_get(&d, x, "next"); uint64_t at = (uint64_t)l + 1; more = nx >= 0 && d.node[nx].t != WJ_NULL;
            for (uint64_t k = 0; l >= 0 && k < d.node[l].n; k++, at = wj_next(&d, at)) {
                char *p = vj_dup(&d, ov_get(&d, (int64_t)at, "path")), *t = vj_dup(&d, ov_get(&d, (int64_t)at, "text")); const int64_t line = vj_int(&d, (int64_t)at, "line", 0);
                if (p) { vu_s(out, s.n++ ? ",{" : "{"); wu_q(out, "path", p); wu_q(out, "kind", "file"); if (line) wu_i(out, "line", line); if (t) wu_q(out, "text", t); vu_s(out, "}"); }
                free(p); free(t);
            }
        }
        wj_free(&d); free(w.p); free(r.p);
    }
    vu_f(out, "],\"seen\":%llu,\"more\":%s}", VU_U(s.seen), more ? "true" : "false"); free(text); return rc;
}

/* ---- what the first page shows. v: the administrator; user: who looks */
typedef struct { WJBuf *b; uint64_t n, user; const uint64_t *in; uint32_t nin; char *name; } WuPeople;
static int wu_named(const WuPeople *l, uint64_t id) { if (!l->user || id == l->user || id == VFS_EVERYBODY) return 1; for (uint32_t k = 0; k < l->nin; k++) if (l->in[k] == id) return 1; return 0; }
static int wu_person(void *who, const VfsPrincipal *p) { WuPeople *l = (WuPeople *)who; if (p->id == (l->user ? l->user : VFS_ADMIN)) { free(l->name); l->name = vu_dup(p->name, strlen(p->name)); } if (wu_named(l, p->id)) { PfList x = {l->b, l->n++, 0}; pf_user(&x, p); } return 0; }
static int wu_member(void *who, const VfsMember *m) { WuPeople *l = (WuPeople *)who; if (!l->user || m->member == l->user) { PfList x = {l->b, l->n++, 0}; pf_member(&x, m); } return 0; }
typedef struct { uint64_t of, *p; uint32_t n; } WuGroups;
static int wu_group_of(void *who, const VfsMember *m) { WuGroups *g = (WuGroups *)who; if (m->member == g->of) { g->p = (uint64_t *)conv_xrealloc(g->p, (g->n + 1ull) * 8); g->p[g->n++] = m->of; } return 0; }
static int wu_fs_facts(const WuAsk *q, const char *path, WJBuf *out) {
    Vfs *v = NULL; uint64_t own, user, sum[5] = {0}; char e[300]; V9Stat st; int both, rc = wu_vfs_who(q, path, 0, &v, &own, &user, &both); if (rc) return rc;
    if (user) rc = vfs_as(v, VFS_ADMIN, WU_ERR(q));                           /* who this is, is clear now; what others are called is told only to the administrator, also while that one looks as somebody else */
    WuGroups g = {own, NULL, 0}; if (!rc && own) rc = vfs_members(v, wu_group_of, &g, WU_ERR(q));
    WuPeople l = {out, 0, own, g.p, g.n, NULL}, name = {NULL, 0, user, NULL, 0, NULL}; WJBuf none = {NULL, 0, 0}; name.b = &none;
    if (!rc && !(rc = vfs_principals(v, wu_person, &name, WU_ERR(q)))) {
        vu_s(out, "{\"user\":{"); wu_n(out, "id", user ? user : VFS_ADMIN); wu_q(out, "name", name.name ? name.name : ""); vu_s(out, "},\"users\":["); rc = vfs_principals(v, wu_person, &l, WU_ERR(q));
        vu_s(out, "],\"members\":["); l.n = 0; if (!rc) rc = vfs_members(v, wu_member, &l, WU_ERR(q));
        vu_s(out, "]");
    }
    if (!rc) {                                                        /* counting reads the whole tree: once for each state */
        const uint64_t now = v->st.s[FSS_COMMITS]; WuState *s = q->state; pthread_mutex_lock(&s->mu); const int have = s->sums_of && !strcmp(s->sums_of, path) && s->sums_at == now; if (have) memcpy(sum, s->sums, sizeof sum); pthread_mutex_unlock(&s->mu);
        if (!have && !(rc = vfs_sums(v, sum, WU_ERR(q)))) { pthread_mutex_lock(&s->mu); free(s->sums_of); s->sums_of = vu_dup(path, strlen(path)); s->sums_at = v->st.s[FSS_COMMITS]; memcpy(s->sums, sum, sizeof sum); pthread_mutex_unlock(&s->mu); }
    }
    if (!rc) {
        uint64_t size = v9_stat(path, &st) ? 0 : (uint64_t)st.st_size; const uint64_t files = v->st.s[FSS_FILE]; for (uint64_t k = 1; k <= files; k++) { char *p = fsd_path(v, k, ""); if (!v9_stat(p, &st)) size += (uint64_t)st.st_size; free(p); }
        wu_q(out, "mode", pf_mode[v->st.s[FSS_MODE] % 3]); wu_n(out, "files", sum[0]); wu_n(out, "folders", sum[1]); wu_n(out, "bytes", sum[2]); wu_n(out, "older", sum[3]); wu_n(out, "unused", sum[4]); wu_n(out, "size", size);
        wu_n(out, "most", v->st.s[FSS_KEEP]); wu_n(out, "gap_ms", v->st.s[FSS_GAP]); wu_n(out, "data_files", v->st.s[FSS_FILE_MOST]); vu_s(out, "}");
    }
    free(name.name); free(l.name); free(none.p); free(g.p); vfs_close(v, e, sizeof e); return rc;
}
static int wu_fs_list(const WuAsk *q, Vfs *v, const char *in, WJBuf *out) {      /* as the engine lists it, and how many files are below each folder */
    PfList one = {NULL, 0, 0}; WuEntries l = {NULL, 0, 0, in}; WJBuf b = {NULL, 0, 0}; one.b = &b; uint64_t room = 50000; char e[400]; int rc = vfs_list(v, in, NULL, wu_collect, &l, WU_ERR(q)), left; vu_s(out, "[");
    for (uint64_t k = 0; k < l.n && !rc; k++) {
        VfsEntry x; if ((left = vfs_stat(v, l.p[k].path, &x, e, sizeof e))) { if (left == VU_E_NOTFOUND || left == VU_E_PERM) continue; rc = vu_fail(WU_ERR(q), left, "%s", e); break; }      /* gone since; or only its name may be seen */
        b.n = 0; one.n = 0; (void)pf_see(&one, &x); if (out->p[out->n - 1] != '[') vu_s(out, ","); wjb_put(out, b.p, b.n - 1);
        if (x.kind == VFS_FOLDER && room) { WuSeen s; memset(&s, 0, sizeof s); s.most = room; rc = wu_walk(q, v, l.p[k].path, 1, wu_count_it, &s); room -= s.seen < room ? s.seen : room; if (!rc) wu_n(out, "files", s.files); else if (rc > 0) { rc = 0; room = 0; } }
        vu_s(out, "}");
    }
    vu_s(out, "]"); wu_entries_free(&l); free(b.p); return rc;
}

/* ---- between it and the disk */
static int wu_fs_take(const WuAsk *q, Vfs *v, const char *from, const char *path, uint64_t user) {      /* the bytes come in under another name, so that nobody sees half a file; one with names, versions or attributes stays the same file */
    V9Stat st; VfsEntry was; char e[400], tail[40]; uint8_t r[8]; uint8_t *b = (uint8_t *)edit_xmalloc(WU_TAKE); FILE *f = v9_fopen(from, "rb"); int rc = f && !v9_stat(from, &st) ? VU_OK : vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be read", q->to);
    const int there = !rc && !vfs_stat(v, path, &was, e, sizeof e); size_t n = rc ? 0 : fread(b, 1, WU_TAKE, f); uint64_t at = n; char *as = NULL; const char *to = path; const uint64_t all = rc ? 0 : (uint64_t)st.st_size;
    if (!rc && there && was.kind != VFS_FILE) rc = vu_fail(WU_ERR(q), VU_E_EXISTS, "%s is there already and is no file", path);
    const int keep = there && (was.names > 1 || was.versions || was.attributes || v->st.s[FSS_KEEP]);
    if (!rc && keep && there && was.size) { uint64_t no; rc = vfs_version_save(v, path, &no, WU_ERR(q)); if (rc == VU_E_PERM) { rc = 0; *q->err = 0; } }
    if (!rc && n == WU_TAKE && !keep) { if (v9_random_bytes(r, 8)) rc = vu_fail(WU_ERR(q), VU_E_IO, "no random numbers"); else { snprintf(tail, sizeof tail, ".vcol-part-%llu", VU_U(vcf_g(r))); const char *s = strrchr(path, '/'); char *up = vu_dup(path, s ? (size_t)(s - path) + 1 : 0); to = as = vu_join(up, tail); free(up); } }
    int begun = 0; if (!rc && !(rc = vfs_put(v, to, b, n, WU_ERR(q)))) begun = 1;
    while (!rc && n == WU_TAKE) { n = fread(b, 1, WU_TAKE, f); if (n && !(rc = wu_left(q))) rc = vfs_write(v, to, at, b, n, WU_ERR(q)); at += n; wu_tell((void *)(uintptr_t)q, at, all); }
    if (!rc && ferror(f)) rc = vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be read to its end", q->to);
    if (!rc && as) rc = vfs_move(v, as, path, 1, WU_ERR(q));
    if (rc && as && begun) (void)vfs_remove(v, as, e, sizeof e);
    if (!rc) (void)vfs_time(v, path, vu_mtime_ns(&st), e, sizeof e);
    if (!rc && wu_has(q, "group")) { const int64_t g = wu_int(q, "group", 0); if (g > 0 && !(rc = vfs_stat(v, path, &was, WU_ERR(q)))) rc = vfs_owner(v, path, there ? was.owner : user ? user : VFS_ADMIN, (uint64_t)g, WU_ERR(q)); }
    if (f) fclose(f);
    free(as); free(b); return rc;
}
typedef struct { const WuAsk *q; Vfs *v; uint64_t files, bytes, all; WJBuf notes; } WuOut;
static void wu_note(WuOut *o, const char *path, const char *error) { vu_s(&o->notes, o->notes.n ? ",{" : "{"); wu_q(&o->notes, "path", path); wu_q(&o->notes, "error", error); vu_s(&o->notes, "}"); }
/* to: always a new name, below a folder that the page has chosen. What cannot be taken out is told, the rest goes on; only a stop ends it */
static int wu_fs_out(WuOut *o, const char *path, const char *to, const char *name, int deep) {
    VfsEntry e; char err[600]; int rc = wu_left(o->q); if (rc) return rc;
    if (!vso_part_ok(name, strlen(name))) { wu_note(o, path, "a file on the disk cannot have this name here"); return VU_OK; }
    if ((rc = vfs_stat(o->v, path, &e, err, sizeof err))) { wu_note(o, path, err); return VU_OK; }
    if (e.kind == VFS_LINK) { wu_note(o, path, "links are not taken out"); return VU_OK; }
    if (deep > (int)VFS_DEEP_MOST) { wu_note(o, path, "too many folders in each other"); return VU_OK; }
    const int64_t mtime = e.mtime; const int mode = e.mode == VFS_LINUX ? (int)(e.perm & 0777) : -1;
    if (e.kind == VFS_FOLDER) {
        if (sys_mkdir(to, 0777)) { wu_note(o, path, errno == EEXIST ? "a folder of this name is there already" : strerror(errno)); return VU_OK; }
        WuEntries l = {NULL, 0, 0, path}; if (vfs_list(o->v, path, NULL, wu_collect, &l, err, sizeof err)) wu_note(o, path, err);
        for (uint64_t k = 0; k < l.n && !rc; k++) { if (!l.p[k].name) { wu_note(o, path, "a name in it is no text"); continue; } char *t = vu_path(to, l.p[k].name); rc = wu_fs_out(o, l.p[k].path, t, l.p[k].name, deep + 1); free(t); }
        wu_entries_free(&l); return rc;
    }
    if (!(e.right & VFS_EXPORT)) { wu_note(o, path, "this user may not take it out"); return VU_OK; }
    FILE *f = v9_fopen(to, "wbx"); if (!f) { wu_note(o, path, errno == EEXIST ? "a file of this name is there already" : strerror(errno)); return VU_OK; }
    uint8_t *b = (uint8_t *)edit_xmalloc(WU_TAKE); uint64_t got = 0, at = 0; const uint64_t size = e.size; int bad = 0;
    for (; at < size && !bad && !(rc = wu_left(o->q)); at += got) { bad = vfs_read(o->v, path, at, b, WU_TAKE, &got, err, sizeof err); if (!bad && !got) break; if (!bad && fwrite(b, 1, (size_t)got, f) != got) { bad = 1; snprintf(err, sizeof err, "it cannot be written: %s", strerror(errno)); } o->bytes += got; wu_tell((void *)(uintptr_t)o->q, o->bytes, o->all); }
    if (!bad && !rc && (vfs_stat(o->v, path, &e, err, sizeof err) || e.size != size || e.mtime != mtime)) { bad = 1; snprintf(err, sizeof err, "it was changed while it was read"); }
    if (fclose(f) && !bad) { bad = 1; snprintf(err, sizeof err, "it cannot be written: %s", strerror(errno)); }
    free(b); if (bad || rc) { v9_unlink(to); if (bad) wu_note(o, path, err); return rc; }
    o->files++;
#ifndef _WIN32
    const mode_t u = umask(077); umask(u); if (mode >= 0) (void)chmod(to, ((mode_t)mode & ~u) | 0600);
    struct timespec t[2]; int64_t s = mtime / 1000000000, ns = mtime % 1000000000; if (ns < 0) { ns += 1000000000; s--; } t[0].tv_sec = 0; t[0].tv_nsec = UTIME_OMIT; t[1].tv_sec = (time_t)s; t[1].tv_nsec = (long)ns; (void)utimensat(AT_FDCWD, to, t, AT_SYMLINK_NOFOLLOW);
#else
    (void)mode;
#endif
    return VU_OK;
}
static int wu_fs_outs(const WuAsk *q, Vfs *v, const char *dir, WJBuf *out) {
    const int64_t l = ov_get(&q->d, q->x, "paths"); WuOut o; memset(&o, 0, sizeof o); o.q = q; o.v = v; int rc = VU_OK; char e[400]; if (l < 0 || q->d.node[l].t != WJ_ARR || !q->d.node[l].n) return vu_fail(WU_ERR(q), VU_E_ARG, "which files?");
    uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; k < q->d.node[l].n; k++, at = wj_next(&q->d, at)) { char *p = vj_dup(&q->d, (int64_t)at); VfsEntry x; if (p && !vfs_stat(v, p, &x, e, sizeof e) && x.kind == VFS_FILE) o.all += x.size; else o.all = 0, k = q->d.node[l].n; free(p); }      /* with a folder nobody knows it before */
    at = (uint64_t)l + 1; for (uint64_t k = 0; k < q->d.node[l].n && !rc; k++, at = wj_next(&q->d, at)) {
        char *p = vj_dup(&q->d, (int64_t)at); if (!p || *p != '/') rc = vu_fail(WU_ERR(q), VU_E_ARG, "a path in it begins with /");
        else { const char *n = strrchr(p, '/') + 1; char *t = vu_path(dir, *n ? n : "files"); rc = wu_fs_out(&o, p, t, *n ? n : "files", 0); free(t); }
        free(p);
    }
    if (!rc) { vu_f(out, "{\"files\":%llu,\"notes\":[", VU_U(o.files)); if (o.notes.n) wjb_put(out, o.notes.p, o.notes.n); vu_s(out, "]}"); }
    free(o.notes.p); return rc;
}

/* ---- as folders of this computer. They belong to the service and last as long as it does, not as long as the page: with one of them it stays when the last page has gone */
struct WapMount { struct WapMount *next; char *file, *folder, *say_file, *say_folder, *user, err[600]; VmtOpt o; int64_t since, by; volatile int stop; int state; Wap *a; pthread_t t; };      /* state: 0 begins, 1 is there, 2 has ended */
static void wu_mount_there(void *who) { struct WapMount *m = (struct WapMount *)who; pthread_mutex_lock(&m->a->mm); m->state = 1; pthread_cond_broadcast(&m->a->mcond); pthread_mutex_unlock(&m->a->mm); }
static void *wu_mount_run(void *who) {
    struct WapMount *m = (struct WapMount *)who; const int rc = vfs_mount(m->file, m->folder, &m->o, &m->stop, wu_mount_there, m, m->err, sizeof m->err);
    if (rc) vcol_log_emit(VCOL_LVL_WARN, VCOL_SUB_PORT, __FILE__, __LINE__, __func__, "a folder ended: %s", m->err); else *m->err = 0;
    pthread_mutex_lock(&m->a->mm); m->state = 2; pthread_cond_broadcast(&m->a->mcond); pthread_mutex_unlock(&m->a->mm); return NULL;
}
static void wu_mount_free(struct WapMount *m) { pthread_join(m->t, NULL); free(m->file); free(m->folder); free(m->say_file); free(m->say_folder); free(m->user); free(m); }
static int wap_mounted(Wap *a) {                                      /* how many there are; those that have ended by themselves go */
    int n = 0; struct WapMount *dead = NULL; pthread_mutex_lock(&a->mm);
    for (struct WapMount **p = &a->mount; *p;) { struct WapMount *m = *p; if (m->state == 2 && !m->stop) { *p = m->next; m->next = dead; dead = m; } else { n++; p = &m->next; } }
    pthread_mutex_unlock(&a->mm); while (dead) { struct WapMount *m = dead; dead = m->next; wu_mount_free(m); } return n;
}
static void wap_mounts_end(Wap *a) {
    pthread_mutex_lock(&a->mm); struct WapMount *l = a->mount; a->mount = NULL; for (struct WapMount *m = l; m; m = m->next) __atomic_store_n(&m->stop, 1, __ATOMIC_RELEASE); pthread_mutex_unlock(&a->mm);
    while (l) { struct WapMount *m = l; l = m->next; wu_mount_free(m); }      /* everything is written then */
}
static int wu_mount(WuAsk *q, const char *path) {
    if (q->to_folder >= q->a->nfolder) return vu_fail(WU_ERR(q), VU_E_ARG, "which folder?");
    char *dir = NULL, e[300]; uint64_t own, user; Vfs *v = NULL; int both, rc = q->user && !q->manage ? vu_fail(WU_ERR(q), VU_E_PERM, "a folder of this computer is made by the account of this service: only who may manage the users does that") : wu_other(q, RG_ALL, WU_DIR, &dir); if (rc) return rc;
    if ((rc = wu_vfs_who(q, path, 0, &v, &own, &user, &both))) { free(dir); return rc; }
    struct WapMount *m = (struct WapMount *)edit_xcalloc(sizeof *m); WuPeople name = {NULL, 0, user, NULL, 0, NULL}; WJBuf none = {NULL, 0, 0}; name.b = &none; if (!vfs_as(v, VFS_ADMIN, e, sizeof e)) (void)vfs_principals(v, wu_person, &name, e, sizeof e);
    vfs_close(v, e, sizeof e); free(none.p); m->user = name.name ? name.name : vu_dup("", 0);
    m->a = q->a; m->file = vu_dup(path, strlen(path)); m->folder = dir; m->o.user = user; m->o.read_only = wu_yes(q, "read_only"); m->o.no_exec = wu_yes(q, "no_exec"); m->o.allow_other = wu_yes(q, "allow_other"); m->o.sync = wu_yes(q, "sync"); m->since = vu_now_ms(); m->by = q->user;
    m->say_file = vu_dup(q->rel, strlen(q->rel)); m->say_folder = *q->to ? vu_path(q->a->folder[q->to_folder].name, q->to) : vu_dup(q->a->folder[q->to_folder].name, strlen(q->a->folder[q->to_folder].name));
    pthread_mutex_lock(&q->a->mm); if (pthread_create(&m->t, NULL, wu_mount_run, m)) { pthread_mutex_unlock(&q->a->mm); free(m->file); free(m->folder); free(m->say_file); free(m->say_folder); free(m->user); free(m); return vu_fail(WU_ERR(q), VU_E_FULL, "no more threads"); }
    while (!m->state) pthread_cond_wait(&q->a->mcond, &q->a->mm);
    if (m->state == 1) { m->next = q->a->mount; q->a->mount = m; pthread_mutex_unlock(&q->a->mm); return VU_OK; }
    pthread_mutex_unlock(&q->a->mm); WJBuf t = {NULL, 0, 0}; const char *s = *m->err ? m->err : "it ended at once"; wjb_put(&t, s, strlen(s) + 1); wap_mute(q->a, (char *)t.p); rc = vu_fail(WU_ERR(q), VU_E_IO, "%s", (char *)t.p); free(t.p); wu_mount_free(m); return rc;
}
static int wu_unmount(WuAsk *q) {
    char *folder = wu_text(q, "folder"), e[600] = ""; struct WapMount *m = NULL, **p; int rc = VU_E_NOTFOUND; pthread_mutex_lock(&q->a->mm);
    for (p = &q->a->mount; *p && !m; p = &(*p)->next) if (folder && !strcmp((*p)->say_folder, folder) && (*p)->state == 1 && (!q->user || q->manage)) { m = *p; break; }
    char *at = m ? vu_dup(m->folder, strlen(m->folder)) : NULL; pthread_mutex_unlock(&q->a->mm);
    if (!at) { rc = vu_fail(WU_ERR(q), rc, "%s: this service has connected no such folder", folder ? folder : ""); free(folder); return rc; }
    if (!(rc = vfs_unmount(at, e, sizeof e))) for (int k = 0; k < 3000 && !rc; k++) { pthread_mutex_lock(&q->a->mm); int gone = 1; for (struct WapMount *x = q->a->mount; x; x = x->next) if (!strcmp(x->folder, at) && x->state != 2) gone = 0; pthread_mutex_unlock(&q->a->mm); if (gone) break; v9_sleep_ms(10); }
    else rc = rc == VU_E_BUSY ? vu_fail(WU_ERR(q), VU_E_BUSY, "a program still uses %s: close its files first", folder) : vu_fail(WU_ERR(q), rc, "%s cannot be taken off", folder);
    if (!rc) (void)wap_mounted(q->a);
    free(at); free(folder); return rc;
}
typedef struct { const WuAsk *q; WJBuf *out; } WuMounts;
static int wu_mounts_see(void *who, const char *file, const char *folder, int read_only) {      /* under q->a->mm */
    const WuMounts *l = (const WuMounts *)who; const Wap *a = l->q->a; const struct WapMount *m = a->mount; while (m && strcmp(m->folder, folder)) m = m->next;
    if (!m && l->q->user) return 0;                                   /* what others of this computer do is not for everybody who signs in */
    vu_s(l->out, l->out->p[l->out->n - 1] == '[' ? "{" : ",{"); wu_q(l->out, "folder", m ? m->say_folder : wap_tail(folder)); wu_q(l->out, "file", m ? m->say_file : wap_tail(file)); wu_q(l->out, "user", m ? m->user : ""); wu_b(l->out, "read_only", read_only);
    wu_i(l->out, "since", m ? m->since : 0); wu_b(l->out, "mine", m && (!l->q->user || l->q->manage)); vu_s(l->out, "}"); return 0;
}

/* ---- the audit trail of this file: a file of its own, whose name the program was started with */
typedef struct { uint64_t *id; char **name; uint32_t n; } WuWho;
static int wu_who_add(void *who, const VfsPrincipal *p) { WuWho *w = (WuWho *)who; if (!(w->n & 63)) { w->id = (uint64_t *)conv_xrealloc(w->id, (w->n + 64ull) * 8); w->name = (char **)conv_xrealloc(w->name, (w->n + 64ull) * sizeof *w->name); } w->id[w->n] = p->id; w->name[w->n++] = vu_dup(p->name, strlen(p->name)); return 0; }
static const char *wu_who_is(const WuWho *w, uint64_t id) { for (uint32_t k = 0; k < w->n; k++) if (w->id[k] == id) return w->name[k]; return NULL; }
static void wu_who_free(WuWho *w) { for (uint32_t k = 0; k < w->n; k++) free(w->name[k]); free(w->id); free(w->name); }
static int64_t wu_iso(const char *s) {                                /* 2026-12-31T01:50:05.866282Z -> ms since 1970 */
    int y, mo, d, h, mi, se, ms = 0; if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d.%3d", &y, &mo, &d, &h, &mi, &se, &ms) < 6) return 0;
    y -= mo <= 2; const int64_t era = y / 400, yoe = y - era * 400, doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return ((days * 24 + h) * 60 + mi) * 60000 + se * 1000ll + ms;
}
static int wu_trail(const WuAsk *q, const char *path, Vfs *v, uint64_t user, WJBuf *out) {
    char *file = vcol_audit_running(NULL, NULL) == 1 ? vaud_where() : NULL; const int64_t m = wu_int(q, "most", 1000); const uint64_t most = m > 0 && m < 100000 ? (uint64_t)m : 100000; VfsEntry top; int rc = VU_OK;
    if (!file) { vu_s(out, "{\"on\":false,\"lines\":[]}"); return VU_OK; }
    if (user && !(rc = vfs_stat(v, "/", &top, WU_ERR(q))) && !(top.right & VFS_AUDIT)) rc = vu_fail(WU_ERR(q), VU_E_PERM, "this user may not read the audit trail");
    V9Stat st; const int fd = rc ? -1 : v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (!rc && (fd < 0 || v9_fstat(fd, &st))) rc = vu_fail(WU_ERR(q), VU_E_IO, "the trail cannot be read");
    const uint64_t size = rc ? 0 : (uint64_t)st.st_size, from = size > (64ull << 20) ? size - (64ull << 20) : 0, n = size - from; uint8_t *t = (uint8_t *)edit_xmalloc((size_t)n + 1); if (!rc && read_full(fd, t, n, from) != (int64_t)n) rc = vu_fail(WU_ERR(q), VU_E_IO, "the trail cannot be read"); if (fd >= 0) v9_close_fd(fd);
    WuWho w; memset(&w, 0, sizeof w); if (!rc && !(rc = vfs_as(v, VFS_ADMIN, WU_ERR(q)))) rc = vfs_principals(v, wu_who_add, &w, WU_ERR(q));
    uint64_t some = 0; vu_s(out, "{\"on\":true,\"lines\":[");
    for (uint64_t e = n; e && !rc && some < most;) {                  /* the newest first */
        uint64_t a = e; while (a && t[a - 1] != '\n') a--;
        WJDoc d; wj_init(&d); const int64_t x = e > a && (a || !from) ? wj_parse(&d, t + a, e - a) : -1; char *on = x < 0 ? NULL : vj_dup(&d, ov_get(&d, x, "resource"));
        if (on && !strcmp(on, path)) {
            char *what = vj_dup(&d, ov_get(&d, x, "action")), *time_ = vj_dup(&d, ov_get(&d, x, "time")), *is = vj_dup(&d, ov_get(&d, x, "outcome")); const int64_t meta = ov_get(&d, x, "meta"), z = meta >= 0 ? meta : x; char *at = vj_dup(&d, ov_get(&d, z, "path")); const int64_t who = vj_int(&d, z, "user", -1); const char *name = who >= 0 ? wu_who_is(&w, (uint64_t)who) : NULL; char *actor = vj_dup(&d, ov_get(&d, x, "actor"));
            vu_s(out, some++ ? ",{" : "{"); wu_i(out, "at", wu_iso(time_)); wu_q(out, "who", name ? name : actor ? actor : ""); wu_q(out, "what", what ? what : ""); wu_q(out, "path", at ? at : ""); wu_q(out, "result", !is || !strcmp(is, "ok") ? "done" : !strcmp(is, "denied") ? "refused" : "error"); vu_s(out, "}");
            free(what); free(time_); free(is); free(at); free(actor);
        }
        free(on); wj_free(&d); e = a ? a - 1 : 0;
    }
    vu_s(out, "]}"); wu_who_free(&w); free(t); free(file); return rc;
}

/* ---- one question */
static int wu_fs_make(WuAsk *q, WJBuf *out) {                       /* the owner all, the group reads, all others nothing: so says the page */
    char *path = NULL, *first = wu_text(q, "first"), *m = wu_text(q, "mode"), e[300]; int mode = 0, rc = wu_own(q, RG_CREATE, WU_NEW, &path); const int64_t keep = wu_int(q, "keep", 0); Vfs *v = NULL; uint64_t id = 0;
    while (m && mode < 3 && strcmp(m, pf_mode[mode])) mode++;
    if (!rc && !wap_ends(path, ".vcol")) rc = vu_fail(WU_ERR(q), VU_E_ARG, "the name has to end with .vcol");
    else if (!rc && (mode > 2 || !first || !*first || keep < 0 || keep > (int64_t)VFS_VERSIONS_MOST)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "a mode, the first user and how many older states to keep");
    if (!rc && !(rc = vfs_make(path, mode, mode == VFS_LINUX ? fsp_format(VFS_FOLDER) | 0750 : mode == VFS_MASK8 ? 0xFF3100ull : 0xFFFF11310000ull, WU_ERR(q)))) {
        VfsPrincipal p; memset(&p, 0, sizeof p); p.name = first; p.kind = VFS_USER; p.signin = (uint64_t)q->user; VfsOpt o; memset(&o, 0, sizeof o);
        if (!(rc = vfs_open(path, &o, &v, WU_ERR(q))) && !(rc = vfs_principal_add(v, &p, &id, WU_ERR(q))) && !(rc = vfs_owner(v, "/", id, 0, WU_ERR(q))) && keep) rc = vfs_versions_keep(v, (uint32_t)keep, 60000, WU_ERR(q));
        if (v) { const int z = vfs_close(v, e, sizeof e); if (!rc && z) rc = vu_fail(WU_ERR(q), z, "%s", e); }
        if (rc) { v9_unlink(path); tmp_beside(path); } else { vu_s(out, "{"); wu_n(out, "id", id); vu_s(out, "}"); }
    }
    free(path); free(first); free(m); return rc;
}
static int wu_disk(WuAsk *q, WJBuf *out) {
    static const char reads[] = " stat list read attrs attr versions version_read rules why users members tenants check walk find owned out trail ",
        changes[] = " folder put write many cut remove move link name time attr_set attr_remove version_save version_restore version_drop versions_keep perm owner policy rule_add rule_remove user_add user_suspend member_add member_remove tenant_add tenant_limits tenant_suspend tenant_remove log data_files clean join alike take ";
    if (wu_is(q, "make")) return wu_fs_make(q, out);
    char *path = NULL, *other = NULL, *in = NULL; Vfs *v = NULL; uint64_t own, user; char e[600]; int rc, both = 0; const int logs = wu_is(q, "log") && !wu_has(q, "what"), change = wu_in(changes, q->what) && !logs, is = wu_is(q, "is");
    if (wu_is(q, "mounts")) { WuMounts l = {q, out}; vu_s(out, "["); pthread_mutex_lock(&q->a->mm); rc = vfs_mounts(wu_mounts_see, &l, WU_ERR(q)); pthread_mutex_unlock(&q->a->mm); vu_s(out, "]"); return rc; }
    if (wu_is(q, "unmount")) return wu_unmount(q);
    if (!is && !change && !logs && !wu_in(reads, q->what) && !wu_in(" facts as close mount ", q->what)) return wu_unknown(q);
    if ((rc = wu_own(q, change ? WU_CHANGE : RG_SELECT, WU_THERE, &path))) return rc;
    if (is) { vu_s(out, wu_kind(path, NULL) == WU_FS ? "true" : "false"); free(path); return VU_OK; }
    WuOld old; memset(&old, 0, sizeof old); const int64_t at = change ? 0 : wu_int(q, "at", 0); if (at > 0) rc = wu_old(q, path, (uint64_t)at, &old); const char *of = old.path ? old.path : path;
    if (rc) {}
    else if (wu_is(q, "close")) (void)wu_as(q, 1, 0);
    else if (wu_is(q, "facts")) rc = wu_fs_facts(q, of, out);
    else if (wu_is(q, "mount")) rc = wu_mount(q, path);
    else if (wu_is(q, "as")) {
        char *name = wu_text(q, "user"); if (!name) rc = vu_fail(WU_ERR(q), VU_E_ARG, "as whom?");
        else if (!(rc = wu_vfs_who(q, path, 0, &v, &own, &user, &both))) {
            PfWho w = {name, 0, 0}; if (own) rc = vu_fail(WU_ERR(q), VU_E_PERM, "only the administrator looks at it as somebody else"); else if (!(rc = vfs_as(v, VFS_ADMIN, WU_ERR(q))) && !(rc = vfs_principals(v, pf_is, &w, WU_ERR(q)))) { if (w.found != 1) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "nobody, or more than one, is called %s", name); else if (!(rc = vfs_as(v, w.id, WU_ERR(q)))) (void)wu_as(q, 1, w.id); }
        }
        free(name);
    } else {
        if (wu_is(q, "take")) rc = wu_other(q, RG_SELECT, WU_THERE, &other); else if (wu_is(q, "out")) rc = wu_other(q, RG_CREATE, WU_DIR, &other);
        if (!rc) rc = wu_vfs_who(q, of, change, &v, &own, &user, &both);
        if (!rc && both && ((wu_is(q, "why") && wu_has(q, "who")) || wu_in(" users user_add user_suspend members member_add member_remove tenants tenant_add tenant_limits tenant_suspend tenant_remove versions_keep log data_files check clean join alike trail ", q->what))) { user = 0; rc = vfs_as(v, VFS_ADMIN, WU_ERR(q)); }
        if (!rc && !(in = wu_text(q, "path")) && wu_in(" walk find owned ", q->what)) in = vu_dup("/", 1);
        if (rc) {}
        else if (wu_is(q, "walk")) { WuSeen s; memset(&s, 0, sizeof s); const int64_t m = wu_int(q, "most", 200000); s.b = out; s.most = m > 0 && m < 1000000 ? (uint64_t)m : 1000000; s.folders = !wu_has(q, "folders") || wu_yes(q, "folders"); vu_s(out, "["); if ((rc = wu_walk(q, v, in, 0, wu_walk_it, &s)) > 0) rc = 0; vu_s(out, "]"); }
        else if (wu_is(q, "find")) rc = wu_fs_find(q, v, of, user, in, out);
        else if (wu_is(q, "owned")) { WuSeen s; memset(&s, 0, sizeof s); const int64_t o = wu_int(q, "owner", 0); if (o < 1) rc = vu_fail(WU_ERR(q), VU_E_ARG, "whose?"); else { s.owner = (uint64_t)o; if (!(rc = wu_walk(q, v, "/", 0, wu_count_it, &s))) vu_f(out, "{\"files\":%llu}", VU_U(s.files)); } }
        else if (wu_is(q, "trail")) rc = wu_trail(q, path, v, user, out);
        else if (wu_is(q, "out")) rc = wu_fs_outs(q, v, other, out);
        else if (wu_is(q, "list") && wu_yes(q, "files")) rc = in ? wu_fs_list(q, v, in, out) : vu_fail(WU_ERR(q), VU_E_ARG, "which folder?");
        else if (wu_is(q, "take")) rc = in ? wu_fs_take(q, v, other, in, user) : vu_fail(WU_ERR(q), VU_E_ARG, "under which name?");
        else if (wu_is(q, "write") && !wu_has(q, "start")) {          /* a whole file, and what it was is kept when that is wanted */
            uint64_t no; VfsEntry x; if (!in || !q->has_data) rc = vu_fail(WU_ERR(q), VU_E_ARG, "a path, and the bytes");
            if (!rc && wu_yes(q, "keep") && !vfs_stat(v, in, &x, e, sizeof e) && x.size) rc = vfs_version_save(v, in, &no, WU_ERR(q));
            if (!rc) rc = vfs_put(v, in, q->data, q->ndata, WU_ERR(q));
        } else if (wu_is(q, "folder") && wu_has(q, "like")) {         /* who made it owns it. above: the letters, the group and the rules of the folder above count here, too; me: nobody else */
            char *like = wu_text(q, "like"); const int me = like && !strcmp(like, "me"); const char *s = in ? strrchr(in, '/') : NULL; VfsEntry up; char *above = s > in ? vu_dup(in, (size_t)(s - in)) : vu_dup("/", 1); free(like);
            if (!s) rc = vu_fail(WU_ERR(q), VU_E_ARG, "which folder?");
            if (!rc) rc = vfs_stat(v, above, &up, WU_ERR(q));
            if (!rc && me) rc = vfs_folder(v, in, up.mode, up.mode == VFS_LINUX ? fsp_format(VFS_FOLDER) | 0700 : up.mode == VFS_MASK8 ? 0xFF0000ull : 0xFFFF00000000ull, WU_ERR(q));
            else if (!rc && !(rc = vfs_folder(v, in, up.mode, up.perm, WU_ERR(q))) && up.group && vfs_owner(v, in, user ? user : VFS_ADMIN, up.group, e, sizeof e)) {}      /* one who is not in that group cannot give it the folder; the rules reach down by themselves */
            free(above);
        } else if (wu_is(q, "clean")) { VfsReport r; memset(&r, 0, sizeof r); if (!(rc = vfs_clean(v, &r, WU_ERR(q))) && !(rc = vdb_vacuum(v->d, NULL, WU_ERR(q)))) pf_report(out, &r); }
        else if (wu_is(q, "join") || wu_is(q, "alike")) { VfsReport r; memset(&r, 0, sizeof r); if (!(rc = wu_is(q, "join") ? vfs_join(v, q->stop, &r, WU_ERR(q)) : vfs_alike(v, q->stop, &r, WU_ERR(q)))) pf_report(out, &r); }
        else {
            WJBuf w = {NULL, 0, 0}; LpOpt o; const PfOp *op = NULL; q->bytes = wu_in(" read version_read attr ", q->what);
            static const char *const some[] = {"who", "owner", "group", "principal", "member", "of"}; uint64_t id[6] = {0};      /* names are looked up as the administrator, who alone may do that */
            for (int k = 0; k < 6 && !own && user && !rc; k++) {
                const int64_t n = ov_get(&q->d, q->x, some[k]); char *name = n >= 0 && q->d.node[n].t == WJ_STR ? vj_dup(&q->d, n) : NULL; PfWho one = {name, 0, 0}; if (!name) continue;
                if (!(rc = vfs_as(v, VFS_ADMIN, WU_ERR(q))) && !(rc = vfs_principals(v, pf_is, &one, WU_ERR(q))) && !(rc = vfs_as(v, user, WU_ERR(q))) && one.found != 1) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, one.found ? "several are called %s" : "nobody is called %s", name);
                id[k] = one.id; free(name);
            }
            if (!rc && both && wu_in(" owner perm policy rule_add rule_remove rules ", q->what)) rc = vfs_as(v, VFS_ADMIN, WU_ERR(q));      /* rights are the work of the administrator, who comes everywhere for that: the folder of a tenant belongs to nobody else at first */
            char drop[80] = " at files "; for (int k = 0; k < 6; k++) if (id[k]) { strcat(drop, some[k]); strcat(drop, " "); }
            if (!rc && !(rc = wu_words(q, &w, drop, " file handle user care every_s read_only wait_ms idle_ms level "))) {
                for (int k = 0; k < 6; k++) if (id[k]) wu_n(&w, some[k], id[k]);
                wu_q(&w, "file", path); vu_s(&w, "}"); rc = lp_open(&o, (const char *)w.p, w.n, PFS_NAMES, WU_ERR(q)); if (!rc && !(op = pf_check(&o, q->has_data ? q->data : NULL))) rc = o.rc ? o.rc : VU_E_ARG;
                if (!rc) rc = pf_with(&o, op, v, q->has_data ? q->data : NULL, q->ndata, out, WU_ERR(q));
                lp_close(&o);
            }
            if (rc) q->bytes = 0;
            free(w.p);
        }
    }
    if (v) { const int z = vfs_close(v, e, sizeof e); if (!rc && z && change) rc = vu_fail(WU_ERR(q), z, "%s", e); }
    wu_old_end(&old); free(in); free(path); free(other); return rc;
}
