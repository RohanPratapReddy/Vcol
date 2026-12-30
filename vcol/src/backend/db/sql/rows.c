/* rows.c: locks on single rows, for SELECT .. FOR UPDATE and FOR SHARE. The file path.rows has no content: a row is a place in it, made of its table and its primary key (all its
 * values when there is none), and a lock is one of the system on this place. It belongs to the transaction and is gone with it, also when the program dies. Whoever wants to change
 * or delete a row that another transaction has locked waits until that one ends, and says after VdbOpt.wait_ms that the row is locked. Rows with the same place by chance only wait for each other.
 * db.c includes this file. */

#define RL_TABLE (1ull << 32)                                        /* so many places has a table */
#define RL_MANY 4096u                                                /* with more rows than these the whole table is locked: the system looks through its list for every lock */
static __thread uint64_t rl_hit;                                     /* 1 + the place of the lock that stood in the way of the last change; 0: none did */

static uint64_t rl_table(const VrDb *b, const VrTab *t) {
    if (t->parent != VR_NONE) for (uint32_t k = 0; k < b->nt; k++) if (b->t[k].no == t->parent) t = &b->t[k];
    return (box_g64(t->id) & 0x3FFFFFFF) * RL_TABLE;
}
/* the places of n rows of a table */
static int rl_order(const void *a, const void *b) { uint64_t x, y; memcpy(&x, a, 8); memcpy(&y, b, 8); return x < y ? -1 : x > y; }
static int rl_places(W5Many *s, const VRules *r, const VuSchema *c0, uint64_t table, const uint64_t *rows, uint64_t n, uint64_t *out, char *err, size_t errlen) {
    VNames all = {0}; uint64_t *o; int rc = VU_OK;
    if (!n) return VU_OK;
    if (r->has_key) for (uint32_t k = 0; k < r->uniq[0].n; k++) vn_add(&all, r->uniq[0].c[k]);
    else for (uint32_t k = 0; k < c0->n && all.n < 64; k++) if (vt_structured(c0->f[k].type)) vn_add(&all, c0->f[k].name);
    uint32_t *c = all.n ? vt_cols(s, &all, err, errlen) : NULL;
    if (all.n && !c) { vnames_free(&all); return VU_E_SCHEMA; }
    o = (uint64_t *)edit_xmalloc((size_t)n * 16);                    /* (row, where it goes), by row */
    for (uint64_t k = 0; k < n; k++) { o[2 * k] = rows[k]; o[2 * k + 1] = k; }
    qsort(o, (size_t)n, 16, rl_order);
    for (uint64_t a = 0; a < n && !rc; a += 4096) {
        uint64_t at[4096]; const uint64_t z = n - a < 4096 ? n - a : 4096; VRows v; const W5In *in[64]; WJBuf b = {0};
        for (uint64_t k = 0; k < z; k++) at[k] = o[2 * (a + k)];
        if (all.n && vt_rows_get(s, c, all.n, at, 0, z, &v, err, errlen)) { rc = vu_classify(0, err); break; }
        for (uint32_t q = 0; q < all.n; q++) in[q] = &v.in[q];
        for (uint64_t k = 0; k < z; k++) {
            uint8_t h[8] = {0}; WJBuf every = {0};
            if (all.n && r->has_key) vk_of(in, all.n, k, &b);
            else for (uint32_t q = 0; q < all.n; q++) { if (vk_of(&in[q], 1, k, &b) > 0) wjb_put(&every, b.p, b.n); else wjb_put(&every, "", 1); }
            const WJBuf *w = r->has_key ? &b : &every;
            w5_blake2b(h, 8, NULL, 0, w->p ? w->p : (const uint8_t *)"", w->n);
            out[o[2 * (a + k) + 1]] = table + (box_g64(h) & 0xFFFFFFFF);
            free(every.p);
        }
        free(b.p);
        if (all.n) vt_rows_free(&v);
    }
    free(o); free(c); vnames_free(&all);
    return rc;
}
static int rl_held(const Vdb *d, uint64_t place) { for (uint32_t k = d->rltab ? d->nrl : 0; k-- > 0;) if (d->rl[k].n > 1 && place >= d->rl[k].at && place - d->rl[k].at < d->rl[k].n) return d->rl[k].how; const int64_t i = d->rlmap.n ? w5map_get(&d->rlmap, &place, 8) : -1; return i < 0 ? 0 : d->rl[d->rlno[i]].how; }
static int rl_whole(const Vdb *d, uint64_t at) { for (uint32_t k = d->rltab ? d->nrl : 0; k-- > 0;) if (d->rl[k].n > 1 && d->rl[k].at == at) return 1; return 0; }
static void rl_note(Vdb *d, uint64_t at, uint64_t n, int how) {
    int new = 0;
    d->rl = (VRowLock *)conv_xrealloc(d->rl, ((size_t)d->nrl + 1) * sizeof *d->rl); d->rl[d->nrl] = (VRowLock){at, n, how};
    if (n == 1) {
        if (!d->rlno) w5map_init(&d->rlmap);
        const int64_t i = w5map_put(&d->rlmap, &at, 8, &new);
        d->rlno = (uint32_t *)conv_xrealloc(d->rlno, ((size_t)d->rlmap.n + 1) * 4); d->rlno[i] = d->nrl;
    }
    else d->rltab++;
    d->nrl++;
}
static void rl_free(Vdb *d) {
    if (d->rowfd >= 0) v9_close_fd(d->rowfd);                        /* the locks go with it */
    if (d->rlno) w5map_free(&d->rlmap);
    free(d->rl); free(d->rlno); d->rl = NULL; d->rlno = NULL; d->nrl = d->rltab = 0; d->rowfd = -1; memset(&d->rlmap, 0, sizeof d->rlmap);
}
static double rl_until(const Vdb *d) { return mono_now() + (d->o.wait_ms ? d->o.wait_ms : LOCK_MS) / 1000.0; }
/* waits a little longer each time. 1: time is over, or somebody wants it to end */
static int rl_pause(const Vdb *d, uint32_t *k, double until) { if (mono_now() >= until || v9_told(d->stop)) return 1; v9_sleep_ms(*k < 4 ? 1 : *k < 20 ? 5 : 20); ++*k; return 0; }
static int rl_open(const Vdb *d, int flags) { char *p = vu_join(d->file, ".rows"); const int fd = v9_open(p, (O_RDWR | flags | O_CLOEXEC) | O_BINARY, 0644), e = errno; free(p); errno = e; return fd; }
/* fd is the file in which others look for locks. As long as this handle has a lock in it nobody takes it away */
static int rl_named(const Vdb *d, int fd) { if (d->nrl) return 1; char *p = vu_join(d->file, ".rows"); const int is = same_file(fd, p); free(p); return is; }
/* how: 2 alone, 1 with others who only read. wait: 0 as long as VdbOpt.wait_ms, 1 not at all: an error, 2 not at all. -> 0: it has the lock, 1: somebody else has it (wait 2), < 0: error. fresh: a new one */
static int rl_take(Vdb *d, uint64_t at, uint64_t n, int how, int wait, int *fresh, const char *table, char *err, size_t errlen) {
    if (rl_held(d, at) >= how && (n == 1 || rl_whole(d, at))) return 0;
    const double until = rl_until(d);
#ifdef _WIN32                                                        /* there a handle stands in its own way */
    if (n == 1 && rl_held(d, at)) line_lock(d->rowfd, at, n, -1);
#endif
    for (uint32_t k = 0;;) {
        if (d->rowfd < 0 && (d->rowfd = rl_open(d, O_CREAT)) < 0) return VU_SYS(d->file);
        const int no = line_lock(d->rowfd, at, n, how == 2);
        if (no && errno != EAGAIN && errno != EACCES && errno != EWOULDBLOCK) return VU_SYS(d->file);
        if (!rl_named(d, d->rowfd)) { v9_close_fd(d->rowfd); d->rowfd = -1; continue; }      /* the last one before took it away */
        if (!no) break;
        if (!d->nrl && !line_free(d->rowfd, LINE_AT + 1, 1)) { v9_sleep_ms(0); continue; }      /* or is just taking it away (beside_whole): that is no lock on a row, their places end before this one */
        if (wait == 2) return 1;
        if (wait == 1 || rl_pause(d, &k, until)) return vu_fail(err, errlen, VU_E_BUSY, "a row of table '%s' is locked by another transaction", table);
    }
    rl_note(d, at, n, how); *fresh = 1;
    return 0;
}
/* the caller has the writers' lock: does another transaction hold a row that these operations change? */
static int rl_check(const Vdb *d, VTx *x, const char *db, const char *table, const W5Op *ops, uint32_t n, char *err, size_t errlen) {
    VrDb *b; VrTab *t; VRules *r; VuSchema c = {0}; int rc = VU_OK, fd = d->rowfd >= 0 && rl_named(d, d->rowfd) ? d->rowfd : -1; W5Many *s = NULL;
    rl_hit = 0;
    if (!LINE_THERE) return VU_OK;
    if (fd < 0 && (fd = rl_open(d, 0)) < 0) return VU_OK;            /* nobody has locked a row */
    if (vr_need(x->r, db, table, &b, &t, err, errlen)) goto out;     /* vd_run says it */
    const uint64_t base = rl_table(b, t);
    if (line_free(fd, base, RL_TABLE) || (rc = vt_rules(x->r, t, &r, err, errlen)) || (rc = vt_fields(x->file, x->r, b, t, &c, err, errlen))) goto out;
    for (uint32_t k = 0; k < n && !rc; k++) {
        const W5Op *o = &ops[k]; uint64_t *p = NULL, m = 0, one = 0;
        if (o->op == W5OP_APPEND) continue;
        if (o->op == W5OP_UPSERT) {                                  /* the rows with these keys, if the keys are what a place is made of */
            const W5In *in[64]; WJBuf w = {0}; uint32_t have = 0;
            for (uint32_t q = 0; r->has_key && q < r->uniq[0].n; q++) { const int z = is_named(o->in, o->ncols, (const uint8_t *)r->uniq[0].c[q], (uint32_t)strlen(r->uniq[0].c[q])); if (z >= 0) in[have++] = &o->in[z]; }
            if (!o->ncols) continue;
            m = o->in[0].rows; p = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8);
            if (have && have == r->uniq[0].n) for (uint64_t q = 0; q < m; q++) { uint8_t h[8]; vk_of(in, have, q, &w); w5_blake2b(h, 8, NULL, 0, w.p ? w.p : (const uint8_t *)"", w.n); p[q] = base + (box_g64(h) & 0xFFFFFFFF); }
            else { m = 1; p[0] = base; one = RL_TABLE; }
            free(w.p);
        } else if (o->nrows) {
            if (!s && !(s = vt_open_tab(x->file, x->r, b, t, err, errlen))) { rc = vu_classify(0, err); break; }
            m = o->nrows; p = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8);
            rc = rl_places(s, r, &c, base, o->rows, m, p, err, errlen);
        }
        for (uint64_t q = 0; q < m && !rc; q++) {
            if (!one && rl_held(d, p[q]) == 2) continue;
            int mine = 0;
#ifdef _WIN32
            mine = rl_held(d, p[q]) != 0;
#endif
            if (mine || line_free(fd, p[q], one ? one : 1)) continue;
            rl_hit = p[q] + 1; rc = vu_fail(err, errlen, VU_E_BUSY, "a row of table '%s' is locked by another transaction", table);
        }
        free(p);
    }
out:
    if (s) w5set_close(s);
    vu_schema_free(&c);
    if (fd != d->rowfd) v9_close_fd(fd);
    return rc;
}
/* until that lock is gone. 1: it is still there */
static int rl_wait(const Vdb *d, double until) {
    const int fd = d->rowfd >= 0 && rl_named(d, d->rowfd) ? d->rowfd : rl_open(d, 0); uint32_t k = 0; int late = 0;      /* its own locks are not in its way */
    while (fd >= 0 && !line_free(fd, rl_hit - 1, 1) && !(late = rl_pause(d, &k, until))) {}
    if (fd >= 0 && fd != d->rowfd) v9_close_fd(fd);
    return late || mono_now() >= until;
}
