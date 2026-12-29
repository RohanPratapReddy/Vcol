/* core/zstd.c: bytes through libzstd, large ones with several threads. Part of vcol.c, which includes it. */

/* A string table may be stored as several independent zstd frames back to back (the writer does that for tables of 8 MiB or more, 4 MiB of content per
 * frame). One ZSTD_decompress call decodes them in order; this decodes the frames on up to 8 threads when every frame declares its size. */
typedef struct { uint8_t *dst; const uint8_t *src; size_t dlen, slen; } ZFrame;
typedef struct { ZFrame *fr; size_t n, next, bad; pthread_mutex_t mu; } ZJob;
static inline void *zframe_worker(void *a) {
    ZJob *J = a;
    for (;;) {
        VCOL_LOCK(&J->mu, "column jobs");
        size_t i = J->next++;
        VCOL_UNLOCK(&J->mu);
        if (i >= J->n) return NULL;
        size_t got = Z.dec(J->fr[i].dst, J->fr[i].dlen, J->fr[i].src, J->fr[i].slen);
        if (Z.is_err(got) || got != J->fr[i].dlen) { VCOL_LOCK(&J->mu, "column jobs"); J->bad = 1; VCOL_UNLOCK(&J->mu); }
    }
}
static inline int zdec_table(uint8_t *dst, size_t rawlen, const uint8_t *src, size_t blen) {
    if (rawlen >= (8u << 20) && Z.frame_size && Z.content_size) {
        size_t nf = 0, cap = 16, pos = 0, tot = 0;
        ZFrame *fr = (ZFrame *)malloc(cap * sizeof *fr);
        int ok = fr != NULL;
        while (ok && pos < blen) {
            size_t fs = Z.frame_size(src + pos, blen - pos);
            unsigned long long cs = Z.content_size(src + pos, fs);
            if (Z.is_err(fs) || fs == 0 || cs >= (unsigned long long)-2 || tot + cs > rawlen) { ok = 0; break; }
            if (nf == cap) { ZFrame *g = (ZFrame *)realloc(fr, cap * 2 * sizeof *fr); if (!g) { ok = 0; break; } fr = g; cap *= 2; }
            fr[nf].dst = dst + tot; fr[nf].src = src + pos; fr[nf].dlen = (size_t)cs; fr[nf].slen = fs;
            nf++; tot += (size_t)cs; pos += fs;
        }
        if (ok && nf > 1 && tot == rawlen) {
            ZJob J = {fr, nf, 0, 0, PTHREAD_MUTEX_INITIALIZER};
            pthread_t th[8];
            size_t nt = nf < 8 ? nf : 8, started = 0;
            for (size_t t = 1; t < nt; t++) if (pthread_create(&th[started], NULL, zframe_worker, &J) == 0) started++;
            zframe_worker(&J);
            for (size_t t = 0; t < started; t++) pthread_join(th[t], NULL);
            int bad = (int)J.bad;
            free(fr);
            return bad ? -1 : 0;
        }
        free(fr);
    }
    size_t got = Z.dec(dst, rawlen, src, blen);
    return (Z.is_err(got) || got != rawlen) ? -1 : 0;
}

/* decompress exactly rawlen bytes (the size is known from the file's tables, never taken from the frame) */
int v9z_decompress(uint8_t *dst, size_t rawlen, const uint8_t *src, size_t blen) { return zstd_load(NULL, 0) ? -1 : zdec_table(dst, rawlen, src, blen); }

void v9_free(void *p) { free(p); }
int v9z_have_compress(void) { return zstd_load(NULL, 0) == 0 && Z.bound && Z.cnew && Z.cfree && Z.ccomp; }
void *v9z_cctx_new(void) { return v9z_have_compress() ? Z.cnew() : NULL; }
void v9z_cctx_free(void *c) { if (c && Z.cfree) Z.cfree(c); }
size_t v9z_bound(size_t n) { return v9z_have_compress() ? Z.bound(n) : n + n / 128 + 1024; }   /* may be the first call into libzstd */
/* compressed size of src at `level`, or -1 */
int64_t v9z_compress(void *cctx, void *dst, size_t cap, const void *src, size_t n, int level) {
    size_t r = Z.ccomp(cctx, dst, cap, src, n, level);
    return Z.is_err(r) ? -1 : (int64_t)r;
}
void v9_sha256(const uint8_t *p, uint64_t n, uint8_t out[32]) { sha256(p, n, out); }
#undef ROR
#undef G
