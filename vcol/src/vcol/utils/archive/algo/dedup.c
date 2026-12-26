/* algo/dedup.c: equal stretches of bytes once, over all contents that are given (design section 7; archive.h part 8). To be included by vcol.c before archive.c; compiled by itself it is
 * empty.
 * STATE: compiled and tested 2026-12-25 in .dmp/.compressions/archive_test. Part of vcol.c since 2026-12-26, not compiled there yet; archive.c calls it. It follows phase0/proto/dedup.c, which was measured: 701 MB in 0.7 s on one core, cuts of 1 KiB.
 *
 * HOW
 *   1  Every content is cut where the last 64 bytes say so (a rolling hash), so that the same bytes are cut at the same places wherever they stand. On all threads, in stretches of 8 MiB.
 *   2  One pass over the cuts, in the order of the contents. A cut whose bytes were seen before is compared byte for byte, then the match is made longer to both sides.
 *   3  Where the older bytes are themselves a reference, the new one names what that one names: every reference points to bytes that are new where it points. So reading needs one step.
 * WHAT IS PROMISED: the pieces of a content follow each other without a gap; a reference is at least `shortest` long, lies in one content and points only to what stands before it. The
 *   result is the same with any number of threads and on every machine. A repeat that holds no whole cut is not found: that is a matter of size, never of correctness.
 * MEMORY: about 32 to 40 bytes for each cut: 10 MB per GB with cuts of 4 KiB, 40 MB with 1 KiB. */
#ifndef VCOL_UTILS_INSIDE
typedef int vad_dedup_part_of_vcol_c;
#else
#include "../archive.h"

#define VAD_STRETCH (8ull << 20)                                      /* cut on its own by one thread. Fixed: it is part of the result */
#define VAD_AVG 12u                                                   /* starting values (section 7) */
#define VAD_SHORTEST 256u
#define VAD_AVG_LEAST 8u
#define VAD_AVG_MOST 20u
#define VAD_SHORTEST_LEAST 32u                                        /* below that a reference costs more than it saves */

typedef struct { uint64_t hash, off; uint32_t len, in; } VadCut;
typedef struct { uint64_t off, len; VadCut *cut; uint32_t in, ncut; } VadStretch;
typedef struct { const VacBytes *in; VadStretch *s; uint64_t gear[256], mask; uint32_t least, most; } VadCutting;

/* ================================================================ cutting */

/* the bytes of a cut in one number. Equal bytes give equal numbers; whether the bytes are equal is always looked at */
static uint64_t vad_hash(const uint8_t *p, uint32_t n) {
    uint64_t h = n, w;
    for (; n >= 8; n -= 8, p += 8) { memcpy(&w, p, 8); h = (h ^ w) * 0x9FB21C651E98DF25ull; h ^= h >> 32; }
    if (n) { w = 0; memcpy(&w, p, n); h = (h ^ w) * 0x9FB21C651E98DF25ull; h ^= h >> 32; }
    return mix64(h);
}
static void vad_cut_stretch(uint64_t k, void *ctx) {
    const VadCutting *c = (const VadCutting *)ctx;
    VadStretch *s = &c->s[k];
    const uint8_t *b = c->in[s->in].p + s->off;
    s->cut = (VadCut *)box_xmalloc((size_t)(s->len / c->least + 1) * sizeof *s->cut);      /* all but the last are at least so long */
    for (uint64_t at = 0; at < s->len;) {
        const uint64_t left = s->len - at;
        uint64_t end = left, h = 0;
        if (left > c->least) {
            const uint64_t stop = left < c->most ? left : c->most;
            uint64_t q = c->least > 64 ? c->least - 64 : 0;           /* a bit of h depends on the last 64 bytes only: what is before them need not be read */
            for (; q < c->least; q++) h = (h << 1) + c->gear[b[at + q]];
            while (h & c->mask && q < stop) h = (h << 1) + c->gear[b[at + q++]];
            end = q;
        }
        s->cut[s->ncut++] = (VadCut){vad_hash(b + at, (uint32_t)end), s->off + at, (uint32_t)end, s->in};
        at += end;
    }
}

/* ================================================================ the pieces so far */

typedef struct {
    const VacBytes *in;
    VadPiece *p; uint64_t n, cap;
    uint64_t *first;                                                  /* where the pieces of a content begin, for all up to the one that is worked on */
    uint32_t shortest;
    VadPiece *some; uint64_t nsome, some_cap;                         /* of one match */
} VadOut;

static void vad_push(VadPiece **p, uint64_t *n, uint64_t *cap, VadPiece x) {
    if (*n == *cap) {
        const uint64_t more = *cap ? 2 * *cap : 1024;
        VadPiece *q = (VadPiece *)box_xmalloc((size_t)more * sizeof *q);
        if (*n) memcpy(q, *p, (size_t)*n * sizeof *q);
        free(*p);
        *p = q; *cap = more;
    }
    (*p)[(*n)++] = x;
}
/* 1: b goes on where a ends, in its content and in what it names */
static inline int vad_joins(const VadPiece *a, const VadPiece *b) {
    return a->in == b->in && a->off + a->len == b->off && a->of == b->of && (a->of == VAC_NONE || a->at + a->len == b->at);
}
static void vad_add(VadOut *o, VadPiece x) {
    if (!x.len) return;
    if (o->n > o->first[x.in] && vad_joins(&o->p[o->n - 1], &x)) o->p[o->n - 1].len += x.len;
    else vad_push(&o->p, &o->n, &o->cap, x);
}
/* bytes off .. off + len - 1 of content `in` are those from at on in content of, all of which has pieces already. Those pieces say where the bytes really are */
static void vad_refer(VadOut *o, uint64_t in, uint64_t off, uint64_t len, uint64_t of, uint64_t at) {
    uint64_t lo = o->first[of], hi = of == in ? o->n : o->first[of + 1];
    while (hi - lo > 1) { const uint64_t m = lo + (hi - lo) / 2; if (o->p[m].off <= at) lo = m; else hi = m; }      /* the last piece that begins at or before at */
    o->nsome = 0;
    for (uint64_t k = lo; len; k++) {
        const VadPiece *p = &o->p[k];
        const uint64_t skip = at - p->off, n = p->len - skip < len ? p->len - skip : len;
        const VadPiece x = {in, off, n, p->of == VAC_NONE ? of : p->of, p->of == VAC_NONE ? at : p->at + skip};
        if (o->nsome && vad_joins(&o->some[o->nsome - 1], &x)) o->some[o->nsome - 1].len += n;
        else vad_push(&o->some, &o->nsome, &o->some_cap, x);
        off += n; at += n; len -= n;
    }
    for (uint64_t k = 0; k < o->nsome; k++) {                         /* only now: adding pieces may move the ones that were read. Short scraps are not worth a reference */
        VadPiece x = o->some[k];
        if (x.len < o->shortest) { x.of = VAC_NONE; x.at = 0; }
        vad_add(o, x);
    }
}

/* ================================================================ matches */

static uint64_t vad_same_after(const uint8_t *a, const uint8_t *b, uint64_t most) {      /* how many bytes are equal from here on */
    uint64_t n = 0;
    while (most - n >= 64 && !memcmp(a + n, b + n, 64)) n += 64;
    while (n < most && a[n] == b[n]) n++;
    return n;
}
static uint64_t vad_same_before(const uint8_t *a, const uint8_t *b, uint64_t most) {      /* and in front of here */
    uint64_t n = 0;
    while (most - n >= 64 && !memcmp(a - n - 64, b - n - 64, 64)) n += 64;
    while (n < most && a[-(ptrdiff_t)n - 1] == b[-(ptrdiff_t)n - 1]) n++;
    return n;
}
/* c: a cut of the content that is worked on; w: an older one with the same hash; *done: up to here that content has pieces, or will not be looked at again */
static void vad_match(VadOut *o, const VadCut *c, const VadCut *w, uint64_t *done) {
    const VacBytes *x = &o->in[c->in], *y = &o->in[w->in];
    if (w->len != c->len || memcmp(x->p + c->off, y->p + w->off, c->len)) return;
    const uint64_t skip = *done > c->off ? *done - c->off : 0;        /* the match before may reach into this cut */
    uint64_t a = c->off + skip, b = w->off + skip, len = c->len - skip;
    /* in the same content the older bytes end where the new ones begin at the latest: a - b is the distance, and no match is longer than that */
    const uint64_t most = w->in == c->in ? a - b : UINT64_MAX;
    uint64_t room = a - *done < b ? a - *done : b;
    if (room > most - len) room = most - len;
    const uint64_t back = vad_same_before(x->p + a, y->p + b, room);
    a -= back; b -= back; len += back;
    room = x->n - a - len < y->n - b - len ? x->n - a - len : y->n - b - len;
    if (room > most - len) room = most - len;
    len += vad_same_after(x->p + a + len, y->p + b + len, room);
    if (len < o->shortest) return;
    vad_add(o, (VadPiece){c->in, *done, a - *done, VAC_NONE, 0});     /* first what stands between: the older bytes may lie in it */
    vad_refer(o, c->in, a, len, w->in, b);
    *done = a + len;
}

int vad_find(const VacBytes *in, uint64_t n, const VadOpt *opt, uint32_t threads, VadPiece **out, uint64_t *count, char *err, size_t errlen) {
    VU_ERR;
    if (out) *out = NULL;
    if (count) *count = 0;
    if (!out || !count || (n && !in)) return vu_fail(err, errlen, VU_E_ARG, "no contents, or no place for the pieces");
    const uint32_t avg = opt && opt->avg_log2 ? opt->avg_log2 : VAD_AVG, shortest = opt && opt->shortest ? opt->shortest : VAD_SHORTEST;
    if (avg < VAD_AVG_LEAST || avg > VAD_AVG_MOST || shortest < VAD_SHORTEST_LEAST) return vu_fail(err, errlen, VU_E_ARG, "cuts of 2^%u to 2^%u bytes, and matches of at least %u", VAD_AVG_LEAST, VAD_AVG_MOST, VAD_SHORTEST_LEAST);
    if (n >= UINT32_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "too many contents at a time");
    uint64_t ns = 0;
    for (uint64_t k = 0; k < n; k++) {
        if (in[k].n && !in[k].p) return vu_fail(err, errlen, VU_E_ARG, "content %llu has no bytes", VU_U(k));
        if (in[k].n >= shortest) ns += (in[k].n - 1) / VAD_STRETCH + 1;      /* a shorter one can have no match */
    }

    VadCutting c;
    c.in = in;
    c.least = 1u << (avg - 2); c.most = 1u << (avg + 3);
    c.mask = (((uint64_t)1 << avg) - 1) << (64 - avg);                /* the upper bits: they have seen the most bytes */
    for (uint64_t k = 0; k < 256; k++) c.gear[k] = mix64(k + 1);
    c.s = (VadStretch *)box_xcalloc((size_t)ns * sizeof *c.s);
    ns = 0;
    for (uint64_t k = 0; k < n; k++) {
        if (in[k].n < shortest) continue;
        for (uint64_t at = 0; at < in[k].n; at += VAD_STRETCH) { VadStretch *s = &c.s[ns++]; s->in = (uint32_t)k; s->off = at; s->len = in[k].n - at < VAD_STRETCH ? in[k].n - at : VAD_STRETCH; }
    }
    w5_map(threads_for((int)(threads > 4096 ? 4096 : threads)), ns, vad_cut_stretch, &c);

    /* all cuts in one row, and a table of places in it: 0 is empty, else the place + 1 */
    uint64_t nc = 0;
    for (uint64_t k = 0; k < ns; k++) nc += c.s[k].ncut;
    if (nc >= UINT32_MAX / 2) {
        for (uint64_t k = 0; k < ns; k++) free(c.s[k].cut);
        free(c.s);
        return vu_fail(err, errlen, VU_E_LIMIT, "too many cuts at a time: %llu. Larger cuts make fewer", VU_U(nc));
    }
    VadCut *cut = (VadCut *)box_xmalloc((size_t)nc * sizeof *cut);
    nc = 0;
    for (uint64_t k = 0; k < ns; k++) { memcpy(cut + nc, c.s[k].cut, (size_t)c.s[k].ncut * sizeof *cut); nc += c.s[k].ncut; free(c.s[k].cut); }
    free(c.s);
    uint64_t cap = 64;
    while (cap < nc + nc / 2) cap *= 2;
    uint32_t *seen = (uint32_t *)box_xcalloc((size_t)cap * sizeof *seen);

    VadOut o;
    memset(&o, 0, sizeof o);
    o.in = in; o.shortest = shortest;
    o.first = (uint64_t *)box_xmalloc((size_t)(n + 1) * sizeof *o.first);
    for (uint64_t k = 0, q = 0; k < n; k++) {
        uint64_t done = 0;
        o.first[k] = o.n;
        for (; q < nc && cut[q].in == k; q++) {
            uint64_t at = cut[q].hash & (cap - 1);
            while (seen[at] && cut[seen[at] - 1].hash != cut[q].hash) at = (at + 1) & (cap - 1);
            if (!seen[at]) seen[at] = (uint32_t)q + 1;                /* the first one stays: it is the one that is stored */
            else if (done < cut[q].off + cut[q].len) vad_match(&o, &cut[q], &cut[seen[at] - 1], &done);
        }
        vad_add(&o, (VadPiece){k, done, in[k].n - done, VAC_NONE, 0});      /* the rest */
    }
    o.first[n] = o.n;
    free(seen); free(cut); free(o.first); free(o.some);
    *out = o.p; *count = o.n;
    return VU_OK;
}
#endif
