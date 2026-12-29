/* live.c: step (what a state machine does next), replica (exact copies of a database file that follow it) */

/* ================================================================ step */

static void c_step_name(COut *o, const W5Machine *m, int part, int64_t k) {
    const W5Val *v = &m->part[part].key;
    if (k < 0) { c_out(o, CT_NULL, NULL, 0); return; }
    uint64_t from = k ? v->ends[k - 1] : 0;
    c_out(o, CT_TEXT, v->bytes + from, v->ends[k] - from);
}
static int c_step_find(const W5Machine *m, int part, const char *name, int64_t *k) {
    static const char *const what[] = {"state", "transition", "event", "function", "variable"};
    return (*k = w5sm_find(m, 0, part, name, strlen(name))) < 0 ? c_say(VU_E_NOTFOUND, "the machine has no %s '%s'", what[part], name) : CX_OK;
}
static int c_step_time(const char *s, uint64_t *ns) {                  /* 1500ms, 2.5h; a number alone is seconds */
    static const struct { const char *u; double ns; } unit[] = {{"", 1e9}, {"ns", 1}, {"us", 1e3}, {"ms", 1e6}, {"s", 1e9}, {"m", 6e10}, {"min", 6e10}, {"h", 3.6e12}, {"d", 8.64e13}};
    char *e;
    double x = strtod(s, &e);
    if (e == s || !(x >= 0)) return -1;
    for (size_t k = 0; k < sizeof unit / sizeof *unit; k++) if (!strcmp(unit[k].u, e)) { if (x * unit[k].ns >= 1.8e19) return -1; *ns = (uint64_t)(x * unit[k].ns); return 0; }
    return -1;
}
/* every transition that fits, in the order in which they are tried: the first one whose guard says yes is the one. The program only says what the definition says and calls nothing */
static int c_step(CArgs *a) {
    static const char *const names[] = {"guard", "state", "previous", "exit", "action", "enter", "stay"}, *const wrong[] = {"what", "name", "number"};
    const char *col = c_opt(a, "columns"), *event = c_opt(a, "event"), *value = c_opt(a, "value"), *time = c_opt(a, "waited"), *before = c_opt(a, "previous"), *to = c_opt(a, "to");
    char *at, err[512] = "";
    uint64_t row = 0;
    int rc, doubts = c_has(a, "doubts"), given = !!event + !!value + !!time;
    W5MachineGot got;
    W5Machine m;
    memset(&got, 0, sizeof got);
    if (c_opt(a, "row") && c_number(c_opt(a, "row"), &row)) return c_usage("--row takes one number, the first row is 0");
    if (given > 1) return c_usage("one of --event, --value and --waited: a step has one reason");
    if (doubts && (given || before || to || a->n > 1)) return c_usage("--doubts looks at the whole machine and goes with -c and --row only");
    if (time && c_step_time(time, &got.waited)) return c_usage("--waited takes a time: 90, 1500ms, 2.5h");
    if ((rc = c_table(a, a->pos[0], &at))) return rc;
    W5Many *s = c_open(a, at, &rc);
    free(at);
    if (!s) return rc;
    int64_t c = -1, state = -1, previous = -1, chosen = -1;
    if (col) { if ((c = w5set_find_name(s, (const uint8_t *)col, (uint32_t)strlen(col))) < 0) rc = c_say(VU_E_SCHEMA, "there is no column '%s'", col); }
    else {
        for (uint32_t k = 0; k < w5set_ncols(s) && !rc; k++) if (w5set_dtype(s, k) == W5T_MACHINE) { if (c >= 0) rc = c_usage("there are several columns of state machines: which one? -c COLUMN"); c = k; }
        if (!rc && c < 0) rc = c_say(VU_E_SCHEMA, "%s: there is no column of state machines", a->pos[0]);
    }
    if (!rc && w5set_dtype(s, (uint32_t)c) != W5T_MACHINE) rc = c_say(VU_E_SCHEMA, "'%s' is not a column of state machines", col);
    if (!rc && row >= w5set_rows(s)) rc = c_say(VU_E_ARG, "row %llu is not there: the table has %llu, from 0 on", (unsigned long long)row, (unsigned long long)w5set_rows(s));
    if (rc) { w5set_close(s); return rc; }
    if (w5sm_of_row(s, (uint32_t)c, row, &m, err, sizeof err)) { rc = c_w5(err); w5set_close(s); return rc; }
    w5set_close(s);
    WJBuf js = {NULL, 0, 0};
    COut o;
    if (m.valid && !m.valid[0]) { c_note("null"); rc = CX_NONE; }
    else if (doubts) {
        uint64_t ns = m.ends[W5SM_STATES][0], nt = m.ends[W5SM_TRANSITIONS][0];
        uint8_t *x = (uint8_t *)c_get(ns + 1), *y = (uint8_t *)c_get(nt + 1);
        int64_t n = w5sm_doubts(&m, 0, x, y);
        c_out_open(&o, c_form(a), 3, wrong);
        for (uint64_t k = 0; k < ns; k++) if (x[k]) { c_out(&o, CT_TEXT, "no way leads to this state", 26); c_step_name(&o, &m, W5SM_STATES, (int64_t)k); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)k); }
        for (uint64_t k = 0; k < nt; k++) if (y[k]) { c_out(&o, CT_TEXT, "one before this transition always fits first", 44); c_step_name(&o, &m, W5SM_STATES, m.source[k]); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)k); }
        c_out_close(&o);
        free(x); free(y);
        rc = n > 0 ? CX_NONE : CX_OK;
    } else {
        if (a->n > 1) rc = c_step_find(&m, W5SM_STATES, a->pos[1], &state);
        else for (uint64_t k = 0; k < m.ends[W5SM_STATES][0]; k++) if (m.state_is[k] & W5SM_START) state = (int64_t)k;
        if (!rc && before) rc = c_step_find(&m, W5SM_STATES, before, &previous);
        if (!rc && to) rc = c_step_find(&m, W5SM_STATES, to, &chosen);
        got.on = event ? W5SM_ON_EVENT : value ? W5SM_ON_VALUE : time ? W5SM_ON_TIME : W5SM_ON_NOTHING;
        if (!rc && event) rc = c_step_find(&m, W5SM_EVENTS, event, &got.event);
        if (!rc && value) {                                            /* JSON, or a text without its quotes */
            WJDoc d;
            wj_init(&d);
            int64_t x = wj_parse(&d, (const uint8_t *)value, strlen(value));
            if (x >= 0) wj_dump(&d, (uint64_t)x, 0, &js); else wj_quote((const uint8_t *)value, strlen(value), 0, &js);
            wj_free(&d);
            got.value = (const char *)js.p; got.value_len = (size_t)js.n;
        }
        if (!rc) {
            uint32_t shown = 0;
            c_out_open(&o, c_form(a), 7, names);
            for (int64_t t = -1; !rc && (t = w5sm_next(&m, 0, state, &got, t)) >= 0;) {
                W5MachineStep w;
                if (w5sm_go(&m, 0, t, state, previous, chosen, &w, err, sizeof err)) { rc = c_say(VU_E_ARG, "%s (%s)", err, m.goes[t] == W5SM_PREVIOUS ? "--previous STATE" : "--to STATE"); break; }
                c_step_name(&o, &m, W5SM_FUNCTIONS, m.guard[t]); c_step_name(&o, &m, W5SM_STATES, w.state); c_step_name(&o, &m, W5SM_STATES, w.previous);
                const int64_t f[4] = {w.exit, w.action, w.enter, w.stay};
                for (int k = 0; k < 4; k++) c_step_name(&o, &m, W5SM_FUNCTIONS, f[k]);
                shown++;
                if (m.guard[t] < 0) break;                             /* nothing behind it is ever tried */
            }
            if (shown) c_out_close(&o); else c_out_drop(&o);
            if (!rc && !shown) {
                rc = CX_NONE;
                if (m.state_is[state] & W5SM_END) c_note("this is an end state");
                else c_note(m.unfit == W5SM_IGNORE || !given ? "nothing fits: it stays in this state" : m.unfit == W5SM_ERROR ? "nothing fits, and that is an error in this machine" : "nothing fits: this machine goes to its fault state");
            }
        }
    }
    free(js.p); w5sm_free(&m);
    return rc;
}

/* ================================================================ replica */

typedef struct CServe { Vrep *r; VrepIo io; pthread_t t; int done; uint32_t no; struct CServe *next; } CServe;
static void *c_serve_one(void *x) {
    CServe *s = (CServe *)x;
    char err[512] = "";
    int rc = vrep_serve(s->r, &s->io, err, sizeof err);
    if (rc) c_note("replica %u is gone: %s", s->no, err); else c_note("replica %u is gone", s->no);
    __atomic_store_n(&s->done, 1, __ATOMIC_RELEASE);
    return NULL;
}
static VrepIo c_chan_io(SysChan *c) { VrepIo io; memset(&io, 0, sizeof io); io.read = sys_chan_read; io.write = sys_chan_write; io.close = sys_chan_close; io.ctx = c; io.trusted = 1; return io; }      /* a socket of this user on this machine */
#ifndef _WIN32
static void c_term(int s) { (void)s; c_stop = 1; }                     /* a service is told to end with SIGTERM */
#endif
static void c_until_stopped(void) {
#ifndef _WIN32
    struct sigaction s;
    memset(&s, 0, sizeof s);
    s.sa_handler = c_term; sigemptyset(&s.sa_mask);
    sigaction(SIGTERM, &s, NULL); sigaction(SIGHUP, &s, NULL);
#endif
    c_stoppable = 1;
}
static int c_rep_serve(const char *file, const char *sock) {
    char err[512] = "";
    Vrep *r = NULL;
    SysChan *l = NULL;
    CServe *list = NULL;
    uint32_t no = 0;
    int rc = vrep_open(c_path(file), NULL, &r, err, sizeof err);
    if (rc) return c_say(rc, "%s", err);
    if (sys_listen(c_path(sock), &l)) { rc = errno == EADDRINUSE ? c_say(VU_E_BUSY, "%s: another program listens there", sock) : c_say(vu_classify(errno, NULL), "%s: %s", sock, strerror(errno)); vrep_close(r); return rc; }
    c_until_stopped();
    c_note("ready: replicas can come to %s. Ctrl+C ends it", sock);
    while (!c_stop) {
        SysChan *c;
        int k = sys_accept(l, 300, &c);
        if (!k) {
            CServe *s = (CServe *)c_get(sizeof *s);
            memset(s, 0, sizeof *s);
            s->r = r; s->io = c_chan_io(c); s->no = ++no;
            c_note("replica %u has come", no);
            if (pthread_create(&s->t, NULL, c_serve_one, s)) { sys_chan_close(c); free(s); c_note("no thread for it: it has to come again"); }
            else { s->next = list; list = s; }
        } else if (k != SYS_AGAIN && !c_stop) { rc = c_say(VU_E_IO, "%s: %s", sock, strerror(errno)); break; }
        for (CServe **p = &list; *p;) { CServe *s = *p; if (__atomic_load_n(&s->done, __ATOMIC_ACQUIRE)) { pthread_join(s->t, NULL); *p = s->next; free(s); } else p = &s->next; }
    }
    vrep_close(r);                                                     /* ends all of them */
    while (list) { CServe *s = list; list = s->next; pthread_join(s->t, NULL); free(s); }
    sys_chan_close(l);
    c_stoppable = 0;
    return rc;
}
static int c_rep_follow(const char *file, const char *node, const char *sock) {
    char err[512] = "", was[512] = "";
    int rc = CX_OK, on = 0;
    c_until_stopped();
    while (!c_stop) {
        SysChan *c;
        int r;
        if (sys_connect(c_path(sock), &c)) { r = VU_E_IO; snprintf(err, sizeof err, "%s: %s", sock, strerror(errno)); }
        else {
            VrepIo io = c_chan_io(c);
            if (!on) c_note("connected to %s", sock);
            on = 1; err[0] = 0;
            r = vrep_follow(c_path(file), node, &io, &c_stop, err, sizeof err);
        }
        if (c_stop) break;
        if (r && !vu_retryable(r)) { rc = c_say(r, "%s", err); break; }
        if (on || strcmp(err, was)) c_note("not connected%s%s. It tries again every second", *err ? ": " : "", err);
        on = 0; memcpy(was, err, sizeof was);
        for (int k = 0; k < 10 && !c_stop; k++) v9_sleep_ms(100);
    }
    c_stoppable = 0;
    return rc;
}
static int c_replica(CArgs *a) {
    static const struct { const char *name; uint32_t args; const char *use; } sub[] = {{"status", 0, ""}, {"init", 1, "NODE"}, {"serve", 1, "SOCKET"}, {"follow", 2, "NODE SOCKET"}, {"promote", 0, "[--force]"}, {"leave", 0, ""}, {"wait", 1, "TERM.GENERATION.TRANSACTION"}};
    const char *file = a->pos[0], *what = a->n > 1 ? a->pos[1] : "status";
    char err[512] = "";
    int k = 0, r = 0, n = (int)(sizeof sub / sizeof *sub);
    while (k < n && strcmp(sub[k].name, what)) k++;
    if (k == n) return c_usage("'%s' is none of status, init, serve, follow, promote, leave, wait", what);
    if (a->n > 1 && a->n - 2 != sub[k].args) return c_usage("vcol replica FILE %s %s", what, sub[k].use);
    if (k == 2) return c_rep_serve(file, a->pos[2]);
    if (k == 3) return c_rep_follow(file, a->pos[2], a->pos[3]);
    if (k != 3 && k != 6 && vu_exists(c_path(file)) <= 0) return c_say(VU_E_NOTFOUND, "%s: there is no such file", file);
    if (k == 0) {
        WJBuf b = {NULL, 0, 0};
        if (!(r = vrep_status(c_path(file), &b, err, sizeof err))) c_json_line(&b);
        free(b.p);
        if (r == VU_E_NOTFOUND) { c_note("%s belongs to no group. vcol replica FILE init NODE begins one", file); return CX_NONE; }
    } else if (k == 1) r = vrep_init(c_path(file), a->pos[2], err, sizeof err);
    else if (k == 4) {
        if (!c_sure("%s: this copy becomes the one that is written to. The old one must have ended, else there are two", file)) return CX_USAGE;
        r = vrep_promote(c_path(file), c_has(a, "force"), err, sizeof err);
    } else if (k == 5) { if (!c_sure("%s: it leaves its group and is a file of its own", file)) return CX_USAGE; r = vrep_leave(c_path(file), err, sizeof err); }
    else {
        VrepPos to;
        unsigned long long x[3];
        char end;
        if (sscanf(a->pos[2], "%20llu.%20llu.%20llu%c", &x[0], &x[1], &x[2], &end) != 3) return c_usage("wait takes three numbers of the status of the primary: TERM.GENERATION.TRANSACTION");
        to.term = x[0]; to.generation = x[1]; to.transaction = x[2];
        uint64_t s = c_num(a, "seconds", 30);
        r = vrep_wait(c_path(file), &to, s > 4000000 ? UINT32_MAX : (uint32_t)(s * 1000), err, sizeof err);
    }
    return r ? c_say(r, "%s", err) : CX_OK;
}
