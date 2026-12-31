/* write/write.c: one whole write, and putting the file together (SPEC 19.2). Part of vcol.c, which includes it. */

/* A version 6 file from the parts and models an encoder made (SPEC.md 19.2):
 *   header | metadata | partition blocks | models | program lists | master | footer
 * The file is written under another name first and renamed when it is complete and on the disk: a crash never leaves half a file.
 * The header and the master hold hashes of what comes after them, so they are written last, at the places kept for them. */

static inline uint64_t up8(uint64_t n) { return (n + 7) & ~7ull; }
static inline void file_pad8(W5Buf *b) { static const uint8_t z[8]; if (b->n % 8) w5buf_put(b, z, 8 - b->n % 8); }
static inline void num(W5Buf *b, uint64_t v, int w) { w5buf_put(b, &v, w); }        /* little-endian machines only (checked in the Makefile) */
static inline int file_code_of(uint64_t n) { return n < 256 ? 0 : n < 65536 ? 1 : 2; }
static inline uint32_t crc(const uint8_t *p, uint64_t n) { return v5_crc(0, p, n); }

/* ---- the smallest form of every model: alone, or after one of the three models of its kind before it */
typedef struct { W5Enc *e; int32_t *m, *b; uint8_t **z; int64_t *n; uint8_t *try_; uint64_t large; } file_Pair;
static inline void whole_job(uint64_t k, void *p) { W5Enc *e = (W5Enc *)p; w5_small(e->models[k]); }
/* Of a large model the best of its three partners is found by a quick look, and only with that one the slow way is gone: n = the quick size */
#define PAIR_LARGE (64ull << 10)                                     /* in a small blob (table/parts.c) all of them: there are many blobs */
static void pair_look(uint64_t k, void *p) {
    file_Pair *q = (file_Pair *)p;
    W5Model *m = q->e->models[q->m[k]], *b = q->e->models[q->b[k]];
    if (m->len < q->large) return;
    const uint64_t cap = m->len + m->len / 128 + 1024;
    uint8_t *z = (uint8_t *)w5_alloc(cap);
    q->n[k] = v5_zstd_prefix(z, cap, m->raw, m->len, 3, b->raw, b->len);
    free(z);
}
static inline void pair_job(uint64_t k, void *p) {
    file_Pair *q = (file_Pair *)p;
    if (!q->try_[k]) { q->n[k] = -1; return; }
    W5Model *m = q->e->models[q->m[k]], *b = q->e->models[q->b[k]];
    uint64_t cap = m->len + m->len / 128 + 1024;
    q->z[k] = (uint8_t *)w5_alloc(cap);
    q->n[k] = v5_zstd_prefix(q->z[k], cap, m->raw, m->len, m->level ? m->level : 19, b->raw, b->len);
}

/* set: w5_write puts the file here instead of on disk (this thread only) */
typedef struct { uint8_t *p; uint64_t n, cap; } W5Sink;
static __thread W5Sink *w5_sink;
static __thread int w5_scratch;                                      /* in a change of a database file: images are copied into it and flushed there, their own files need no flush */
static __thread const VHead *w5_head;                                /* what the file that is written next to a file keeps: kind, permissions, salt and id (codec/header.c). NULL: a new ordinary file */
static __thread const char *w5_name_from, *w5_name_to;               /* fold() gives this column another name */
static __thread int w5_emptied;                                      /* 1: asks w5_apply to say with 2 that no row is left of a scratch file, instead of refusing */
static inline int put_all(int fd, uint64_t at, const uint8_t *p, uint64_t n) {
    if (w5_sink) {
        W5Sink *k = w5_sink;
        if (at + n > k->cap) { k->cap = (at + n) * 2 + 4096; k->p = (uint8_t *)realloc(k->p, k->cap); if (!k->p) abort(); }
        if (at > k->n) memset(k->p + k->n, 0, at - k->n);
        if (n) memcpy(k->p + at, p, n);
        if (at + n > k->n) k->n = at + n;
        return 0;
    }
    while (n) {
        int64_t k = v9_pwrite(fd, p, n > (1u << 30) ? (1u << 30) : n, at);
        if (k < 0) { if (errno == EINTR) continue; return -1; }
        p += k; n -= (uint64_t)k; at += (uint64_t)k;
    }
    return 0;
}

/* the program list of a partition as it lies in the file */
static void prog_list(const W5Part *p, W5Buf *key) {
    for (uint32_t k = 0; k < p->nprogs; k++) num(key, p->proglen[k], 2);
    file_pad8(key);
    for (uint32_t k = 0; k < p->nprogs; k++) w5buf_put(key, p->progs[k], p->proglen[k]);
}
/* The leaves of all partitions (SPEC.md 19.2.1), each byte once and by all threads, and over them the digest of every partition. A leaf is about 256 KiB of chunks.
 * With `out` also vcol.hashes (SPEC-SAFE.md 4.1) as part 6 of the metadata, which is the list of the leaves: then of so few chunks each as fit into 16 MiB.
 * Nothing in out when it would be larger */
#define HSH_MOST (16ull << 20)
#define LEAF_BYTES (256ull << 10)
typedef struct { DigBlock *t; uint64_t *first; uint32_t n; uint8_t *out; _Atomic int bad; } Leaves;
static void leaf_job(uint64_t k, void *ctx) {
    Leaves *j = (Leaves *)ctx;
    uint32_t a = 0, z = j->n;
    while (z - a > 1) { uint32_t m = a + (z - a) / 2; if (j->first[m] <= k) a = m; else z = m; }
    if (dig_leaf(&j->t[a], k - j->first[a], j->out + 32 * k)) j->bad = 1;
}
static unsigned leaf_shift(uint64_t chunks, unsigned most) {            /* no more than one group needs */
    unsigned s = 0;
    while (s < most && dig_groups(chunks, s) > 1) s++;
    return s;
}
static int hash_parts(const W5Enc *e, W5Buf *out) {
    const uint32_t np = e->nparts;
    Leaves j = {(DigBlock *)w5_zalloc((np + 1ull) * sizeof(DigBlock)), (uint64_t *)w5_zalloc((np + 1ull) * 8), np, NULL, 0};
    uint64_t count = 0, len = 0, inside = 0;
    int s = 17;
    if (out)
        for (s = 0; s <= 16; s++) {
            len = 48 + 48ull * np;
            for (uint32_t i = 0; i < np; i++) len += 32 * dig_groups(e->parts[i].n, (unsigned)s);
            if (len <= HSH_MOST) break;
        }
    for (uint32_t i = 0; i < np; i++) {
        W5Part *p = &e->parts[i];
        const uint64_t data = p->body.n - p->blobs, want = data > LEAF_BYTES ? (data + LEAF_BYTES - 1) / LEAF_BYTES : 1;
        if (s <= 16) p->group = (int)leaf_shift(p->n, (unsigned)s);
        else for (p->group = 0; p->group < 31 && dig_groups(p->n, (unsigned)p->group) > want;) p->group++;
        j.t[i] = (DigBlock){p->body.p, p->body.n, p->blobs, p->table, 8 + 256ull * (uint64_t)(p->ow + (p->flags & 1)), p->n, (unsigned)p->ow, (unsigned)p->su, (unsigned)p->group};
        j.first[i] = count;
        count += 1 + dig_groups(p->n, (unsigned)p->group);
        inside += p->body.n;
    }
    j.out = (uint8_t *)w5_alloc(32 * count + 1);
    w5_map(inside >= 1u << 19 ? e->opt.threads : 1, count, leaf_job, &j);
    for (uint32_t i = 0; i < np; i++) sha_tag(SHA_PART, j.out + 32 * j.first[i], 32 * ((i + 1 < np ? j.first[i + 1] : count) - j.first[i]), e->parts[i].hash);
    if (s <= 16) {
        W5Buf area = {0}, *keys = (W5Buf *)w5_zalloc((np + 1ull) * sizeof *keys);
        for (uint32_t i = 0; i < np; i++) {
            prog_list(&e->parts[i], &keys[i]);
            int seen = 0;
            for (uint32_t k = 0; k < i && !seen; k++) seen = keys[k].n == keys[i].n && !memcmp(keys[k].p, keys[i].p, keys[i].n);
            if (!seen) w5buf_put(&area, keys[i].p, keys[i].n);
        }
        uint8_t *r = (uint8_t *)w5_zalloc(len);
        memcpy(r, "HSH5\2\1", 6); memcpy(r + 8, &np, 4);
        sha_tag(SHA_LEAF, area.p, area.n, r + 16);
        for (uint32_t i = 0; i < np; i++) {
            const uint32_t n = (uint32_t)((i + 1 < np ? j.first[i + 1] : count) - j.first[i]);
            memcpy(r + 48 + 16ull * i, &j.first[i], 8); memcpy(r + 48 + 16ull * i + 8, &n, 4); r[48 + 16ull * i + 12] = (uint8_t)e->parts[i].group;
        }
        memcpy(r + 48 + 16ull * np, j.out, 32 * count);
        uint32_t x[9] = {1, 11 + (uint32_t)len, 0, W5_NONE, 2, 0, 11, 11, (uint32_t)len};
        w5buf_put(out, "XTN5", 4); w5buf_put(out, x, sizeof x); w5buf_put(out, "vcol.hashes", 11); w5buf_put(out, r, len);
        free(r);
        for (uint32_t i = 0; i < np; i++) w5buf_free(&keys[i]);
        free(keys); w5buf_free(&area);
    }
    free(j.t); free(j.first); free(j.out);
    return j.bad ? -1 : 0;
}

/* the record vcol.hashes (hash_parts) and the records of the caller behind it: there is one part 6 */
static void join_records(W5Buf *h, const uint8_t *more, uint64_t len) {
    uint32_t n, heap, own;
    memcpy(&n, more + 4, 4); memcpy(&heap, more + 8, 4); memcpy(&own, h->p + 8, 4);
    const uint32_t head[3] = {1 + n, own + heap, 0};
    W5Buf o = {0};
    w5buf_put(&o, "XTN5", 4); w5buf_put(&o, head, sizeof head);
    w5buf_put(&o, h->p + 16, 24);
    for (uint32_t k = 0; k < n; k++) {
        uint32_t v[6];
        memcpy(v, more + 16 + 24ull * k, 24);
        v[2] += own; v[4] += own;                                     /* where its name and its data stand */
        w5buf_put(&o, v, 24);
    }
    w5buf_put(&o, h->p + 40, own);
    w5buf_put(&o, more + 16 + 24ull * n, len - 16 - 24ull * n);
    w5buf_free(h);
    *h = o;
}

int w5_assemble(W5Enc *e, uint64_t rows, int content, const W5TableOut *tabs, uint32_t ntab, uint32_t next_id, const uint32_t *cluster, uint32_t ncluster, const uint32_t *more_kind, const uint8_t *const *more, const uint64_t *more_len, uint32_t nmore,
                const char *path, char *err, size_t errlen) {
    W5Col *cols = e->cols;
    uint32_t nc = e->ncols, np = e->nparts, nm = e->nmodels;
    uint64_t longest = 0;
    int wide = 0;
    for (uint32_t i = 0; i < nc; i++) { if (cols[i].name_len > longest) longest = cols[i].name_len; wide |= cols[i].dtype > 255; }
    int iw = file_code_of(nc), nw = file_code_of(longest), pw = file_code_of(np), dw = wide ? 2 : 0;
    int IW = 1 << iw, NW = 1 << nw, PW = 1 << pw, DW = wide ? 4 : 1;

    W5Buf ctab = {0}, ptab = {0}, stages = {0}, list = {0};
    const int tw = file_code_of(next_id ? next_id - 1ull : 0), TW = 1 << tw;      /* a table list says how wide the ids are, and the column table begins every entry with one */
    if (ntab) {
        w5buf_put(&list, "TTB5", 4); num(&list, ntab, 4); num(&list, next_id, 4);
        for (uint32_t t = 0; t < ntab; t++) { num(&list, tabs[t].id, TW); num(&list, tabs[t].name_len, 2); num(&list, (uint64_t)tabs[t].content, 2); num(&list, tabs[t].space, 4); num(&list, tabs[t].ncols, 4); num(&list, tabs[t].rows, 8); }
        w5buf_put(&list, "ttb5", 4);
    }
    w5buf_put(&ctab, "CTB5", 4);
    for (uint32_t i = 0, t = 0, left = ntab ? tabs[0].ncols : 0; i < nc; i++, left--) {
        uint32_t d = cols[i].dtype;
        if (ntab) { if (!left) left = tabs[++t].ncols; num(&ctab, tabs[t].id, TW); }
        if (wide && d <= 255) d = (d >> 4) << 28 | (d & 15);
        num(&ctab, i, IW); num(&ctab, cols[i].name_len, NW); num(&ctab, d, DW);
        w5buf_put(&stages, &cols[i].stages, 1);
    }
    w5buf_put(&ctab, "ctb5", 4);
    w5buf_put(&ptab, "PTB5", 4);
    int most = 1;
    for (uint32_t i = 0; i < np; i++) {
        W5Part *p = &e->parts[i];
        if (p->levels > most) most = p->levels;
        num(&ptab, i, PW);
        num(&ptab, p->first, 8); num(&ptab, p->rows, 8);
        uint8_t b3[3] = {(uint8_t)p->chunk, (uint8_t)p->grain, (uint8_t)p->levels};
        w5buf_put(&ptab, b3, 3);
        int64_t seen = -1;                                            /* the first part with the same columns */
        for (uint32_t j = 0; j < i && seen < 0; j++)
            if (e->parts[j].ncols == p->ncols && !memcmp(e->parts[j].cols, p->cols, p->ncols * 4)) seen = j;
        if (seen >= 0) { num(&ptab, 0, IW); num(&ptab, (uint64_t)seen, PW); }
        else { num(&ptab, p->ncols, IW); for (uint32_t k = 0; k < p->ncols; k++) num(&ptab, p->cols[k], IW); }
    }
    w5buf_put(&ptab, "ptb5", 4);
    uint8_t front[VCOL_HDR_BLOCK];
    const uint32_t hat = hdr_new(front, w5_sink ? NULL : w5_head);    /* an image in memory is a part of something else */
    uint64_t hlen = up8(hat + VCOL_B_TABLES + list.n + ctab.n + nc + ptab.n);

    /* ---- metadata */
    W5Buf names = {0}, rowsof = {0}, extra = {0}, sp = {0};
    if (ntab) {
        w5buf_put(&names, "TNM5", 4);
        for (uint32_t t = 0; t < ntab; t++) { num(&names, tabs[t].id, TW); w5buf_put(&names, tabs[t].name, tabs[t].name_len); }
        w5buf_put(&names, "tnm5", 4);
    }
    w5buf_put(&names, "CNM5", 4);
    for (uint32_t i = 0; i < nc; i++) { num(&names, i, IW); w5buf_put(&names, cols[i].name, cols[i].name_len); }
    w5buf_put(&names, "cnm5", 4);
    for (uint32_t i = 0; i < nc; i++) {
        W5Col *c = &cols[i];
        uint64_t xl = (uint64_t)c->nshape * 4 + c->tail_len;
        uint32_t at = xl ? (uint32_t)(40ull * nc + extra.n) : 0;
        num(&rowsof, i, 4); num(&rowsof, c->parent, 4); num(&rowsof, c->space, 4); num(&rowsof, c->elem, 4);
        uint8_t b4[4] = {c->role, (uint8_t)c->nshape, c->quality, c->order};
        w5buf_put(&rowsof, b4, 4);
        float t = (float)c->target;
        w5buf_put(&rowsof, &t, 4);
        num(&rowsof, c->nulls, 8); num(&rowsof, at, 4); num(&rowsof, xl, 4);
        w5buf_put(&extra, c->shape, (uint64_t)c->nshape * 4);
        if (c->tail_len) w5buf_put(&extra, c->tail, c->tail_len);
    }
    w5buf_put(&rowsof, extra.p, extra.n);
    for (uint32_t i = 0; i < e->nspaces; i++) { num(&sp, i, 4); num(&sp, e->spaces[i].parent, 4); num(&sp, e->spaces[i].rows, 8); num(&sp, e->spaces[i].ends, 4); num(&sp, 0, 4); }
    W5Buf hashes = {0};
    if (hash_parts(e, e->opt.safe && e->opt.hashes ? &hashes : NULL)) { snprintf(err, errlen, "a block whose chunks do not follow each other"); goto none; }
    int joined = 0;
    for (uint32_t k = 0; k < nmore && hashes.n; k++) if (more_kind[k] == 6) { join_records(&hashes, more[k], more_len[k]); joined = 1; break; }
    uint32_t nmeta = 3 + (ncluster ? 1 : 0) + nmore + (hashes.n && !joined ? 1 : 0);
    const uint8_t **mp = (const uint8_t **)w5_alloc(nmeta * sizeof *mp);
    uint64_t *ml = (uint64_t *)w5_alloc(nmeta * 8);
    uint32_t *mk = (uint32_t *)w5_alloc(nmeta * 4);
    uint32_t q = 0;
    mk[q] = 1; mp[q] = names.p; ml[q++] = names.n;
    mk[q] = 2; mp[q] = rowsof.p; ml[q++] = rowsof.n;
    mk[q] = 3; mp[q] = sp.p; ml[q++] = sp.n;
    if (ncluster) { mk[q] = 4; mp[q] = (const uint8_t *)cluster; ml[q++] = 8ull * ncluster; }
    for (uint32_t k = 0; k < nmore; k++) { if (joined && more_kind[k] == 6) continue; mk[q] = more_kind[k]; mp[q] = more[k]; ml[q++] = more_len[k]; }
    if (hashes.n) { mk[q] = 6; mp[q] = hashes.p; ml[q++] = hashes.n; }
    W5Buf dirs = {0}, mbody = {0}, meta = {0};
    uint64_t pos = 16 + 32ull * nmeta;
    for (uint32_t k = 0; k < nmeta; k++) {
        num(&dirs, mk[k], 4); num(&dirs, 0, 4); num(&dirs, pos, 8); num(&dirs, ml[k], 8); num(&dirs, crc(mp[k], ml[k]), 4); num(&dirs, 0, 4);
        if (ml[k]) w5buf_put(&mbody, mp[k], ml[k]);
        file_pad8(&mbody);
        pos += up8(ml[k]);
    }
    uint8_t front8[8] = {'M', 'E', 'T', 'A', 2, 0, (uint8_t)nmeta, (uint8_t)(nmeta >> 8)};
    w5buf_put(&meta, front8, 8);
    num(&meta, v5_crc(crc(front8, 8), dirs.p, dirs.n), 4); num(&meta, 0, 4);
    w5buf_put(&meta, dirs.p, dirs.n);
    w5buf_put(&meta, mbody.p, mbody.n);
    { static const uint8_t z[64]; uint64_t r = (64 - (hlen + FOOT + meta.n) % 64) % 64; if (r) w5buf_put(&meta, z, r); }
    free(mp); free(ml); free(mk);

    /* ---- the file */
    char tmp[4096];
    uint8_t rnd[8];
    if (v9_random_bytes(rnd, 8) != 0) { snprintf(err, errlen, "no random bytes for a temporary name"); goto none; }
    snprintf(tmp, sizeof tmp, "%s.tmp-%02x%02x%02x%02x%02x%02x%02x%02x", path, rnd[0], rnd[1], rnd[2], rnd[3], rnd[4], rnd[5], rnd[6], rnd[7]);
    if (!w5_sink) { extern void vos_made(const char *path); vos_made(tmp); }
    extern int tmp_rights(const char *path);                         /* utils/os/os.c */      /* utils/os/made.c */
    int fd = w5_sink ? -1 : v9_open(tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, tmp_rights(path));
    if (fd < 0 && !w5_sink) { snprintf(err, errlen, "%s: %s", tmp, strerror(errno)); goto none; }
    int bad = 0;
    uint64_t start = hlen + FOOT + meta.n, at = start;
    bad |= put_all(fd, hlen + FOOT, meta.p, meta.n);
    W5Buf recs = {0}, area = {0};
    uint64_t *listat = (uint64_t *)w5_alloc((np + 1) * 8);
    W5Buf *keys = (W5Buf *)w5_zalloc((np + 1) * sizeof *keys);
    for (uint32_t i = 0; i < np && !bad; i++) {
        W5Part *p = &e->parts[i];
        W5Buf *key = &keys[i];
        prog_list(p, key);
        int64_t same = -1;
        for (uint32_t j = 0; j < i && same < 0; j++) if (keys[j].n == key->n && !memcmp(keys[j].p, key->p, key->n)) same = j;
        if (same >= 0) listat[i] = listat[same];
        else { listat[i] = area.n; w5buf_put(&area, key->p, key->n); }
        num(&recs, at, 8); num(&recs, p->body.n, 8); num(&recs, p->n, 4);
        uint8_t b2[2] = {(uint8_t)(p->ow | p->su << 4), (uint8_t)(p->flags | p->group << 3)};
        w5buf_put(&recs, b2, 2);
        num(&recs, p->nprogs, 2); num(&recs, listat[i], 4); num(&recs, 0, 4); num(&recs, p->rowmap, 4); num(&recs, p->table, 4); num(&recs, p->blobs, 8);
        w5buf_put(&recs, p->hash, 32);
        bad |= put_all(fd, at, p->body.p, p->body.n);
        at += p->body.n;
    }
    for (uint32_t i = 0; i < np; i++) w5buf_free(&keys[i]);
    free(keys); free(listat);

    int real = e->opt.level >= 0;
    if (real) w5_map(e->opt.threads, nm, whole_job, e);
    file_Pair pr = {e, (int32_t *)w5_alloc((3ull * nm + 1) * 4), (int32_t *)w5_alloc((3ull * nm + 1) * 4), NULL, NULL, NULL, e->same ? 0 : PAIR_LARGE};
    uint64_t npair = 0;
    if (real)
        for (uint32_t m = 0; m < nm; m++) {
            if (e->models[m]->len <= 256) continue;
            int found = 0;
            for (int32_t b = (int32_t)m - 1; b >= 0 && found < 3; b--)
                if (e->models[b]->kind == e->models[m]->kind) { pr.m[npair] = (int32_t)m; pr.b[npair] = b; npair++; found++; }
        }
    pr.z = (uint8_t **)w5_zalloc((npair + 1) * sizeof *pr.z);
    pr.n = (int64_t *)w5_zalloc((npair + 1) * 8);
    pr.try_ = (uint8_t *)w5_alloc(npair + 1); memset(pr.try_, 1, npair + 1);
    w5_map(e->opt.threads, npair, pair_look, &pr);
    for (uint64_t k = 0, z; k < npair; k = z) {                      /* the pairs of one model lie together, the nearest first */
        uint64_t best = k;
        for (z = k; z < npair && pr.m[z] == pr.m[k]; z++) if (pr.n[z] > 0 && (pr.n[best] <= 0 || pr.n[z] < pr.n[best])) best = z;
        if (e->models[pr.m[k]]->len >= pr.large) for (uint64_t q = k; q < z; q++) pr.try_[q] = q == best;
    }
    w5_map(e->opt.threads, npair, pair_job, &pr);
    int *depth = (int *)w5_zalloc((nm + 1) * sizeof *depth);
    for (uint32_t m = 0; m < nm && !bad; m++) {
        W5Model *mo = e->models[m];
        const uint8_t *z = real ? w5_small_bytes(mo) : mo->raw;
        uint64_t zn = real ? w5_small(mo) : mo->len;
        uint32_t before = 0;
        if (real && zn > 256) {
            int32_t cand[3]; int nca = 0;
            for (int32_t b = (int32_t)m - 1; b >= 0 && nca < 3; b--) if (e->models[b]->kind == mo->kind && depth[b] < 4) cand[nca++] = b;
            for (int t = nca - 1; t >= 0; t--) {
                int32_t b = cand[t];
                const uint8_t *y = NULL; int64_t yn = -1; uint8_t *own = NULL; int tried = 0;
                for (uint64_t k = 0; k < npair; k++) if (pr.m[k] == (int32_t)m && pr.b[k] == b) { y = pr.z[k]; yn = pr.n[k]; tried = 1; }
                if (!y && !tried) {
                    uint64_t cap = mo->len + mo->len / 128 + 1024;
                    own = (uint8_t *)w5_alloc(cap);
                    yn = v5_zstd_prefix(own, cap, mo->raw, mo->len, mo->level ? mo->level : 19, e->models[b]->raw, e->models[b]->len);
                    y = own;
                }
                if (yn > 0 && (double)yn < .95 * (double)zn) {
                    uint8_t *keep = (uint8_t *)w5_alloc((uint64_t)yn);   /* z must stay valid after own is freed */
                    memcpy(keep, y, (uint64_t)yn);
                    if (before) free((void *)z);
                    z = keep; zn = (uint64_t)yn; before = (uint32_t)b + 1;
                }
                free(own);
            }
        }
        int packing = zn < mo->len;
        if (real && mo->kind == W5M_VALUES && mo->len > 8 + 64) {        /* numbers of one range: as digits, where that is smaller */
            const uint64_t w = v5f_r32(mo->raw), n = v5f_r32(mo->raw + 4);
            uint64_t lo = 0, top = 0;
            Radix q = {0};
            if (width_ok((uint32_t)w) && n * w == mo->len - 8) {
                vk()->minmax(mo->raw + 8, n, (unsigned)w, 0, &lo, &top);
                if (top < 1ull << 31 && !radix_best(&q, top + 1, n, 63) && 8 + radix_len(&q) < (packing ? zn : mo->len)) {
                    if (before) free((void *)z);
                    zn = 8 + radix_len(&q); before = 0; packing = 2;
                    uint8_t *own = (uint8_t *)w5_alloc(zn);
                    memcpy(own, mo->raw, 8);
                    radix_write(&q, mo->raw + 8, (unsigned)w, own + 8);
                    z = own;
                }
            }
        }
        if (!packing) { if (before) free((void *)z); z = mo->raw; zn = mo->len; before = 0; }
        depth[m] = before ? depth[before - 1] + 1 : 0;
        uint8_t h[32];
        sha_tag(SHA_LEAF, z, zn, h);
        num(&recs, at, 8); num(&recs, zn, 8); num(&recs, mo->len, 8);
        uint8_t b2[2] = {(uint8_t)mo->kind, (uint8_t)packing};
        w5buf_put(&recs, b2, 2);
        num(&recs, 0, 2); num(&recs, before, 4);
        w5buf_put(&recs, h, 32);
        bad |= put_all(fd, at, z, zn);
        if (zn % 8) { static const uint8_t zz[8]; bad |= put_all(fd, at + zn, zz, 8 - zn % 8); }
        at += up8(zn);
        if (before || packing == 2) free((void *)z);
    }
    for (uint64_t k = 0; k < npair; k++) free(pr.z[k]);
    free(pr.m); free(pr.b); free(pr.z); free(pr.n); free(pr.try_); free(depth);
    bad |= put_all(fd, at, area.p, area.n);
    uint64_t mo_at = at + area.n, mlen = up8(36 + 80ull * np + 64ull * nm), total = mo_at + mlen + 72;

    W5Buf master = {0};
    w5buf_put(&master, "MST5", 4);
    num(&master, np, 4); num(&master, nm, 4); num(&master, crc(area.p, area.n), 4); num(&master, at, 8); num(&master, area.n, 8);
    w5buf_put(&master, recs.p, recs.n);
    w5buf_put(&master, "mst5", 4);
    file_pad8(&master);
    bad |= put_all(fd, mo_at, master.p, master.n);
    uint8_t data_dg[32], mst_dg[32];
    v9_sha256(master.p, master.n, mst_dg);
    dig_data(area.p, area.n, mst_dg, data_dg);

    W5Buf foot = {0};
    w5buf_put(&foot, "VCLF", 4);
    num(&foot, 6, 2); num(&foot, 0, 2);
    num(&foot, total, 8); num(&foot, hlen, 8); num(&foot, start, 8); num(&foot, mo_at, 8); num(&foot, mo_at, 8); num(&foot, mlen, 8);
    num(&foot, crc(master.p, master.n), 4);
    num(&foot, crc(foot.p, foot.n), 4);
    w5buf_put(&foot, "FLCVFCLV", 8);
    bad |= put_all(fd, hlen, foot.p, foot.n);          /* leading footer mirror */
    bad |= put_all(fd, mo_at + mlen, foot.p, foot.n);  /* trailing footer */

    uint8_t used = 0;
    int keyed = 0;
    for (uint32_t i = 0; i < nc; i++) { used |= cols[i].stages; keyed |= cols[i].role == 1; }
    W5Buf body = {0};
    num(&body, nc, 8); num(&body, rows, 8);
    uint8_t b4[4] = {(uint8_t)(dw << 6 | nw << 4 | iw << 2 | 2), (uint8_t)pw, (uint8_t)content, (uint8_t)most};
    w5buf_put(&body, b4, 4);
    num(&body, ctab.n, 4); num(&body, ptab.n, 4); num(&body, np, 4);
    uint8_t special[36] = {0};
    special[1] = 0x5C; special[2] = (uint8_t)keyed;
    w5buf_put(&body, special, 36);
    uint8_t u4[4] = {used, ntab != 0, (uint8_t)(ntab ? tw : 0), 0};
    w5buf_put(&body, u4, 4);
    num(&body, hlen, 8); num(&body, meta.n, 8);
    uint8_t meta_dg[32];
    v9_sha256(meta.p, meta.n, meta_dg); w5buf_put(&body, meta_dg, 32);
    w5buf_put(&body, mst_dg, 32);
    if (ntab) w5buf_put(&body, list.p, list.n);
    w5buf_put(&body, ctab.p, ctab.n);
    w5buf_put(&body, stages.p, stages.n);
    w5buf_put(&body, ptab.p, ptab.n);
    { static const uint8_t z[64]; const uint64_t bl = hlen - hat - VCOL_B_BODY; while (body.n < bl) w5buf_put(&body, z, bl - body.n > 64 ? 64 : bl - body.n); }
    W5Buf hd = {0};
    uint64_t seen = 0;                                                /* columns that a user sees */
    for (uint32_t i = 0; i < nc; i++) {
        hdr_type_col(front + VCOL_OFF_TYPES, cols[i].role, cols[i].dtype, cols[i].tail_len);
        if (cols[i].form) hdr_type_set(front + VCOL_OFF_TYPES, cols[i].form);
        seen += cols[i].parent == V5_NONE && !cols[i].role;
    }
    hdr_size_put(front, total);
    hdr_p64(front + VCOL_OFF_ROWS, rows); hdr_p64(front + VCOL_OFF_COLS, seen);
    memcpy(front + VCOL_OFF_META_SHA, meta_dg, 32); memcpy(front + VCOL_OFF_DATA_SHA, data_dg, 32);
    w5buf_put(&hd, front, hat);
    num(&hd, hlen, 8); num(&hd, total, 8);
    w5buf_put(&hd, data_dg, 32);
    w5buf_put(&hd, body.p, body.n);
    if (hdr_uid_make(hd.p, hd.n)) { bad = 1; errno = EIO; }
    hdr_digest(hd.p, hd.n, hd.p + VCOL_OFF_HDR_SHA);
    bad |= put_all(fd, 0, hd.p, hd.n);
    int saved = 0;
    if (!w5_sink) {
        if (!bad && !w5_scratch && v9_fsync(fd)) bad = 1;
        saved = errno;
        if (v9_close_fd(fd)) bad = 1;
        if (!bad && v9_rename_replace(tmp, path)) { saved = errno; bad = 1; }
    }
    if (bad) { if (!w5_sink) v9_unlink(tmp); snprintf(err, errlen, "%s: %s", path, strerror(saved ? saved : EIO)); }
    W5Buf *all[] = {&list, &ctab, &ptab, &stages, &names, &rowsof, &extra, &sp, &hashes, &dirs, &mbody, &meta, &recs, &area, &master, &foot, &body, &hd};
    for (size_t k = 0; k < sizeof all / sizeof *all; k++) w5buf_free(all[k]);
    return bad ? -1 : 0;
none:
    {
        W5Buf *made[] = {&list, &ctab, &ptab, &stages, &names, &rowsof, &extra, &sp, &hashes, &dirs, &mbody, &meta};
        for (size_t k = 0; k < sizeof made / sizeof *made; k++) w5buf_free(made[k]);
    }
    return -1;
}

/* One whole write: sort by a column, build the stored columns, encode, assemble (vcol.v5.write). */

void w5_write_defaults(W5Write *w) {
    memset(w, 0, sizeof *w);
    w->level = 3; w->read_speed = 100; w->partition_rows = 1u << 20; w->vocabulary = -1; w->filters = 1; w->purge = W5_PURGE_AUTO;
}

/* what one image holds: a table without a name, or the n tables of a table list, their ids rising (then next is the id after all that were ever given) */
typedef struct { const W5TableIn *t; uint32_t n, next; } WrTabs;
static int write_once(const char *path, const WrTabs *a, const W5Write *w, double deadline, char *err, size_t errlen);
/* with a budget: passes of more effort while there is time for one more, each into a file of its own; the smallest becomes path */
static int write_in_go(const char *path, const WrTabs *a, const W5Write *w, char *err, size_t errlen) {
    if (!(w->budget > 0) || w->safe) return write_once(path, a, w, 0, err, errlen);
    if (w->optimize < 0 || w->optimize > 2) { snprintf(err, errlen, "optimize is 0, 1 (size) or 2 (best)"); return -1; }
    double t0 = mono_now(), end = t0 + w->budget, first = 0;
    uint8_t r[6];
    if (v9_random_bytes(r, sizeof r) != 0) { snprintf(err, errlen, "no random bytes for a temporary name"); return -1; }
    size_t pl = strlen(path) + 40;
    char *names[3] = {NULL, NULL, NULL};
    int best = -1, rc = 0;
    uint64_t least = 0;
    for (int k = 0; w->optimize + k <= 2; k++) {
        double now = mono_now();
        if (k && end - now < first) break;                             /* the next pass would not get as far as the first one did */
        W5Write p = *w;
        p.optimize = w->optimize + k;
        names[k] = (char *)w5_alloc(pl);
        snprintf(names[k], pl, "%s.pass%d-%02x%02x%02x%02x%02x%02x", path, k, r[0], r[1], r[2], r[3], r[4], r[5]);
        if (write_once(names[k], a, &p, end, err, errlen)) { rc = -1; break; }
        if (!k) first = mono_now() - t0;
        V9Stat st;
        if (v9_stat(names[k], &st)) { snprintf(err, errlen, "%s: %s", names[k], strerror(errno)); rc = -1; break; }
        if (best < 0 || (uint64_t)st.st_size < least) { best = k; least = (uint64_t)st.st_size; }
    }
    if (!rc && best >= 0 && v9_rename_replace(names[best], path)) { snprintf(err, errlen, "%s: %s", path, strerror(errno)); rc = -1; }
    for (int k = 0; k < 3; k++) if (names[k]) { if (rc || k != best) v9_unlink(names[k]); free(names[k]); }
    return rc;
}
static int write_tabs(const char *path, const WrTabs *a, const W5Write *w, char *err, size_t errlen) {
    const VHead *was = w5_head;
    VHead own = was ? *was : hdr_plain;
    if (w->permissions && !w5_sink && (!was || was->fresh)) {                        /* a file that keeps what it was brings its own */
        own.may = (uint8_t)w->permissions;
        if (w->permissions & 512) own.state = VCOL_S_NO_INNER;
        w5_head = &own;
    }
    int rc = write_in_go(path, a, w, err, errlen);
    w5_head = was;
    V9Stat st;
    if (!rc && !w5_sink && vlog_on()) { int e = errno; if (!v9_stat(path, &st)) vcol_count_add(VCOL_COUNT_BYTES_WRITTEN, (uint64_t)st.st_size); errno = e; }
    return rc;
}
static int write_in(const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    const W5TableIn t = {NULL, in, n, w, 0};
    const WrTabs a = {&t, 1, 0};
    return write_tabs(path, &a, w, err, errlen);
}
/* Of extension records a safe file holds only what a partition file says about itself (utils/partitions, layout section 17), for the file, flags 0, each once, and vcol.hashes.
 * 1: one of these two, and its lengths are right */
static int part_ext(const uint8_t *name, uint32_t nl, const uint8_t *d, uint64_t len) {
    uint32_t v[4];
    const int part = nl == 9 && !memcmp(name, "vcol.part", 9), table = nl == 15 && !memcmp(name, "vcol.part.table", 15);
    if (!(part || table) || len < 16) return 0;
    memcpy(v, d, 16);
    if (v[0] != 1) return 0;
    if (table) return len == 16 + (uint64_t)v[2] + v[3];
    const uint64_t ids = 16 + 4ull * v[2], head = 16 + up8(4ull * v[2]);      /* version | table | columns | tiles | column ids, to 8 | per tile 72, with a group 136 */
    if (len < head || (len - head != 72ull * v[3] && len - head != 136ull * v[3])) return 0;
    for (uint64_t k = ids; k < head; k++) if (d[k]) return 0;
    return 1;
}
/* the ids of the rows in the safe class: as "vcol.rowids" (SPEC 19.13), but not compressed: the next id, then pairs of a first id and how many follow it */
static int rowids_raw(const uint8_t *name, uint32_t nl, uint64_t len) { return nl == 15 && !memcmp(name, "vcol.rowids.raw", 15) && len >= 24 && len % 16 == 8; }
/* a record that a safe file may hold. vcol.change makes it an image of a change, which only a segment of a table can be */
static int safe_ext(const W5Ext *x) {
    if (x->column >= 0 || x->critical) return 0;
    if (x->follows) return rowids_raw(x->name, x->name_len, x->len);
    return part_ext(x->name, x->name_len, x->data, x->len) || (x->name_len == 11 && !memcmp(x->name, "vcol.change", 11));
}
static const char *safe_kind(const W5In *in) {                       /* what a safe file cannot hold; NULL: it can. A struct: what one of its fields cannot be */
    switch (in->kind) {
    case W5I_LABELS: return "labels";
    case W5I_DOCS: return "documents";
    case W5I_TABLE: return "nested tables";
    case W5I_TREE: return "trees";
    case W5I_GRAPH: return "graphs";
    case W5I_MACHINE: return "state machines";
    case W5I_CODE: return "code";
    case W5I_CLIPS: return "clips";
    case W5I_ARRAY: return in->arr.lossy || in->arr.has_similarity ? "arrays with loss or similarity" : NULL;
    case W5I_STRUCT: case W5I_COMPLEX: for (uint32_t k = 0; k < in->nfield; k++) { const char *no = safe_kind(&in->field[k]); if (no) return no; } return NULL;
    default: return NULL;
    }
}
/* what a safe file cannot hold is refused by name, before anything is written */
static int safe_fits(const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    if (w->hashes && !w->safe) { snprintf(err, errlen, "hashes: only a safe file can have them"); return -1; }
    if (w->qat && !w->safe && accel_start(err, errlen)) return -1;
    if (w->lepton && !w->safe && !vcol_lepton_here()) { snprintf(err, errlen, "lepton: this library was built without it"); return -1; }
    if (!w->safe) return 0;
    int other = 0;
    for (uint32_t k = 0; k < w->next; k++) other |= !safe_ext(&w->ext[k]);
    const char *no = w->cluster_by ? "cluster_by" : other ? "extension records" : w->nevents ? "events" : w->collection ? "collection" : w->nhash_dir ? "hash_dir"
                     : w->versioned ? "versions" : w->budget > 0 ? "budget" : w->qat ? "qat" : w->lepton ? "lepton" : NULL;
    if (no) { snprintf(err, errlen, "a safe file cannot be written with this option: %s", no); return -1; }
    for (uint32_t k = 0; k < n; k++) {
        const char *what = safe_kind(&in[k]);
        if (what) { snprintf(err, errlen, "column '%.*s': a safe file cannot hold %s", (int)(in[k].name_len > 200 ? 200 : in[k].name_len), in[k].name, what); return -1; }
    }
    return 0;
}
/* a table on its way into the file */
typedef struct { const W5In *in; W5In *cols; uint64_t *order; int32_t by; uint32_t from; const W5Write *w; } WrOne;
/* the rows in the order of a column, when that is asked for */
static int wr_sort(WrOne *s, uint32_t n, W5Keep *keep, char *err, size_t errlen) {
    const W5In *in = s->in; const W5Write *w = s->w;
    s->by = -1;
    if (!w->cluster_by) return 0;
    for (uint32_t k = 0; k < n; k++) if (in[k].name_len == w->cluster_len && !memcmp(in[k].name, w->cluster_by, w->cluster_len)) s->by = (int32_t)k;
    if (s->by < 0) { snprintf(err, errlen, "cluster_by: no column '%.*s'", (int)(w->cluster_len > 200 ? 200 : w->cluster_len), w->cluster_by); return -1; }
    const W5In *by = &in[s->by];
    for (uint32_t k = 0; k < n; k++)
        if (in[k].rows != by->rows) { snprintf(err, errlen, "column '%.*s' has %llu rows, expected %llu", (int)in[k].name_len, in[k].name, (unsigned long long)in[k].rows, (unsigned long long)by->rows); return -1; }
    if (w->order) { if (!w->forget_order) { s->order = (uint64_t *)w5_alloc(by->rows * 8 + 8); memcpy(s->order, w->order, by->rows * 8); } return 0; }
    if (!(s->order = w5b_order(by, err, errlen))) return -1;
    s->cols = (W5In *)w5_alloc(n * sizeof *s->cols);
    for (uint32_t k = 0; k < n; k++) if (w5b_permute(&in[k], s->order, &s->cols[k], keep, err, errlen)) return -1;
    s->in = s->cols;
    if (w->forget_order) { free(s->order); s->order = NULL; }
    return 0;
}
/* the extension records of a table, whose columns are named by name, with the numbers of the stored columns. bufs: memory of records made here */
typedef struct { W5Ext *x; uint32_t n, cap; W5Keep bufs; } WrExt;
static void wr_ext_add(WrExt *o, W5Ext x) {
    if (o->n == o->cap) { o->cap = o->cap * 2 + 8; o->x = (W5Ext *)w5_realloc(o->x, o->cap * sizeof *o->x); }
    o->x[o->n++] = x;
}
static int wr_exts(WrExt *o, W5B *b, const WrOne *s, uint32_t n, uint32_t table, char *err, size_t errlen) {
    const W5Write *w = s->w;
    for (uint32_t k = 0; k < w->next; k++) {
        if (w->ext[k].name_len == 12 && !memcmp(w->ext[k].name, "vcol.hashdir", 12) && w->nhash_dir) continue;
        W5Ext item = w->ext[k];
        if (item.column >= 0) {
            if ((uint32_t)item.column >= n) { snprintf(err, errlen, "an extension names a column that is not there"); return -1; }
            item.column = (int32_t)w5b_number(b, s->from + (uint32_t)item.column);
        }
        item.table = item.column < 0 ? table : 0;
        wr_ext_add(o, item);
    }
    return 0;
}
/* the directories of values (hash_dir) of a table */
static int wr_hashes(WrExt *o, W5B *b, W5Enc *e, const WrOne *s, uint32_t n, char *err, size_t errlen) {
    const W5In *in = s->in; const W5Write *w = s->w;
    uint32_t ncols;
    const W5Col *c = w5b_cols(b, &ncols);
    uint8_t hseed[8];
    if (w->seed) memcpy(hseed, w->seed, 8); else memcpy(hseed, "VCOLHDI5", 8);
    for (uint32_t h = 0; h < w->nhash_dir; h++) {
        const char *hn = w->hash_dir[h];
        if (!hn) continue;
        const size_t hlen = strlen(hn);
        int32_t idx = -1;
        for (uint32_t k = 0; k < n; k++) if (in[k].name_len == hlen && !memcmp(in[k].name, hn, hlen)) { idx = (int32_t)k; break; }
        if (idx < 0) { snprintf(err, errlen, "hash_dir: no column '%s'", hn); return -1; }
        const uint32_t scol = w5b_number(b, s->from + (uint32_t)idx);
        int dup = 0;                                                  /* named twice */
        for (uint32_t z = 0; z < o->n; z++) if (o->x[z].column == (int32_t)scol && o->x[z].name_len == 12 && !memcmp(o->x[z].name, "vcol.hashdir", 12)) { dup = 1; break; }
        if (dup) continue;
        uint32_t tcol = scol;
        if (in[idx].kind == W5I_TEXT || in[idx].kind == W5I_URL || in[idx].kind == W5I_EMAIL || in[idx].kind == W5I_PHONE || in[idx].kind == W5I_DATETIME) {
            uint32_t ends_c = W5_NONE, idx_c = W5_NONE;
            for (uint32_t j = 0; j < ncols; j++) {
                if (c[j].parent == scol && c[j].role == W5R_INDEX) idx_c = j;
                if (c[j].parent == scol && c[j].role == W5R_ENDS) ends_c = j;
            }
            if (idx_c != W5_NONE) tcol = idx_c;
            else if (ends_c != W5_NONE) tcol = ends_c;
        }
        uint8_t *hbuf = NULL; uint64_t hblen = 0;
        if (hdi5_build_col(e, &in[idx], tcol, hseed, &hbuf, &hblen) && hbuf) {
            if (o->bufs.n == o->bufs.cap) { o->bufs.cap = o->bufs.cap * 2 + 8; o->bufs.p = (void **)w5_realloc(o->bufs.p, o->bufs.cap * sizeof *o->bufs.p); }
            o->bufs.p[o->bufs.n++] = hbuf;
            wr_ext_add(o, (W5Ext){(const uint8_t *)"vcol.hashdir", 12, (int32_t)scol, 0, 1, hbuf, hblen, 0});
        }
    }
    return 0;
}
static int cmp_event(const void *a, const void *b) {
    const W5Event *x = (const W5Event *)a, *y = (const W5Event *)b;
    return x->number != y->number ? (x->number < y->number ? -1 : 1) : x->table != y->table ? (x->table < y->table ? -1 : 1) : x < y ? -1 : x > y;
}
/* the changes of the schema of all tables as one list, the last ones of every table, their numbers rising */
static W5Event *wr_events(const WrTabs *a, const WrOne *s, uint32_t *n) {
    uint64_t all = 0;
    for (uint32_t k = 0; k < a->n; k++) all += s[k].w->nevents < W5_KEEP_EVENTS ? s[k].w->nevents : W5_KEEP_EVENTS;
    *n = (uint32_t)all;
    if (!all) return NULL;
    W5Event *o = (W5Event *)w5_alloc(all * sizeof *o);
    uint64_t at = 0;
    for (uint32_t k = 0; k < a->n; k++) {
        const uint32_t m = s[k].w->nevents < W5_KEEP_EVENTS ? s[k].w->nevents : W5_KEEP_EVENTS;
        for (uint32_t q = 0; q < m; q++) { o[at] = s[k].w->events[s[k].w->nevents - m + q]; o[at++].table = a->t[k].id + 1; }
    }
    qsort(o, all, sizeof *o, cmp_event);
    return o;
}
static int wr_named(const WrTabs *a, const W5Write *w, char *err, size_t errlen) {
    if (w->safe) { snprintf(err, errlen, "a safe file holds one table, without a name"); return -1; }
    W5Map names; w5map_init(&names);
    int rc = 0;
    for (uint32_t k = 0; k < a->n && !rc; k++) {
        const char *nm = a->t[k].name;
        const size_t l = nm ? strlen(nm) : 0;
        int added = 1, odd = !l || l > V5_TABLE_NAME || !wj_utf8((const uint8_t *)nm, l);
        for (size_t q = 0; q < l && !odd; q++) odd = (uint8_t)nm[q] < 32 || nm[q] == 127;
        if (odd) { snprintf(err, errlen, "the name of a table needs 1 to %u bytes of UTF-8 without control characters", V5_TABLE_NAME); rc = -1; break; }
        w5map_put(&names, nm, l, &added);
        if (!added) { snprintf(err, errlen, "two tables have the name '%.200s'", nm); rc = -1; }
        else if ((k && a->t[k].id <= a->t[k - 1].id) || a->t[k].id >= a->next || a->t[k].id > V5_TABLES_MOST) { snprintf(err, errlen, "too many tables"); rc = -1; }
    }
    w5map_free(&names);
    return rc;
}
static int write_once(const char *path, const WrTabs *a, const W5Write *w, double deadline, char *err, size_t errlen) {
    char own[4096]; const char *at = path;
    if (w->fec_pct > 0) { uint8_t q[8]; if (v9_random_bytes(q, 8)) return -1; snprintf(own, sizeof own, "%s.fec-%02x%02x%02x%02x%02x%02x%02x%02x", path, q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7]); at = own; }
    if (err && errlen) err[0] = 0;
    if (w->optimize < 0 || w->optimize > 2) { snprintf(err, errlen, "optimize is 0, 1 (size) or 2 (best)"); return -1; }
    if (!(w->read_speed > 0) || w->partition_rows < 1 || w->chunk_bytes > 1u << 23) { snprintf(err, errlen, "read_speed and partition_rows must be positive, chunk_bytes at most 8 MiB"); return -1; }
    const int list = a->next != 0;                                   /* the tables have names */
    if (list && wr_named(a, w, err, errlen)) return -1;
    for (uint32_t k = 0; k < a->n; k++) {
        if (!a->t[k].n) { if (list) snprintf(err, errlen, "table '%.200s': empty table", a->t[k].name); else snprintf(err, errlen, "empty table"); return -1; }
        if (safe_fits(a->t[k].in, a->t[k].n, w, err, errlen)) return -1;
    }
    static const W5Write nothing;
    W5Keep keep = {0};
    WrOne *s = (WrOne *)w5_zalloc((a->n + 1ull) * sizeof *s);
    W5TableOut *tabs = (W5TableOut *)w5_zalloc((a->n + 1ull) * sizeof *tabs);
    uint32_t *cl = (uint32_t *)w5_alloc((a->n + 1ull) * 8), ncl = 0, nev = 0;
    WrExt ext = {0};
    W5Event *evs = NULL;
    uint8_t *tree = NULL, *recs = NULL;
    W5B *b = NULL;
    W5Enc *e = NULL;
    int rc = -1;
    uint64_t rows = 0;
    uint32_t now = 0;                                                 /* the table that is at work, for the message */
    W5Opt o;
    for (; now < a->n; now++) {
        s[now].in = a->t[now].in; s[now].w = a->t[now].w ? a->t[now].w : &nothing;
        if (wr_sort(&s[now], a->t[now].n, &keep, err, errlen)) goto out;
    }
    w5_options(&o, w->optimize ? 19 : w->level, w->read_speed, w->optimize, w->chunk_bytes, w->threads, w->vocabulary);
    o.deadline = deadline;
    o.no_runs = w->no_sharing;
    o.lepton = w->lepton != 0;
    o.qat = w->qat && o.level >= 1 && o.level <= 12;      /* the device knows these; optimize searches longer than it can */
    if (w->safe) { o.safe = 1; o.hashes = w->hashes != 0; o.level = -1; o.words = 0; if (!w->chunk_bytes) o.chunk_bytes = 1u << 18; }
    b = w5b_new(&o, w->seed, err, errlen);
    uint32_t ncols = 0, nsp;
    for (now = 0; now < a->n; now++) {
        const uint32_t first = ncols;
        if (w5b_table(b, s[now].in, a->t[now].n, s[now].w->collection, s[now].w->max_shred_cols, &s[now].from)) goto out;
        if (s[now].order) {
            cl[2 * ncl] = w5b_number(b, s[now].from + (uint32_t)s[now].by);
            cl[2 * ncl++ + 1] = w5b_add_u8(b, "\0order", 6, 0x53, W5R_ORDER, w5a(s[now].order, s[now].in[0].rows, 8, 'u'));
        }
        w5b_cols(b, &ncols);
        tabs[now] = (W5TableOut){a->t[now].id, b->root, ncols - first, w5b_rows(b), a->t[now].name, list ? (uint32_t)strlen(a->t[now].name) : 0, w5b_content(b)};
        rows += tabs[now].rows;
    }
    now = a->n;
    if (ncols > 1u << 20) { snprintf(err, errlen, "too many columns: %u are stored, %u can be", ncols, 1u << 20); goto out; }
    W5Col *c = w5b_cols(b, &ncols);
    W5Space *sp = w5b_spaces(b, &nsp);
    /* Run encoder first so e->parts has final chunk boundaries for optional "vcol.hashdir" records */
    e = w5_enc_new(c, ncols, sp, nsp, &o, w->filters, w->partition_rows < 1ull << 31 ? w->partition_rows : 1ull << 31);
    if (w5_enc_run(e)) { snprintf(err, errlen, "%s", e->err); goto out; }
    for (now = 0; now < a->n; now++) if (wr_exts(&ext, b, &s[now], a->t[now].n, list ? a->t[now].id + 1 : 0, err, errlen)) goto out;
    for (uint32_t k = 0; k < b->ndoc_exts; k++) {
        const DocExt *de = &b->doc_exts[k];
        wr_ext_add(&ext, (W5Ext){(const uint8_t *)de->name, de->name_len, (int32_t)de->col, de->critical, 1, de->data, de->len, 0});
    }
    for (now = 0; now < a->n; now++) if (wr_hashes(&ext, b, e, &s[now], a->t[now].n, err, errlen)) goto out;
    if (list) evs = wr_events(a, s, &nev); else nev = s[0].w->nevents;
    uint64_t tl, xl;
    if (w5_tree(c, ncols, list ? evs : s[0].w->events, nev, &tree, &tl, err, errlen) || w5_records(ext.x, ext.n, &recs, &xl, err, errlen)) goto out;
    uint32_t mk[2], nm = 0;
    const uint8_t *mp[2];
    uint64_t ml[2];
    if (tree) { mk[nm] = 5; mp[nm] = tree; ml[nm++] = tl; }
    if (recs) { mk[nm] = 6; mp[nm] = recs; ml[nm++] = xl; }
    if (w5_assemble(e, rows, list ? 0 : tabs[0].content, tabs, list ? a->n : 0, a->next, cl, ncl, mk, mp, ml, nm, at, err, errlen)) goto out;
    if (w->fec_pct > 0 && (fec_add_held(at, w->fec_pct, err, errlen) || v9_rename_replace(at, path))) { v9_unlink(at); goto out; }
    rc = 0;
out:
    if (rc && list && now < a->n && err && errlen) {                  /* which of them */
        char why[400];
        snprintf(why, sizeof why, "%s", err);
        snprintf(err, errlen, "table '%.200s': %s", a->t[now].name, why);
    }
    if (e) w5_enc_free(e);
    w5b_free(b);
    for (uint32_t k = 0; k < a->n; k++) { free(s[k].cols); free(s[k].order); }
    free(s); free(tabs); free(cl); free(evs); free(ext.x); free(tree); free(recs);
    w5b_keep_free(&ext.bufs); w5b_keep_free(&keep);
    return rc;
}
