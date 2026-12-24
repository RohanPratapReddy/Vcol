/* utils/statemachine/statemachine.c: state machines as values of a column (SPEC 19.18): from the arrays of a caller to stored columns, back, and what the definition says about the next
 * step. Part of vcol.c, which includes it after tree.c and graph.c and uses their helpers. No function named in a machine is called here. */
#include "statemachine.h"

static const char *const SM_POLICY[] = {"ignore", "error", "fault"}, *const SM_PART[] = {"state", "transition", "event", "function", "variable"};
static const char *const SM_GOES[] = {"fixed", "previous", "by event"}, *const SM_ON[] = {"event", "value", "time", "nothing"}, *const SM_FOR[] = {"guard", "action", "enter", "stay", "exit"};
static const uint8_t SM_ROLE[] = {NODES, EDGES, EVENTS, FUNCTIONS, VARIABLES};
static int machine_text(char out[80], int unfit, int failed) { return snprintf(out, 80, "{\"machine\": 1, \"unfit\": \"%s\", \"failed\": \"%s\"}", SM_POLICY[unfit], SM_POLICY[failed]); }

/* ---------------------------------------------------------------- the rules of one machine: the writer asks them of the caller, the reader of the file */

typedef struct {
    uint64_t n[W5SM_PARTS];
    const uint8_t *is; const int64_t *hook[3];                         /* enter, stay, exit */
    const int64_t *source, *target, *event, *guard, *action;
    const uint8_t *goes, *on, *has_value, *reenter; const uint64_t *after, *priority;          /* has_value NULL: none */
    const uint8_t *internal, *use;
    int unfit, failed;
} SmView;
/* -> NULL, or what is wrong; *where: the state or transition, *part: which of them */
static const char *machine_check(const SmView *v, uint64_t *where, int *part) {
    const uint64_t n = v->n[W5SM_STATES], f = v->n[W5SM_FUNCTIONS];
    int starts = 0, faults = 0;
    *part = W5SM_FUNCTIONS;
    for (uint64_t k = 0; k < f; k++) { *where = k; if (v->use[k] > W5SM_EXIT) return "no such use of a function"; }
    *part = W5SM_EVENTS;
    for (uint64_t k = 0; k < v->n[W5SM_EVENTS]; k++) { *where = k; if (v->internal[k] > 1) return "internal is 0 or 1"; }
    *part = W5SM_STATES;
    for (uint64_t k = 0; k < n; k++) {
        *where = k;
        if (v->is[k] > 7) return "no such kind of state";
        starts += v->is[k] & 1; faults += v->is[k] >> 2;
        if (starts > 1) return "a second start state";
        if (faults > 1) return "a second fault state";
        for (int h = 0; h < 3; h++) { const int64_t x = v->hook[h][k]; if (x < -1 || (x >= 0 && ((uint64_t)x >= f || v->use[x] != W5SM_ENTER + h))) return "it names a function that is not there or is for something else"; }
    }
    *where = 0;
    if (!starts) return "the machine has no start state";
    if (!faults && (v->unfit == W5SM_TO_FAULT || v->failed == W5SM_TO_FAULT)) return "the machine has no fault state to go to";
    *part = W5SM_TRANSITIONS;
    for (uint64_t k = 0; k < v->n[W5SM_TRANSITIONS]; k++) {
        const int64_t s = v->source[k], d = v->target[k], e = v->event[k];
        *where = k;
        if (s < -1 || (s >= 0 && (uint64_t)s >= n)) return "its source is not a state";
        if (s >= 0 && v->is[s] & W5SM_END) return "it leaves an end state";
        if (v->goes[k] > W5SM_BY_EVENT || v->on[k] > W5SM_ON_NOTHING || v->reenter[k] > 1) return "no such kind of transition";
        if (d < -1 || (d >= 0 && (uint64_t)d >= n) || (d >= 0) != (v->goes[k] == W5SM_FIXED)) return "its target is not a state, or it has one although it goes elsewhere";
        if (e < -1 || (e >= 0 && (uint64_t)e >= v->n[W5SM_EVENTS]) || (e >= 0) != (v->on[k] == W5SM_ON_EVENT)) return "its event is not there, or it has one although it waits for something else";
        if (v->goes[k] == W5SM_BY_EVENT && v->on[k] != W5SM_ON_EVENT) return "the event chooses its target, but it waits for no event";
        if ((v->after[k] > 0) != (v->on[k] == W5SM_ON_TIME)) return "a time belongs to a transition that waits for it, and to no other";
        if ((v->has_value && v->has_value[k]) != (v->on[k] == W5SM_ON_VALUE)) return "a value belongs to a transition that waits for it, and to no other";
        for (int z = 0; z < 2; z++) { const int64_t x = (z ? v->action : v->guard)[k]; if (x < -1 || (x >= 0 && ((uint64_t)x >= f || v->use[x] != W5SM_GUARD + z))) return "it names a function that is not there or is for something else"; }
    }
    return NULL;
}

/* ---------------------------------------------------------------- writing */

typedef struct { const int64_t *source; const uint64_t *priority; } SmOrder;
static int machine_sort(const void *x, const void *y, void *p) {
    const SmOrder *o = (const SmOrder *)p;
    const uint64_t a = *(const uint64_t *)x, b = *(const uint64_t *)y, s = (uint64_t)o->source[a], t = (uint64_t)o->source[b];      /* -1, any state: the largest */
    if (s != t) return s < t ? -1 : 1;
    if (o->priority && o->priority[a] != o->priority[b]) return o->priority[a] < o->priority[b] ? -1 : 1;
    return (a > b) - (a < b);
}
/* numbers of which none (-1) is kept as 0 and k as k + 1; left out when there are only -1 */
static void machine_refs(W5B *b, uint32_t c, uint32_t s, const char *name, uint8_t role, const int64_t *v, uint64_t n, const uint64_t *old, uint64_t *tmp, int always) {
    uint64_t any = 0;
    for (uint64_t k = 0; k < n; k++) any |= tmp[k] = (uint64_t)(v[old ? old[k] : k] + 1);
    if (any || always) tree_part(b, c, s, name, role, tmp, n);
}
static int machine_docs(const W5In *x, uint64_t n) { return !x || (x->kind == W5I_DOCS && !x->yaml && !x->mode && x->rows == n); }
static int machine_col(W5B *b, const W5In *in, const At *at) {
    const W5MachineIn *t = in->machine;
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t rows = in->rows;
    uint64_t total[W5SM_PARTS] = {0}, most = 0;
    if (!t && in->bytes) return bld_fail(b, "column '%.*s': trees, graphs and state machines cannot be changed or written again yet", cl, in->name);
    if (!t || !t->ends[W5SM_STATES]) return bld_fail(b, "column '%.*s': no state machines given", cl, in->name);
    for (int p = 0; p < W5SM_PARTS; p++) { if (t->ends[p] && graph_ends(b, in, t->ends[p], SM_PART[p], &total[p])) return -1; if (total[p] > most) most = total[p]; }
    const uint64_t ns = total[W5SM_STATES], nt = total[W5SM_TRANSITIONS], ne = total[W5SM_EVENTS], nf = total[W5SM_FUNCTIONS], nv = total[W5SM_VARIABLES];
    if (t->unfit < 0 || t->unfit > W5SM_TO_FAULT || t->failed < 0 || t->failed > W5SM_TO_FAULT) return bld_fail(b, "column '%.*s': no such policy", cl, in->name);
    if ((ns && !t->state_is) || (nt && (!t->source || !t->target)) || (nf && !t->function_for)) return bld_fail(b, "column '%.*s': what states are, where transitions go and what functions are for must be given", cl, in->name);
    static const uint64_t no_ends[1] = {0};
    static const W5In no_names = {.kind = W5I_TEXT, .bytes = (const uint8_t *)"", .ends = no_ends};
    const W5In *const names[W5SM_PARTS] = {ns ? t->state_name : &no_names, NULL, t->event_name, t->function_name, t->variable_name};
    for (int p = 0; p < W5SM_PARTS; p++) {
        const W5In *x = names[p];
        if (p == W5SM_TRANSITIONS || !total[p]) continue;
        if (!x || x->kind != W5I_TEXT || x->rows != total[p]) return bld_fail(b, "column '%.*s': every %s needs a name, a text", cl, in->name, SM_PART[p]);
        for (uint64_t k = 0; k < total[p]; k++) if ((x->valid && !x->valid[k]) || x->ends[k] == (k ? x->ends[k - 1] : 0)) return bld_fail(b, "column '%.*s': %s %llu has no name", cl, in->name, SM_PART[p], (unsigned long long)k);
    }
    if (part_inputs(b, in, "state", NULL, NULL, t->state_fields, t->n_state_fields, ns) || part_inputs(b, in, "transition", NULL, NULL, t->transition_fields, t->n_transition_fields, nt)) return -1;
    if (!machine_docs(t->payload, ne) || !machine_docs(t->variable_start, nv)) return bld_fail(b, "column '%.*s': payloads of events and starting values of variables are JSON documents, one for each", cl, in->name);
    if (t->value && (t->value->rows != nt)) return bld_fail(b, "column '%.*s': values of transitions are given for each transition, null where it waits for none", cl, in->name);

    int rc = -1, moved = 0;
    /* what the caller left out, made whole */
    int64_t *none = (int64_t *)w5_alloc(most * 8 + 8);
    uint64_t *zero = (uint64_t *)w5_zalloc(most * 8 + 8), *old = (uint64_t *)w5_alloc(nt * 8 + 8), *tmp = (uint64_t *)w5_alloc((most > rows ? most : rows) * 8 + 8), *out = (uint64_t *)w5_alloc(ns * 8 + 8);
    memset(none, 0xFF, most * 8 + 8);
    const uint8_t *zb = (const uint8_t *)zero;
    uint8_t *ones = (uint8_t *)w5_alloc(nt + 1);
    memset(ones, 1, nt + 1);
    SmView all = {.is = t->state_is, .hook = {t->enter ? t->enter : none, t->stay ? t->stay : none, t->exit ? t->exit : none}, .source = t->source, .target = t->target, .event = t->event ? t->event : none,
                  .guard = t->guard ? t->guard : none, .action = t->action ? t->action : none, .goes = t->goes ? t->goes : zb, .on = t->on ? t->on : zb, .has_value = !t->value ? NULL : t->value->valid ? t->value->valid : ones,
                  .reenter = t->reenter ? t->reenter : zb, .after = t->after ? t->after : zero, .internal = t->internal ? t->internal : zb, .use = t->function_for, .unfit = t->unfit, .failed = t->failed};
    for (uint64_t r = 0; r < rows; r++) {
        uint64_t a[W5SM_PARTS];
        SmView v = all;
        for (int p = 0; p < W5SM_PARTS; p++) { a[p] = r && t->ends[p] ? t->ends[p][r - 1] : 0; v.n[p] = t->ends[p] ? t->ends[p][r] - a[p] : 0; }
        if (in->valid && !in->valid[r]) continue;
        const uint64_t s = a[W5SM_STATES], e = a[W5SM_TRANSITIONS], m = v.n[W5SM_TRANSITIONS];
        v.is += s; for (int h = 0; h < 3; h++) v.hook[h] += s;
        v.source += m ? e : 0; v.target += m ? e : 0; v.event += e; v.guard += e; v.action += e; v.goes += e; v.on += e; v.reenter += e; v.after += e;
        if (v.has_value) v.has_value += e;
        v.internal += a[W5SM_EVENTS]; if (v.use) v.use += a[W5SM_FUNCTIONS];
        uint64_t where = 0, x, y; int part = 0;
        const char *no = machine_check(&v, &where, &part);
        if (no) { bld_fail(b, "column '%.*s', row %llu, %s %llu: %s", cl, in->name, (unsigned long long)r, SM_PART[part], (unsigned long long)where, no); goto out; }
        for (int p = 0; p < W5SM_PARTS; p++) if (names[p] && part_twice(names[p], a[p], v.n[p], tmp, &x, &y)) { bld_fail(b, "column '%.*s', row %llu, %s %llu: it has the name of %s %llu", cl, in->name, (unsigned long long)r, SM_PART[p], (unsigned long long)(y - a[p]), SM_PART[p], (unsigned long long)(x - a[p])); goto out; }
        SmOrder o = {v.source, t->priority ? t->priority + e : NULL};
        for (uint64_t k = 0; k < m; k++) old[e + k] = k;
        v9_qsort_r(old + e, m, 8, machine_sort, &o);
        for (uint64_t k = 0; k < v.n[W5SM_STATES]; k++) out[s + k] = 0;
        for (uint64_t k = 0; k < m; k++) { moved |= old[e + k] != k; if (v.source[k] >= 0) out[s + (uint64_t)v.source[k]]++; }
        for (uint64_t k = 1; k < v.n[W5SM_STATES]; k++) out[s + k] += out[s + k - 1];
    }

    char text[80];
    Kw kw = {0};
    machine_text(text, t->unfit, t->failed);
    kw.tail = text_of(b, text, &kw.tail_len);
    const uint32_t i = add_at(b, at, W5T_MACHINE, NULL, NULL, 0, &kw);
    valid_col(b, i, at->space, in->valid, rows);
    for (int p = 0; p < W5SM_PARTS; p++) {
        static const char *const label[] = {"states", "transitions", "events", "functions", "variables"};
        if (p > W5SM_TRANSITIONS && !total[p]) continue;               /* what no machine has is left out */
        At c;
        c.name = kid(b, i, label[p], (uint32_t)strlen(label[p]), &c.nl); c.parent = i; c.space = at->space; c.role = SM_ROLE[p];
        const uint32_t q = add_at(b, &c, W5T_TABLE, NULL, NULL, 0, NULL);
        for (uint64_t r = 0; r < rows; r++) tmp[r] = t->ends[p] ? t->ends[p][r] - (r ? t->ends[p][r - 1] : 0) : 0;
        const uint32_t s = ends_col(b, q, at->space, tmp, rows);
        const W5In *extra = NULL; int role = 0;
        if (p == W5SM_STATES) {
            for (uint64_t k = 0; k < ns; k++) tmp[k] = t->state_is[k];
            tree_part(b, q, s, "is", W5R_IS, tmp, ns);
            tree_part(b, q, s, "out", W5R_OUT, out, ns);
            machine_refs(b, q, s, "enter", W5R_ENTER, all.hook[0], ns, NULL, tmp, 0);
            machine_refs(b, q, s, "stay", W5R_STAY, all.hook[1], ns, NULL, tmp, 0);
            machine_refs(b, q, s, "exit", W5R_EXIT, all.hook[2], ns, NULL, tmp, 0);
        } else if (p == W5SM_TRANSITIONS) {
            if (moved) tree_part(b, q, s, "order", W5R_ORDER, old, nt);
            for (uint64_t r = 0, e = 0; t->ends[p] && r < rows; e = t->ends[p][r++]) for (uint64_t k = e; k < t->ends[p][r]; k++) old[k] += e;      /* rows of all transitions */
            for (uint64_t k = 0; k < nt; k++) tmp[k] = (uint64_t)all.goes[old[k]] | (uint64_t)all.on[old[k]] << 2 | (uint64_t)all.reenter[old[k]] << 4;
            tree_part(b, q, s, "rule", W5R_RULE, tmp, nt);
            machine_refs(b, q, s, "target", W5R_TARGET, t->target, nt, old, tmp, 1);
            machine_refs(b, q, s, "event", W5R_EVENT, all.event, nt, old, tmp, 0);
            machine_refs(b, q, s, "guard", W5R_GUARD, all.guard, nt, old, tmp, 0);
            machine_refs(b, q, s, "action", W5R_ACTION, all.action, nt, old, tmp, 0);
            uint64_t any = 0;
            for (uint64_t k = 0; k < nt; k++) any |= tmp[k] = all.after[old[k]];
            if (any) tree_part(b, q, s, "after", W5R_AFTER, tmp, nt);
            if (t->priority) { for (uint64_t k = 0; k < nt; k++) tmp[k] = t->priority[old[k]]; tree_part(b, q, s, "priority", W5R_PRIORITY, tmp, nt); }
            extra = t->value; role = W5R_VALUE;
        } else if (p == W5SM_EVENTS) {
            for (uint64_t k = 0; k < ne; k++) tmp[k] = all.internal[k];
            tree_part(b, q, s, "internal", W5R_INTERNAL, tmp, ne);
            extra = t->payload; role = W5R_ABOUT;
        } else if (p == W5SM_FUNCTIONS) {
            for (uint64_t k = 0; k < nf; k++) tmp[k] = t->function_for[k];
            tree_part(b, q, s, "for", W5R_FOR, tmp, nf);
        } else { extra = t->variable_start; role = W5R_ABOUT; }
        const uint64_t *turn = p == W5SM_TRANSITIONS && moved ? old : NULL;
        if (part_columns(b, q, s, NULL, names[p], p == W5SM_STATES ? t->state_fields : p == W5SM_TRANSITIONS ? t->transition_fields : NULL, p == W5SM_STATES ? t->n_state_fields : p == W5SM_TRANSITIONS ? t->n_transition_fields : 0, turn)) goto out;
        if (extra) {
            W5In x = *extra;
            if (turn && w5b_permute(extra, turn, &x, &b->bld_keep, b->err, b->errlen)) goto out;
            c.name = role == W5R_VALUE ? kid(b, q, "value", 5, &c.nl) : kid(b, q, "about", 5, &c.nl);
            c.parent = q; c.space = s; c.role = (uint8_t)role;
            x.name = c.name; x.name_len = c.nl;
            if (column_in(b, &x, &c) < 0) goto out;
        }
    }
    rc = (int)i;
out:
    free(ones); free(none); free(zero); free(old); free(tmp); free(out);
    return rc;
}

/* rows o[0 .. n) of the machines */
static int machine_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen) {
    const W5MachineIn *t = c->machine;
    if (!t || !t->ends[W5SM_STATES]) { snprintf(err, errlen, "no state machines given"); return -1; }
    W5MachineIn *q = (W5MachineIn *)kept(k, w5_alloc(sizeof *q));
    *q = *t;
    const uint64_t *at[W5SM_PARTS] = {NULL};
    uint64_t had[W5SM_PARTS] = {0}, m[W5SM_PARTS] = {0};
    for (int p = 0; p < W5SM_PARTS; p++) {
        if (!t->ends[p]) continue;
        for (uint64_t r = 0; r < c->rows; r++) { if (t->ends[p][r] < had[p]) { snprintf(err, errlen, "ends of state machines go back"); return -1; } had[p] = t->ends[p][r]; }
        at[p] = graph_pick_rows(t->ends[p], o, n, k, &q->ends[p], &m[p]);
    }
#define TAKE(p, x, type, w) q->x = (const type *)perm_fixed(k, at[p] ? t->x : NULL, m[p], w, at[p])
    TAKE(W5SM_STATES, state_is, uint8_t, 1); TAKE(W5SM_STATES, enter, int64_t, 8); TAKE(W5SM_STATES, stay, int64_t, 8); TAKE(W5SM_STATES, exit, int64_t, 8);
    TAKE(W5SM_TRANSITIONS, source, int64_t, 8); TAKE(W5SM_TRANSITIONS, target, int64_t, 8); TAKE(W5SM_TRANSITIONS, goes, uint8_t, 1); TAKE(W5SM_TRANSITIONS, on, uint8_t, 1);
    TAKE(W5SM_TRANSITIONS, event, int64_t, 8); TAKE(W5SM_TRANSITIONS, guard, int64_t, 8); TAKE(W5SM_TRANSITIONS, action, int64_t, 8); TAKE(W5SM_TRANSITIONS, after, uint64_t, 8);
    TAKE(W5SM_TRANSITIONS, priority, uint64_t, 8); TAKE(W5SM_TRANSITIONS, reenter, uint8_t, 1); TAKE(W5SM_EVENTS, internal, uint8_t, 1); TAKE(W5SM_FUNCTIONS, function_for, uint8_t, 1);
#undef TAKE
    const struct { int p; const W5In *from; const W5In **to; uint32_t n; } get[] = {
        {W5SM_STATES, t->state_name, &q->state_name, 1}, {W5SM_STATES, t->state_fields, &q->state_fields, t->n_state_fields}, {W5SM_TRANSITIONS, t->value, &q->value, 1},
        {W5SM_TRANSITIONS, t->transition_fields, &q->transition_fields, t->n_transition_fields}, {W5SM_EVENTS, t->event_name, &q->event_name, 1}, {W5SM_EVENTS, t->payload, &q->payload, 1},
        {W5SM_FUNCTIONS, t->function_name, &q->function_name, 1}, {W5SM_VARIABLES, t->variable_name, &q->variable_name, 1}, {W5SM_VARIABLES, t->variable_start, &q->variable_start, 1}};
    for (unsigned z = 0; z < sizeof get / sizeof *get; z++) {
        const int p = get[z].p;
        if (!get[z].from || !at[p]) continue;
        W5In *x = (W5In *)kept(k, w5_alloc((get[z].n + 1ull) * sizeof *x));
        for (uint32_t j = 0; j < get[z].n; j++) {
            if (get[z].from[j].rows != had[p]) { snprintf(err, errlen, "a column of a state machine has the wrong number of rows"); return -1; }
            if (in_pick(&get[z].from[j], at[p], m[p], &x[j], k, err, errlen)) return -1;
        }
        *get[z].to = x;
    }
    out->machine = q;
    return 0;
}

/* ---------------------------------------------------------------- reading */

static int machine_kind_of(const W5R *r, uint32_t i, int *unfit, int *failed) {     /* the settings: one of nine texts */
    uint32_t n;
    const uint8_t *t = tail_of(r, i, &n);
    for (int k = 0; k < 9; k++) { char x[80]; int l = machine_text(x, k / 3, k % 3); if ((uint32_t)l == n && !memcmp(x, t, n)) { *unfit = k / 3; *failed = k % 3; return 0; } }
    return -1;
}
static int machine_rules(W5R *r, uint32_t i, char *err, size_t errlen) {
    static const uint64_t must[] = {BIT(ENDS) | BIT(KEY) | BIT(IS) | BIT(OUT), BIT(ENDS) | BIT(RULE) | BIT(TARGET), BIT(ENDS) | BIT(KEY) | BIT(INTERNAL), BIT(ENDS) | BIT(KEY) | BIT(FOR), BIT(ENDS) | BIT(KEY)};
    static const uint64_t may[] = {BIT(VALUES) | BIT(ENTER) | BIT(STAY) | BIT(EXIT), BIT(VALUES) | BIT(ORDER) | BIT(EVENT) | BIT(VALUE) | BIT(AFTER) | BIT(GUARD) | BIT(ACTION) | BIT(PRIORITY), BIT(ABOUT), 0, BIT(ABOUT)};
    const V5Col *c = &r->c[i];
    int unfit, failed;
    uint32_t by[NROLES];
    const char *bad = NULL;
    if (c->elem || c->rank || machine_kind_of(r, i, &unfit, &failed)) return rd_fail(err, errlen, "a state machine with settings that this program does not know");
    if ((bad = part_rules(r, i, -1, BIT(VALID) | BIT(NODES) | BIT(EDGES) | BIT(EVENTS) | BIT(FUNCTIONS) | BIT(VARIABLES), by))) return rd_fail(err, errlen, "%s", bad);
    if (!by[NODES] || !by[EDGES]) return rd_fail(err, errlen, "a state machine needs states and transitions");
    for (int p = 0; p < W5SM_PARTS; p++) {
        const int q = rd_kid(r, i, SM_ROLE[p]);
        if (q < 0) continue;
        const int64_t s = tree_space(r, (uint32_t)q);
        if (s < 0 || r->sp[s][0] != c->space) return rd_fail(err, errlen, "a part of a state machine without rows of its own");
        if ((bad = part_rules(r, (uint32_t)q, s, must[p] | may[p], by))) return rd_fail(err, errlen, "%s", bad);
        for (int z = 1; z < NROLES; z++) if ((must[p] >> z & 1) && !by[z]) return rd_fail(err, errlen, "a state machine lacks a part");
        const int name = rd_kid(r, (uint32_t)q, KEY);
        if (name >= 0 && (r->c[name].dtype != W5T_TEXT || r->c[name].nulls || rd_kid(r, (uint32_t)name, VALID) >= 0)) return rd_fail(err, errlen, "names in a state machine are texts without nulls");
        static const uint8_t small[] = {IS, RULE, INTERNAL, FOR};
        for (unsigned z = 0; z < sizeof small; z++) { const int y = rd_kid(r, (uint32_t)q, small[z]); if (y >= 0 && r->c[y].elem != 0x50) return rd_fail(err, errlen, "a bad part of a state machine"); }
    }
    return 0;
}
void w5sm_free(W5Machine *m) {
    if (!m) return;
    for (int p = 0; p < W5SM_PARTS; p++) { free(m->ends[p]); part_free(&m->part[p]); }
    void *all[] = {m->valid, m->state_is, m->enter, m->stay, m->exit, m->source, m->target, m->event, m->guard, m->action, m->out, m->goes, m->on, m->reenter, m->after, m->priority, m->order, m->internal, m->function_for};
    for (unsigned k = 0; k < sizeof all / sizeof *all; k++) free(all[k]);
    w5v_free(&m->value); w5v_free(&m->payload); w5v_free(&m->start);
    memset(m, 0, sizeof *m);
}
/* numbers of child `role` of column q (-1: the column is not there). refs: 0 is none and becomes -1. A child that is not there: all none, or all 0 */
static uint64_t *machine_numbers(W5R *r, int q, int role, uint64_t first, uint64_t n, int refs, char *err, size_t errlen) {
    const int c = q < 0 ? -1 : rd_kid(r, (uint32_t)q, role);
    uint64_t *o = c >= 0 ? tree_numbers(r, c, first, n, err, errlen) : (uint64_t *)calloc(n + 1, 8);
    if (!o) { if (c < 0) rd_fail(err, errlen, "out of memory"); return NULL; }
    if (refs) for (uint64_t k = 0; k < n; k++) o[k] = o[k] > INT64_MAX ? (uint64_t)INT64_MAX : o[k] - 1;      /* too large stays too large */
    return o;
}
static uint8_t *machine_bytes(W5R *r, int q, int role, uint64_t first, uint64_t n, char *err, size_t errlen) {      /* elements of 1 byte: machine_rules saw to it */
    const int c = q < 0 ? -1 : rd_kid(r, (uint32_t)q, role);
    return c >= 0 && n ? raw1(r, (uint32_t)c, first, n, err, errlen) : (uint8_t *)xcalloc(n + 1);
}
static int machine_load(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Machine *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (start > r->c[i].rows || count > r->c[i].rows - start) return rd_fail(err, errlen, "rows out of range");
    if (machine_kind_of(r, i, &o->unfit, &o->failed)) return rd_fail(err, errlen, "not a state machine");
    int part[W5SM_PARTS], bad = 0, rc = -1;
    uint64_t first[W5SM_PARTS] = {0}, total[W5SM_PARTS] = {0}, all = 0;
    uint8_t *seen = NULL, *rule = NULL;
    o->rows = count;
    o->valid = valid_of(r, i, start, count, err, errlen, &bad);
    if (bad) goto out;
    for (int p = 0; p < W5SM_PARTS; p++) {
        uint64_t *b, *n;
        part[p] = rd_kid(r, i, SM_ROLE[p]);
        o->ends[p] = (uint64_t *)xcalloc(count * 8 + 8);
        if (part[p] < 0) continue;
        if (spans(r, (uint32_t)part[p], start, count, &b, &n, err, errlen)) goto out;
        if (count) first[p] = b[0];
        for (uint64_t q = 0; q < count; q++) { if (n[q] >= TREE_TOP || (n[q] && o->valid && !o->valid[q])) bad = 1; o->ends[p][q] = total[p] += n[q]; }
        free(b); free(n);
        if (bad) { rd_fail(err, errlen, "a null state machine with parts, or one with too many"); goto out; }
        all += total[p];
    }
    if (all > default_limit() / 128) { rd_fail(err, errlen, "the state machines are larger than the limit: read fewer rows at once"); goto out; }
    const uint64_t nt = total[W5SM_TRANSITIONS];
#define REFS(x, p, role) if (!(o->x = (int64_t *)machine_numbers(r, part[p], role, first[p], total[p], 1, err, errlen))) goto out
#define NUMBERS(x, p, role) if (!(o->x = machine_numbers(r, part[p], role, first[p], total[p], 0, err, errlen))) goto out
#define BYTES(x, p, role) if (!(x = machine_bytes(r, part[p], role, first[p], total[p], err, errlen))) goto out
    BYTES(o->state_is, W5SM_STATES, IS); NUMBERS(out, W5SM_STATES, OUT); REFS(enter, W5SM_STATES, ENTER); REFS(stay, W5SM_STATES, STAY); REFS(exit, W5SM_STATES, EXIT);
    BYTES(rule, W5SM_TRANSITIONS, RULE); REFS(target, W5SM_TRANSITIONS, TARGET); REFS(event, W5SM_TRANSITIONS, EVENT); REFS(guard, W5SM_TRANSITIONS, GUARD); REFS(action, W5SM_TRANSITIONS, ACTION); NUMBERS(after, W5SM_TRANSITIONS, AFTER);
    if (rd_kid(r, (uint32_t)part[W5SM_TRANSITIONS], PRIORITY) >= 0) NUMBERS(priority, W5SM_TRANSITIONS, PRIORITY);
    if (rd_kid(r, (uint32_t)part[W5SM_TRANSITIONS], ORDER) >= 0) NUMBERS(order, W5SM_TRANSITIONS, ORDER);
    BYTES(o->internal, W5SM_EVENTS, INTERNAL); BYTES(o->function_for, W5SM_FUNCTIONS, FOR);
#undef REFS
#undef NUMBERS
#undef BYTES
    o->goes = (uint8_t *)xmalloc(nt + 1); o->on = (uint8_t *)xmalloc(nt + 1); o->reenter = (uint8_t *)xmalloc(nt + 1);
    for (uint64_t k = 0; k < nt; k++) { o->goes[k] = rule[k] & 3; o->on[k] = rule[k] >> 2 & 3; o->reenter[k] = rule[k] >> 4; }
    for (int p = 0; p < W5SM_PARTS; p++) if (part[p] >= 0 && part_load(r, (uint32_t)part[p], first[p], total[p], o->ends[p], count, TREE_DATA | TREE_NAMES | TREE_ALL, &o->part[p], err, errlen)) goto out;
    const struct { int p, role; W5Val *v; int *has; } get[] = {{W5SM_TRANSITIONS, VALUE, &o->value, &o->has_value}, {W5SM_EVENTS, ABOUT, &o->payload, &o->has_payload}, {W5SM_VARIABLES, ABOUT, &o->start, &o->has_start}};
    for (unsigned z = 0; z < 3; z++) {
        const int p = get[z].p, c = part[p] < 0 ? -1 : rd_kid(r, (uint32_t)part[p], get[z].role);
        if (c < 0) continue;
        if (rd_values(r, (uint32_t)c, first[p], total[p], get[z].v, err, errlen)) goto out;
        *get[z].has = 1;
    }
    if (o->has_value && !o->value.valid) { o->value.valid = (uint8_t *)xmalloc(nt + 1); memset(o->value.valid, 1, nt + 1); }
    o->source = (int64_t *)xmalloc(nt * 8 + 8);
    seen = (uint8_t *)xmalloc(nt + 1);
    for (uint64_t q = 0; q < count; q++) {
        uint64_t a[W5SM_PARTS], was = 0, where; int p;
        SmView v = {.unfit = o->unfit, .failed = o->failed};
        for (p = 0; p < W5SM_PARTS; p++) { a[p] = q ? o->ends[p][q - 1] : 0; v.n[p] = o->ends[p][q] - a[p]; }
        if (o->valid && !o->valid[q]) continue;
        const uint64_t s = a[W5SM_STATES], e = a[W5SM_TRANSITIONS], n = v.n[W5SM_STATES], m = v.n[W5SM_TRANSITIONS];
        for (uint64_t k = 0; k < n; k++) {
            const uint64_t to = o->out[s + k];
            if (to < was || to > m) { rd_fail(err, errlen, "the ends of the transitions of a state machine go back"); goto out; }
            while (was < to) o->source[e + was++] = (int64_t)k;
        }
        while (was < m) o->source[e + was++] = -1;
        v.is = o->state_is + s; v.hook[0] = o->enter + s; v.hook[1] = o->stay + s; v.hook[2] = o->exit + s;
        v.source = o->source + e; v.target = o->target + e; v.event = o->event + e; v.guard = o->guard + e; v.action = o->action + e; v.goes = o->goes + e; v.on = o->on + e; v.reenter = o->reenter + e; v.after = o->after + e;
        v.has_value = o->has_value ? o->value.valid + e : NULL; v.internal = o->internal + a[W5SM_EVENTS]; v.use = o->function_for + a[W5SM_FUNCTIONS];
        const char *no = machine_check(&v, &where, &p);
        if (no) { rd_fail(err, errlen, "a state machine, %s %llu: %s", SM_PART[p], (unsigned long long)where, no); goto out; }
        for (uint64_t k = 1; o->priority && k < m; k++) if (o->source[e + k] == o->source[e + k - 1] && o->priority[e + k] < o->priority[e + k - 1]) { rd_fail(err, errlen, "the transitions of a state machine are not sorted by priority"); goto out; }
        memset(seen, 0, m);
        for (uint64_t k = 0; o->order && k < m; k++) { const uint64_t x = o->order[e + k]; if (x >= m || seen[x]) { rd_fail(err, errlen, "the old numbers of the transitions of a state machine are wrong"); goto out; } seen[x] = 1; }
    }
    rc = 0;
out:
    free(seen); free(rule);
    if (rc) w5sm_free(o);
    return rc;
}
int w5sm_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Machine *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (!r || k >= r->nnamed || r->c[r->named[k]].dtype != W5T_MACHINE) return rd_fail(err, errlen, "not a column of state machines");
    return machine_load(r, r->named[k], start, count, o, err, errlen);
}
/* every machine of the file, and the number of nulls */
static int machines_verify(W5R *r, char *err, size_t errlen) {
    for (uint32_t i = 0; i < r->ncol; i++) {
        if (r->c[i].dtype != W5T_MACHINE) continue;
        uint64_t nulls = 0, end[W5SM_PARTS] = {0}, step = 4096;
        for (uint64_t at = 0; at < r->c[i].rows;) {
            const uint64_t m = r->c[i].rows - at < step ? r->c[i].rows - at : step;
            W5Machine o;
            if (machine_load(r, i, at, m, &o, err, errlen)) {
                if (m > 1 && err && strstr(err, "larger than the limit")) { step = m / 2; continue; }
                return -1;
            }
            for (uint64_t x = 0; o.valid && x < m; x++) nulls += !o.valid[x];
            for (int p = 0; p < W5SM_PARTS; p++) end[p] += o.ends[p][m - 1];
            w5sm_free(&o);
            at += m;
        }
        for (int p = 0; p < W5SM_PARTS; p++) { const int q = rd_kid(r, i, SM_ROLE[p]); if (q >= 0 && end[p] != r->sp[tree_space(r, (uint32_t)q)][1]) return rd_fail(err, errlen, "parts that are in no state machine"); }
        if (nulls != r->c[i].nulls) return rd_fail(err, errlen, "wrong null count of a column of state machines");
    }
    return 0;
}

/* ---------------------------------------------------------------- what the definition says */

static uint64_t machine_at(const W5Machine *m, uint64_t q, int p, uint64_t *n) { const uint64_t a = q ? m->ends[p][q - 1] : 0; *n = m->ends[p][q] - a; return a; }
int64_t w5sm_find(const W5Machine *m, uint64_t q, int part, const char *name, size_t len) {
    uint64_t n, a;
    if (!m || q >= m->rows || part < 0 || part >= W5SM_PARTS || !m->part[part].has_key) return -1;
    a = machine_at(m, q, part, &n);
    const W5Val *k = &m->part[part].key;
    for (uint64_t x = a; x < a + n; x++) { const uint64_t f = x ? k->ends[x - 1] : 0; if (k->ends[x] - f == len && !memcmp(k->bytes + f, name, len)) return (int64_t)(x - a); }
    return -1;
}
int64_t w5sm_next(const W5Machine *m, uint64_t q, int64_t state, const W5MachineGot *got, int64_t behind) {
    if (!m || !got || q >= m->rows || (m->valid && !m->valid[q])) return -2;
    uint64_t n, nt;
    const uint64_t s = machine_at(m, q, W5SM_STATES, &n), e = machine_at(m, q, W5SM_TRANSITIONS, &nt);
    if (state < 0 || (uint64_t)state >= n || behind < -1 || (behind >= 0 && (uint64_t)behind >= nt)) return -2;
    if (m->state_is[s + (uint64_t)state] & W5SM_END) return -1;
    const uint64_t from = state ? m->out[s + (uint64_t)state - 1] : 0, to = m->out[s + (uint64_t)state], any = m->out[s + n - 1];
    if (behind >= 0 && !((uint64_t)behind >= from && (uint64_t)behind < to) && (uint64_t)behind < any) return -2;
    WJBuf t = {0};
    int64_t found = -1;
    for (uint64_t k = behind < 0 ? from : (uint64_t)behind + 1; found < 0; k++) {
        if (k >= to && k < any) k = any;                               /* its own are over: those from any state */
        if (k >= nt) break;
        const uint64_t x = e + k;
        if (m->on[x] != got->on) continue;
        if (got->on == W5SM_ON_EVENT && m->event[x] != got->event) continue;
        if (got->on == W5SM_ON_TIME && got->waited < m->after[x]) continue;
        if (got->on == W5SM_ON_VALUE) { t.n = 0; if (!m->has_value || w5v_json(&m->value, x, 0, &t) || t.n != got->value_len || memcmp(t.p, got->value, t.n)) continue; }
        found = (int64_t)k;
    }
    free(t.p);
    return found;
}
int w5sm_go(const W5Machine *m, uint64_t q, int64_t t, int64_t state, int64_t previous, int64_t chosen, W5MachineStep *o, char *err, size_t errlen) {
    if (!m || !o || q >= m->rows) return rd_fail(err, errlen, "no such state machine");
    uint64_t n, nt;
    const uint64_t s = machine_at(m, q, W5SM_STATES, &n), e = machine_at(m, q, W5SM_TRANSITIONS, &nt);
    if (state < 0 || (uint64_t)state >= n || t < 0 || (uint64_t)t >= nt) return rd_fail(err, errlen, "no such state or transition");
    const uint64_t x = e + (uint64_t)t;
    if ((m->source[x] >= 0 && m->source[x] != state) || m->state_is[s + (uint64_t)state] & W5SM_END) return rd_fail(err, errlen, "this transition does not leave this state");
    const int64_t to = m->goes[x] == W5SM_FIXED ? m->target[x] : m->goes[x] == W5SM_PREVIOUS ? previous : chosen;
    if (to < 0 || (uint64_t)to >= n) return rd_fail(err, errlen, m->goes[x] == W5SM_PREVIOUS ? "there is no previous state to go back to" : "the event names a state that is not there");
    const int moves = to != state || m->reenter[x];
    o->state = to; o->previous = moves ? state : previous;
    o->exit = moves ? m->exit[s + (uint64_t)state] : -1; o->action = m->action[x]; o->enter = moves ? m->enter[s + (uint64_t)to] : -1; o->stay = moves ? -1 : m->stay[s + (uint64_t)state];
    return 0;
}

int64_t w5sm_doubts(const W5Machine *m, uint64_t q, uint8_t *states, uint8_t *transitions) {
    if (!m || q >= m->rows || (m->valid && !m->valid[q])) return -1;
    uint64_t n, nt, ne;
    const uint64_t s = machine_at(m, q, W5SM_STATES, &n), e = machine_at(m, q, W5SM_TRANSITIONS, &nt);
    (void)machine_at(m, q, W5SM_EVENTS, &ne);
    uint64_t *list = (uint64_t *)xmalloc(n * 8 + 8), *seen = (uint64_t *)xcalloc(ne * 8 + 8), have = 0;
    const uint64_t any = n ? m->out[s + n - 1] : 0;
    memset(states, 1, n); memset(transitions, 0, nt);
#define REACH(k) do { const uint64_t z_ = (k); if (states[z_]) { states[z_] = 0; list[have++] = z_; } } while (0)
    for (uint64_t k = 0; k < n; k++) if (m->state_is[s + k] & W5SM_START || (m->state_is[s + k] & W5SM_FAULT && (m->unfit == W5SM_TO_FAULT || m->failed == W5SM_TO_FAULT))) REACH(k);
    for (uint64_t at = 0; at <= have; at++) {                          /* the last turn is for those from any state */
        const int last = at == have;
        const uint64_t v = last ? 0 : list[at], a = last ? any : v ? m->out[s + v - 1] : 0, b = last ? nt : m->out[s + v];
        const uint64_t was = have;
        for (uint64_t k = a; k < b; k++) {
            if (m->goes[e + k] == W5SM_FIXED) REACH((uint64_t)m->target[e + k]);
            else if (m->goes[e + k] == W5SM_BY_EVENT) for (uint64_t z = 0; have < n && z < n; z++) REACH(z);
        }
        if (last) { if (have == was) break; at--; }                    /* on with what it added */
    }
#undef REACH
    uint64_t group = 0, time = UINT64_MAX;
    int always = 0;
    for (uint64_t k = 0; k < nt; k++) {
        const uint64_t x = e + k, on = m->on[x];
        if (!k || m->source[x] != m->source[x - 1]) { group = k + 1; time = UINT64_MAX; always = 0; }
        const int hid = on == W5SM_ON_EVENT ? seen[m->event[x]] == group : on == W5SM_ON_TIME ? m->after[x] >= time : on == W5SM_ON_NOTHING && always;
        transitions[k] = (uint8_t)hid;
        if (m->guard[x] >= 0) continue;
        if (on == W5SM_ON_EVENT) seen[m->event[x]] = group;
        else if (on == W5SM_ON_TIME) { if (m->after[x] < time) time = m->after[x]; }
        else if (on == W5SM_ON_NOTHING) always = 1;
    }
    int64_t sum = 0;
    for (uint64_t k = 0; k < n; k++) sum += states[k];
    for (uint64_t k = 0; k < nt; k++) sum += transitions[k];
    free(list); free(seen);
    return sum;
}

/* {"states": [{"id": name, "start": true, "enter": name, .. fields}], "transitions": [{"source": name or null, "target": name or "previous" or "by event", "on": .., "event": name, .. fields}],
 * "events": [..], "functions": [..], "variables": [..], "unfit": .., "failed": ..}. What a state, a transition or an event does not have is left out */
static int machine_name(WJBuf *o, int *any, const W5NodeData *d, const char *member, const W5NodeData *of, uint64_t base, int64_t k) {
    if (k < 0) return 0;
    tree_member(o, any, d, member);
    return w5v_json(&of->key, base + (uint64_t)k, 0, o);
}
static void machine_word(WJBuf *o, int *any, const W5NodeData *d, const char *member, const char *word) {
    tree_member(o, any, d, member);
    wjb_put(o, "\"", 1); wjb_put(o, word, strlen(word)); wjb_put(o, "\"", 1);
}
static int machine_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    W5Machine m;
    if (machine_load(r, i, start, count, &m, err, errlen)) return -1;
    WJBuf out = {0};
    uint64_t *ends = (uint64_t *)xmalloc(count * 8 + 8);
    int rc = 0;
    const W5NodeData *S = &m.part[W5SM_STATES], *F = &m.part[W5SM_FUNCTIONS];
    for (uint64_t q = 0; q < count && !rc; q++) {
        if (m.valid && !m.valid[q]) { ends[q] = out.n; continue; }
        uint64_t n, a[W5SM_PARTS];
        for (int p = 0; p < W5SM_PARTS; p++) a[p] = machine_at(&m, q, p, &n);
        for (int p = 0; p < W5SM_PARTS; p++) {
            const W5NodeData *d = &m.part[p];
            (void)machine_at(&m, q, p, &n);
            if (p > W5SM_TRANSITIONS && !n) continue;
            wjb_put(&out, p ? ",\"" : "{\"", 2); wjb_put(&out, SM_PART[p], strlen(SM_PART[p])); wjb_put(&out, "s\":[", 4);
            for (uint64_t k = 0; k < n; k++) {
                const uint64_t x = a[p] + k;
                int any = 0;
                wjb_put(&out, k ? ",{" : "{", k ? 2 : 1);
                rc |= part_json_names(&out, &any, d, x);
                if (p == W5SM_STATES) {
                    static const char *const is[] = {"start", "end", "fault"};
                    const int64_t hook[] = {m.enter[x], m.stay[x], m.exit[x]};
                    for (int z = 0; z < 3; z++) if (m.state_is[x] >> z & 1) { tree_member(&out, &any, d, is[z]); wjb_put(&out, "true", 4); }
                    for (int z = 0; z < 3; z++) rc |= machine_name(&out, &any, d, SM_FOR[W5SM_ENTER + z], F, a[W5SM_FUNCTIONS], hook[z]);
                } else if (p == W5SM_TRANSITIONS) {
                    tree_member(&out, &any, d, "source");
                    if (m.source[x] < 0) wjb_put(&out, "null", 4); else rc |= w5v_json(&S->key, a[W5SM_STATES] + (uint64_t)m.source[x], 0, &out);
                    if (m.goes[x] == W5SM_FIXED) rc |= machine_name(&out, &any, d, "target", S, a[W5SM_STATES], m.target[x]); else machine_word(&out, &any, d, "goes", SM_GOES[m.goes[x]]);
                    machine_word(&out, &any, d, "on", SM_ON[m.on[x]]);
                    rc |= machine_name(&out, &any, d, "event", &m.part[W5SM_EVENTS], a[W5SM_EVENTS], m.event[x]);
                    if (m.on[x] == W5SM_ON_VALUE) { tree_member(&out, &any, d, "value"); rc |= w5v_json(&m.value, x, 0, &out); }
                    if (m.after[x]) { tree_member(&out, &any, d, "after"); tree_number(&out, m.after[x]); }
                    rc |= machine_name(&out, &any, d, "guard", F, a[W5SM_FUNCTIONS], m.guard[x]);
                    rc |= machine_name(&out, &any, d, "action", F, a[W5SM_FUNCTIONS], m.action[x]);
                    if (m.reenter[x]) { tree_member(&out, &any, d, "reenter"); wjb_put(&out, "true", 4); }
                    if (m.priority) { tree_member(&out, &any, d, "priority"); tree_number(&out, m.priority[x]); }
                } else if (p == W5SM_EVENTS) {
                    if (m.internal[x]) { tree_member(&out, &any, d, "internal"); wjb_put(&out, "true", 4); }
                    if (m.has_payload && (!m.payload.valid || m.payload.valid[x])) { tree_member(&out, &any, d, "payload"); rc |= w5v_json(&m.payload, x, 0, &out); }
                } else if (p == W5SM_FUNCTIONS) machine_word(&out, &any, d, "for", SM_FOR[m.function_for[x]]);
                else if (m.has_start) { tree_member(&out, &any, d, "start"); rc |= w5v_json(&m.start, x, 0, &out); }
                rc |= part_json_fields(&out, &any, d, x);
                wjb_put(&out, "}", 1);
            }
            wjb_put(&out, "]", 1);
        }
        int any = 1;
        const W5NodeData bare = {0};
        machine_word(&out, &any, &bare, "unfit", SM_POLICY[m.unfit]); machine_word(&out, &any, &bare, "failed", SM_POLICY[m.failed]);
        wjb_put(&out, "}", 1);
        ends[q] = out.n;
    }
    if (rc) { rd_fail(err, errlen, "a value JSON cannot hold"); free(out.p); free(ends); }
    else { o->kind = W5V_BYTES; o->json = 1; o->rows = count; o->ends = ends; o->bytes = out.p ? out.p : (uint8_t *)xmalloc(1); }
    w5sm_free(&m);
    return rc ? -1 : 0;
}
#undef BIT
#undef PART_DATA
#undef TREE_TOP
#undef TREE_CHUNK
