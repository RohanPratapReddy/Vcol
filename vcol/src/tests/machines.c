/* State machines (SPEC 19.18), tested with the tools of trees.c and graphs.c: one bad file for every rule, random machines there and back, the step function and the doubts against a slow
 * count by hand, many damaged files. The library and the independent checker must give the same verdict.
 *   machines [HOW_MANY [SEED [PART]]]      PART r: rules, inputs and special ones, t: random ones, d: damaged ones; else all */
#define GRAPHS_NO_MAIN
#include "graphs.c"

typedef struct {
    uint64_t rows, n[5]; uint64_t *ends[5]; uint8_t *valid;
    uint8_t *is, *goes, *on, *re, *hv, *internal, *use, *fv, *pv;
    int64_t *hook[3], *s, *d, *e, *g, *a, *val, *field, *tf; uint64_t *after, *prio;
    uint8_t *text[7]; uint64_t *te[7];
    W5In name[5], value, sf[2], tfield, about, start, in; W5MachineIn m;
} MSet;
static void m_free(MSet *m) {
    void *p[] = {m->valid, m->is, m->goes, m->on, m->re, m->hv, m->internal, m->use, m->fv, m->pv, m->hook[0], m->hook[1], m->hook[2], m->s, m->d, m->e, m->g, m->a, m->val, m->field, m->tf, m->after, m->prio};
    for (size_t k = 0; k < sizeof p / sizeof *p; k++) free(p[k]);
    for (int k = 0; k < 7; k++) { free(m->text[k]); free(m->te[k]); if (k < 5) free(m->ends[k]); }
}
static W5In m_text(MSet *m, int k, const char *name, int kind, uint64_t n) { return (W5In){.name = (const uint8_t *)name, .name_len = (uint32_t)strlen(name), .kind = kind, .rows = n, .bytes = m->text[k], .ends = m->te[k]}; }
static int64_t m_use(const MSet *m, uint64_t from, uint64_t n, int use) { for (int k = 0; n && k < 3; k++) { uint64_t x = rng() % n; if (m->use[from + x] == use) return (int64_t)x; } return -1; }
/* rich 0: only states and what they need */
static void m_make(MSet *m, uint64_t rows, uint64_t states, uint64_t moves, int rich) {
    static const char *const word[5] = {"s", "", "e", "f", "v"};
    memset(m, 0, sizeof *m);
    m->rows = rows; m->valid = malloc(rows + 1);
    for (int p = 0; p < 5; p++) m->ends[p] = malloc(rows * 8 + 8);
    for (uint64_t r = 0; r < rows; r++) {
        uint64_t n[5] = {1 + rng() % states, rng() % (moves + 1), rich ? rng() % 6 : 0, rich ? rng() % 12 : 0, rich ? rng() % 4 : 0};
        m->valid[r] = rows == 1 || rng() % 7 != 0;
        for (int p = 0; p < 5; p++) m->ends[p][r] = m->n[p] += m->valid[r] ? n[p] : 0;
    }
    const uint64_t N = m->n[0], M = m->n[1], E = m->n[2], F = m->n[3], V = m->n[4];
    uint8_t **b[] = {&m->is, &m->goes, &m->on, &m->re, &m->hv, &m->internal, &m->use, &m->fv, &m->pv};
    for (int k = 0; k < 9; k++) *b[k] = calloc(N + M + E + F + V + 1, 1);
    int64_t **i[] = {&m->hook[0], &m->hook[1], &m->hook[2], &m->s, &m->d, &m->e, &m->g, &m->a, &m->val, &m->field, &m->tf};
    for (int k = 0; k < 11; k++) *i[k] = calloc(N + M + 1, 8);
    m->after = calloc(M + 1, 8); m->prio = calloc(M + 1, 8);
    for (uint64_t k = 0; k < F; k++) m->use[k] = rng() % 5;
    for (uint64_t k = 0; k < E; k++) { m->internal[k] = rng() % 4 == 0; m->pv[k] = rng() % 2; }
    for (int p = 0; p < 7; p++) {
        const uint64_t n = p < 5 ? m->n[p] : p == 5 ? E : V;
        uint64_t at = 0;
        m->text[p] = malloc(n * 24 + 1); m->te[p] = malloc(n * 8 + 8);
        for (uint64_t k = 0; k < n; k++) { at += (uint64_t)(p < 5 ? sprintf((char *)m->text[p] + at, "%s%llu", word[p], (unsigned long long)k) : p == 5 ? sprintf((char *)m->text[p] + at, "{\"a\":\"f64\"}") : sprintf((char *)m->text[p] + at, "%u", (unsigned)(rng() % 99))); m->te[p][k] = at; }
    }
    for (uint64_t r = 0; r < rows; r++) {
        uint64_t a[5], n[5];
        for (int p = 0; p < 5; p++) { a[p] = r ? m->ends[p][r - 1] : 0; n[p] = m->ends[p][r] - a[p]; }
        if (!n[0]) continue;
        for (uint64_t k = 0; k < n[0]; k++) { m->is[a[0] + k] = rng() % 6 == 0 ? 2 : 0; for (int h = 0; h < 3; h++) m->hook[h][a[0] + k] = m_use(m, a[3], n[3], 2 + h); m->field[a[0] + k] = rng() % 100; m->fv[a[0] + k] = rng() % 3 != 0; }
        m->is[a[0] + rng() % n[0]] |= 1; m->is[a[0] + rng() % n[0]] |= 4;
        for (uint64_t k = a[1]; k < a[1] + n[1]; k++) {
            int64_t s = (int64_t)(rng() % (n[0] + 1)) - 1;
            if (s >= 0 && m->is[a[0] + (uint64_t)s] & 2) s = -1;
            m->s[k] = s; m->on[k] = n[2] ? rng() % 4 : 1 + rng() % 3; m->goes[k] = rng() % 4 ? 0 : m->on[k] ? rng() % 2 : rng() % 3;
            m->d[k] = m->goes[k] ? -1 : (int64_t)(rng() % n[0]); m->e[k] = m->on[k] ? -1 : (int64_t)(rng() % n[2]);
            m->hv[k] = m->on[k] == 1; m->val[k] = m->hv[k] ? rng() % 3 : 0; m->after[k] = m->on[k] == 2 ? 1 + rng() % 1000 : 0; m->prio[k] = rng() % 4; m->re[k] = rng() % 2;
            m->g[k] = m_use(m, a[3], n[3], 0); m->a[k] = m_use(m, a[3], n[3], 1); m->tf[k] = (int64_t)k;
        }
    }
    for (int p = 0; p < 5; p++) m->name[p] = m_text(m, p, "name", W5I_TEXT, m->n[p]);
    m->value = ints("value", m->val, M); m->value.valid = m->hv;
    m->sf[0] = ints("tries", m->field, N); m->sf[0].valid = m->fv; m->sf[1] = ints("start", m->field, N); m->tfield = ints("t", m->tf, M);
    m->about = m_text(m, 5, "about", W5I_DOCS, E); m->about.valid = m->pv; m->start = m_text(m, 6, "start", W5I_DOCS, V);
    m->m = (W5MachineIn){.ends = {m->ends[0], m->ends[1], m->ends[2], m->ends[3], m->ends[4]}, .unfit = (int)(rng() % 3), .failed = (int)(rng() % 3), .state_name = &m->name[0], .state_is = m->is, .enter = m->hook[0], .stay = m->hook[1], .exit = m->hook[2],
        .state_fields = m->sf, .n_state_fields = 2, .source = m->s, .target = m->d, .goes = m->goes, .on = m->on, .event = m->e, .guard = m->g, .action = m->a, .value = &m->value, .after = m->after, .priority = m->prio, .reenter = m->re,
        .transition_fields = &m->tfield, .n_transition_fields = 1, .event_name = &m->name[2], .internal = m->internal, .payload = &m->about, .function_name = &m->name[3], .function_for = m->use, .variable_name = &m->name[4], .variable_start = &m->start};
    m->in = (W5In){.name = (const uint8_t *)"machine", .name_len = 7, .kind = W5I_MACHINE, .rows = rows, .valid = m->valid, .machine = &m->m};
}
/* does given transition x (of all) come before y? */
static int m_before(const MSet *m, uint64_t x, uint64_t y) {
    const uint64_t s = (uint64_t)m->s[x], t = (uint64_t)m->s[y];
    return s != t ? s < t : m->m.priority && m->prio[x] != m->prio[y] ? m->prio[x] < m->prio[y] : x < y;
}
static void m_same(const char *what, const MSet *m, uint64_t start, uint64_t count) {
    W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er);
    W5Machine t;
    int all = 1, step = 1, doubt = 1;
    if (!r || w5sm_read(r, 0, start, count, &t, er, sizeof er)) { CHECK(0, "%s: %s", what, er); if (r) w5r_close(r); return; }
    all &= t.rows == count && t.unfit == m->m.unfit && t.failed == m->m.failed;
    for (uint64_t q = 0; all && q < count; q++) {
        uint64_t a[5], b[5], n[5];
        for (int p = 0; p < 5; p++) { a[p] = start + q ? m->ends[p][start + q - 1] : 0; n[p] = m->ends[p][start + q] - a[p]; b[p] = q ? t.ends[p][q - 1] : 0; all &= t.ends[p][q] - b[p] == n[p]; }
        all &= !t.valid || t.valid[q] == m->valid[start + q];
        for (int p = 0; all && p < 5; p++) for (uint64_t k = 0; p != 1 && k < n[p]; k++) {
            const uint64_t x = a[p] + k, f = x ? m->te[p][x - 1] : 0;
            all &= w5sm_find(&t, q, p, (const char *)m->text[p] + f, m->te[p][x] - f) == (int64_t)k;
        }
        for (uint64_t k = 0; all && k < n[0]; k++) {
            const uint64_t x = a[0] + k, y = b[0] + k;
            all &= t.state_is[y] == m->is[x] && t.enter[y] == m->hook[0][x] && t.stay[y] == m->hook[1][x] && t.exit[y] == m->hook[2][x] && (t.part[0].fields[0].valid ? t.part[0].fields[0].valid[y] : 1) == m->fv[x] && (!m->fv[x] || ((int64_t *)t.part[0].fields[0].data)[y] == m->field[x]);
        }
        for (uint64_t k = 0; all && k < n[2]; k++) all &= t.internal[b[2] + k] == m->internal[a[2] + k];
        for (uint64_t k = 0; all && k < n[3]; k++) all &= t.function_for[b[3] + k] == m->use[a[3] + k];
        for (uint64_t k = 0; all && k < n[1]; k++) {
            const uint64_t y = b[1] + k, x = a[1] + (t.order ? t.order[y] : k);
            all &= t.source[y] == m->s[x] && t.target[y] == m->d[x] && t.event[y] == m->e[x] && t.guard[y] == m->g[x] && t.action[y] == m->a[x] && t.goes[y] == m->goes[x] && t.on[y] == m->on[x] && t.reenter[y] == m->re[x] && t.after[y] == m->after[x]
                && (!t.priority || t.priority[y] == m->prio[x]) && (m->on[x] != 1 || ((int64_t *)t.value.data)[y] == m->val[x]) && ((int64_t *)t.part[1].fields[0].data)[y] == m->tf[x] && (!k || m_before(m, a[1] + (t.order ? t.order[y - 1] : k - 1), x));
        }
        /* the step, against all given transitions one by one */
        for (int z = 0; all && z < 12 && n[0]; z++) {
            const int64_t s = (int64_t)(rng() % n[0]);
            char v[8]; snprintf(v, sizeof v, "%d", (int)(rng() % 3));
            W5MachineGot got = {.on = (int)(rng() % 4), .event = n[2] ? (int64_t)(rng() % n[2]) : 0, .value = v, .value_len = 1, .waited = rng() % 1200};
            int64_t at = -1;
            uint64_t last = UINT64_MAX;
            for (int more = 1; more;) {
                uint64_t best = UINT64_MAX;
                if (!(m->is[a[0] + (uint64_t)s] & 2)) for (uint64_t x = a[1]; x < a[1] + n[1]; x++) {
                    if ((m->s[x] != s && m->s[x] != -1) || m->on[x] != got.on || (got.on == 0 && m->e[x] != got.event) || (got.on == 1 && m->val[x] != v[0] - '0') || (got.on == 2 && got.waited < m->after[x])) continue;
                    if ((last == UINT64_MAX || m_before(m, last, x)) && (best == UINT64_MAX || m_before(m, x, best))) best = x;
                }
                at = w5sm_next(&t, q, s, &got, at);
                step &= best == UINT64_MAX ? at == -1 : at >= 0 && a[1] + (t.order ? t.order[b[1] + (uint64_t)at] : (uint64_t)at) == best;
                more = step && at >= 0; last = best;
                if (!more) break;
                W5MachineStep o;
                const int64_t before = (int64_t)(rng() % (n[0] + 1)) - 1, chosen = (int64_t)(rng() % (n[0] + 1)) - 1, to = m->goes[best] == 0 ? m->d[best] : m->goes[best] == 1 ? before : chosen;
                const int rc = w5sm_go(&t, q, at, s, before, chosen, &o, er, sizeof er), moves = to != s || m->re[best];
                step &= to < 0 ? rc == -1 : !rc && o.state == to && o.previous == (moves ? s : before) && o.action == m->a[best] && o.exit == (moves ? m->hook[2][a[0] + (uint64_t)s] : -1)
                    && o.enter == (moves ? m->hook[0][a[0] + (uint64_t)to] : -1) && o.stay == (moves ? -1 : m->hook[1][a[0] + (uint64_t)s]);
            }
        }
        /* the doubts, turn after turn until nothing changes, and every pair */
        uint8_t *x = malloc(n[0] + 1), *y = malloc(n[1] + 1), *w = calloc(n[0] + 1, 1);
        int64_t sum = 0, got = w5sm_doubts(&t, q, x, y);
        if (n[0]) {
            for (uint64_t k = 0; k < n[0]; k++) w[k] = m->is[a[0] + k] & 1 || (m->is[a[0] + k] & 4 && (t.unfit == 2 || t.failed == 2));
            for (int more = 1; more;) {
                more = 0;
                for (uint64_t k = a[1]; k < a[1] + n[1]; k++) {
                    if (m->s[k] >= 0 && !w[m->s[k]]) continue;
                    for (uint64_t j = 0; j < n[0]; j++) if (!w[j] && (m->goes[k] == 2 || (!m->goes[k] && (uint64_t)m->d[k] == j))) w[j] = more = 1;
                }
            }
            for (uint64_t k = 0; k < n[0]; k++) { doubt &= x[k] == !w[k]; sum += !w[k]; }
            for (uint64_t k = 0; k < n[1]; k++) {
                const uint64_t i = b[1] + k; int hid = 0;
                for (uint64_t j = b[1]; j < i; j++) hid |= t.source[j] == t.source[i] && t.on[j] == t.on[i] && t.guard[j] < 0 && (t.on[i] == 0 ? t.event[j] == t.event[i] : t.on[i] == 2 ? t.after[j] <= t.after[i] : t.on[i] == 3);
                doubt &= y[k] == hid; sum += hid;
            }
            doubt &= got == sum;
        } else doubt &= got == -1;
        free(x); free(y); free(w);
    }
    CHECK(all && step && doubt, "%s: data %d step %d doubts %d", what, all, step, doubt);
    w5sm_free(&t);
    W5Val v;
    const int rc = w5r_values(r, 0, start, count, &v, er, sizeof er);
    CHECK(!rc && v.json, "%s: JSON: %s", what, er);
    if (!rc) w5v_free(&v);
    w5r_close(r);
}

/* states new (start), paid, sent (end), failed (fault). In the file: new: pay > paid (guard, action), 5 ns > failed; paid: send > sent, value 7 > paid again; any: back > the previous one */
static void m_small(MSet *m) {
    static const char *const names[5] = {"newpaidsentfailed", "", "paysendback", "okstorebellwaitbye", "total"};
    static const uint64_t ne[5][5] = {{3, 7, 11, 17}, {0}, {3, 7, 11}, {2, 7, 11, 15, 18}, {5}};
    static const uint8_t is[4] = {1, 0, 2, 4}, use[5] = {0, 1, 2, 3, 4}, on[5] = {0, 2, 0, 1, 0}, re[5] = {0, 0, 0, 1, 0};
    static const int64_t s[5] = {0, 0, 1, 1, -1}, d[5] = {1, 3, 2, 1, -1}, e[5] = {0, -1, 1, -1, 2}, h[3][4] = {{-1, 2, -1, -1}, {-1, 3, -1, -1}, {4, -1, -1, -1}};
    static const uint64_t n[5] = {4, 5, 3, 5, 1};
    m_make(m, 1, 40, 60, 1);                                           /* room enough; then the small one over it */
    for (int p = 0; p < 5; p++) {
        m->ends[p][0] = m->n[p] = n[p];
        m->text[p] = realloc(m->text[p], 64); m->te[p] = realloc(m->te[p], 64);
        memcpy(m->text[p], names[p], strlen(names[p])); memcpy(m->te[p], ne[p], 40); m->name[p] = m_text(m, p, "name", W5I_TEXT, n[p]);
    }
    uint8_t **b[] = {&m->is, &m->goes, &m->on, &m->re, &m->hv, &m->internal, &m->use, &m->fv, &m->pv};
    for (int k = 0; k < 9; k++) { *b[k] = realloc(*b[k], 16); memset(*b[k], 0, 16); }
    int64_t **i[] = {&m->hook[0], &m->hook[1], &m->hook[2], &m->s, &m->d, &m->e, &m->g, &m->a, &m->val, &m->field, &m->tf, (int64_t **)&m->after, (int64_t **)&m->prio};
    for (int k = 0; k < 13; k++) { *i[k] = realloc(*i[k], 64); memset(*i[k], 0, 64); }
    memcpy(m->is, is, 4); memcpy(m->use, use, 5); memcpy(m->on, on, 5); memcpy(m->re, re, 5); m->goes[4] = 1; m->hv[3] = 1; m->val[3] = 7; m->after[1] = 5; m->prio[1] = m->prio[3] = 1; m->internal[2] = 1; m->pv[0] = 1; m->fv[1] = 1; m->field[1] = 3;
    memcpy(m->s, s, 40); memcpy(m->d, d, 40); memcpy(m->e, e, 40); for (int k = 0; k < 3; k++) memcpy(m->hook[k], h[k], 32);
    for (int k = 0; k < 5; k++) { m->g[k] = m->a[k] = -1; m->tf[k] = k; } m->g[0] = 0; m->a[0] = 1;
    m->text[5] = realloc(m->text[5], 64); m->te[5] = realloc(m->te[5], 64); memcpy(m->text[5], "{\"a\":\"f64\"}", 11); for (int k = 0; k < 3; k++) m->te[5][k] = 11;
    m->text[6] = realloc(m->text[6], 64); m->te[6] = realloc(m->te[6], 64); memcpy(m->text[6], "10", 2); m->te[6][0] = 2;
    m->value = ints("value", m->val, 5); m->value.valid = m->hv; m->sf[0] = ints("tries", m->field, 4); m->sf[0].valid = m->fv; m->sf[1] = ints("start", m->field, 4); m->tfield = ints("t", m->tf, 5);
    m->about = m_text(m, 5, "about", W5I_DOCS, 3); m->about.valid = m->pv; m->start = m_text(m, 6, "start", W5I_DOCS, 1);
    m->m.state_is = m->is; m->m.enter = m->hook[0]; m->m.stay = m->hook[1]; m->m.exit = m->hook[2]; m->m.source = m->s; m->m.target = m->d; m->m.goes = m->goes; m->m.on = m->on; m->m.event = m->e; m->m.guard = m->g; m->m.action = m->a;
    m->m.after = m->after; m->m.priority = m->prio; m->m.reenter = m->re; m->m.internal = m->internal; m->m.function_for = m->use; m->m.unfit = W5SM_ERROR; m->m.failed = W5SM_TO_FAULT; m->m.n_state_fields = 1;
}
static int m_hand(Hand *h, const MSet *m) {
    W5Opt o; w5_options(&o, 3, 100, 0, 0, 1, 0);
    memset(h, 0, sizeof *h);
    if (!(h->b = w5b_build(&m->in, 1, &o, NULL, 0, er, sizeof er))) return -1;
    h->c = w5b_cols(h->b, &h->n); h->s = w5b_spaces(h->b, &h->ns);
    return 0;
}
static void m_rule(const char *what, int how, int table, int role, uint64_t at, uint64_t v, int want) {
    MSet m; Hand h; char why[400];
    m_small(&m);
    if (m_hand(&h, &m)) { CHECK(0, "%s: %s", what, er); m_free(&m); return; }
    W5Col *c = g_part(&h, table, role);
    if (!c) CHECK(0, "%s: the part is not there", what);
    else {
        if (how == NUMBER) set(c, at, v);
        if (how == ROLE) c->role = (uint8_t)v;
        if (how == TAIL) c->tail[at] = (uint8_t)v;
        if (how == ELEM) { if (v < 0xE0) c->elem = (uint32_t)v; c->dtype = (uint32_t)v; }
        if (hand_write(&h)) CHECK(want == 0, "%s: %s", what, er);
        else { int got = both(what, why); CHECK(got == want, "%s: %s", what, got ? "accepted" : why); }
    }
    w5b_free(h.b); m_free(&m);
}
static void m_rules(void) {
    const int S = W5R_NODES, T = W5R_EDGES, E = W5R_EVENTS, F = W5R_FUNCTIONS, V = W5R_VARIABLES;
    m_rule("whole", NOTHING, 0, -1, 0, 0, 1);
    m_rule("a second start", NUMBER, S, W5R_IS, 1, 1, 0); m_rule("no start", NUMBER, S, W5R_IS, 0, 0, 0); m_rule("a second fault", NUMBER, S, W5R_IS, 1, 4, 0); m_rule("no fault, but the settings want one", NUMBER, S, W5R_IS, 3, 0, 0);
    m_rule("a state of kind 8", NUMBER, S, W5R_IS, 1, 8, 0); m_rule("a way out of an end", NUMBER, S, W5R_IS, 1, 2, 0); m_rule("start and fault in one", NUMBER, S, W5R_IS, 0, 5, 0);
    m_rule("out falls", NUMBER, S, W5R_OUT, 1, 1, 0); m_rule("out too large", NUMBER, S, W5R_OUT, 3, 6, 0); m_rule("the end state has one", NUMBER, S, W5R_OUT, 2, 5, 0); m_rule("the fault state has one", NUMBER, S, W5R_OUT, 3, 5, 1);
    m_rule("enter is a guard", NUMBER, S, W5R_ENTER, 0, 1, 0); m_rule("enter is not there", NUMBER, S, W5R_ENTER, 0, 6, 0); m_rule("enter", NUMBER, S, W5R_ENTER, 0, 3, 1); m_rule("stay is an exit", NUMBER, S, W5R_STAY, 0, 5, 0); m_rule("exit is an enter", NUMBER, S, W5R_EXIT, 0, 3, 0);
    m_rule("rule 32", NUMBER, T, W5R_RULE, 0, 32, 0); m_rule("goes 3", NUMBER, T, W5R_RULE, 4, 3, 0); m_rule("goes back, with a target", NUMBER, T, W5R_RULE, 0, 1, 0); m_rule("by event, without one", NUMBER, T, W5R_RULE, 1, 2 | 2 << 2, 0); m_rule("by event", NUMBER, T, W5R_RULE, 4, 2, 1);
    m_rule("on nothing, with an event", NUMBER, T, W5R_RULE, 0, 3 << 2, 0); m_rule("on a value, without one", NUMBER, T, W5R_RULE, 1, 1 << 2, 0); m_rule("on nothing, with a value", NUMBER, T, W5R_RULE, 3, 3 << 2, 0); m_rule("on nothing, with a time", NUMBER, T, W5R_RULE, 1, 3 << 2, 0);
    m_rule("target too large", NUMBER, T, W5R_TARGET, 0, 5, 0); m_rule("no target", NUMBER, T, W5R_TARGET, 0, 0, 0); m_rule("another target", NUMBER, T, W5R_TARGET, 0, 4, 1); m_rule("event too large", NUMBER, T, W5R_EVENT, 0, 4, 0); m_rule("no event", NUMBER, T, W5R_EVENT, 0, 0, 0); m_rule("event of a time", NUMBER, T, W5R_EVENT, 1, 1, 0);
    m_rule("no time", NUMBER, T, W5R_AFTER, 1, 0, 0); m_rule("time of an event", NUMBER, T, W5R_AFTER, 0, 1, 0); m_rule("guard is an action", NUMBER, T, W5R_GUARD, 1, 2, 0); m_rule("guard too large", NUMBER, T, W5R_GUARD, 1, 99, 0); m_rule("action is a guard", NUMBER, T, W5R_ACTION, 1, 1, 0); m_rule("priority falls", NUMBER, T, W5R_PRIORITY, 0, 2, 0);
    m_rule("a function for 5", NUMBER, F, W5R_FOR, 0, 5, 0); m_rule("a guard for something else", NUMBER, F, W5R_FOR, 0, 1, 0); m_rule("internal 2", NUMBER, E, W5R_INTERNAL, 0, 2, 0);
    for (int p = 0; p < 5; p++) { static const int t[5] = {W5R_NODES, W5R_EDGES, W5R_EVENTS, W5R_FUNCTIONS, W5R_VARIABLES}; m_rule("parts of no machine", NUMBER, t[p], W5R_ENDS, 0, 0, 0); m_rule("a table is a tree", ELEM, t[p], -1, 0, 0xED, 0); m_rule("a table is a field", ROLE, t[p], -1, 0, W5R_VALUES, 0); }
    m_rule("settings: version", TAIL, 0, -1, 12, '2', 0); m_rule("settings: policy", TAIL, 0, -1, 26, 'x', 0);
    m_rule("states twice", ROLE, T, -1, 0, W5R_NODES, 0); m_rule("no name", ROLE, S, W5R_KEY, 0, W5R_KIND, 0); m_rule("a target of a state", ROLE, S, W5R_ENTER, 0, W5R_TARGET, 0); m_rule("no rule", ROLE, T, W5R_RULE, 0, W5R_BACK, 0); m_rule("guard twice", ROLE, T, W5R_ACTION, 0, W5R_GUARD, 0);
    m_rule("payload as a field", ROLE, E, W5R_ABOUT, 0, W5R_VALUES, 0); m_rule("payload as a value", ROLE, E, W5R_ABOUT, 0, W5R_VALUE, 0); m_rule("start as a payload of a function", ROLE, V, W5R_ABOUT, 0, W5R_FOR, 0); m_rule("a graph with states", ELEM, 0, -1, 0, 0xEE, 0); m_rule("a tree with states", ELEM, 0, -1, 0, 0xED, 0); m_rule("a table with states", ELEM, 0, -1, 0, 0xEC, 0);
}
static void m_refused(const char *what, MSet *m, const char *why) { const int rc = put(&m->in, 1, 1); CHECK(rc && strstr(er, why), "%s: %s", what, rc ? er : "accepted"); m_free(m); }
static void m_inputs(void) {
    MSet m;
    m_small(&m); m.is[1] = 1; m_refused("two starts", &m, "state 1: a second start"); m_small(&m); m.is[0] = 0; m_refused("no start", &m, "no start state"); m_small(&m); m.is[3] = 0; m_refused("no fault", &m, "no fault state");
    m_small(&m); m.s[1] = 2; m_refused("leaves an end", &m, "transition 1: it leaves an end state"); m_small(&m); m.d[0] = 4; m_refused("target outside", &m, "transition 0: its target"); m_small(&m); m.d[4] = 0; m_refused("target and previous", &m, "transition 4: its target");
    m_small(&m); m.e[0] = 3; m_refused("event outside", &m, "its event is not there"); m_small(&m); m.after[1] = 0; m_refused("no time", &m, "a time belongs"); m_small(&m); m.hv[3] = 0; m_refused("no value", &m, "a value belongs"); m_small(&m); m.g[0] = 1; m_refused("an action as a guard", &m, "it names a function");
    m_small(&m); m.te[0][1] = 3; m_refused("no name", &m, "state 1 has no name"); m_small(&m); memcpy(m.text[2], "paypay", 6); m.te[2][1] = 6; m_refused("name twice", &m, "event 1: it has the name of event 0"); m_small(&m); m.valid[0] = 0; m_refused("null with states", &m, "a null has");
    m_small(&m); m.m.unfit = 3; m_refused("policy 3", &m, "no such policy"); m_small(&m); m.m.variable_start = &m.name[4]; m_refused("start is no JSON", &m, "JSON documents"); m_small(&m); m.m.state_name = NULL; m_refused("no names", &m, "needs a name");
    m_small(&m);
    W5Write w = {.level = -1, .safe = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20};
    CHECK(w5_write(path, &m.in, 1, &w, er, sizeof er) && strstr(er, "state machines"), "a safe file: %s", er);
    m_free(&m);
}
static void m_special(void) {
    MSet m;
    m_small(&m);
    CHECK(!put(&m.in, 1, 3), "small: %s", er); CHECK(both("small", NULL) == 1, "small"); m_same("small", &m, 0, 1);
    json("small", "{\"states\":[{\"id\":\"new\",\"start\":true,\"exit\":\"bye\",\"tries\":null},{\"id\":\"paid\",\"enter\":\"bell\",\"stay\":\"wait\",\"tries\":3},{\"id\":\"sent\",\"end\":true,\"tries\":null},{\"id\":\"failed\",\"fault\":true,\"tries\":null}],"
         "\"transitions\":[{\"source\":\"new\",\"target\":\"paid\",\"on\":\"event\",\"event\":\"pay\",\"guard\":\"ok\",\"action\":\"store\",\"priority\":0,\"t\":0},{\"source\":\"new\",\"target\":\"failed\",\"on\":\"time\",\"after\":5,\"priority\":1,\"t\":1},"
         "{\"source\":\"paid\",\"target\":\"sent\",\"on\":\"event\",\"event\":\"send\",\"priority\":0,\"t\":2},{\"source\":\"paid\",\"target\":\"paid\",\"on\":\"value\",\"value\":7,\"reenter\":true,\"priority\":1,\"t\":3},"
         "{\"source\":null,\"goes\":\"previous\",\"on\":\"event\",\"event\":\"back\",\"priority\":0,\"t\":4}],"
         "\"events\":[{\"id\":\"pay\",\"payload\":{\"a\":\"f64\"}},{\"id\":\"send\"},{\"id\":\"back\",\"internal\":true}],"
         "\"functions\":[{\"id\":\"ok\",\"for\":\"guard\"},{\"id\":\"store\",\"for\":\"action\"},{\"id\":\"bell\",\"for\":\"enter\"},{\"id\":\"wait\",\"for\":\"stay\"},{\"id\":\"bye\",\"for\":\"exit\"}],"
         "\"variables\":[{\"id\":\"total\",\"start\":10}],\"unfit\":\"error\",\"failed\":\"fault\"}");
    m_free(&m);
    /* every transition waits for a value: no nulls; valid given and left out */
    for (int z = 0; z < 2; z++) {
        m_small(&m);
        for (int k = 0; k < 5; k++) { m.on[k] = 1; m.goes[k] = 0; m.d[k] = 1; m.e[k] = -1; m.after[k] = 0; m.hv[k] = 1; }
        if (z) m.value.valid = NULL;
        CHECK(!put(&m.in, 1, 3), "values: %s", er); CHECK(both("values", NULL) == 1, "values"); m_same("values", &m, 0, 1); m_free(&m);
    }
    m_make(&m, 0, 1, 1, 1); CHECK(!put(&m.in, 1, 3), "no rows: %s", er); CHECK(both("no rows", NULL) == 1, "no rows"); m_free(&m);
    m_make(&m, 3, 2, 2, 1); memset(m.valid, 0, 3); for (int p = 0; p < 5; p++) memset(m.ends[p], 0, 24); m.m = (W5MachineIn){.ends = {m.ends[0]}}; CHECK(!put(&m.in, 1, 3), "only nulls: %s", er); CHECK(both("only nulls", NULL) == 1, "only nulls"); m_free(&m);
    /* the least a machine can be */
    m_small(&m); m.ends[0][0] = 1; m.name[0].rows = 1; m.m = (W5MachineIn){.ends = {m.ends[0]}, .state_name = &m.name[0], .state_is = m.is};
    CHECK(!put(&m.in, 1, 3), "one state: %s", er); CHECK(both("one state", NULL) == 1, "one state"); json("one state", "{\"states\":[{\"id\":\"new\",\"start\":true}],\"transitions\":[],\"unfit\":\"ignore\",\"failed\":\"ignore\"}"); m_free(&m);
    /* sorted by another column; more rows; changes; verify of the tools */
    m_make(&m, 40, 9, 20, 1);
    int64_t n[40]; for (int k = 0; k < 40; k++) n[k] = 40 - k;
    W5In two[2] = {m.in, ints("n", n, 40)};
    W5Write w = {.level = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20, .cluster_by = (const uint8_t *)"n", .cluster_len = 1};
    remove(path); CHECK(!w5_write(path, two, 2, &w, er, sizeof er), "clustered: %s", er); CHECK(both("clustered", NULL) == 1, "clustered");
    W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er); W5Machine t;
    if (r && !w5sm_read(r, 0, 0, 40, &t, er, sizeof er)) {
        int ok = 1;
        for (int q = 0; q < 40; q++) {
            const int o = 39 - q; uint64_t f[5], e[5];
            for (int p = 0; p < 5; p++) { f[p] = o ? m.ends[p][o - 1] : 0; e[p] = q ? t.ends[p][q - 1] : 0; ok &= t.ends[p][q] - e[p] == m.ends[p][o] - f[p]; }
            for (uint64_t k = 0; ok && k < t.ends[0][q] - e[0]; k++) ok &= t.state_is[e[0] + k] == m.is[f[0] + k] && t.enter[e[0] + k] == m.hook[0][f[0] + k];
            for (uint64_t k = 0; ok && k < t.ends[1][q] - e[1]; k++) { const uint64_t x = f[1] + (t.order ? t.order[e[1] + k] : k); ok &= t.source[e[1] + k] == m.s[x] && t.target[e[1] + k] == m.d[x] && ((int64_t *)t.part[1].fields[0].data)[e[1] + k] == m.tf[x]; }
        }
        CHECK(ok, "clustered: order"); w5sm_free(&t);
    } else CHECK(0, "clustered: %s", er);
    if (r) w5r_close(r);
    w.cluster_by = NULL; w.cluster_len = 0;
    CHECK(!put(&m.in, 1, 1) && !w5_append(path, &m.in, 1, &w, NULL, er, sizeof er), "append: %s", er);
    CHECK(!w5_delete(path, 0, 1, &w, er, sizeof er), "delete: %s", er);
    VuReport rep;
    CHECK(!vu_validate(path, NULL, NULL, &rep, er, sizeof er) && rep.ok && rep.rows == 79, "validate: %s", rep.json.p ? (const char *)rep.json.p : er);
    vu_report_free(&rep); m_free(&m);
    /* a graph whose nodes hold a machine each */
    GSet g; m_make(&m, 5, 4, 6, 1); g_make(&g, 1, 5, 9, W5G_PAIRS, W5G_OUT, 0, 0); g.g.node_fields = &m.in;
    CHECK(!put(&g.in, 1, 3), "machines in a graph: %s", er); CHECK(both("machines in a graph", NULL) == 1, "machines in a graph"); g_free(&g); m_free(&m);
}
static void m_damaged(uint64_t many) {
    uint64_t taken = 0;
    char why[400], name[60];
    for (uint64_t k = 0; k < many; k++) {
        MSet m; Hand h;
        m_make(&m, 1 + rng() % 5, 1 + rng() % 8, rng() % 20, rng() % 5 != 0);
        if (rng() % 2) { m.m.n_state_fields = m.m.n_transition_fields = 0; m.m.priority = NULL; }
        if (m_hand(&h, &m)) { CHECK(0, "%s", er); m_free(&m); continue; }
        for (int z = 1 + (int)(rng() % 2); z--;) {
            W5Col *c = &h.c[rng() % h.n];
            for (int q = 0; q < 6 && !(c->parent != W5_NONE && c->parent && h.c[c->parent].parent == 0); q++) c = &h.c[rng() % h.n];
            const uint64_t what = rng() % 24;
            if (what == 0) c->role = (uint8_t)(rng() % 2 ? 47 + rng() % 18 : rng() % 34);
            else if (what == 1) { const uint32_t v = (uint32_t)(rng() % h.ns); if (h.s[v].rows <= h.s[c->space].rows && !c->ndims) { c->space = v; c->rows = h.s[v].rows; if (c->has_data) c->data.n = c->rows; } }
            else if (what == 2 && c->dtype == 0xEF) c->tail[rng() % c->tail_len] ^= (uint8_t)(1u << rng() % 7);
            else if (what == 3) c->nulls = rng() % 2;
            else if (what == 4 && c->parent != W5_NONE) c->parent = (uint32_t)(rng() % (uint64_t)(c - h.c));
            else if (what == 5 && !c->has_data) c->dtype = 0xEA + (uint32_t)(rng() % 6);
            else if (c->has_data && c->data.n) { uint64_t at = rng() % c->data.n, v = get(c, at); set(c, at, rng() % 3 == 0 ? rng() % 30 : rng() % 2 ? v + 1 : v - 1); }
        }
        snprintf(name, sizeof name, "damaged %llu", (unsigned long long)k);
        if (!hand_write(&h)) {
            int got = both(name, why);
            taken += got == 1;
            if (got == 1) { W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er); W5Val v; if (r && !w5r_values(r, 0, 0, w5r_rows(r), &v, er, sizeof er)) w5v_free(&v); if (r) w5r_close(r); }
        }
        w5b_free(h.b); m_free(&m);
    }
    printf("damaged: %llu, still whole machines: %llu, refused for something else than its machines: %llu\n", (unsigned long long)many, (unsigned long long)taken, (unsigned long long)others);
}
#ifndef MACHINES_NO_MAIN
int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 1500;
    const char *of = n > 3 ? a[3] : "rtd";
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    snprintf(path, sizeof path, "%s/machines_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    if (strchr(of, 'r')) { m_rules(); CHECK(!others, "%llu rules that the checker did not see", (unsigned long long)others); m_inputs(); m_special(); }
    for (uint64_t k = 0; strchr(of, 't') && k < many / 4; k++) {
        MSet m; char what[80];
        m_make(&m, k % 9 ? 1 + rng() % 30 : 1, k % 9 ? 1 + rng() % 12 : 300, k % 9 ? rng() % 40 : 2000, k % 5 != 0);
        if (k % 3 == 0) m.m.priority = NULL;
        snprintf(what, sizeof what, "random %llu", (unsigned long long)k);
        CHECK(!put(&m.in, 1, k % 7 ? 1 : 9), "%s: %s", what, er); CHECK(both(what, NULL) == 1, "%s", what);
        m_same(what, &m, 0, m.rows);
        uint64_t at = rng() % m.rows; m_same(what, &m, at, 1 + rng() % (m.rows - at));
        m_free(&m);
    }
    if (strchr(of, 'd')) m_damaged(many);
    remove(path);
    printf("machines: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
#endif
