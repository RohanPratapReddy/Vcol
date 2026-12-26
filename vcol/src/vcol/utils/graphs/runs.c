/* utils/graphs/runs.c: equal stretches of values once (SPEC 19.19). A column of the nodes, edges or parts of trees, graphs and state machines may have no blocks of its own: "parts" holds the
 * different stretches one after the other, "runs" the row at which each run begins, "ref" the place in parts where it goes on. Values far apart that repeat are then stored once; a value that
 * changed in the middle of an equal stretch costs itself and two more runs, since a run may begin anywhere in parts. Here is the writer; the reader is run_rows in codec/program.c, below everything that reads. Part of vcol.c. */

#define RUNS_LEAST 4096                                     /* rows: below this zstd finds the repeats itself */
#define RUNS_MATCH 48                                       /* rows: a shorter match costs more than it saves */

/* about what these take in a file: cut as cuts_of in encode.c cuts numbers, by bytes, and packed as they are or as differences. The size of the chunks matters: with
 * optimize they are larger, and zstd finds more of the repeats without runs. The level hardly does (measured with 1, 3, 9 and 19 on syntax trees), and 1 is the fastest */
static uint64_t runs_cost(const W5Opt *o, const uint8_t *p, uint64_t n, unsigned w) {
    int g = 0;
    while (g < 20 && (uint64_t)w << (g + 1) <= o->chunk_bytes) g++;
    const uint64_t step = 1ull << g, most = n < step ? n : step;
    const uint64_t cap = most * w + most * w / 128 + 1024;
    uint8_t *d = (uint8_t *)w5_alloc(most * w + 8), *z = (uint8_t *)w5_alloc(cap);
    uint64_t sum = 0;
    for (uint64_t a = 0; a < n; a += step) {
        const uint64_t m = n - a < step ? n - a : step;
        uint64_t was = 0;
        for (uint64_t k = 0; k < m; k++) { uint64_t v = 0, e; memcpy(&v, p + (a + k) * w, w); e = v - was; was = v; for (unsigned y = 0; y < w; y++) d[y * m + k] = (uint8_t)(e >> (8 * y)); }
        const int64_t x = v5_zstd(z, cap, p + a * w, m * w, 1, NULL, 0), y = v5_zstd(z, cap, d, m * w, 1, NULL, 0);
        const uint64_t l = x < 0 ? m * w : (uint64_t)x, r = y < 0 ? m * w : (uint64_t)y;
        sum += (l < r ? l : r) + 40;
    }
    free(z);
    free(d);
    return sum;
}
typedef struct { uint64_t hash, at; } RunSlot;
static uint64_t runs_mix(uint64_t h) { h ^= h >> 32; h *= 0xD6E8FEB86659FD93ull; h ^= h >> 32; h *= 0xD6E8FEB86659FD93ull; return h ^ h >> 32; }
static uint64_t runs_hash(const uint8_t *p, uint64_t n) { uint64_t h = n * 0x9E3779B97F4A7C15ull, v; for (; n >= 8; n -= 8, p += 8) { memcpy(&v, p, 8); h = runs_mix(h ^ v); } v = 0; memcpy(&v, p, n); h = runs_mix(h ^ v); return h ? h : 1; }

/* column c in runs, when that is clearly smaller; else it stays as it is */
static void runs_of(W5B *b, uint32_t c) {
    W5Col *q = &b->cols[c];
    if (!q->has_data || q->ndims || q->nshape || q->data.w > 8 || q->beside >= 0 || q->model || q->recipe || q->quality || q->rows > q->data.n) return;
    const uint64_t n = q->data.n;
    const unsigned w = q->data.w;
    const int always = b->opt->no_runs < 0;
    if (n < (always ? 2 * RUNS_MATCH : RUNS_LEAST) || n >> 40) return;
    const uint8_t *x = q->data.p;
    /* cuts where the last four values say so, so that a value put in moves no cut behind it */
    uint64_t cap = 1024, bits = 10;
    while (cap < n / 16) { cap *= 2; bits++; }
    RunSlot *map = (RunSlot *)w5_alloc(cap * sizeof *map);
    memset(map, 0, cap * sizeof *map);
    uint8_t *part = (uint8_t *)w5_alloc(n * w + 8);
    uint64_t np = 0, nr = 0, rcap = 256, equal = 0, open = 0, filled = 0;            /* open: rows of the last run that stand in part because of it alone; a match may take them back */
    uint64_t *run = (uint64_t *)w5_alloc(rcap * 8), *ref = (uint64_t *)w5_alloc(rcap * 8);
#define PUT_RUN(row_, ref_) do { if (nr == rcap) { rcap *= 2; run = (uint64_t *)w5_realloc(run, rcap * 8); ref = (uint64_t *)w5_realloc(ref, rcap * 8); } run[nr] = (row_); ref[nr++] = (ref_); } while (0)
    for (uint64_t a = 0; a < n;) {
        uint64_t e = a, h = 0, v[4] = {0, 0, 0, 0};
        while (e < n && e - a < 512) {
            uint64_t y = 0;
            memcpy(&y, x + e * w, w);
            v[e & 3] = y; e++;
            h = runs_mix(v[(e - 1) & 3] + 3 * v[(e - 2) & 3] + 5 * v[(e - 3) & 3] + 7 * v[e & 3]);
            if (e - a >= 16 && !(h & 63)) break;
        }
        const uint64_t m = e - a, key = runs_hash(x + a * w, m * w);
        uint64_t s = key >> (64 - bits);
        while (map[s].hash && map[s].hash != key) s = (s + 1) & (cap - 1);
        const uint64_t at = map[s].at;
        if (map[s].hash && at + m <= np && !memcmp(part + at * w, x + a * w, m * w)) {
            uint64_t back = 0, more = 0;
            while (back < open && at > back && at + m < np - back && !memcmp(part + (at - back - 1) * w, x + (a - back - 1) * w, w)) back++;
            while (e + more < n && at + m + more < np - back && !memcmp(part + (at + m + more) * w, x + (e + more) * w, w)) more++;
            if (back + m + more >= RUNS_MATCH) {
                np -= back;
                if (back && back == open) nr--;                         /* nothing of that run is left */
                if (!nr || ref[nr - 1] + (a - back - run[nr - 1]) != at - back) PUT_RUN(a - back, at - back);
                equal += back + m + more;
                a = e + more; open = 0;
                continue;
            }
        }
        if (!map[s].hash && filled < cap / 2) { map[s].hash = key; map[s].at = np; filled++; }
        else if (map[s].hash == key && at + m > np) map[s].at = np;     /* what stood there was taken back */
        if (!open) PUT_RUN(a, np);
        memcpy(part + np * w, x + a * w, m * w);
        np += m; open += m;
        a = e;
    }
#undef PUT_RUN
    free(map);
    int good = always ? equal > 0 : equal >= n / 4 && nr <= n / 64;
    if (good) {
        const int rw = n >> 32 ? 8 : 4, code = rw == 8 ? 0x53 : 0x52;
        W5A ra = owned(b, nr, rw, 'u'), fa = owned(b, nr, rw, 'u');
        for (uint64_t k = 0; k < nr; k++) { w5a_set(ra, k, run[k]); w5a_set(fa, k, ref[k]); }
        good = always || (double)(runs_cost(b->opt, part, np, w) + runs_cost(b->opt, ra.p, nr, (unsigned)rw) + runs_cost(b->opt, fa.p, nr, (unsigned)rw)) < .85 * (double)runs_cost(b->opt, x, n, w);
        if (good) {
            uint32_t nl; const uint8_t *nm;
            const uint32_t elem = q->elem, space = q->space;
            W5A pa = owned(b, np, (int)w, q->data.k);
            memcpy(pa.p, part, np * w);
            q->has_data = 0;
            memset(&q->data, 0, sizeof q->data);
            nm = kid(b, c, "parts", 5, &nl); add_data(b, nm, nl, elem, c, space_of(b, space, np), W5R_PARTS, pa);
            const uint32_t s = space_of(b, space, nr);
            nm = kid(b, c, "runs", 4, &nl); add_data(b, nm, nl, (uint32_t)code, c, s, W5R_RUNS, ra);
            nm = kid(b, c, "ref", 3, &nl); add_data(b, nm, nl, (uint32_t)code, c, s, W5R_REF, fa);
        }
    }
    free(part); free(run); free(ref);
}
/* every column with one value per row of table i (a tree, or the nodes, edges or parts), whose rows are this space, and what says which of its values are null or which text they are */
static void runs_in(W5B *b, uint32_t i, uint32_t space) {
    const uint32_t n = b->ncols;
    if (b->opt->no_runs > 0) return;
    for (uint32_t c = 0; c < n; c++) {
        const uint8_t role = b->cols[c].role;
        const uint32_t of = role == W5R_VALID || role == W5R_INDEX ? b->cols[c].parent : c;
        if (b->cols[c].space == space && of != W5_NONE && of != i && b->cols[of].parent == i && b->cols[of].space == space) runs_of(b, c);
    }
}
