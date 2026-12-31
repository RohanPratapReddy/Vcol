/* audios.c: what can be done with a sound, and how loud it is, for a page to draw. Part of ../media.c */
static const MdaJob mds_jobs[] = {
    {"keep", "from:n to:n?", 0}, {"cut", "from:n to:n", 0}, {"fade", "in:n out:n?", 0}, {"gain", "by:n", 0}, {"level", "to:n?", 0}, {"mono", "", 0}, {"backwards", "", 0}, {"rate", "to:n", 0}, {"speed", "by:n", 0}, {NULL, NULL, 0}};

static int mds_wave(const MdsView *v, LpOpt *q, WJBuf *o) {
    const uint64_t columns = (uint64_t)lp_in(q, q->x, "columns", 1000, 1, 20000); const int64_t from = lp_in(q, q->x, "from_ms", 0, 0, INT64_MAX / 1000000), to = lp_in(q, q->x, "to_ms", -1, 1, INT64_MAX / 1000000); uint64_t n; uint32_t ch; double rate; if (q->rc) return q->rc;
    mds_shape(v, v->n, &n, &ch, &rate); const double a = (double)from * rate / 1000, b = (double)to * rate / 1000; const uint64_t lo = a >= (double)n ? n : (uint64_t)a, hi = to < 0 || b >= (double)n ? n : (uint64_t)b, ms = (uint64_t)((double)n * 1000 / rate); if (lo >= hi) return vu_fail(q->err, q->errlen, VU_E_ARG, "nothing of the sound lies there: it is %llu ms long", VU_U(ms));
    const uint64_t all = hi - lo, w = all < columns ? all : columns; float *f = (float *)malloc((size_t)MDS_PIECE * ch * sizeof *f), *peak = (float *)malloc((size_t)w * 2 * sizeof *peak); int rc = f && peak ? VU_OK : vu_fail(q->err, q->errlen, VU_E_LIMIT, "out of memory");
    for (uint64_t k = 0; k < w && !rc; k++) { peak[2 * k] = 1; peak[2 * k + 1] = -1; }
    for (uint64_t at = 0; at < all && !rc; at += MDS_PIECE) {
        const uint64_t m = all - at < MDS_PIECE ? all - at : MDS_PIECE; if (mds_read(v, v->n, lo + at, m, f)) { rc = vu_fail(q->err, q->errlen, VU_E_LIMIT, "out of memory"); break; }
        for (uint64_t i = 0; i < m; i++) { uint64_t k = (uint64_t)((double)(at + i) * (double)w / (double)all); if (k >= w) k = w - 1; for (uint32_t c = 0; c < ch; c++) { const float x = f[i * ch + c]; if (x < peak[2 * k]) peak[2 * k] = x; if (x > peak[2 * k + 1]) peak[2 * k + 1] = x; } }
    }
    if (!rc) {
        vu_f(o, "{\"ms\":%llu,\"peaks\":[", VU_U(ms));
        for (uint64_t k = 0; k < w; k++) { const float l = peak[2 * k], h = peak[2 * k + 1]; vu_f(o, "%s[%d,%d]", k ? "," : "", (int)((l < -1 ? -1 : l > 1 ? 1 : l) * 32767), (int)((h < -1 ? -1 : h > 1 ? 1 : h) * 32767)); }
        vu_s(o, "]}");
    }
    free(f); free(peak); return rc;
}
