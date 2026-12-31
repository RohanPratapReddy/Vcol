/* arc.c: part of use.c. Archives: porting/tools/archive/archive.h does what is asked */
/* a table of a database file, or a version of a file, that goes into an archive: made as a file first. *made: remove it after use */
static int wu_made(const WuAsk *q, const char *from, const char *dir, char **made) {
    char *table = wu_text(q, "table"); const int64_t version = wu_int(q, "version", 0); int rc = VU_OK; char e[300]; *made = NULL;
    if (table) {
        Vdb *d = NULL; VdbOpt o; memset(&o, 0, sizeof o); o.read_only = 1; char *db = wu_text(q, "database"), *to = vu_path(dir, "table.vcol");
        if (!(rc = vdb_open(from, &o, &d, WU_ERR(q))) && !(db && *db && (rc = vdb_use(d, db, WU_ERR(q))))) { d->no_files = 1; rc = vdb_to_plain(d, table, to, WU_ERR(q)); }
        if (d) vdb_close(d, e, sizeof e);
        if (rc) free(to); else *made = to;
        free(db);
    } else if (version > 0) {
        Vvr *v = NULL; char *to = vu_path(dir, "version.vcol"); if (!(rc = vvr_open(from, &v, WU_ERR(q)))) { rc = vvr_export(v, (uint64_t)version, to, VU_CREATE, WU_ERR(q)); vvr_close(v); }
        if (rc) free(to); else *made = to;
    }
    free(table); return rc;
}
static int wu_pack(WuAsk *q, WJBuf *out) {                            /* at: the new archive, to: the folder that is packed */
    char *path = NULL, *dir = NULL; VacPack p; VacReport r; memset(&p, 0, sizeof p); memset(&r, 0, sizeof r); int rc = wu_own(q, RG_CREATE, WU_NEW, &path);
    if (!rc && !wap_ends(path, ".vcol")) rc = vu_fail(WU_ERR(q), VU_E_ARG, "the name has to end with .vcol");
    if (!rc) rc = wu_other(q, RG_SELECT, WU_DIR, &dir);
    if (!rc) {
        p.flags = (wu_yes(q, "owners") ? VAC_OWNERS : 0) | (wu_yes(q, "xattr") ? VAC_XATTR : 0) | (wu_yes(q, "sha256") ? VAC_SHA256 : 0) | (wu_yes(q, "keep_packed") ? VAC_NO_OPEN : 0) | (wu_yes(q, "lepton") ? VAC_LEPTON : 0);
        const int64_t g = wu_int(q, "group", 0); p.group = g > 0 && g <= (int64_t)VAC_GROUP_MOST ? (uint32_t)g : 0; p.go = wu_go; p.who = q; rc = vac_create(dir, path, &p, &r, WU_ERR(q));
    }
    if (!rc && wu_yes(q, "prove")) {                                  /* every file is unpacked once more, and its bytes compared with what lies in the folder */
        Vac *a = NULL; VacReport t; char e[300]; memset(&t, 0, sizeof t);
        if (!(rc = vac_open(path, NULL, &a, WU_ERR(q)))) { rc = vac_test(a, wu_go, q, &t, WU_ERR(q)); vac_close(a, e, sizeof e); }
        if (!rc && t.n) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "%llu files do not come out as they went in; the first is %s", VU_U(t.n), t.note[0].path);
        vac_report_free(&t); if (rc) v9_unlink(path);                 /* nobody should trust it */
    }
    if (!rc) ap_report(out, &r);
    vac_report_free(&r); free(path); free(dir); return rc;
}
static int wu_arc(WuAsk *q, WJBuf *out) {
    static const char reads[] = " list info find grep read stat test unpack ", changes[] = " put move remove clean repack ";
    if (wu_is(q, "pack")) return wu_pack(q, out);
    if (wu_is(q, "from")) {                                           /* a .zip or .tar as an archive of ours */
        char *from = NULL, *to = NULL; VacPack p; VacReport r; memset(&p, 0, sizeof p); memset(&r, 0, sizeof r); p.go = wu_go; p.who = q; int no = wu_own(q, RG_SELECT, WU_THERE, &from); if (!no) no = wu_other(q, RG_CREATE, WU_NEW, &to);
        if (!no && !wap_ends(q->to, ".vcol")) no = vu_fail(WU_ERR(q), VU_E_ARG, "the name has to end with .vcol");
        if (!no && !(no = vac_create(from, to, &p, &r, WU_ERR(q)))) ap_report(out, &r);
        if (no) { char *d = from ? vu_dir_of(from) : NULL; if (d) { vso_hide(q->err, d); free(d); } }
        vac_report_free(&r); free(from); free(to); return no;
    }
    char *path = NULL, *other = NULL, *dir = NULL, *made = NULL; const int is = wu_is(q, "is"), change = wu_in(changes, q->what), put = wu_is(q, "put"); int rc; char e[300];
    if (!is && !change && !wu_in(reads, q->what)) return wu_unknown(q);
    if ((rc = wu_own(q, change ? WU_CHANGE : RG_SELECT, WU_THERE, &path))) return rc;
    if (is) { vu_s(out, wu_kind(path, NULL) == WU_ARCHIVE ? "true" : "false"); free(path); return VU_OK; }
    const int64_t at = change ? 0 : wu_int(q, "at", 0); WuOld old; memset(&old, 0, sizeof old); if (at > 0) rc = wu_old(q, path, (uint64_t)at, &old); const char *of = old.path ? old.path : path;
    if (rc) {}
    else if (wu_is(q, "test") && !wu_yes(q, "untrusted")) {           /* it says how far it is */
        Vac *a = NULL; VacReport r; memset(&r, 0, sizeof r); if (!(rc = vac_open(of, NULL, &a, WU_ERR(q)))) { if (!(rc = vac_test(a, wu_go, q, &r, WU_ERR(q)))) ap_report(out, &r); vac_close(a, e, sizeof e); } vac_report_free(&r);
    } else if (wu_is(q, "unpack") && !wu_yes(q, "untrusted")) {
        Vac *a = NULL; VacReport r; VacOut o; memset(&r, 0, sizeof r); memset(&o, 0, sizeof o); char **names = NULL; uint64_t n = 0; const int64_t l = ov_get(&q->d, q->x, "names");
        o.flags = (wu_yes(q, "replace") ? VAC_OVER : 0) | (wu_yes(q, "links_out") ? VAC_LINKS_OUT : 0) | (wu_yes(q, "restore") ? VAC_RESTORE : 0) | (wu_yes(q, "setuid") ? VAC_SETUID : 0) | (wu_yes(q, "flat") ? VAC_FLAT : 0); o.go = wu_go; o.who = q;
        if (l >= 0 && q->d.node[l].t == WJ_ARR && q->d.node[l].n) { names = (char **)edit_xcalloc((q->d.node[l].n + 1ull) * sizeof *names); uint64_t z = (uint64_t)l + 1; for (uint64_t k = 0; k < q->d.node[l].n; k++, z = wj_next(&q->d, z)) { char *s = vj_dup(&q->d, (int64_t)z); if (s) names[n++] = s; } }
        if (!(rc = wu_other(q, RG_CREATE, WU_DIR_NEW, &other)) && !(rc = vac_open(of, NULL, &a, WU_ERR(q)))) { if (!(rc = vac_get(a, (const char *const *)names, n, other, &o, &r, WU_ERR(q)))) ap_report(out, &r); vac_close(a, e, sizeof e); }
        for (uint64_t k = 0; k < n; k++) free(names[k]);
        free(names); vac_report_free(&r);
    } else {
        WJBuf w = {NULL, 0, 0}; const uint8_t *data = NULL; uint64_t n = 0; char *as = put && !wu_has(q, "name") ? wu_text(q, "path") : NULL;
        if (put && q->has_data) { data = q->data; n = q->ndata; }
        if (put && q->to && !(rc = wu_other(q, RG_SELECT, WU_THERE, &other)) && (wu_has(q, "table") || wu_int(q, "version", 0) > 0)) { if (!(dir = wap_aside(path, WU_ERR(q)))) rc = VU_E_IO; else rc = wu_made(q, other, dir, &made); }
        if (wu_is(q, "unpack")) rc = wu_other(q, RG_CREATE, WU_DIR_NEW, &other);
        if (!rc) rc = wu_words(q, &w, put ? " at path table database version replace " : wu_is(q, "unpack") ? " at " : " at ", put ? " handle items from seal_password seal_keys threads " : wu_is(q, "move") ? " path handle seal_password seal_keys " : " path handle from to seal_password seal_keys threads ");
        if (!rc) {
            if (as) wu_q(&w, "name", as);
            wu_q(&w, "path", of);
            if (put && other) wu_q(&w, "from", made ? made : other);
            if (wu_is(q, "unpack")) wu_q(&w, "to", other);
            vu_s(&w, "}"); q->bytes = wu_is(q, "read");
            rc = vcol_port_archive((const char *)w.p, w.n, data, n, out, WU_ERR(q)); if (rc) q->bytes = 0;
            if (!rc && put) wu_mute(q->a, out);
            if (!rc && wu_is(q, "clean")) {                           /* it takes the groups apart; the room comes back with this */
                Vdb *d = NULL; VdbOpt v; memset(&v, 0, sizeof v); if (!(rc = vdb_open(path, &v, &d, WU_ERR(q)))) { rc = vdb_vacuum(d, NULL, WU_ERR(q)); vdb_close(d, e, sizeof e); }
            }
        }
        free(w.p); free(as);
    }
    if (dir) { wap_sweep(dir, 1); free(dir); }
    wu_old_end(&old); free(made); free(path); free(other); return rc;
}
