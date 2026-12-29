/* clips.c: films cut, laid on each other, written on and looked through. exec.c includes it behind tones.c.
 * A film is a file (animated PNG, GIF, WebP, AVI with JPEG pictures) or numbers [picture][line][place][channel]; numbers count as 25 pictures in a second. Times are seconds. */
#ifndef VCOL_EXEC_H
typedef int vdb_clips_part_of_vcol_c;
#else

static int xcl_film(XCtx *c, const XVal *a, XGim *g) { return xg_picture(c, a, g) ? -1 : !g->film ? x_no(c, VU_E_DATA, "a film was expected, this is one picture") : 0; }
static uint64_t xcl_each(const XGim *g) { return (uint64_t)g->w * g->h * g->ch; }
/* the picture shown at a time, 0 .. frames */
static uint32_t xcl_at(const XGim *g, double seconds) { const double k = floor(xl_cut(seconds * xi_fps(g))); return !(k > 0) ? 0 : k >= g->frames ? g->frames : (uint32_t)k; }
/* lines of text around x, the first one at y, on a dark edge so that they can be read everywhere */
static void xcl_write(XGim *g, uint32_t f, const uint8_t *p, uint64_t n, double x, double y, double size, const double q[4]) {
    static const double dark[4] = {0, 0, 0, 0.75}; const double s = size / 8;
    for (uint64_t from = 0; from < n; y += 9 * s) {
        uint64_t to = from, many = 0; while (to < n && p[to] != '\n') { to = xu_next(p, n, to); many++; }
        uint64_t end = to; if (end > from && p[end - 1] == '\r') { end--; many--; }
        const double left = x - (6 * (double)many - 1) * s / 2; for (int e = 0; e < 8; e++) xvi_letters(g, f, p + from, end - from, left + xvi_dx[e] * s, y + xvi_dy[e] * s, size, dark);
        xvi_letters(g, f, p + from, end - from, left, y, size, q); from = to + 1;
    }
}
static uint32_t xcl_lines(const uint8_t *p, uint64_t n) { uint32_t k = 1; for (uint64_t i = 0; i + 1 < n; i++) k += p[i] == '\n'; return k; }
/* 01:02:03,456 or 02:03.456 -> seconds; the place behind it, 0: none */
static uint64_t xcl_clock(const uint8_t *p, uint64_t n, uint64_t at, double *s) {
    double all = 0, part = 0, by = 0; int some = 0, colons = 0;
    for (; at < n; at++) {
        const uint8_t x = p[at];
        if (x >= '0' && x <= '9') { if (by > 0) { part += (x - '0') * by; by /= 10; } else part = 10 * part + (x - '0'); some = 1; }
        else if (x == ':' && some && by == 0 && colons < 2) { all = (all + part) * 60; part = 0; some = 0; colons++; }
        else if ((x == ',' || x == '.') && some && by == 0) by = 0.1;
        else break;
    }
    *s = all + part; return some && colons ? at : 0;
}
enum { XCL_CROSS, XCL_FADE, XCL_OVER, XCL_TITLE, XCL_LOOP, XCL_STACK, XCL_FREEZE, XCL_SHEET, XCL_BACK, XCL_MOTION, XCL_DIFF, XCL_SUBS, XCL_PICK, XCL_TIMES, XCL_TRACK };
static int xcl_edit(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {0}, p = {0}, r = {0}; XTen t = {0}; double u, v, w; int64_t i, j; int way; XEA_NULL(o)
    if (xcl_film(c, a, &g)) return -1;
    const double fps = xi_fps(&g); const uint64_t each = xcl_each(&g);
    switch (how) {
    case XCL_CROSS: {                                                /* the end of the first passes into the beginning of the second */
        if (xcl_film(c, &a[1], &p) || xea_num(c, a, n, 2, 1, &u)) return -1;
        if (p.w != g.w || p.h != g.h || p.ch != g.ch) return x_no(c, VU_E_DATA, "the films are of different size");
        const uint32_t most = g.frames < p.frames ? g.frames : p.frames, want = xcl_at(&g, u), mix = want < most ? want : most, from = g.frames - mix; const uint64_t all = (uint64_t)from + p.frames;
        if (all > UINT32_MAX || xg_new(c, &g, g.w, g.h, g.ch, (uint32_t)all, &r)) return c->code ? -1 : x_big(c);
        memcpy(r.v, g.v, (size_t)(from * each) * 8);
        for (uint32_t f = 0; f < p.frames; f++) { const double x = f < mix ? (f + 1.0) / (mix + 1.0) : 1, *s = xi_at(&p, f, 0, 0), *z = f < mix ? xi_at(&g, from + f, 0, 0) : NULL; double *d = xi_at(&r, from + f, 0, 0); for (uint64_t k = 0; k < each; k++) d[k] = s[k] * g.top / p.top * x + (z ? z[k] * (1 - x) : 0); }
        return xg_give(c, &r, o);
    }
    case XCL_FADE: {                                                 /* seconds out of a colour (black), seconds into it */
        double col[4]; if (xea_num(c, a, n, 1, 1, &u) || xea_num(c, a, n, 2, 1, &v) || xvi_colour(c, a, n, 3, &g, 0, col)) return -1;
        const double in = u * fps, end = v * fps; for (uint32_t f = 0; f < g.frames; f++) {
            const double x = fmin(1, fmin(in > 0 ? f / in : 1, end > 0 ? (g.frames - 1.0 - f) / end : 1)); if (x >= 1) continue;
            double *d = xi_at(&g, f, 0, 0); for (uint64_t k = 0; k < each; k++) d[k] = d[k] * x + col[k % g.ch] * (1 - x);
        }
        return xg_give(c, &g, o);
    }
    case XCL_OVER: {                                                 /* a picture or film, x, y, from second, for how many seconds, how much is seen */
        if (xg_picture(c, &a[1], &p) || xea_num(c, a, n, 2, 0, &u) || xea_num(c, a, n, 3, 0, &v)) return -1;
        double from, many, alpha; if (xea_num(c, a, n, 4, 0, &from) || xea_num(c, a, n, 5, p.film ? p.frames / xi_fps(&p) : g.frames / fps, &many) || xea_num(c, a, n, 6, 1, &alpha)) return -1;
        if (!(alpha >= 0 && alpha <= 1) || !(fabs(u) < 1e9 && fabs(v) < 1e9)) return x_no(c, VU_E_DATA, "how much is seen lies between 0 and 1");
        const uint32_t lo = xcl_at(&g, from), hi = xcl_at(&g, fmax(0, from) + many); const double step = p.film ? xi_fps(&p) / fps : 0;
        for (uint32_t f = lo; f < hi; f++) { const double k = floor((f - lo) * step + 1e-9); XGim one = p; one.v = xi_at(&p, k < p.frames ? (uint32_t)k : p.frames - 1, 0, 0); one.frames = 1; xvi_lay(&g, &one, (int64_t)floor(u), (int64_t)floor(v), alpha, 0, f, 1); }      /* each at its own speed */
        return xg_give(c, &g, o);
    }
    case XCL_TITLE: case XCL_SUBS: {                                 /* TITLE: text, from second, for how many, height of a letter, colour; SUBS: an SRT or VTT file as text, height, colour */
        XVal s; double col[4], q[4], from = 0, many = 0; const uint32_t at = how == XCL_TITLE ? 4 : 2; if (x_text(c, &a[1], &s) || (how == XCL_TITLE && (xea_num(c, a, n, 2, 0, &from) || xea_num(c, a, n, 3, g.frames / fps, &many))) || xea_num(c, a, n, at, fmax(8, floor(g.h / 16.0)), &w) || xvi_colour(c, a, n, at + 1, &g, g.top, col)) return -1;
        if (!(w >= 8 && w <= 2000)) return x_no(c, VU_E_DATA, "letters are 8 to 2000 places high");
        xvi_unit(&g, col, q); q[3] = 1; const uint8_t *z = s.v.p; const uint64_t N = s.n; const double line = 9 * w / 8;
        if (how == XCL_TITLE) { const uint32_t hi = xcl_at(&g, fmax(0, from) + many); const double y = (g.h - xcl_lines(z, N) * line) / 2; for (uint32_t f = xcl_at(&g, from); f < hi; f++) xcl_write(&g, f, z, N, g.w / 2.0, y, w, q); return xg_give(c, &g, o); }
        uint64_t some = 0; for (uint64_t k = 0; k < N;) {            /* a line with an arrow gives the times, what follows up to an empty line the text */
            uint64_t end = k; while (end < N && z[end] != '\n') end++;
            double lo, hi; uint64_t e = xcl_clock(z, end, k, &lo); while (e && e < end && z[e] == ' ') e++;
            if (!e || end - e < 3 || memcmp(z + e, "-->", 3)) { k = end + 1; continue; }
            e += 3; while (e < end && z[e] == ' ') e++;
            if (!xcl_clock(z, end, e, &hi)) { k = end + 1; continue; }
            const uint64_t text = end < N ? end + 1 : N; uint64_t stop = text; k = text;
            while (k < N) { uint64_t m = k; while (m < N && z[m] != '\n') m++; if (m == k || (m == k + 1 && z[k] == '\r')) break; stop = m; k = m + 1; }
            some++; if (stop <= text) continue;
            const double y = g.h - (xcl_lines(z + text, stop - text) + 0.5) * line; const uint32_t last = xcl_at(&g, hi); for (uint32_t f = xcl_at(&g, lo); f < last; f++) xcl_write(&g, f, z + text, stop - text, g.w / 2.0, y, w, q);
        }
        if (!some) return x_no(c, VU_E_DATA, "there are no lines such as 00:00:01,000 --> 00:00:02,500 in this text");
        return xg_give(c, &g, o);
    }
    case XCL_LOOP: case XCL_FREEZE: case XCL_PICK: {                 /* those that say which pictures follow each other */
        uint64_t m = 0, all = 0; uint32_t *z, at = 0; double hold = 0;
        if (how == XCL_LOOP) { if (xq_int(c, &a[1], 1, 1000000, &i)) return -1; all = (uint64_t)i * g.frames; }
        else if (how == XCL_FREEZE) { if (xl_float(c, &a[1], &u) || xl_float(c, &a[2], &v)) return -1; if (!(u >= 0 && v >= 0 && v * fps < 1e7)) return x_no(c, VU_E_DATA, "times from 0 were expected"); at = xcl_at(&g, u); if (at == g.frames) at--; hold = nearbyint(v * fps); all = g.frames + (uint64_t)hold; }
        else { if (xq_vec(c, &a[1], &t)) return -1; all = t.n; }
        if ((double)all * (double)each > XG_MOST) return x_no(c, VU_E_LIMIT, "the film would be too long");
        if (!(z = (uint32_t *)xm_get(c->mem, all * 4 + 4))) return x_big(c);
        if (how == XCL_LOOP) for (; m < all; m++) z[m] = (uint32_t)(m % g.frames);
        else if (how == XCL_FREEZE) for (; m < all; m++) z[m] = m <= at ? (uint32_t)m : m <= at + (uint64_t)hold ? at : (uint32_t)(m - (uint64_t)hold);
        else for (; m < all; m++) { double x = t.v[m]; if (x < 0) x += g.frames; if (!(x >= 0 && x < g.frames && x == trunc(x))) return x_no(c, VU_E_DATA, "the film has the pictures 0 to %u", g.frames - 1); z[m] = (uint32_t)x; }
        if (xi_take(c, &g, z, m, &r)) return -1;
        return xg_give(c, &r, o);
    }
    case XCL_STACK: {                                                /* side by side, or one below the other; the shorter one stands still at the end */
        if (xcl_film(c, &a[1], &p) || xea_word(c, a, n, 2, " h v ", 0, &way)) return -1;
        if (p.ch != g.ch || (way ? p.w != g.w : p.h != g.h)) return x_no(c, VU_E_DATA, "the films do not fit next to each other");
        if (xg_new(c, &g, way ? g.w : g.w + p.w, way ? g.h + p.h : g.h, g.ch, g.frames > p.frames ? g.frames : p.frames, &r)) return -1;
        for (uint32_t f = 0; f < r.frames; f++) for (int e = 0; e < 2; e++) { const XGim *s = e ? &p : &g; const uint32_t k = f < s->frames ? f : s->frames - 1; for (uint32_t y = 0; y < s->h; y++) { const double *z = xi_at(s, k, y, 0); double *d = xi_at(&r, f, e && way ? (int64_t)g.h + y : y, e && !way ? g.w : 0); for (uint64_t q = 0; q < (uint64_t)s->w * s->ch; q++) d[q] = z[q] * g.top / s->top; } }
        return xg_give(c, &r, o);
    }
    case XCL_SHEET: {                                                /* how many pictures, in how many columns, how wide each: one picture with all of them */
        if (xea_whole(c, a, n, 1, 16, 1, 10000, &i) || xea_whole(c, a, n, 2, 4, 1, 1000, &j)) return -1;
        int64_t wide; if (xea_whole(c, a, n, 3, g.w < 160 ? g.w : 160, 1, 65535, &wide)) return -1;
        if (i > g.frames) i = g.frames;
        if (j > i) j = i;
        const double high = fmax(1, nearbyint((double)wide * g.h / g.w)); uint32_t *z = (uint32_t *)xm_get(c->mem, (uint64_t)i * 4); if (!z) return x_big(c);
        const double tw = (double)wide * (double)j, th = high * (double)((i + j - 1) / j); if (tw > 65535 || th > 65535) return x_no(c, VU_E_LIMIT, "the sheet would be too large");
        for (int64_t k = 0; k < i; k++) z[k] = (uint32_t)(((double)k + 0.5) * g.frames / (double)i);
        XGim few = {0}; if (xi_take(c, &g, z, (uint64_t)i, &few) || xi_size(c, &few, (uint32_t)wide, (uint32_t)high, XI_AREA, &p) || xg_new(c, &g, (uint32_t)tw, (uint32_t)th, g.ch, 1, &r)) return -1;
        r.film = 0; for (int64_t k = 0; k < i; k++) for (uint32_t y = 0; y < p.h; y++) memcpy(xi_at(&r, 0, k / j * p.h + y, k % j * p.w), xi_at(&p, (uint32_t)k, y, 0), (size_t)p.w * p.ch * 8);
        return xg_give(c, &r, o);
    }
    case XCL_BACK: {                                                 /* the middle one of at most 50 pictures, for every place: what moves is gone */
        if (xea_whole(c, a, n, 1, 50, 1, 1000, &i) || xg_new(c, &g, g.w, g.h, g.ch, 1, &r)) return -1;
        const uint32_t m = g.frames < (uint64_t)i ? g.frames : (uint32_t)i; double *z = xla_room(c, m); if (!z) return -1;
        r.film = 0; for (uint64_t k = 0; k < each; k++) { for (uint32_t f = 0; f < m; f++) z[f] = g.v[(uint64_t)f * g.frames / m * each + k]; r.v[k] = xi_middle(z, m); }
        return xg_give(c, &r, o);
    }
    case XCL_MOTION: case XCL_TIMES:                                 /* for every picture: how much is different from the one before, 0 .. 1; the second at which it is shown */
        if (xq_line(c, g.frames, 0, &t)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) { double s = 0; if (how == XCL_TIMES) s = f / fps; else if (f) { const double *x = xi_at(&g, f, 0, 0), *y = xi_at(&g, f - 1, 0, 0); for (uint64_t k = 0; k < each; k++) s += fabs(x[k] - y[k]); s /= (double)each * g.top; } t.v[f] = nearbyint(s * 1e9) / 1e9; }
        return xq_out(c, &t, o);
    case XCL_DIFF:                                                   /* a film of what has changed since so many pictures (1) */
        if (xea_whole(c, a, n, 1, 1, 1, 1 << 30, &i) || xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) { const double *x = xi_at(&g, f, 0, 0), *y = xi_at(&g, f >= i ? f - (uint32_t)i : 0, 0, 0); double *d = xi_at(&r, f, 0, 0); for (uint64_t k = 0; k < each; k++) d[k] = xi_colours(&g) != g.ch && k % g.ch == g.ch - 1 ? x[k] : fabs(x[k] - y[k]); }
        return xg_give(c, &r, o);
    case XCL_TRACK: default: {                                       /* x, y, width, height in the first picture, how far it moves at most: [[x, y, likeness], ..] */
        int64_t x, y, pw, ph, R; if (xq_int(c, &a[1], 0, g.w - 1, &x) || xq_int(c, &a[2], 0, g.h - 1, &y) || xq_int(c, &a[3], 2, g.w - x, &pw) || xq_int(c, &a[4], 2, g.h - y, &ph) || xea_whole(c, a, n, 5, 16, 1, 1024, &R)) return -1;
        const double work = (double)pw * (double)ph * (2.0 * (double)R + 1) * (2.0 * (double)R + 1) * g.frames; if (work > 5e10) return x_no(c, VU_E_LIMIT, "too much work: make the film smaller, or the way it may go");
        if (xi_grey_of(c, &g, &p) || xq_mat(c, g.frames, 3, &t)) return -1;
        double *z = xla_room(c, (uint64_t)(pw * ph)), mean = 0, var = 0; if (!z) return -1;
        for (int64_t k = 0; k < pw * ph; k++) { z[k] = *xi_at(&p, 0, y + k / pw, x + k % pw); mean += z[k] / (double)(pw * ph); }
        for (int64_t k = 0; k < pw * ph; k++) { z[k] -= mean; var += z[k] * z[k]; }
        for (uint32_t f = 0; f < g.frames; f++) {                    /* the likeness as in IMAGE.FIND; the first picture stays the pattern, so that it does not drift away */
            double best = -2; int64_t bx = x, by = y; for (int64_t e = y - R; e <= y + R; e++) for (int64_t q = x - R; q <= x + R; q++) {
                if (e < 0 || q < 0 || e + ph > g.h || q + pw > g.w || (!f && (e != y || q != x))) continue;
                double s = 0, s2 = 0, sz = 0; for (int64_t k = 0; k < ph; k++) { const double *l = xi_at(&p, f, e + k, q), *b = z + k * pw; for (int64_t m = 0; m < pw; m++) { s += l[m]; s2 += l[m] * l[m]; sz += l[m] * b[m]; } }
                const double d = sqrt(fmax(0, s2 - s * s / (double)(pw * ph)) * var), like = d > 1e-9 ? sz / d : 0; if (like > best) { best = like; bx = q; by = e; }
            }
            if (best > 0.3) { x = bx; y = by; }                      /* else it is hidden: it is waited for where it was */
            t.v[3 * (uint64_t)f] = (double)x; t.v[3 * (uint64_t)f + 1] = (double)y; t.v[3 * (uint64_t)f + 2] = nearbyint(fmin(1, best) * 1e6) / 1e6;
        }
        return xq_out(c, &t, o);
    }
    }
}
enum { XCL_AUDIO, XCL_WITH };
static int xcl_sound(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s = {0}; XGim g = {0}; int64_t q; XEA_NULL(o)
    if (how == XCL_AUDIO) { if (xg_sound(c, a, 1, &s)) return -1; s.file = 1; return xg_wav_out(c, &s, 32, o); }      /* of an AVI file; a sound stays one */
    if (xcl_film(c, a, &g) || xg_sound(c, &a[1], 1, &s) || xea_whole(c, a, n, 2, 90, 1, 100, &q)) return -1;
    return xfo_avi_out(c, &g, &s, (int)q, o);
}

#define X_CLIP_FNS \
    {"video_crossfade", 2, 3, 1, XCL_CROSS, xcl_edit}, {"video_fade", 1, 4, 1, XCL_FADE, xcl_edit}, {"video_overlay", 2, 7, 1, XCL_OVER, xcl_edit}, {"video_title", 2, 6, 1, XCL_TITLE, xcl_edit}, {"video_subtitles", 2, 4, 1, XCL_SUBS, xcl_edit}, {"video_loop", 2, 2, 0, XCL_LOOP, xcl_edit}, {"video_freeze", 3, 3, 0, XCL_FREEZE, xcl_edit}, {"video_pick", 2, 2, 0, XCL_PICK, xcl_edit}, \
    {"video_stack", 2, 3, 1, XCL_STACK, xcl_edit}, {"video_contact_sheet", 1, 4, 1, XCL_SHEET, xcl_edit}, {"video_background", 1, 2, 1, XCL_BACK, xcl_edit}, {"video_motion", 1, 1, 1, XCL_MOTION, xcl_edit}, {"video_timestamps", 1, 1, 1, XCL_TIMES, xcl_edit}, {"video_difference", 1, 2, 1, XCL_DIFF, xcl_edit}, {"video_track", 5, 6, 1, XCL_TRACK, xcl_edit}, \
    {"video_audio", 1, 1, 1, XCL_AUDIO, xcl_sound}, {"video_with_audio", 2, 3, 1, XCL_WITH, xcl_sound},
#endif
