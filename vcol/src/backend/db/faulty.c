/* The list of faults.c for the programs that ask. Part of db.c. */
/* around a command. The commands that programs run belong to the one that started them */
static VFaults *vf_begin(Vdb *d) {
    VFaults *const had = vt_faults; if (had || !d) return had;
    if (!d->faults) d->faults = (VFaults *)edit_xcalloc(sizeof *d->faults);
    vf_clear(d->faults); vt_faults = d->faults; return NULL;
}
/* the list stays only when it belongs to what the command says */
static void vf_leave(Vdb *d, VFaults *had, int rc, const char *err) {
    if (had || !d) return;
    VFaults *f = d->faults; vt_faults = NULL; if (!f->total) return;
    char s[121]; snprintf(s, sizeof s, "%.120s", f->said);
    if (!rc || !*s || !err || !strstr(err, s)) vf_clear(f);
}
static int rg_need(Vdb *d, const char *db, const char *tab, uint32_t need, char *err, size_t errlen);      /* db/code/rights.c */
int vdb_faults(Vdb *d, WJBuf *o) {
    const VFaults *f = d ? d->faults : NULL; const uint32_t n = f ? f->n : 0; char e[300]; int yes = 0;
    vu_s(o, "{\"faults\":[");
    for (uint32_t k = 0; k < n; k++) {
        const VFault *v = &f->v[k];
        if (!k || strcmp(v->db, f->v[k - 1].db) || strcmp(v->table, f->v[k - 1].table)) { const int sys = d->sys, as = d->as; d->sys = d->as = 0; yes = !rg_need(d, v->db, v->table, RG_SELECT, e, sizeof e); d->sys = sys; d->as = as; vt_code = 0; }
        if (k) vu_s(o, ",");
        wjb_put(o, v->head.p, v->head.n); if (yes && v->vals.n) { vu_s(o, ",\"values\":{"); wjb_put(o, v->vals.p, v->vals.n); vu_s(o, "}"); } vu_s(o, "}");
    }
    vu_f(o, "],\"total\":%llu,\"more\":%s}", VU_U(f ? f->total : 0), f && f->more ? "true" : "false");
    return (int)n;
}
