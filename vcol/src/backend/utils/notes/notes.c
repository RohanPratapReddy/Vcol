/* notes.c: notes.h says what it is for. The bytes are read and written by utils/dataset/file.c, which is behind the same reader in Rust */
#include "notes.h"
#define NT_NAMES " do path of check number revision objects numbers belongs "

/* what may stand in an object, "member:type": s text, S list of texts, b yes or no, n number from 0 on, o anything. Members that are not known here are kept */
static const struct { uint8_t sort, kind; const char *has; } nt_has[] = {
    {1, 1, " title:s about:s first:s views:S "}, {1, 2, " title:s about:s tags:S "}, {1, 3, " below:s match:s sort:o columns:S group:s "}, {1, 4, " leave_out:S level:n lines:b twice:b "}, {1, 5, " for:s in:o options:o "},
    {2, 1, " title:s about:s first:s "}, {2, 2, " title:s about:s tags:S "}, {2, 3, " title:s about:s place:n "}, {2, 4, " from:o to:o tables:S only:S "}, {2, 5, " every:o at_most:n days:n "}, {2, 6, " branches:S sort:o columns:S "},
    {3, 1, " title:s about:s first:s "}, {3, 2, " title:s about:s tags:S path:s "}, {3, 3, " sort:o columns:S group:s as:s "}, {3, 4, " for:s below:s options:o "}, {3, 5, " read_only:b cache:n "}};
typedef struct { LpOpt *o; const char *path; int k; DvFile f; HdrOf of; WJBuf *out; char *err; size_t errlen; } NtQ;
#define NT_NO(code, ...) vu_fail(q->err, q->errlen, code, __VA_ARGS__)
static const char *const nt_of[DV_SORTS] = {"", "archive", "versions", "files"};

static uint64_t nt_number(const char *t) {                            /* 1 .., written as a number is; else 0 */
    uint64_t v = 0; size_t n = strlen(t); if (!n || n > 19 || *t == '0') return 0;
    for (; *t; t++) { if (*t < '0' || *t > '9') return 0; v = v * 10 + (uint64_t)(*t - '0'); }
    return v;
}
static int nt_text_ok(NtQ *q, int kind, const char *name, uint64_t x) {      /* x: the object with the text */
    const WJDoc *j = &q->o->d; const char *has = ""; const char *const what = dv_sorts[q->k].kind[kind];
    for (size_t k = 0; k < sizeof nt_has / sizeof *nt_has; k++) if (nt_has[k].sort == q->k && nt_has[k].kind == kind) has = nt_has[k].has;
    uint64_t at = x + 1;
    for (uint64_t z = 0; z < j->node[x].n; z += 2) {
        const WJNode *key = &j->node[at], *v = &j->node[at + 1]; char m[40]; const uint64_t n = key->v.s.b; at = wj_next(j, wj_next(j, at));
        if (q->k == 3 && kind == 5 && ((n == 4 && !memcmp(j->text + key->v.s.a, "path", 4)) || (n == 2 && !memcmp(j->text + key->v.s.a, "to", 2)))) return NT_NO(VU_E_ARG, "%s '%.60s': where it is mounted is no business of the file", what, name);
        if (n > 30) continue;
        m[0] = ' '; memcpy(m + 1, j->text + key->v.s.a, (size_t)n); m[n + 1] = ':'; m[n + 2] = 0;
        const char *is = strstr(has, m); if (!is) continue;
        const char t = is[n + 2]; int ok = t == 'o' || (t == 's' && v->t == WJ_STR) || (t == 'b' && (v->t == WJ_TRUE || v->t == WJ_FALSE)) || (t == 'n' && v->t == WJ_INT && v->v.i >= 0) || (t == 'S' && v->t == WJ_ARR);
        if (t == 'S' && ok) { uint64_t e = (uint64_t)(v - j->node) + 1; for (uint64_t i = 0; i < v->n; i++, e = wj_next(j, e)) ok &= j->node[e].t == WJ_STR; }
        if (!ok) return NT_NO(VU_E_ARG, "%s '%.60s': '%.*s' is %s", what, name, (int)n, m + 1, t == 's' ? "a text" : t == 'b' ? "true or false" : t == 'n' ? "a number from 0 on" : "a list of texts");
    }
    return VU_OK;
}
static int nt_name_ok(NtQ *q, int kind, const char *name) {
    const char *what = dv_sorts[q->k].kind[kind]; const int number = (q->k == 2 && (kind == 2 || kind == 3)) || (q->k == 3 && kind == 2);
    if (!*name || strlen(name) > 1000 || !wj_utf8((const uint8_t *)name, strlen(name))) return NT_NO(VU_E_ARG, "a name has 1 to 1000 bytes of UTF-8");
    if (kind == 1 && strcmp(name, what)) return NT_NO(VU_E_ARG, "this object is called '%s': what people read is its 'title'", what);
    if (number && !nt_number(name)) return NT_NO(VU_E_ARG, "%s '%.60s': the name is its number", what, name);
    return VU_OK;
}
static DvObj *nt_find(DvFile *f, uint64_t no) { for (uint32_t k = 0; k < f->n; k++) if (f->o[k].no == no) return &f->o[k]; return NULL; }
static void nt_put(WJBuf *o, const DvObj *x, const char *kind) { vu_f(o, "{\"number\":%u,\"kind\":", x->no); if (kind) vu_q(o, kind); else vu_f(o, "%u", x->kind); vu_s(o, ",\"name\":"); vu_q(o, x->name); }
static const char *nt_kind(const NtQ *q, const DvObj *x) { return x->form == 1 && x->kind < dv_sorts[q->k].kinds ? dv_sorts[q->k].kind[x->kind] : NULL; }

/* ---- what an object is about, and is not there any more */
static int nt_missing(NtQ *q) {
    int some = 0, rc = VU_OK; char e[300]; vu_s(q->out, ",\"missing\":[");
    Vac *a = NULL; Vvr *v = NULL; Vfs *s = NULL; WJBuf br = {0}; WJDoc j; wj_init(&j); int64_t list = -1;
    if (q->k == 1) rc = vac_open(q->path, NULL, &a, q->err, q->errlen);
    else if (q->k == 2) { if (vvr_is(q->path)) rc = vvr_open(q->path, &v, q->err, q->errlen); if (!rc && v && !(rc = vvr_branches(v, &br, q->err, q->errlen))) list = wj_parse(&j, br.p, br.n); }
    else { VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1; rc = vfs_open(q->path, &o, &s, q->err, q->errlen); }
    for (uint32_t k = 0; k < q->f.n && !rc; k++) {
        const DvObj *x = &q->f.o[k]; const uint64_t no = nt_number(x->name); int gone = 0, r = VU_OK; if (x->form != 1) continue;
        if (q->k == 1 && x->kind == 2) { VacEntry w; r = vac_stat(a, x->name, &w, e, sizeof e); }
        else if (q->k == 2 && x->kind == 2) { WJBuf w = {0}; r = v ? vvr_show(v, no, &w, e, sizeof e) : VU_E_NOTFOUND; free(w.p); }
        else if (q->k == 2 && x->kind == 3) { gone = 1; uint64_t at = (uint64_t)list + 1; for (uint64_t z = 0; list >= 0 && j.node[list].t == WJ_ARR && z < j.node[list].n; z++, at = wj_next(&j, at)) if ((uint64_t)vu_get_int(&j, (int64_t)at, "id", -1) == no) gone = 0; }
        else if (q->k == 3 && x->kind == 3) { VfsEntry w; r = vfs_stat(s, x->name, &w, e, sizeof e); }
        else if (q->k == 3 && x->kind == 2) {                        /* the place where it was last. Moved since then: it is there, but nobody can say it without looking through everything */
            WJDoc t; wj_init(&t); const int64_t at = wj_parse(&t, (const uint8_t *)x->text, x->ntext), p = at < 0 ? -1 : vu_get(&t, at, "path"); VfsEntry w; memset(&w, 0, sizeof w);
            if (p >= 0 && t.node[p].t == WJ_STR) { char *c = vu_dup((const char *)t.text + t.node[p].v.s.a, t.node[p].v.s.b); r = vfs_stat(s, c, &w, e, sizeof e); gone = !r && w.id != no; free(c); }
            wj_free(&t);
        }
        if (r && r != VU_E_NOTFOUND && r != VU_E_ARG) rc = vu_fail(q->err, q->errlen, r, "%s", e);
        if ((r || gone) && !rc) { if (some++) vu_s(q->out, ","); nt_put(q->out, x, nt_kind(q, x)); vu_s(q->out, "}"); }
    }
    vt_code = 0;
    if (a) (void)vac_close(a, e, sizeof e);
    if (v) vvr_close(v);
    if (s) (void)vfs_close(s, e, sizeof e);
    wj_free(&j); free(br.p); vu_s(q->out, "]"); return rc;
}
static int nt_save(NtQ *q) {
    const WJDoc *j = &q->o->d; const int64_t l = ov_get(j, q->o->x, "objects"); if (l < 0 || j->node[l].t != WJ_ARR || !j->node[l].n || j->node[l].n > DV_OBJECTS) return NT_NO(VU_E_ARG, "'objects' is a list of objects");
    const uint32_t m = (uint32_t)j->node[l].n; int rc = VU_OK; DvFile *f = &q->f; WJBuf no = {0};
    f->o = (DvObj *)edit_xrealloc(f->o, (f->n + (size_t)m + 1) * sizeof *f->o); if (!f->next) f->next = 1;
    uint64_t at = (uint64_t)l + 1;
    for (uint32_t k = 0; k < m && !rc; k++, at = wj_next(j, at)) {
        if (j->node[at].t != WJ_OBJ) { rc = NT_NO(VU_E_ARG, "'objects' is a list of objects"); break; }
        const int64_t want = lp_in(q->o, (int64_t)at, "number", 0, 0, UINT32_MAX - 1); const WJNode *nk = lp_get(q->o, (int64_t)at, "kind"), *nn = lp_get(q->o, (int64_t)at, "name"); const int64_t t = ov_get(j, (int64_t)at, "text");
        const char *kind = nk ? lp_node_text(q->o, nk, "kind") : NULL, *name = nn ? lp_node_text(q->o, nn, "name") : NULL; if ((rc = q->o->rc)) break;
        DvObj *x = want ? nt_find(f, (uint64_t)want) : NULL; int is = x ? x->kind : 0;
        if (want && !x) { rc = NT_NO(VU_E_NOTFOUND, "there is no object %lld", (long long)want); break; }
        if (kind) { is = 0; for (int z = 1; z < dv_sorts[q->k].kinds; z++) if (!strcmp(kind, dv_sorts[q->k].kind[z])) is = z; }
        if (!is) { rc = NT_NO(VU_E_ARG, "'kind' %s%.40s is not known here", kind ? "" : "is missing", kind ? kind : ""); break; }
        if (x && x->kind != is) { rc = NT_NO(VU_E_ARG, "object %u stays a %s", x->no, dv_sorts[q->k].kind[x->kind]); break; }
        if (!name) name = x ? x->name : is == 1 ? dv_sorts[q->k].kind[1] : "";
        if ((rc = nt_name_ok(q, is, name))) break;
        if ((t < 0 && !x) || (t >= 0 && j->node[t].t != WJ_OBJ)) { rc = NT_NO(VU_E_ARG, "'text' is a JSON object"); break; }
        if (t >= 0 && (rc = nt_text_ok(q, is, name, (uint64_t)t))) break;
        for (uint32_t z = 0; z < f->n && !rc; z++) if (&f->o[z] != x && f->o[z].kind == is && !strcmp(f->o[z].name, name)) rc = NT_NO(VU_E_EXISTS, "there is a %s '%.60s' already (%u)", dv_sorts[q->k].kind[is], name, f->o[z].no);
        if (rc) break;
        if (!x) {
            if (f->n >= DV_OBJECTS || f->next >= UINT32_MAX) { rc = NT_NO(VU_E_LIMIT, "at most %u objects belong to one file", DV_OBJECTS); break; }
            x = &f->o[f->n++]; memset(x, 0, sizeof *x); x->kind = (uint8_t)is; x->form = 1; x->no = (uint32_t)f->next++; x->tab = VR_NONE;
        }
        char *n2 = v9_strdup(name); free(x->name); x->name = n2; x->nname = (uint32_t)strlen(n2);
        if (t >= 0) { WJBuf b = {0}; wj_dump(j, (uint64_t)t, 0, &b); if (b.n > DV_TEXT) { free(b.p); rc = NT_NO(VU_E_LIMIT, "the text of an object can have 1 MiB"); break; } free(x->text); x->text = vu_dup((const char *)b.p, b.n); x->ntext = (uint32_t)b.n; free(b.p); }
        vu_f(&no, "%s%u", no.n ? "," : "", x->no);
    }
    if (!rc) { char *p = dv_side(q->path, q->k); f->of = q->of; if (!(rc = dv_save(p, f, q->err, q->errlen))) { wjb_put(&no, "", 1); vu_f(q->out, "{\"revision\":%llu,\"numbers\":[%s]}", VU_U(f->rev), (const char *)no.p); } free(p); }
    free(no.p); return rc;
}
static int nt_drop(NtQ *q) {
    const WJDoc *j = &q->o->d; const int64_t l = ov_get(j, q->o->x, "numbers"); int rc = VU_OK; DvFile *f = &q->f; if (l < 0 || j->node[l].t != WJ_ARR || !j->node[l].n) return NT_NO(VU_E_ARG, "'numbers' is a list of numbers");
    uint64_t at = (uint64_t)l + 1;
    for (uint64_t k = 0; k < j->node[l].n; k++, at = wj_next(j, at)) {
        DvObj *x = j->node[at].t == WJ_INT && j->node[at].v.i > 0 ? nt_find(f, (uint64_t)j->node[at].v.i) : NULL; if (!x) return NT_NO(VU_E_NOTFOUND, "an object that is to go is not there");
        free(x->name); free(x->text); memmove(x, x + 1, (size_t)(f->o + f->n - (x + 1)) * sizeof *x); f->n--;
    }
    char *p = dv_side(q->path, q->k); f->of = q->of; if (!(rc = dv_save(p, f, q->err, q->errlen))) vu_f(q->out, "{\"revision\":%llu}", VU_U(f->rev)); free(p); return rc;
}
/* May it be read, or changed? As for descriptions of a whole file: a database with rights asks for all tables */
static int nt_may(NtQ *q, int change) {
    VHead h; int rc = dv_closed(q->path, q->err, q->errlen); if (rc) return rc;
    if (hdr_head(q->path, &h) <= 0 || h.history) return NT_NO(VU_E_UNSUPPORTED, "%s: this is no Vcol file with data", q->path);
    if (hdr_in_set(&h)) return NT_NO(VU_E_UNSUPPORTED, "%s: it belongs to a set or to versions", q->path);
    if (!q->k) q->k = h.flags & VCOL_F_ARCHIVE ? 1 : h.flags & VCOL_F_FS ? 3 : 2;
    if ((q->k == 1 && !(h.flags & VCOL_F_ARCHIVE)) || (q->k == 3 && !(h.flags & VCOL_F_FS))) return NT_NO(VU_E_UNSUPPORTED, "%s: this is no %s", q->path, q->k == 1 ? "archive" : "file system");
    if (change && may_go(q->path, VCOL_MAY_WRITE, q->err, q->errlen)) return VU_E_PERM;
    if (!(h.flags & VCOL_F_DB)) { hdr_of_path(q->path, &q->of); return VU_OK; }
    if (change && (rc = vrep_may_write(q->path, q->err, q->errlen))) return rc;
    Vdb *d = NULL; VdbOpt o; char x[300]; memset(&o, 0, sizeof o); o.read_only = 1; if ((rc = vdb_open(q->path, &o, &d, q->err, q->errlen))) return rc;
    if (!(rc = rg_need(d, d->use, NULL, change ? RG_GRANT : RG_SELECT, q->err, q->errlen)) && change && qv_shut(d)) rc = NT_NO(VU_E_PERM, "nothing may be changed here");
    if (!rc) rc = qv_of(d, &q->of, q->err, q->errlen);
    (void)vdb_close(d, x, sizeof x); return rc;
}
static int nt_do(LpOpt *o, WJBuf *out, char *err, size_t errlen) {
    static const char *const doing[] = {"list", "get", "save", "drop"}; NtQ one, *q = &one; memset(q, 0, sizeof *q); q->o = o; q->out = out; q->err = err; q->errlen = errlen;
    const char *what = lp_text(o, "do"), *of = lp_text(o, "of"); q->path = lp_text(o, "path"); const int64_t no = lp_in(o, o->x, "number", 0, 1, UINT32_MAX - 1), rev = lp_in(o, o->x, "revision", -1, 0, INT64_MAX); const int belongs = lp_flag(o, "belongs"), check = lp_flag(o, "check"); int k = 0, rc = o->rc;
    if (rc) return rc;
    if (!q->path || !*q->path || vt_is(q->path)) return lp_bad(o, "path", "the path of a file");
    if (!what) what = "list";
    while (k < 4 && strcmp(what, doing[k])) k++;
    if (k == 4) return lp_bad(o, "do", "list, get, save or drop");
    if (of) { for (int z = 1; z < DV_SORTS; z++) if (!strcmp(of, nt_of[z])) q->k = z; if (!q->k) return lp_bad(o, "of", "archive, versions or files"); }
    if (k > 1 && rev < 0) return NT_NO(VU_E_ARG, "'revision' is missing: that of the state that was looked at, 0 when there was none");
    if (k > 1 && vt_tx) return NT_NO(VU_E_UNSUPPORTED, "descriptions are not changed inside a transaction");
    if ((rc = nt_may(q, k > 1))) return rc;
    W5Lock l = {-1, -1}; char *p = dv_side(q->path, q->k), *lock = dv_path(q->path); V9Stat st;      /* one lock for all four sorts: whoever gives the data another name holds it */
    if (k > 1 && (rc = vcf_lock(lock, &l, err, errlen))) { free(p); free(lock); return rc; }
    if (hdr_of_is(&q->of)) hdr_of_path(q->path, &q->of);              /* behind the lock: a copy has its own uid only now */
    if (k > 1 && v9_stat(q->path, &st)) rc = NT_NO(VU_E_CONFLICT, "%s: it got another name meanwhile, or is gone", q->path);
    else if (!(rc = dv_read(p, k > 1, &q->f, err, errlen))) {
        const int other = q->f.have && hdr_of_is(&q->of) && hdr_of_is(&q->f.of) && memcmp(q->f.of.uid, q->of.uid, VCOL_UID_LEN);
        if (k > 1 && (uint64_t)rev != q->f.rev) rc = NT_NO(VU_E_CONFLICT, "they were changed meanwhile: they are at revision %llu, not %lld", VU_U(q->f.rev), (long long)rev);
        else if (k > 1 && q->f.newer) rc = NT_NO(VU_E_UNSUPPORTED, "%s: made by a newer Vcol, it can be read here and not be changed", p);
        else if (k > 1 && other && !belongs) rc = NT_NO(VU_E_UNSUPPORTED, "%s was made for another data file: 'belongs' says that it is about this one", p);
        else if (k == 0) {
            vu_f(out, "{\"of\":\"%s\",\"revision\":%llu,\"next\":%llu%s,\"objects\":[", nt_of[q->k], VU_U(q->f.rev), VU_U(q->f.next ? q->f.next : 1), other ? ",\"other_file\":true" : "");
            for (uint32_t z = 0; z < q->f.n; z++) { if (z) vu_s(out, ","); nt_put(out, &q->f.o[z], nt_kind(q, &q->f.o[z])); vu_s(out, "}"); }
            vu_s(out, "]"); if (check) rc = nt_missing(q);
            vu_s(out, "}");
        } else if (k == 1) {
            const DvObj *x = no ? nt_find(&q->f, (uint64_t)no) : NULL;
            if (!x) rc = NT_NO(VU_E_NOTFOUND, "there is no object %lld", (long long)no);
            else { nt_put(out, x, nt_kind(q, x)); vu_f(out, ",\"revision\":%llu,\"text\":", VU_U(q->f.rev)); wjb_put(out, x->text, x->ntext); vu_s(out, "}"); }
        } else rc = k == 2 ? nt_save(q) : nt_drop(q);
    }
    if (k > 1) w5box_unlock(&l);
    dv_free(&q->f); free(p); free(lock); return rc;
}
int vcol_notes(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    LpOpt o; const uint64_t was = out->n; int rc = lp_open(&o, ask, n, NT_NAMES, err, errlen); if (!rc) rc = nt_do(&o, out, err, errlen);
    if (rc) out->n = was;
    lp_close(&o); return rc;
}
