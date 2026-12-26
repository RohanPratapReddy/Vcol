/* table/card.c: columns into the memory of a graphics card (vcol.h: W5Card). Part of vcol.c.
 *
 * A long column is read in pieces on all threads. Each thread decodes the chunks of its piece as far as the processor has to (codec/card.c) and sends them up; copies and kernels
 * go one after another, which is what the bus does anyway. Columns that are made of several stored ones, or have changes laid over them, are read as always and copied. */

#define CARD_PIECE (4ull << 20)                            /* bytes of values in a piece */
#define CARD_WHOLE (32ull << 20)                           /* up to here one block holds all values, and pieces without work for the card go up together: every copy costs some 40 us */
#define CARD_WORTH (10ull << 20)                           /* smaller columns are there before a kernel has begun */

typedef struct { uint32_t col; uint64_t start, count, step, w, to, work; const GpuCard *card; uint64_t cap; pthread_mutex_t lock; CardStage *idle[THREADS_MOST + 1]; uint8_t *flat[THREADS_MOST + 1]; uint32_t nidle; uint8_t *whole, *waits; } CardRead;      /* waits: per piece, whether it lies in `whole` and has not been sent */

/* rows [r, r + m) of one stored column; what the card cannot take is in flat, at its place, and goes up as it is */
static int card_rows(V5File *f, CardRead *j, uint64_t piece, CardStage *s, uint8_t *flat, uint64_t r, uint64_t m, char *err, size_t errlen) {
    v5f_Col *c = &f->cols[j->col];
    const uint64_t w = j->w, to = j->to + (r - j->start) * w;
    uint64_t at = 0, from = 0, cells = 0, which = 0;       /* flat[from .. at) waits */
    int rc = 0;
    card_clear(s);
    f->card = s;
    while (m && !rc) {
        uint64_t direct = 0;
        s->out = to + at; s->on = s->took = 0;
        if (load_chunk(f, j->col, r, flat + at, m, &direct, err, errlen)) { rc = -1; break; }
        uint64_t take = direct;
        if (!direct) {
            const uint64_t in = r - c->first;
            take = c->n - in < m ? c->n - in : m;
            memcpy(flat + at, c->data + in * w, take * w);
        }
        if (s->took) {
            pthread_mutex_lock(&j->lock);
            rc = gpu_up(j->card, GPU_VALUES, to + from, flat + from, at - from, err, errlen);
            pthread_mutex_unlock(&j->lock);
            from = at + take * w;
        }
        at += take * w; r += take; m -= take;
    }
    f->card = NULL;
    if (!rc && s->ncells && card_close(s, &cells, &which)) rc = rd_fail(err, errlen, "the working memory on the graphics card is too small");
    if (rc) return rc;
    if (j->waits && !s->ncells) { j->waits[piece] = 1; return 0; }
    pthread_mutex_lock(&j->lock);
    rc = gpu_up(j->card, GPU_VALUES, to + from, flat + from, at - from, err, errlen);
    if (!rc && s->ncells) rc = gpu_up(j->card, GPU_WORK, s->at, s->p, s->used, err, errlen) || gpu_cells(j->card, cells, which, s->groups, err, errlen) ? -1 : 0;
    pthread_mutex_unlock(&j->lock);
    return rc;
}
static int card_piece(V5File *f, uint64_t k, void *p, char *err, size_t errlen) {
    CardRead *j = (CardRead *)p;
    uint64_t a = k ? (j->start / j->step + k) * j->step : j->start, b = (j->start / j->step + k + 1) * j->step;
    if (b > j->start + j->count) b = j->start + j->count;
    if (a >= b) return 0;
    CardStage *s = NULL; uint8_t *flat = NULL;
    pthread_mutex_lock(&j->lock);
    if (j->nidle) { s = j->idle[--j->nidle]; flat = j->flat[j->nidle]; }
    pthread_mutex_unlock(&j->lock);
    if (!s) {
        s = (CardStage *)calloc(1, sizeof *s);
        flat = j->whole ? j->whole : (uint8_t *)big_alloc(j->step * j->w + 8);
        if (s && !(s->p = (uint8_t *)malloc(j->cap + 1))) { free(s); s = NULL; }
        if (!s || !flat) { free(s); if (!j->whole) free(flat); return rd_fail(err, errlen, "out of memory"); }
        s->cap = j->cap; s->at = j->work;
    }
    const int rc = card_rows(f, j, k, s, j->whole ? flat + (a - j->start) * j->w : flat, a, b - a, err, errlen);
    pthread_mutex_lock(&j->lock);
    j->idle[j->nidle] = s; j->flat[j->nidle++] = flat;
    pthread_mutex_unlock(&j->lock);
    return rc;
}
/* rows [start, start + count) of a stored column, whose values lie there as the caller gets them. work: size bytes on the card, or 0 */
static int card_col(V5File *f, uint32_t col, uint64_t start, uint64_t count, uint64_t to, const GpuCard *card, uint64_t work, uint64_t size, char *err, size_t errlen) {
    if (!count) return 0;
    const V5Col *c = &f->cols[col].c;
    const v5f_Part *p = &f->parts[f->cols[col].plist[0]];
    CardRead *j = (CardRead *)calloc(1, sizeof *j);
    if (!j) return rd_fail(err, errlen, "out of memory");
    const uint64_t chunk = p->flags & 2 || p->chunk > 40 ? 1 : 1ull << p->chunk, bytes = count * c->width;
    int t = par_threads(f);
    uint64_t piece = CARD_PIECE;
    const uint64_t row = chunk * c->width;
    while (piece > 1u << 16 && size && size < card_need(piece, piece / row + 2)) piece /= 2;
    while (piece > PAR_PIECE && piece * (uint64_t)t > 2 * bytes) piece /= 2;      /* every thread gets some */
    j->step = (piece / c->width / chunk + (piece / c->width < chunk)) * chunk;
    j->col = col; j->start = start; j->count = count; j->w = c->width; j->to = to; j->card = card; j->work = work; j->cap = size;
    const uint64_t need = card_need(j->step * c->width, j->step / chunk + 2);
    if (j->cap > need) j->cap = need;
    const uint64_t n = (start + count - 1) / j->step - start / j->step + 1;
    if (bytes <= CARD_WHOLE && (j->waits = (uint8_t *)calloc(n, 1)) && !(j->whole = (uint8_t *)big_alloc(bytes + 8))) { free(j->waits); j->waits = NULL; }
    pthread_mutex_init(&j->lock, NULL);
    int rc = par_run(f, t, n, card_piece, j, err, errlen);
    for (uint64_t k = 0, e; j->waits && !rc && k < n; k = e + 1) {
        for (e = k; e < n && j->waits[e]; e++) {}
        if (e == k) continue;
        const uint64_t a = k ? (start / j->step + k) * j->step - start : 0, b = e < n ? (start / j->step + e) * j->step - start : count;
        rc = gpu_up(card, GPU_VALUES, to + a * j->w, j->whole + a * j->w, (b - a) * j->w, err, errlen);
    }
    for (uint32_t k = 0; k < j->nidle; k++) { free(j->idle[k]->p); free(j->idle[k]); if (!j->whole) free(j->flat[k]); }
    free(j->whole); free(j->waits);
    pthread_mutex_destroy(&j->lock);
    free(j);
    return rc;
}

/* whether the stored rows are the values, with nothing to check, to widen or to put together */
static int card_plain(W5R *r, uint32_t i, const W5Card *c) {
    const V5Col *v = &r->c[i];
    int w; char k;
    uint32_t shape[8];
    if (!v->parts || !v->width || !elem_info(v->elem, &w, &k) || k == 'b' || w != c->w || k != c->k || r->judge) return 0;
    if (rd_kid(r, i, INDEX) >= 0 || rd_kid(r, i, UNITS) >= 0 || rd_kid(r, i, SHAPE) >= 0) return 0;
    if (c->kind == W5V_ARRAY) return rd_shape_of(r, i, shape) == c->ndim && !memcmp(shape, c->shape, c->ndim * 4) && v->width * c->rows == c->bytes;
    return (c->kind == W5V_NUMBERS || c->kind == W5V_DATETIME || c->kind == W5V_DECIMAL) && v->width == (uint64_t)w;
}
static int card_like(const W5Val *v, const W5Card *c) {
    return v->kind == c->kind && v->w == c->w && v->k == c->k && v->unit == c->unit && v->places == c->places && (v->kind != W5V_ARRAY || (v->fixed && v->ndim == c->ndim && !memcmp(v->shape, c->shape, c->ndim * 4)));
}
static int w5set_card_ask_go(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *c, char *err, size_t errlen) {
    W5Val v;
    memset(c, 0, sizeof *c);
    if (col < s->ncols && (start > s->rows || count > s->rows - start)) return box_fail(err, errlen, "rows out of range");
    if (w5set_values_go(s, col, start, 0, &v, err, errlen)) return -1;
    const int ok = v.kind == W5V_NUMBERS || v.kind == W5V_DATETIME || v.kind == W5V_DECIMAL || v.kind == W5V_LABELS || v.kind == W5V_CHAR || (v.kind == W5V_ARRAY && v.fixed);
    c->kind = v.kind; c->k = v.k; c->w = v.w; c->unit = v.unit; c->places = v.places; c->rows = count;
    uint64_t one = (uint64_t)v.w;
    if (ok && v.kind == W5V_ARRAY) { c->ndim = v.ndim; memcpy(c->shape, v.shape, sizeof c->shape); for (uint32_t k = 0; k < v.ndim; k++) one = v.shape[k] && one > (UINT64_MAX >> 1) / v.shape[k] ? UINT64_MAX >> 1 : one * v.shape[k]; }
    const int kind = v.kind;
    w5v_free(&v);
    if (!ok) return box_fail(err, errlen, kind == W5V_ARRAY ? "arrays of different shapes cannot lie in one block on a graphics card" : "only numbers and arrays of numbers can be read into the memory of a graphics card");
    if (count && one > (UINT64_MAX >> 1) / count) return box_fail(err, errlen, "too many values");
    c->bytes = one * count;
    const uint32_t g = s->col_group[col];
    c->may_null = s->ov != NULL || g == OV_NOGROUP;
    if (g != OV_NOGROUP) for (uint32_t k = 0; k < s->gn[g]; k++) { W5R *r = w5set_at(s, g, k, err, errlen); if (!r) return -1; c->may_null |= rd_kid(r, w5r_named(r, s->col_local[col]), VALID) >= 0; }
    c->work_size = c->bytes < CARD_WORTH ? 0 : card_need(c->bytes < CARD_PIECE ? c->bytes : CARD_PIECE, 256) + 256;
    return 0;
}
/* the values of these rows as always, then copied. mask: where their 0s and 1s go, 0: nowhere */
static int card_copy(const GpuCard *card, W5Val *v, const W5Card *c, uint64_t rows, uint64_t to, uint64_t mask, uint64_t *nulls, char *err, size_t errlen) {
    if (v->rows != rows || !card_like(v, c)) return box_fail(err, errlen, "the column changed its type");
    if (c->rows && gpu_up(card, GPU_VALUES, to, v->data, c->bytes / c->rows * rows, err, errlen)) return -1;
    uint64_t none = 0;
    for (uint64_t k = 0; v->valid && k < rows; k++) none += !v->valid[k];
    *nulls += none;
    if (none && !mask) return box_fail(err, errlen, "the column has nulls: a mask is needed");
    if (!mask || !rows) return 0;
    uint8_t *all = v->valid;
    if (!all) { all = (uint8_t *)box_xmalloc(rows); memset(all, 1, rows); }
    const int rc = gpu_up(card, GPU_MASK, mask, all, rows, err, errlen);
    if (all != v->valid) free(all);
    return rc;
}
static int w5set_card_read_go(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *c, W5Vk *vk, const W5VkBuffer *block, char *err, size_t errlen) {
    W5Card now;
    if (w5set_card_ask_go(s, col, start, count, &now, err, errlen)) return -1;
    c->nulls = 0;
    if (now.kind != c->kind || now.k != c->k || now.w != c->w || now.unit != c->unit || now.places != c->places || now.rows != c->rows || now.bytes != c->bytes || now.ndim != c->ndim || memcmp(now.shape, c->shape, sizeof now.shape))
        return box_fail(err, errlen, "this is not what w5set_card_ask said about these rows");
    if (!c->bytes && (!c->rows || !c->mask)) return 0;     /* nothing to put anywhere */
    if (c->bytes && c->to_size < c->bytes) return box_fail(err, errlen, "the memory for the values is too small");
    if (c->mask && c->mask_size < c->rows) return box_fail(err, errlen, "the memory for the mask is too small");
    if (c->to % (uint64_t)c->w) return box_fail(err, errlen, "the address of the values does not suit their width");
    const uint64_t at[3] = {c->to, c->mask, c->work}, size[3] = {c->bytes, c->mask ? c->rows : 0, c->work ? c->work_size : 0};
    for (int a = 0; a < 3; a++) for (int b = 0; b < a; b++) if (size[a] && size[b] && at[a] < at[b] + size[b] && at[b] < at[a] + size[a]) return box_fail(err, errlen, "the blocks of memory overlap");
    GpuCard card;
    if (gpu_open(&card, vk, block, at, size, err, errlen)) return -1;
    const uint64_t work = up(c->work, 256), lost = work - c->work;
    uint64_t room = size[2] > lost ? size[2] - lost : 0;
    const uint32_t g = s->col_group[col];
    int rc = 0, plain = !s->ov && g != OV_NOGROUP;
    if (plain) for (uint32_t k = 0; k < s->gn[g]; k++) {      /* a column whose segments differ is put together by the processor */
        W5R *r = w5set_at(s, g, k, err, errlen); W5Val v;
        if (!r || w5r_values(r, s->col_local[col], 0, 0, &v, err, errlen)) { gpu_close(&card); return -1; }
        plain &= card_like(&v, c);
        w5v_free(&v);
    }
    if (room && plain && gpu_ready(&card, err, errlen)) { gpu_close(&card); return -1; }
    const uint64_t one = c->bytes / c->rows;
    if (!plain) {
        W5Val v;
        rc = w5set_values_go(s, col, start, count, &v, err, errlen);
        if (!rc) { rc = card_copy(&card, &v, c, count, c->to, c->mask, &c->nulls, err, errlen); w5v_free(&v); }
    } else for (uint32_t k = w5set_seg(s->gfirst[g], s->gn[g], start); k < s->gn[g] && s->gfirst[g][k] < start + count && !rc; k++) {
        W5R *r = w5set_at(s, g, k, err, errlen);
        if (!r) { rc = -1; break; }
        const uint64_t first = s->gfirst[g][k], a = start > first ? start - first : 0, end = start + count - first, b = end < w5r_rows(r) ? end : w5r_rows(r), row = first + a - start;
        const uint32_t i = w5r_named(r, s->col_local[col]);
        if (a >= b) continue;
        W5Val v = {0};
        if (one && card_plain(r, i, c)) {
            int bad;
            v.valid = valid_of(r, i, a, b - a, err, errlen, &bad);
            v.rows = b - a; v.kind = c->kind; v.w = c->w; v.k = c->k; v.unit = c->unit; v.places = c->places; v.ndim = c->ndim; v.fixed = 1; memcpy(v.shape, c->shape, sizeof v.shape);
            W5Card none = *c; none.bytes = 0;              /* only the mask */
            rc = bad || card_copy(&card, &v, &none, b - a, 0, c->mask ? c->mask + row : 0, &c->nulls, err, errlen) || card_col(r->f, i, a, b - a, c->to + row * one, &card, work, room, err, errlen) ? -1 : 0;
        } else rc = w5r_values(r, s->col_local[col], a, b - a, &v, err, errlen) || card_copy(&card, &v, c, b - a, c->to + row * one, c->mask ? c->mask + row : 0, &c->nulls, err, errlen) ? -1 : 0;
        w5v_free(&v);
    }
    char late[200] = "";
    if (gpu_wait(&card, late, sizeof late) && !rc) rc = box_fail(err, errlen, "%s", late);      /* also after an error: nothing is on its way when the caller gets the memory back */
    gpu_close(&card);
    return rc;
}
int w5set_card_ask(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *c, char *err, size_t errlen) {
    if (!s || !c) return box_fail(err, errlen, "bad arguments");
    VLOG_ENTER(s, "W5Many");
    const int rc = w5set_card_ask_go(s, col, start, count, c, err, errlen);
    VLOG_LEAVE(s);
    return rc;
}
static int card_read_as(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *c, W5Vk *vk, const W5VkBuffer *block, char *err, size_t errlen) {
    VLOG_ENTER(s, "W5Many");
    VlogHook c_ = vlog_in(VCOL_OP_READ, VCOL_SUB_READER, err, errlen);
    int rc_ = w5set_card_read_go(s, col, start, count, c, vk, block, err, errlen);
    VLOG_DONE(c_, rc_, s->path, count);
    VLOG_LEAVE(s);
    return rc_;
}
int w5set_card_read(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *c, char *err, size_t errlen) {
    return s && c ? card_read_as(s, col, start, count, c, NULL, NULL, err, errlen) : box_fail(err, errlen, "bad arguments");
}
int w5set_card_read_vk(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *c, W5Vk *vk, const W5VkBuffer block[3], char *err, size_t errlen) {
    if (!s || !c || !vk || !block) return box_fail(err, errlen, "bad arguments");
    pthread_mutex_lock(&vk->lock);
    const int rc = card_read_as(s, col, start, count, c, vk, block, err, errlen);
    pthread_mutex_unlock(&vk->lock);
    return rc;
}
