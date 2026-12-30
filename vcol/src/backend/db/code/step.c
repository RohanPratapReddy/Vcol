/* step.c: a run of commands that is looked at from outside: by another process, through a server by a browser. db.c includes this file behind tool.c.
 * The run has a thread and a handle of its own and stays in this process; whoever has its number asks what it does, lets it go on, step by step or up to a place, or ends it.
 * A pause lasts ST_PAUSE seconds unless somebody asks for more: a run that stands still may hold what others wait for. Then it is stopped, and what is not saved is undone. */

#define ST_PAUSE 60
#define ST_KEEP 600                                                   /* seconds that the results of a run stay */
#define ST_MOST 32
enum { SM_GO, SM_INTO, SM_OVER, SM_OUT };
enum { SC_WAIT, SC_RUN, SC_OK, SC_ERROR };
typedef struct { uint64_t from, end; int what; uint32_t no, line, col, len; char *kind; int state; uint64_t seq; WJBuf said; double ms; } StCmd;      /* said: the rest of its JSON object. no: which command of the stored text it is */
typedef struct { char *kind, *name; uint32_t line; } StBreak;         /* name NULL: a line of the text itself */
typedef struct StRun {
    struct StRun *next; char id[33], *file, *ident, *user, *text; pthread_cond_t c; Vdb *d; StCmd *cmd; uint32_t n, at, rows; StBreak *brk; uint32_t nbrk;
    int refs, over, paused, go, trial, mode, deep, wait, once; volatile int stop, hold; const char *why; char *stored, *bad; uint64_t rev, seq; double until, ended; WJBuf calls, left;      /* stored: the commands of this text of the .qvcol, for real (text.c), as it was at rev; bad: why it could not run at all. mode, deep: how far it goes; wait: it stands still before the first command; once: the last of brk is only for this time; hold: somebody wants it to stand still */
    const void *lf; uint32_t lpc;                                     /* of its thread: the last step */
    int64_t capu;                                                     /* Vdb.capu of who began it: nobody else finds it */
} StRun;
static struct { pthread_mutex_t mu; StRun *v; uint32_t n; } st = {PTHREAD_MUTEX_INITIALIZER, NULL, 0};

static void st_brk_free(StBreak *b, uint32_t n) { for (uint32_t k = 0; k < n; k++) { free(b[k].kind); free(b[k].name); } free(b); }
static void st_free(StRun *s) {
    for (uint32_t k = 0; k < s->n; k++) { free(s->cmd[k].kind); free(s->cmd[k].said.p); }
    st_brk_free(s->brk, s->nbrk); free(s->cmd); free(s->file); free(s->ident); free(s->user); free(s->text); free(s->stored); free(s->bad); free(s->calls.p); free(s->left.p); pthread_cond_destroy(&s->c); free(s);
}
static void st_drop(StRun *s) { if (!--s->refs) st_free(s); }         /* with the lock */
static void st_out(StRun *s) { for (StRun **p = &st.v; *p; p = &(*p)->next) if (*p == s) { *p = s->next; st.n--; st_drop(s); return; } }
static void st_sleep(StRun *s) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_nsec += 200000000; if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; } pthread_cond_timedwait(&s->c, &st.mu, &t); }      /* looks again five times a second: at flags that nobody rings for */
static void st_ring(StRun *s) { s->seq++; pthread_cond_broadcast(&s->c); }

/* its thread, before a step or a command. 1: it ends here */
static int st_pause(StRun *s, Vdb *d, const char *why) {
    WJBuf b = {0}; char e[300]; if (d && d->frame) vdb_code_state(d, &b, e, sizeof e);
    pthread_mutex_lock(&st.mu);
    if (s->once) { s->once = 0; s->nbrk--; free(s->brk[s->nbrk].kind); free(s->brk[s->nbrk].name); }
    free(s->calls.p); s->calls = b; s->paused = 1; s->go = 0; __atomic_store_n(&s->hold, 0, __ATOMIC_RELEASE); s->why = why; s->until = mono_now() + ST_PAUSE; st_ring(s);
    while (!s->go && !s->stop) { if (mono_now() >= s->until) { __atomic_store_n(&s->stop, 1, __ATOMIC_RELEASE); s->why = "time"; break; } st_sleep(s); }
    s->paused = 0; s->calls.n = 0; const int stop = s->stop; if (!stop) s->why = NULL;
    st_ring(s); pthread_mutex_unlock(&st.mu);
    return stop;
}
static int st_broken(StRun *s, const char *kind, const char *name, uint32_t line) {
    int hit = 0; pthread_mutex_lock(&st.mu);
    for (uint32_t k = 0; k < s->nbrk && !hit; k++) { const StBreak *b = &s->brk[k]; hit = b->line == line && !b->name == !name && (!name || (!strcasecmp(b->name, name) && (!b->kind || !strcmp(b->kind, kind)))); }
    pthread_mutex_unlock(&st.mu);
    return hit;
}
static int st_step(void *who, Vdb *d) {
    StRun *s = (StRun *)who; const PgFrame *f = (const PgFrame *)d->frame; if (v9_told(&s->stop)) return 1;
    const PgIns *i = &f->p->i[f->pc]; const int next = s->lf == f && f->pc == s->lpc + 1; const uint32_t was = s->lpc; s->lf = f; s->lpc = f->pc;
    if (i->op == PO_JMP || i->op == PO_LAST || (next && i->at == f->p->i[was].at)) return 0;      /* nothing that stands in the text: a jump, or the second half of FOR */
    const int m = __atomic_load_n(&s->mode, __ATOMIC_ACQUIRE); int hit = m == SM_INTO || (m == SM_OVER && f->deep <= s->deep) || (m == SM_OUT && f->deep < s->deep);
    const char *why = "step"; if (v9_told(&s->hold)) { hit = 1; why = "pause"; }
    if (!hit && __atomic_load_n(&s->nbrk, __ATOMIC_ACQUIRE)) {
        uint32_t line, col, before = 0; pg_place(f->p->text, i->at, &line, &col); if (next) pg_place(f->p->text, f->p->i[was].at, &before, &col);
        if (line != before && st_broken(s, qv_kind[f->p->kind], f->p->name, line)) { hit = 1; why = "breakpoint"; }
    }
    return hit ? st_pause(s, d, why) : 0;
}
/* what a command gave: ,"changed":..,"columns":[..],"rows":[[..]],"count":..,"notice":.. */
static void st_said(const VdbResult *a, uint32_t most, WJBuf *o) {
    XMem m = {0}; m.max = 64u << 20; char e[300]; XCtx c; memset(&c, 0, sizeof c); c.mem = &m; c.err = e; c.errlen = sizeof e;
    vu_f(o, ",\"changed\":%llu,\"columns\":[", VU_U(a->changed)); for (uint32_t k = 0; k < a->ncol; k++) { if (k) vu_s(o, ","); vu_q(o, a->name[k]); }
    vu_s(o, "],\"rows\":["); for (uint64_t k = 0; k < a->rows.n && k < most && o->n < (8u << 20); k++) { vu_s(o, k ? ",[" : "["); for (uint32_t z = 0; z < a->ncol; z++) { if (z) vu_s(o, ","); pg_json(&c, &a->rows.v[k * a->rows.w + z], o); } vu_s(o, "]"); xm_clear(&m); }
    vu_f(o, "],\"count\":%llu,\"notice\":", VU_U(a->rows.n)); tl_str(o, a->notice[0] ? a->notice : NULL); xm_free(&m);
}
static int cq_run(Vdb *d, const char *text, uint64_t n, VdbResult **out, char *err, size_t errlen);      /* utils/blocks/calc.c */
/* ---- a run of what is stored: tx_run (text.c) carries it out and marks it as done, and asks here before each command. Whether it goes in small steps: then every command is a commit of its own */
static StRun *st_of(const Vdb *d) { return (StRun *)d->lookers; }
static int st_slow(const Vdb *d) { StRun *s = st_of(d); return s && (__atomic_load_n(&s->mode, __ATOMIC_ACQUIRE) != SM_GO || __atomic_load_n(&s->nbrk, __ATOMIC_ACQUIRE) || v9_told(&s->hold)); }
static uint32_t st_find(const StRun *s, uint32_t no) { uint32_t lo = 0, hi = s->n; while (lo < hi) { const uint32_t m = lo + (hi - lo) / 2; if (s->cmd[m].no < no) lo = m + 1; else hi = m; } return lo < s->n && s->cmd[lo].no == no ? lo : UINT32_MAX; }
static void st_before(Vdb *d, uint32_t no) {                         /* it may stand still here. Whoever is told to stop finds that in d->stop */
    StRun *s = st_of(d); const uint32_t k = s ? st_find(s, no) : UINT32_MAX; if (k == UINT32_MAX) return;
    StCmd *c = &s->cmd[k]; pthread_mutex_lock(&st.mu); s->at = k; st_ring(s); pthread_mutex_unlock(&st.mu);
    const int m = __atomic_load_n(&s->mode, __ATOMIC_ACQUIRE), first = !k && s->wait, held = v9_told(&s->hold);
    if ((held || first || (k && m != SM_GO) || st_broken(s, NULL, NULL, c->line)) && st_pause(s, NULL, held ? "pause" : first || (k && m != SM_GO) ? "step" : "breakpoint")) return;
    pthread_mutex_lock(&st.mu); c->state = SC_RUN; c->seq = s->seq + 1; if (s->mode != SM_GO && s->mode != SM_INTO) { s->mode = SM_OVER; s->deep = 0; } st_ring(s); pthread_mutex_unlock(&st.mu); s->lf = NULL;
}
static void st_after(Vdb *d, uint32_t no, int state, const WJBuf *said, double ms, const char *err) {      /* how a command stands now; it may be waiting again, when it was undone */
    StRun *s = st_of(d); const uint32_t k = s ? st_find(s, no) : UINT32_MAX; if (k == UINT32_MAX) return;
    StCmd *c = &s->cmd[k]; WJBuf b = {0}; if (state == SC_OK && said->n) wjb_put(&b, said->p, said->n);
    if (state == SC_ERROR) { vu_s(&b, ",\"error\":"); vu_q(&b, err); if (d->faults && d->faults->n) { vu_s(&b, ",\"refused\":"); vdb_faults(d, &b); } }
    pthread_mutex_lock(&st.mu); free(c->said.p); c->said = b; c->ms = state >= SC_OK ? ms : 0; c->state = state; c->seq = s->seq + 1; if (state == SC_ERROR && !s->why) s->why = s->stop ? "stopped" : "error"; st_ring(s); pthread_mutex_unlock(&st.mu);
}
static int tx_plan(Vdb *d, const WJDoc *j, int64_t x, StRun *s, char *err, size_t errlen);      /* text.c: the commands of the text that a run would carry out */
static void st_stored(StRun *s) {
    Vdb *d = s->d; char err[1000] = "", no[300]; WJBuf ask = {0}, o = {0}; vdb_limits(d, d->mem_max, &s->stop); vdb_code_watch(d, st_step, s); d->lookers = s;
    vu_s(&ask, "{\"do\":\"run\",\"name\":"); vu_q(&ask, s->stored); vu_f(&ask, ",\"revision\":%llu,\"rows\":%u,\"commands\":[", VU_U(s->rev), s->rows);
    for (uint32_t k = 0; k < s->n; k++) vu_f(&ask, "%s%u", k ? "," : "", s->cmd[k].no + 1);
    vu_s(&ask, "]}"); wjb_put(&ask, "", 1);
    const int rc = vdb_code_text(d, (const char *)ask.p, &o, err, sizeof err); d->lookers = NULL; vdb_code_watch(d, NULL, NULL); vdb_limits(d, d->mem_max, NULL); vdb_close(d, no, sizeof no);
    free(ask.p); free(o.p);
    pthread_mutex_lock(&st.mu); s->d = NULL; if (rc) { s->bad = v9_strdup(err); if (!s->why) s->why = "error"; }
    for (uint32_t k = 0; k < s->n; k++) if (s->cmd[k].state == SC_RUN) { s->cmd[k].state = SC_WAIT; s->cmd[k].seq = s->seq + 1; }
    s->over = 1; s->ended = mono_now(); if (!s->why) s->why = s->stop ? "stopped" : "end"; st_ring(s); st_drop(s); pthread_mutex_unlock(&st.mu);
}
static void *st_run(void *who) {
    StRun *s = (StRun *)who; if (s->stored) { st_stored(s); return NULL; }
    Vdb *d = s->d; char err[1000] = "", no[300]; int rc = VU_OK; WJBuf left = {0}; const char *next = s->text;
    if (s->trial) rc = vdb_trial(d, 1, NULL, err, sizeof err);
    vdb_limits(d, d->mem_max, &s->stop); vdb_code_watch(d, st_step, s);
    for (uint32_t k = 0; k < s->n && !v9_told(&s->stop); k++) {
        StCmd *c = &s->cmd[k]; if (s->text + c->from < next) continue;
        pthread_mutex_lock(&st.mu); s->at = k; st_ring(s); pthread_mutex_unlock(&st.mu);
        const int m = __atomic_load_n(&s->mode, __ATOMIC_ACQUIRE), first = !k && s->wait, held = v9_told(&s->hold);
        if (!rc && (held || first || (k && m != SM_GO) || st_broken(s, NULL, NULL, c->line)) && st_pause(s, NULL, held ? "pause" : first || (k && m != SM_GO) ? "step" : "breakpoint")) break;
        pthread_mutex_lock(&st.mu); c->state = SC_RUN; c->seq = s->seq + 1; if (s->mode != SM_GO && s->mode != SM_INTO) { s->mode = SM_OVER; s->deep = 0; } st_ring(s); pthread_mutex_unlock(&st.mu);
        VdbResult *a = NULL; WJBuf b = {0}; const double t0 = mono_now(); s->lf = NULL;
        if (!rc && c->what == PGC_CALC) { rc = cq_run(d, s->text + c->from, c->end - c->from, &a, err, sizeof err); next = s->text + c->end; }
        else if (!rc) rc = vdb_exec(d, s->text + c->from, NULL, 0, &next, &a, err, sizeof err);
        const double ms = (mono_now() - t0) * 1000;
        if (!rc) st_said(a, s->rows, &b); else { vu_s(&b, ",\"error\":"); vu_q(&b, err); if (d->faults && d->faults->n) { vu_s(&b, ",\"refused\":"); vdb_faults(d, &b); } }
        vdb_result_free(a);
        pthread_mutex_lock(&st.mu); c->said = b; c->ms = ms; c->state = rc ? SC_ERROR : SC_OK; c->seq = s->seq + 1; if (rc && !s->why) s->why = s->stop ? "stopped" : "error"; st_ring(s); pthread_mutex_unlock(&st.mu);
        if (rc) break;
    }
    vdb_code_watch(d, NULL, NULL); vdb_limits(d, d->mem_max, NULL);
    if (d->trial) vdb_trial(d, 0, &left, no, sizeof no);
    vdb_close(d, no, sizeof no);                                      /* a transaction that is still open is undone */
    pthread_mutex_lock(&st.mu); s->d = NULL; s->left = left; s->over = 1; s->ended = mono_now(); if (!s->why) s->why = s->stop ? "stopped" : "end"; st_ring(s); st_drop(s); pthread_mutex_unlock(&st.mu);
    return NULL;
}
/* {"run","seq","state":"running"|"paused"|"done","reason","left": seconds of the pause,"at": the command,"trial","commands":[{"kind","line","column","length","state","ms",..}],"calls":[..],"not_done":[..]}.
 * What a command gave is only there when it is newer than seen */
static void st_say(const StRun *s, uint64_t seen, WJBuf *o) {
    static const char *const w[] = {"waiting", "running", "ok", "error"};
    vu_f(o, "{\"run\":\"%s\",\"seq\":%llu,\"state\":\"%s\",\"reason\":", s->id, VU_U(s->seq), s->over ? "done" : s->paused ? "paused" : "running"); tl_str(o, s->why); if (s->bad) { vu_s(o, ",\"error\":"); vu_q(o, s->bad); }
    const double left = s->paused ? s->until - mono_now() : 0; vu_f(o, ",\"pausing\":%s,\"left\":%d,\"at\":%u,\"trial\":%s,\"commands\":[", s->hold && !s->over ? "true" : "false", s->paused ? (int)(left > 0 ? left + 0.999 : 0) : 0, s->at, s->trial ? "true" : "false");
    for (uint32_t k = 0; k < s->n; k++) { const StCmd *c = &s->cmd[k]; vu_s(o, k ? ",{\"kind\":" : "{\"kind\":"); vu_q(o, c->kind); vu_s(o, ","); tl_at(o, c->line, c->col, c->len); vu_f(o, ",\"state\":\"%s\",\"ms\":%.3f", w[c->state], c->ms); if (c->state >= SC_OK && c->seq > seen) wjb_put(o, c->said.p, c->said.n); vu_s(o, "}"); }
    vu_s(o, "],\"calls\":"); if (s->calls.n) wjb_put(o, s->calls.p, s->calls.n); else vu_s(o, "[]");
    vu_s(o, ",\"not_done\":"); if (s->left.n > 13) wjb_put(o, s->left.p + 12, s->left.n - 13); else vu_s(o, "[]"); vu_s(o, "}");
}
static int64_t st_num(const WJDoc *j, int64_t x, const char *key, int64_t none) { return vj_int(j, x, key, none); }
static int st_flag(const WJDoc *j, int64_t x, const char *key, int none) { const int64_t v = ov_get(j, x, key); return v < 0 || (j->node[v].t != WJ_TRUE && j->node[v].t != WJ_FALSE) ? none : j->node[v].t == WJ_TRUE; }
static int st_one(const WJDoc *j, int64_t x, StBreak *b) { memset(b, 0, sizeof *b); const int64_t l = x < 0 || j->node[x].t != WJ_OBJ ? 0 : st_num(j, x, "line", 0); if (l < 1 || l > UINT32_MAX) return -1; b->line = (uint32_t)l; b->kind = vj_dup(j, ov_get(j, x, "kind")); b->name = vj_dup(j, ov_get(j, x, "name")); return 0; }
static int st_breaks(const WJDoc *j, int64_t x, StBreak **v, uint32_t *n, char *err, size_t errlen) {
    *v = NULL; *n = 0; if (x < 0 || j->node[x].t == WJ_NULL) return VU_OK;
    if (j->node[x].t != WJ_ARR || j->node[x].n > 10000) return vu_fail(err, errlen, VU_E_ARG, "'breaks' is a list of up to 10000 places: {\"line\"}, with \"kind\" and \"name\" of a program");
    *v = (StBreak *)edit_xcalloc(((size_t)j->node[x].n + 1) * sizeof **v); uint64_t k = (uint64_t)x + 1;
    for (; *n < (uint32_t)j->node[x].n; k = wj_next(j, k)) { if (st_one(j, (int64_t)k, &(*v)[*n])) { st_brk_free(*v, *n); *v = NULL; *n = 0; return vu_fail(err, errlen, VU_E_ARG, "a breakpoint needs a line"); } ++*n; }
    return VU_OK;
}
static int st_same(const char *a, const char *b) { return a && b ? !strcmp(a, b) : !a && !b; }
static int st_start(Vdb *d, const WJDoc *j, int64_t x, StRun **out, char *err, size_t errlen) {
    char *text = vj_dup(j, ov_get(j, x, "text")), *use = vj_dup(j, ov_get(j, x, "database")); TlCmds a; int rc; const int stored = ov_get(j, x, "name") >= 0; memset(&a, 0, sizeof a);
    if (stored && (text || st_flag(j, x, "trial", 1))) { free(text); free(use); return vu_fail(err, errlen, VU_E_ARG, "'name', a text of the .qvcol, is for a run that counts, without 'text' and with \"trial\":false: a test run takes the commands as 'text'"); }
    if (stored) text = v9_strdup("");
    if (!text) { free(use); return vu_fail(err, errlen, VU_E_ARG, "'text' is not given: the commands to run"); }
    if (d->in || d->frame) { free(text); free(use); return vu_fail(err, errlen, VU_E_ARG, "a run does not begin inside a transaction"); }
    if ((rc = tl_split(text, strlen(text), 0, &a, err, errlen))) { free(text); free(use); return rc; }
    StRun *s = (StRun *)edit_xcalloc(sizeof *s); uint8_t id[16]; const double now = mono_now(); const int64_t most = st_num(j, x, "rows", 100); VdbOpt o = d->o; TlPlace p = {text, 0, 1, 1};
    pthread_cond_init(&s->c, NULL); s->refs = 1; s->text = text; s->rows = (uint32_t)(most < 0 ? 0 : most > 100000 ? 100000 : most); s->trial = st_flag(j, x, "trial", 1); s->wait = st_flag(j, x, "pause", 0); s->mode = SM_GO; s->n = a.n; s->cmd = (StCmd *)edit_xcalloc(((size_t)a.n + 1) * sizeof *s->cmd);
    for (uint32_t k = 0; k < a.n; k++) { StCmd *c = &s->cmd[k]; tl_goto(&p, a.c[k].from); c->from = a.c[k].from; c->end = a.c[k].end; c->what = a.c[k].what; c->line = p.line; c->col = p.col; c->len = tl_chars(text, a.c[k].from, a.c[k].end); c->kind = v9_strdup(a.c[k].kind); }
    tl_cmds_free(&a); if (stored) rc = tx_plan(d, j, x, s, err, errlen);
    s->file = v9_strdup(d->file); s->ident = d->ident ? v9_strdup(d->ident) : NULL; s->user = d->user ? v9_strdup(d->user) : NULL; s->capu = d->capu;
    if (!rc && v9_random_bytes(id, 16)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); else if (!rc) qv_hex(id, 16, s->id);
    if (!rc) rc = st_breaks(j, ov_get(j, x, "breaks"), &s->brk, &s->nbrk, err, errlen);
    if (!rc && !(rc = vdb_open(d->file, &o, &s->d, err, errlen))) {
        s->d->no_files = d->no_files; s->d->page = d->page; s->d->mem_max = d->mem_max; s->d->cap = rg_cap_hold(d->cap); s->d->capu = d->capu; if (d->ident) s->d->ident = v9_strdup(d->ident); if (d->user) s->d->user = v9_strdup(d->user);
        if (use || d->use) rc = vdb_use(s->d, use ? use : d->use, err, errlen);
        if (rc) { char e[300]; vdb_close(s->d, e, sizeof e); s->d = NULL; }
    }
    if (!rc) {
        pthread_mutex_lock(&st.mu);
        for (StRun *v = st.v, *w; v; v = w) { w = v->next; if (v->over && now - v->ended > ST_KEEP) st_out(v); }
        if (st.n >= ST_MOST) { StRun *old = NULL; for (StRun *v = st.v; v; v = v->next) if (v->over && (!old || v->ended < old->ended)) old = v; if (old) st_out(old); }
        if (st.n >= ST_MOST) rc = vu_fail(err, errlen, VU_E_BUSY, "%d runs are going on already", ST_MOST);
        else { pthread_t t; s->refs = 3; if (pthread_create(&t, NULL, st_run, s)) rc = vu_fail(err, errlen, VU_E_LIMIT, "no thread for the run"); else { pthread_detach(t); s->next = st.v; st.v = s; st.n++; } }
        pthread_mutex_unlock(&st.mu);
        if (rc) { char e[300]; vdb_close(s->d, e, sizeof e); s->d = NULL; }
    }
    free(use); if (rc) { st_free(s); return rc; }
    *out = s;                                                         /* one part for the list, one for its thread, one for the caller */
    return VU_OK;
}
/* {"do":"start","text" (or "name", a text of the .qvcol, with "trial":false, "commands": numbers of those that shall run, all without it, and "revision"),"database","trial":true,"pause":false,"breaks":[{"kind","name","line"}],"rows":100}; then with "run": "look" ("seq": what was seen, "ms": wait up to 10000 for something newer), "go", "into", "over",
 * "out", each with "until": a place, "pause" (a run that is going stands still before its next step, after a command that cannot be interrupted; until then "pausing" is true), "more" (the pause begins anew), "breaks", "stop", "end" (stop, and forget it). The answer is always how it stands, st_say */
int vdb_code_step(Vdb *d, const char *ask, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d); if (!ask || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const char *const can[] = {"start", "look", "go", "into", "over", "out", "more", "breaks", "stop", "end", "pause"};
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)ask, strlen(ask)); int what = -1, rc = VU_OK; StRun *s = NULL;
    if (x < 0 || j.node[x].t != WJ_OBJ) { wj_free(&j); return vu_fail(err, errlen, VU_E_ARG, "a JSON object with \"do\" was expected"); }
    for (int k = 0; k < 11; k++) if (ov_is(&j, ov_get(&j, x, "do"), can[k])) what = k;
    if (what < 0) { wj_free(&j); return vu_fail(err, errlen, VU_E_ARG, "'do' is start, look, go, into, over, out, pause, more, breaks, stop or end"); }
    uint64_t seen = (uint64_t)st_num(&j, x, "seq", 0); int64_t ms = st_num(&j, x, "ms", 0);
    if (!what && !ms && st_flag(&j, x, "pause", 0)) ms = 2000;          /* it stands still at once */
    if (!what) { rc = st_start(d, &j, x, &s, err, errlen); if (!rc) pthread_mutex_lock(&st.mu); }
    else {
        char *id = vj_dup(&j, ov_get(&j, x, "run")); pthread_mutex_lock(&st.mu);
        for (StRun *v = st.v; v && id; v = v->next) if (!strcmp(v->id, id) && !strcmp(v->file, d->file) && st_same(v->ident, d->ident) && st_same(v->user, d->user) && v->capu == d->capu) s = v;
        free(id); if (s) s->refs++; else { pthread_mutex_unlock(&st.mu); rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no such run: it was ended, or its results are too old"); }
    }
    if (rc) { wj_free(&j); vt_code = 0; return rc; }
    if (what >= 2 && what <= 5) {
        StBreak b; const int64_t u = ov_get(&j, x, "until");
        if (s->over) rc = vu_fail(err, errlen, VU_E_ARG, "the run is over"); else if (!s->paused) rc = vu_fail(err, errlen, VU_E_ARG, "the run does not stand still");
        else if (u >= 0 && st_one(&j, u, &b)) rc = vu_fail(err, errlen, VU_E_ARG, "'until' needs a line");
        else {
            if (u >= 0) { s->brk = (StBreak *)conv_xrealloc(s->brk, ((size_t)s->nbrk + 1) * sizeof *s->brk); s->brk[s->nbrk++] = b; s->once = 1; }
            const PgFrame *f = s->d ? (const PgFrame *)s->d->frame : NULL; s->deep = f ? f->deep : 0; __atomic_store_n(&s->mode, what == 2 ? SM_GO : what == 3 ? SM_INTO : what == 4 ? SM_OVER : SM_OUT, __ATOMIC_RELEASE);
            s->go = 1; s->paused = 0; st_ring(s); if (!ms) ms = 100;    /* most steps are over by then */
        }
    } else if (what == 6) { if (!s->paused) rc = vu_fail(err, errlen, VU_E_ARG, "the run does not stand still"); else { s->until = mono_now() + ST_PAUSE; st_ring(s); } }
    else if (what == 7) { StBreak *b; uint32_t n; if (!(rc = st_breaks(&j, ov_get(&j, x, "breaks"), &b, &n, err, errlen))) { st_brk_free(s->brk, s->nbrk); s->brk = b; __atomic_store_n(&s->nbrk, n, __ATOMIC_RELEASE); s->once = 0; } }
    else if (what == 10) { if (s->over) rc = vu_fail(err, errlen, VU_E_ARG, "the run is over"); else if (!s->paused) { __atomic_store_n(&s->hold, 1, __ATOMIC_RELEASE); st_ring(s); if (!ms) ms = 100; } }
    else if (what >= 8) { if (!s->over) s->why = "stopped"; __atomic_store_n(&s->stop, 1, __ATOMIC_RELEASE); st_ring(s); }
    if (!rc) {
        const double until = mono_now() + (double)(ms < 0 ? 0 : ms > 10000 ? 10000 : ms) / 1000;
        if (what == 1) while (s->seq <= seen && !s->over && mono_now() < until && !v9_told(d->stop)) st_sleep(s);
        else if (!what || what == 10 || (what >= 2 && what <= 5)) while (!s->paused && !s->over && mono_now() < until && !v9_told(d->stop)) st_sleep(s);
        else if (what >= 8) { const double t = mono_now() + 10; while (!s->over && mono_now() < t) st_sleep(s); }
        st_say(s, seen, o);
        if (what == 9) st_out(s);
    }
    st_drop(s); pthread_mutex_unlock(&st.mu); wj_free(&j); vt_code = 0;
    return rc;
}
