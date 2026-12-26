/* work.c: many tasks at once, by the workers of the library. Part of cmd.c */

static char *c_work_line(FILE *f, WJBuf *b) {                          /* the next line without its end, or NULL */
    char t[4096];
    b->n = 0;
    while (fgets(t, sizeof t, f)) {
        const size_t n = strlen(t);
        wjb_put(b, t, n);
        if (n && t[n - 1] == '\n') break;
    }
    if (!b->n) return NULL;
    while (b->n && (b->p[b->n - 1] == '\n' || b->p[b->n - 1] == '\r')) b->n--;
    wjb_put(b, "", 1);
    b->n--;
    return (char *)b->p;
}
/* a result that came -> 1, none within ms -> 0, no task is open any more -> -1. *rc: how the first one that failed ends the program */
static int c_work_next(int ms, int *rc) {
    char o[40], err[512] = "";
    WJBuf b = {NULL, 0, 0};
    int got = -1;
    snprintf(o, sizeof o, "{\"ms\":%d}", ms);
    const int r = vcol_port_work(VCOL_WORK_NEXT, o, strlen(o), &b, err, sizeof err);
    if (r) *rc = c_say(r, "%s", err);
    else {
        wjb_put(&b, "", 1);
        b.n--;
        const char *t = (const char *)b.p, *bad = strstr(t, "\"ok\":");      /* it stands before every text of the user */
        if (!strncmp(t, "{\"open\":", 8)) got = strcmp(t, "{\"open\":0}") ? 0 : -1;
        else {
            got = 1;
            c_json_line(&b);
            if (bad && !strncmp(bad, "\"ok\":false,\"code\":", 19)) {
                const int code = atoi(bad + 19);
                unsigned long long task = 0;
                sscanf(t, "{\"task\":%llu", &task);
                const int e = c_say(code < VU_E_OTHER ? VU_E_OTHER : code, "task %llu failed", task);
                if (!*rc) *rc = e;
            }
        }
    }
    free(b.p);
    return got;
}
static int c_work(CArgs *a) {
    char err[512] = "", o[80];
    WJBuf b = {NULL, 0, 0}, s = {NULL, 0, 0};
    int rc = CX_OK, r;
    uint64_t line = 0, last = 0;
    if (c_has(a, "state")) {
        if ((r = vcol_port_work(VCOL_WORK_STATE, NULL, 0, &b, err, sizeof err))) return c_say(r, "%s", err);
        v9_sleep_ms(300);                                            /* how busy something is shows only between two looks */
        b.n = 0;
        if ((r = vcol_port_work(VCOL_WORK_STATE, NULL, 0, &b, err, sizeof err))) { free(b.p); return c_say(r, "%s", err); }
        c_json_line(&b);
        free(b.p);
        return CX_OK;
    }
    const char *from = a->n ? a->pos[0] : "-";
    FILE *f = strcmp(from, "-") ? v9_fopen(c_path(from), "rb") : stdin;
    if (!f) { r = errno; return c_say(vu_classify(r, NULL), "%s: %s", from, strerror(r)); }
    if (c_has(a, "jobs")) {
        const unsigned long long jobs = c_num(a, "jobs", 0);
        if (jobs < 1 || jobs > 64) { if (f != stdin) fclose(f); return c_usage("--jobs is a number from 1 to 64"); }
        const int n = snprintf(o, sizeof o, "{\"calculate\":%llu,\"wait\":%llu}", jobs, jobs);
        if ((r = vcol_port_work(VCOL_WORK_LIMITS, o, (uint64_t)n, NULL, err, sizeof err))) { if (f != stdin) fclose(f); return c_say(r, "%s", err); }
    }
    c_stoppable = 1;
    for (const char *t; !c_stop && (t = c_work_line(f, &b));) {
        line++;
        while (*t == ' ' || *t == '\t') t++;
        if (!*t || *t == '#') continue;
        s.n = 0;
        if (*t == '{') {                                               /* its result comes to c_work_next, whatever the line says */
            const char *in = t + 1, *more = in;
            while (*more == ' ' || *more == '\t') more++;
            size_t n = strlen(in);
            while (n && (in[n - 1] == ' ' || in[n - 1] == '\t')) n--;
            if (n && in[n - 1] == '}') { wjb_put(&s, "{", 1); wjb_put(&s, in, n - 1); wjb_put(&s, *more == '}' ? "\"next\":true}" : ",\"next\":true}", *more == '}' ? 12 : 13); }
        }
        if (!s.n) { r = c_say(VU_E_ARG, "line %llu is not a JSON object", (unsigned long long)line); if (!rc) rc = r; continue; }
        WJBuf q = {NULL, 0, 0};
        while ((r = vcol_port_work(VCOL_WORK_START, (const char *)s.p, s.n, &q, err, sizeof err)) == VU_E_BUSY && !c_stop && c_work_next(200, &rc) >= 0) q.n = 0;      /* too much is waiting: first some results */
        if (r) { r = c_say(r, "line %llu: %s", (unsigned long long)line, err); if (!rc) rc = r; }
        else { unsigned long long id = 0; wjb_put(&q, "", 1); sscanf((const char *)q.p, "{\"task\":%llu", &id); last = id; }
        free(q.p);
        while (c_work_next(0, &rc) == 1) {}
    }
    if (f != stdin) fclose(f);
    free(b.p); free(s.p);
    int told = 0;
    for (int got; (got = c_work_next(200, &rc)) >= 0;) if (c_stop && !told) {      /* Ctrl+C: what has begun is finished, the rest is not begun */
        told = 1;
        for (uint64_t k = 1; k <= last; k++) { const int n = snprintf(o, sizeof o, "{\"task\":%llu}", (unsigned long long)k); (void)vcol_port_work(VCOL_WORK_CANCEL, o, (uint64_t)n, NULL, err, sizeof err); }
    }
    c_stoppable = 0;
    return c_stop ? CX_STOPPED : rc;
}
