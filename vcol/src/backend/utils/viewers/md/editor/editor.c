/* editor.c: see editor.h. Part of vcol.c, through ../md.c */
#include "editor.h"

/* ================================================================ places in the text */

static uint64_t mde_size(const VcolNote *v, uint64_t at, uint32_t *units) {      /* the character there: its bytes, and how many units a page counts for it. \r\n is one */
    uint32_t c = 0; const uint64_t l = v->text[at] == '\r' && at + 1 < v->n && v->text[at + 1] == '\n' ? 2 : mdv_cp(v->text + at, v->n - at, &c);
    *units = c > 0xFFFF ? 2 : 1; return l;
}
static void mde_known(VcolNote *v, uint64_t unit, uint64_t byte) { v->unit = unit; v->byte = byte; }
/* unit -> byte. 0: there is no such place, or it is in the middle of a character */
static int mde_byte(VcolNote *v, int bytes, uint64_t want, uint64_t *at) {
    if (bytes) {
        if (want > v->n || (want < v->n && (v->text[want] & 0xC0) == 0x80) || (want && want < v->n && v->text[want] == '\n' && v->text[want - 1] == '\r')) return 0;
        *at = want; return 1;
    }
    uint64_t u = want >= v->unit ? v->unit : 0, b = want >= v->unit ? v->byte : 0;
    while (u < want && b < v->n) { uint32_t w; b += mde_size(v, b, &w); u += w; }
    if (u != want) return 0;
    mde_known(v, u, b); *at = b; return 1;
}
static uint64_t mde_unit(VcolNote *v, int bytes, uint64_t at) {
    if (bytes) return at;
    uint64_t u = at >= v->byte ? v->unit : 0, b = at >= v->byte ? v->byte : 0;
    while (b < at) { uint32_t w; b += mde_size(v, b, &w); u += w; }
    mde_known(v, u, b); return u;
}
static uint32_t mde_ends(const uint8_t *s, uint64_t n) { uint32_t l = 0; for (uint64_t k = 0; k < n; k++) if (s[k] == '\n' || (s[k] == '\r' && !(k + 1 < n && s[k + 1] == '\n'))) l++; return l; }      /* line ends */
static uint32_t mde_lines(const uint8_t *s, uint64_t n) { return mde_ends(s, n) + (n && s[n - 1] != '\n' && s[n - 1] != '\r'); }

/* ================================================================ changes */

static void mde_splice(VcolNote *v, uint64_t at, uint64_t gone, const uint8_t *p, uint64_t n) {
    const uint64_t back = v->n - at - gone, all = v->n - gone + n;
    if (all > v->cap) { v->cap = all + all / 8 + 256; v->text = (uint8_t *)edit_xrealloc(v->text, (size_t)v->cap); }
    if (back && gone != n) memmove(v->text + at + n, v->text + at + gone, (size_t)back);
    if (n) memcpy(v->text + at, p, (size_t)n);
    v->n = all;
    if (at < v->front) v->front = at;
    if (back < v->back) v->back = back;
    if (v->byte > at) mde_known(v, 0, 0);
}
static void mde_step_free(MdeStep *s) { free(s->out); free(s->in); }
static void mde_forget(VcolNote *v) {                                 /* the oldest ones, all of one change together */
    uint64_t k = 0;
    while (v->kept > MDE_KEPT && k < v->done && v->step[k].group != v->group) { const uint64_t g = v->step[k].group; for (; k < v->done && v->step[k].group == g; k++) { v->kept -= v->step[k].nout + v->step[k].nin; mde_step_free(&v->step[k]); } }
    if (!k) return;
    memmove(v->step, v->step + k, (size_t)(v->nstep - k) * sizeof *v->step); v->nstep -= k; v->done -= k;
    v->saved = v->saved < (int64_t)k ? -1 : v->saved - (int64_t)k;
}
static void mde_do(VcolNote *v, uint64_t at, uint64_t gone, const uint8_t *p, uint64_t n, int typed, int64_t now) {      /* a new step; those that were taken back are gone already */
    MdeStep *l = v->done ? &v->step[v->done - 1] : NULL;
    if (l && typed && l->typed && now - l->ms < MDE_TYPING && now >= l->ms && v->saved != (int64_t)v->done) {
        if (!gone && !l->nout && l->at + l->nin == at) { l->in = (uint8_t *)edit_xrealloc(l->in, (size_t)(l->nin + n) + 1); memcpy(l->in + l->nin, p, (size_t)n); l->nin += n; l->ms = now; v->kept += n; mde_splice(v, at, 0, p, n); return; }
        if (!n && !l->nin && at + gone == l->at) {                    /* one letter after the other goes */
            uint8_t *o = (uint8_t *)edit_xmalloc((size_t)(gone + l->nout) + 1); memcpy(o, v->text + at, (size_t)gone); memcpy(o + gone, l->out, (size_t)l->nout); free(l->out);
            l->out = o; l->nout += gone; l->at = at; l->ms = now; v->kept += gone; mde_splice(v, at, gone, p, 0); return;
        }
    }
    if (v->nstep == v->cstep) { v->cstep = v->cstep ? 2 * v->cstep : 64; v->step = (MdeStep *)edit_xrealloc(v->step, (size_t)v->cstep * sizeof *v->step); }
    MdeStep s; memset(&s, 0, sizeof s);
    s.at = at; s.nout = gone; s.nin = n; s.group = v->group; s.ms = now; s.typed = typed;
    s.out = gone ? (uint8_t *)vu_dup(v->text + at, (size_t)gone) : NULL; s.in = n ? (uint8_t *)vu_dup(p, (size_t)n) : NULL;
    v->step[v->nstep++] = s; v->done = v->nstep; v->kept += gone + n; mde_splice(v, at, gone, p, n);
}
static void mde_times(VcolNote *v) { const int64_t now = (int64_t)sys_mono_ms(); v->last_ms = now; if (v->saved == (int64_t)v->done) v->first_ms = 0; else if (!v->first_ms) v->first_ms = now; }
/* all steps of one change back, or once more. at, n: what is to be marked then */
static int mde_back(VcolNote *v, int again, uint64_t *at, uint64_t *n) {
    if (again ? v->done == v->nstep : !v->done) return 0;
    const uint64_t g = v->step[again ? v->done : v->done - 1].group;
    while (again ? v->done < v->nstep && v->step[v->done].group == g : v->done && v->step[v->done - 1].group == g) {
        const MdeStep *s = &v->step[again ? v->done : v->done - 1];
        if (again) { mde_splice(v, s->at, s->nout, s->in, s->nin); v->done++; } else { mde_splice(v, s->at, s->nin, s->out, s->nout); v->done--; }
        *at = s->at; *n = again ? s->nin : s->nout;
    }
    v->step[v->done ? v->done - 1 : 0].typed = 0;                     /* what is typed now is a change of its own */
    mde_times(v); return 1;
}
static int mde_may(const VcolNote *v, char *err, size_t errlen) {
    if (v->wrong >= 0) return vu_fail(err, errlen, VU_E_DATA, "%s: byte %lld is no text in %s, so the file can only be looked at. 'read' takes another encoding", v->path, (long long)v->wrong, v->as ? v->as : "utf-8");
    return v->change ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "%s: it was opened to look at only", v->path);
}
static void mde_own_ends(const VcolNote *v, const uint8_t *s, uint64_t n, WJBuf *o) {      /* line ends as the file has them */
    static const char *const end[] = {"\n", "\r\n", "\r"};
    for (uint64_t k = 0; k < n;) {
        uint64_t z = k;
        while (z < n && s[z] != '\n' && s[z] != '\r') z++;
        wjb_put(o, s + k, z - k);
        if (z < n) { vu_s(o, end[v->ends]); z += s[z] == '\r' && z + 1 < n && s[z + 1] == '\n' ? 2 : 1; }
        k = z;
    }
}
/* a text among the options. NULL: there is none, or it cannot be taken: then q->rc */
static const uint8_t *mde_given(LpOpt *q, int64_t obj, const char *key, uint64_t *n) {
    const WJNode *b = lp_get(q, obj, key); *n = 0;
    if (!b) return NULL;
    if (b->t != WJ_STR) { lp_bad(q, key, "a text"); return NULL; }
    const uint8_t *p = q->d.text + b->v.s.a; *n = b->v.s.b;
    if (*n && (memchr(p, 0, (size_t)*n) || !wj_utf8(p, *n))) { lp_bad(q, key, "a text of whole characters without a zero byte"); *n = 0; return NULL; }
    return p;
}
static int mde_in_bytes(LpOpt *q) { const char *u = lp_text(q, "units"); if (u && strcmp(u, "page") && strcmp(u, "bytes")) lp_bad(q, "units", "page or bytes"); return u && !strcmp(u, "bytes"); }
static int mde_change(VcolNote *v, LpOpt *q) {
    const int64_t x = ov_get(&q->d, q->x, "changes"); const int bytes = mde_in_bytes(q), typed = lp_flag(q, "typed"); int rc = mde_may(v, q->err, q->errlen);
    if (rc || q->rc) return rc ? rc : q->rc;
    if (x < 0 || q->d.node[x].t != WJ_ARR || !q->d.node[x].n) return lp_bad(q, "changes", "a list of changes");
    const uint32_t m = q->d.node[x].n; const int64_t now = (int64_t)sys_mono_ms(); const uint64_t was = v->done, nold = v->nstep - v->done; const int64_t saved = v->saved;
    /* what was taken back waits aside: if one of the changes is wrong, everything is as it was */
    MdeStep *old = nold ? (MdeStep *)edit_xmalloc((size_t)nold * sizeof *old) : NULL;
    if (nold) memcpy(old, v->step + v->done, (size_t)nold * sizeof *old);
    v->nstep = v->done; v->group++; if (saved > (int64_t)was) v->saved = -1;
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; k < m && !rc; k++, at = wj_next(&q->d, at)) {
        uint64_t a = 0, z = 0, l = 0; WJBuf t = {NULL, 0, 0};
        if (q->d.node[at].t != WJ_OBJ) { rc = lp_bad(q, "changes", "a list of {at, n, text}"); break; }
        if ((rc = lp_known(q, (int64_t)at, " at n text "))) break;
        const int64_t from = lp_in(q, (int64_t)at, "at", 0, 0, INT64_MAX), n = lp_in(q, (int64_t)at, "n", 0, 0, INT64_MAX); const uint8_t *p = mde_given(q, (int64_t)at, "text", &l);
        if ((rc = q->rc)) break;
        if (n > INT64_MAX - from || !mde_byte(v, bytes, (uint64_t)from, &a) || !mde_byte(v, bytes, (uint64_t)(from + n), &z)) { rc = vu_fail(q->err, q->errlen, VU_E_ARG, "change %u: there is no such place in the text", k + 1); break; }
        /* a lone \r and a \n that come to stand side by side would be one line end where there were two */
        const int joins = a && v->text[a - 1] == '\r' && !(a < v->n && v->text[a] == '\n' && z == a && !l); uint64_t unit = (uint64_t)from;
        mde_own_ends(v, p, l, &t);
        if (joins && (t.n ? t.p[0] == '\n' : z < v->n && v->text[z] == '\n')) { WJBuf w = {NULL, 0, 0}; vu_s(&w, v->ends ? "\r\n" : "\n"); if (t.n) wjb_put(&w, t.p, t.n); free(t.p); t = w; a--; unit--; }
        if (t.n && t.p[t.n - 1] == '\r' && z < v->n && v->text[z] == '\n') vu_s(&t, "\n");
        if (v->n - (z - a) + t.n > VCOL_NOTE_ROOM) rc = vu_fail(q->err, q->errlen, VU_E_LIMIT, "the text would be longer than %u MB", VCOL_NOTE_ROOM >> 20);
        else if (z > a || t.n) mde_do(v, a, z - a, t.p, t.n, typed && m == 1 && !(t.n && (memchr(t.p, '\n', (size_t)t.n) || memchr(t.p, '\r', (size_t)t.n))), now);
        if (!rc && !bytes) mde_known(v, unit, a);                     /* the next change is mostly near this one */
        free(t.p);
    }
    if (rc || (nold && v->done == was)) {                             /* wrong, or nothing was changed */
        while (v->nstep > was) { MdeStep *s = &v->step[--v->nstep]; mde_splice(v, s->at, s->nin, s->out, s->nout); v->kept -= s->nout + s->nin; mde_step_free(s); }
        v->done = was; v->saved = saved;
        if (nold) memcpy(v->step + was, old, (size_t)nold * sizeof *old);      /* there was room for them before */
        v->nstep = was + nold; free(old); return rc;
    }
    for (uint64_t k = 0; k < nold; k++) { v->kept -= old[k].nout + old[k].nin; mde_step_free(&old[k]); }
    free(old); mde_times(v); mde_forget(v); return VU_OK;
}
/* - [ ] becomes - [x], and the other way round */
static int mde_tick(VcolNote *v, uint32_t line, char *err, size_t errlen) {
    MdvDoc d; uint32_t at = 0; int rc = mde_may(v, err, errlen); uint64_t k = 0;
    if (rc || (rc = mdv_read(v->text, v->n, &d, err, errlen))) return rc;
    for (uint32_t x = 1; x < d.n && !at; x++) if (d.node[x].kind == MDV_ITEM && d.node[x].a && d.node[x].line == line) at = d.node[d.node[x].first].line;
    mdv_free(&d);
    for (uint32_t l = 1; at && l < at && k < v->n; k++) if (v->text[k] == '\n' || (v->text[k] == '\r' && !(k + 1 < v->n && v->text[k + 1] == '\n'))) l++;
    for (; at && k + 2 < v->n && v->text[k] != '\n' && v->text[k] != '\r'; k++) {
        const uint8_t c = v->text[k + 1];
        if (v->text[k] != '[' || v->text[k + 2] != ']' || (c != ' ' && c != 'x' && c != 'X')) continue;
        for (uint64_t i = v->done; i < v->nstep; i++) { v->kept -= v->step[i].nout + v->step[i].nin; mde_step_free(&v->step[i]); }
        v->nstep = v->done; if (v->saved > (int64_t)v->done) v->saved = -1;
        v->group++; mde_do(v, k + 1, 1, (const uint8_t *)(c == ' ' ? "x" : " "), 1, 0, (int64_t)sys_mono_ms()); mde_times(v); mde_forget(v); return VU_OK;
    }
    return vu_fail(err, errlen, VU_E_NOTFOUND, "line %u: no task begins there", line);
}

/* ================================================================ the tree, and what of it is new */

static MdeBlock *mde_blocks(const MdvDoc *d, uint32_t *n) {           /* what lies in the document itself; as mdv_json_blocks counts it */
    uint32_t m = 0; MdeBlock *b;
    for (uint32_t k = d->node[0].first; k; k = d->node[k].next) m++;
    b = (MdeBlock *)edit_xmalloc(((size_t)m + 1) * sizeof *b); *n = 0;
    for (uint32_t k = d->node[0].first; k; k = d->node[k].next) { const MdvNode *a = &d->node[k]; if (a->kind != MDV_GONE && a->kind != MDV_NOTE) { const MdeBlock x = {a->kind, a->line, a->end}; b[(*n)++] = x; } }
    return b;
}
static void mdv_json_tail(const MdvDoc *d, WJBuf *o) { vu_s(o, ",\"notes\":"); mdv_json_notes(d, o); vu_f(o, ",\"lines\":%u}", d->lines); }
static int mde_tree(VcolNote *v, int after, WJBuf *o, char *err, size_t errlen) {
    MdvDoc d; uint32_t n = 0, keep = 0, to, from; const int rc = mdv_read(v->text, v->n, &d, err, errlen);
    if (rc) return rc;
    MdeBlock *b = mde_blocks(&d, &n);
    if (!after || !v->have || v->defs != d.defs) { vu_s(o, after ? "{\"whole\":true,\"blocks\":" : "{\"blocks\":"); mdv_json_blocks(&d, 0, o); }
    else {
        /* Lines before the first change and behind the last one are the same as they were. A block that begins where one began before, on a line that is the same, is the same, and so is everything behind it:
         * a block in the document itself does not depend on what stands before it. The last one before the change may go on into it, so it is made anew. */
        const uint64_t front = v->front < v->n ? v->front : v->n, back = v->back < v->n ? v->back : v->n; const uint32_t same = mde_ends(v->text, front);
        const uint8_t *tail = v->text + v->n - back; const uint32_t ends = mde_ends(tail, back), below = ends && (tail[back - 1] == '\n' || tail[back - 1] == '\r') ? ends - 1 : ends;      /* so many whole lines at the end */
        const int64_t shift = (int64_t)d.lines - v->seenlines; const uint32_t safe = v->seenlines - (below < v->seenlines ? below : v->seenlines);
        while (keep < v->nseen && keep < n && v->seen[keep].to <= same && v->seen[keep].kind == b[keep].kind && v->seen[keep].from == b[keep].from && v->seen[keep].to == b[keep].to) keep++;
        if (keep) keep--;
        if (front == v->n && back == v->n) keep = v->nseen < n ? v->nseen : n;      /* nothing was changed */
        for (from = to = keep; from < v->nseen; from++) {
            if (v->seen[from].from <= safe) continue;
            const int64_t want = (int64_t)v->seen[from].from + shift;
            while (to < n && (int64_t)b[to].from < want) to++;
            if (to < n && b[to].from == want && b[to].kind == v->seen[from].kind && (int64_t)b[to].to == (int64_t)v->seen[from].to + shift) break;
        }
        if (from == v->nseen) to = n;
        vu_f(o, "{\"keep\":%u,\"drop\":%u,\"shift\":%lld,\"blocks\":[", keep, from - keep, (long long)shift);
        uint32_t i = 0; int any = 0;
        for (uint32_t k = d.node[0].first; k; k = d.node[k].next) { if (d.node[k].kind == MDV_GONE || d.node[k].kind == MDV_NOTE) continue; if (i >= keep && i < to) { vu_s(o, any++ ? "," : ""); mdv_json_block(&d, k, o); } i++; }
        vu_s(o, "]");
    }
    mdv_json_tail(&d, o);
    free(v->seen); v->seen = b; v->nseen = n; v->seenlines = d.lines; v->defs = d.defs; v->have = 1; v->front = v->back = v->n;
    mdv_free(&d); return VU_OK;
}

/* ================================================================ the file */

static char *mde_real(const char *path) { char *t = (char *)edit_xmalloc(PATH_MAX + 1), *r = v9_realpath(path, t) ? vu_dup(t, strlen(t)) : NULL; const int e = errno; free(t); errno = e; return r; }      /* where it is, without links. NULL: errno */
static MdeFile mde_file(const V9Stat *s) { MdeFile f; memset(&f, 0, sizeof f); f.dev = (uint64_t)s->st_dev; f.ino = (uint64_t)s->st_ino; f.size = (uint64_t)s->st_size; f.mtime = vu_mtime_ns(s); return f; }
static int mde_other(const MdeFile *a, const MdeFile *b) { return a->dev != b->dev || a->ino != b->ino || a->size != b->size || a->mtime != b->mtime; }
/* old: the file that it takes the place of, NULL: none. The caller has the lock of the path when it replaces */
typedef struct { const uint8_t *p; uint64_t n; int mark; int (*fn)(void *who, int fd, char *err, size_t errlen); void *who; } MdeWhat;      /* bytes; or fn writes them itself, and n is about how many. mark: a BOM first */
static int mde_write(const char *path, const MdeWhat *w, int mode, const V9Stat *old, int held, char *err, size_t errlen) {
    const uint64_t room = cln_space(path), head = w->mark ? 3 : 0; VuStage s;
    if (room < w->n + head + (1u << 20)) return vu_fail(err, errlen, VU_E_FULL, "%s: there is no room for it on the disk", path);
    int rc = vu_stage_open(path, &s, err, errlen);
    if (rc) return rc;
    const int fd = v9_open(s.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, old ? 0600 : 0644);
    if (fd < 0) rc = VU_SYS(s.tmp);
    else {
#ifndef _WIN32
        if (old) {                                                    /* owner, group and rights stay. Where the group cannot be kept, no other group gets its rights */
            unsigned m = (unsigned)old->st_mode & 0777u;
            if (fchown(fd, old->st_uid, old->st_gid) && fchown(fd, (uid_t)-1, old->st_gid)) m &= ~070u;
            if (fchmod(fd, (mode_t)m)) rc = VU_SYS(s.tmp);
        }
#endif
        if (!rc && ((head && wall(fd, "\xEF\xBB\xBF", head, 0)) || (!w->fn && wall(fd, w->p, w->n, head)))) rc = VU_SYS(s.tmp);
        if (!rc && w->fn) rc = w->fn(w->who, fd, err, errlen);
        if (v9_close_fd(fd) && !rc) rc = VU_SYS(s.tmp);
    }
    if (rc) { vu_stage_abort(&s); return rc; }
    return vu_commit(&s, mode, NULL, held, err, errlen);
}
/* The bytes of an open file under its name or another one: for Markdown, Word files and PDF. path, file, fresh: of the file that is open, as they are afterwards. The options are those of `save` in ../md.h */
static int mde_put_by(char **path_, MdeFile *file, int *fresh, LpOpt *q, const MdeWhat *w) {
    char *err = q->err, *real, *bak = NULL; const size_t errlen = q->errlen; const char *path = lp_text(q, "path"), *mine = *path_; V9Stat st; W5Lock l = {-1, -1}; memset(&st, 0, sizeof st);
    const int backup = lp_flag(q, "backup"), replace = lp_flag(q, "replace"), links = lp_flag(q, "links"), anyway = lp_flag(q, "anyway"); int rc = q->rc;
    if (!rc && path && !*path) rc = lp_bad(q, "path", "a name");
    if (rc) return rc;
    if (!(real = mde_real(path ? path : mine))) { if (errno != ENOENT) return VU_SYS(path ? path : mine); real = vu_dup(path ? path : mine, strlen(path ? path : mine)); }
    const int own = !path || !strcmp(real, mine);
    if (lock_name(real, &l, err, errlen)) { rc = vu_classify(0, err); free(real); return rc ? rc : VU_E_IO; }
    const int there = !v9_stat(real, &st);
    if (!there && errno != ENOENT) rc = VU_SYS(real);
    else if (there && !V9_ISREG(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", real);
    else if (there && !(st.st_mode & 0222)) rc = vu_fail(err, errlen, VU_E_PERM, "%s: it may only be read", real);
    else if (own && !*fresh && !anyway) {
        const MdeFile now = mde_file(&st);
        if (!there) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it is gone. 'anyway' makes it again", real);
        else if (mde_other(&now, file)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else changed it since it was opened. 'anyway' writes over that", real);
    } else if (there && (!own || *fresh) && !(own ? anyway : replace)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", real);
#ifndef _WIN32
    if (!rc && there && st.st_nlink > 1 && !links) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: the file has %llu names. Saved with 'links', only this one gets the new text", real, VU_U(st.st_nlink));
#else
    (void)links;
#endif
    if (!rc && there && backup) {
        uint8_t *was = NULL; uint64_t m = 0;
        bak = vu_join(real, ".bak");
        if (w->fn) {                                                  /* large files: the old one gets a second name, which takes no room */
            V9Stat b; if (!v9_stat(bak, &b) && !replace) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", bak);
            if (!rc) { char *t = tmp_name(real, "bak"); if (!t) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); else if (v9_link(real, t)) rc = vu_copy(real, bak, replace ? VU_REPLACE : VU_CREATE, err, errlen); else if (v9_rename_replace(t, bak)) { rc = VU_SYS(bak); (void)v9_unlink(t); } free(t); }
        } else rc = vu_get_file(real, 1ull << 30, &was, &m, err, errlen);
        const MdeWhat old = {was, m, 0, NULL, NULL}; if (!rc && !w->fn) rc = mde_write(bak, &old, replace ? VU_REPLACE : VU_CREATE, &st, 0, err, errlen);
        free(was); free(bak);
    }
    if (!rc) rc = mde_write(real, w, there ? VU_REPLACE : VU_CREATE, there ? &st : NULL, 1, err, errlen);
    if (!rc) {
        char *full = mde_real(real);                                  /* a new file has a whole name only now */
        if (!v9_stat(real, &st)) *file = mde_file(&st);
        *fresh = 0; free(*path_);
        if (full) { *path_ = full; free(real); } else *path_ = real;
        real = NULL;
    }
    w5box_unlock(&l); free(real); return rc;
}
static int mde_put(char **path, MdeFile *file, int *fresh, LpOpt *q, int mark, const uint8_t *p, uint64_t n) { const MdeWhat w = {p, n, mark, NULL, NULL}; return mde_put_by(path, file, fresh, q, &w); }
static int mde_save(VcolNote *v, LpOpt *q) {
    const char *want = lp_text(q, "as"), *name = want ? hx_name(want) : v->as ? v->as : "utf-8"; WJBuf o = {NULL, 0, 0}; int mark = v->mark, rc = q->rc;
    if (rc || (rc = mde_may(v, q->err, q->errlen))) return rc;
    if (!name) return lp_bad(q, "as", "an encoding that can be written");
    const int plain = !strcmp(name, "utf-8");
    if (strcmp(name, v->as ? v->as : "utf-8")) mark = !strncmp(name, "utf-16", 6) || !strncmp(name, "utf-32", 6);      /* without it nobody would know the order of the bytes */
    if (!plain) {
        uint8_t m[8]; const uint32_t l = mark ? hx_mark_put(name, m) : 0;
        if (l) wjb_put(&o, m, l);
        if ((rc = hx_of_utf8(name, v->text, v->n, &o, q->err, q->errlen))) { free(o.p); return rc; }
    }
    rc = mde_put(&v->path, &v->file, &v->fresh, q, plain && mark, plain ? v->text : o.p, plain ? v->n : o.n);
    if (!rc) { v->saved = (int64_t)v->done; v->first_ms = 0; v->mark = mark; v->as = plain ? NULL : name; v->bytes = plain ? 0 : o.n; }
    free(o.p); return rc;
}
/* the file that an address in the text means. Only in the folder of the note and below it, also when links lead elsewhere */
static int mde_beside(const VcolNote *v, const uint8_t *s, uint64_t n, WJBuf *o, char *err, size_t errlen) {
    WJBuf t = {NULL, 0, 0}; V9Stat st; char *dir = NULL, *file = NULL, *want = NULL, *d; int rc = VU_OK;
    if (mdv_kind_of(s, n) != 'f') return vu_fail(err, errlen, VU_E_ARG, "this is no file beside the text");
    for (uint64_t k = 0; k < n && s[k] != '?' && s[k] != '#'; k++) {
        uint8_t c = s[k]; int h[2] = {-1, -1};
        if (c == '%' && k + 2 < n) for (int i = 0; i < 2; i++) { const uint8_t q = s[k + 1 + (uint64_t)i]; h[i] = mdm_digit(q) ? q - '0' : (q | 32) >= 'a' && (q | 32) <= 'f' ? (q | 32) - 'a' + 10 : -1; }
        if (h[0] >= 0 && h[1] >= 0) { c = (uint8_t)(h[0] * 16 + h[1]); k += 2; }
        if (c < 32 || c == 127 || c == '\\' || c == ':') rc = VU_E_ARG;      /* : a drive, or another stream of a file, on Windows */
        wjb_put(&t, &c, 1);
    }
    if (!t.n || *t.p == '/' || !wj_utf8(t.p, t.n)) rc = VU_E_ARG;
    if (rc) { free(t.p); return vu_fail(err, errlen, VU_E_ARG, "this is no name of a file"); }
    wjb_put(&t, "", 1); d = vu_dir_of(v->path); want = vu_path(d, (const char *)t.p); dir = mde_real(d); file = dir ? mde_real(want) : NULL;
    if (!file) rc = VU_SYS(want);
    else {
        size_t m = strlen(dir);
        while (m && dir[m - 1] == '/') m--;
        if (strncmp(dir, file, m) || file[m] != '/') rc = vu_fail(err, errlen, VU_E_PERM, "%s: it does not lie in the folder of the text", (const char *)t.p);
        else if (v9_stat(file, &st)) rc = VU_SYS(file);
        else if (!V9_ISREG(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", (const char *)t.p);
        else { vu_s(o, "{\"path\":"); wj_quote((const uint8_t *)file, strlen(file), 0, o); vu_s(o, "}"); }
    }
    free(t.p); free(d); free(want); free(dir); free(file); return rc;
}

static void mde_look(VcolNote *v, const char *as) {                   /* encoding, mark, wrong bytes, line ends of what was read. as: NULL: what the mark says, else UTF-8 */
    static const char *const no = "\xEF\xBF\xBD"; uint64_t kind[3] = {0, 0, 0}; uint32_t head = 0; const char *says = hx_mark(v->text, v->n, &head);
    v->bytes = v->n; v->wrong = -1; if (!as) as = says ? says : "utf-8"; if (!says || strcmp(says, as)) head = 0;
    v->mark = head > 0; v->as = strcmp(as, "utf-8") ? as : NULL;
    if (v->as) {
        WJBuf o = {NULL, 0, 0}; const int64_t bad = hx_to_utf8(as, v->text + head, v->n - head, &o);
        free(v->text); if (!o.p) wjb_put(&o, " ", 1), o.n = 0;
        v->text = o.p; v->n = o.n; v->cap = o.cap; if (bad >= 0) { v->wrong = bad + head; v->change = 0; }
    }
    else if (head) { v->n -= head; memmove(v->text, v->text + head, (size_t)v->n); }
    if (!v->as) for (uint64_t k = 0; k < v->n && v->wrong < 0;) { uint32_t c = 0; const uint64_t l = mdv_cp(v->text + k, v->n - k, &c); if (!c || (l == 1 && c == 0xFFFD)) v->wrong = (int64_t)k; k += l; }
    if (v->wrong >= 0) v->guess = v->as ? NULL : hx_may_be(v->text, v->n);
    if (v->wrong >= 0 && !v->as) {                                    /* only to look at: each wrong byte becomes the sign for "unknown" */
        WJBuf o = {NULL, 0, 0};
        for (uint64_t k = 0; k < v->n;) { uint32_t c = 0; const uint64_t l = mdv_cp(v->text + k, v->n - k, &c); if (!c || (l == 1 && c == 0xFFFD)) vu_s(&o, no); else wjb_put(&o, v->text + k, l); k += l; }
        free(v->text); v->text = o.p; v->n = o.n; v->cap = o.cap; v->change = 0; if (v->mark) v->wrong += 3;
    }
    for (uint64_t k = 0; k < v->n; k++) if (v->text[k] == '\n') kind[0]++; else if (v->text[k] == '\r') { if (k + 1 < v->n && v->text[k + 1] == '\n') { kind[1]++; k++; } else kind[2]++; }
    v->ends = kind[1] > kind[0] && kind[1] >= kind[2] ? 1 : kind[2] > kind[0] ? 2 : 0;
}
static void mde_state(VcolNote *v, WJBuf *o) {
    static const char *const end[] = {"lf", "crlf", "cr"}; const int changed = v->saved != (int64_t)v->done; const int64_t now = (int64_t)sys_mono_ms(); V9Stat st; int outside = 0;
    if (!v->fresh) { if (v9_stat(v->path, &st)) outside = 1; else { const MdeFile f = mde_file(&st); outside = mde_other(&f, &v->file); } }
    vu_s(o, "{\"path\":"); wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o);
    vu_f(o, ",\"bytes\":%llu,\"lines\":%u,\"new\":%s,\"change\":%s,\"changed\":%s,\"undo\":%s,\"redo\":%s", VU_U(v->wrong >= 0 || v->as ? v->bytes : v->n + (v->mark ? 3 : 0)), mde_lines(v->text, v->n), v->fresh ? "true" : "false", v->change ? "true" : "false", changed ? "true" : "false", v->done ? "true" : "false", v->done < v->nstep ? "true" : "false");
    vu_f(o, ",\"mark\":%s,\"ends\":\"%s\",\"outside\":%s,\"wrong\":", v->mark ? "true" : "false", end[v->ends], outside ? "true" : "false");
    if (v->wrong >= 0) vu_f(o, "%lld", (long long)v->wrong); else vu_s(o, "null");
    vu_s(o, ",\"as\":"); vu_q(o, v->as ? v->as : "utf-8"); vu_s(o, ",\"guess\":"); if (v->guess) vu_q(o, v->guess); else vu_s(o, "null");
    vu_f(o, ",\"since_ms\":%lld,\"open_ms\":%lld}", (long long)(changed ? now - v->last_ms : 0), (long long)(changed && v->first_ms ? now - v->first_ms : 0));
}
static void mde_text(const VcolNote *v, WJBuf *o) {                   /* line ends as LF */
    WJBuf t = {NULL, 0, 0};
    for (uint64_t k = 0; k < v->n;) { const uint8_t *e = (const uint8_t *)memchr(v->text + k, '\r', (size_t)(v->n - k)); const uint64_t z = e ? (uint64_t)(e - v->text) : v->n; wjb_put(&t, v->text + k, z - k); if (e) vu_s(&t, "\n"); k = !e ? z : z + 1 + (z + 1 < v->n && v->text[z + 1] == '\n'); }
    vu_s(o, "{\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_s(o, "}"); free(t.p);
}
