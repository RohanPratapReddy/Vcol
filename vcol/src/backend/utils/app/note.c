/* note.c: what a server was doing when it ended (host.c). A change that is asked for over the network can be on its way while the server is killed, or its machine loses power. So every connection writes down
 * what it does, in a file of its own among the state of this account, closed to all others: that a change begins, which commit it is about to make (v9_heed, told right before the bytes that make it count),
 * and how it ended. When the server starts again it looks which of these commits are in their files, before anybody opens one. Then it can say what became of a change: done, not done, or a part of it.
 * Nothing is flushed for this: what a program has written is there when the program is killed. After a loss of power the last lines may be missing; the start of the machine tells the two apart, and then only
 * what can be proved is said. No value of a table stands in a note, only the answer that is owed.
 *
 *     vcol-notes 1 GOOD BOOT PID WHO        GOOD: 1, or 0 when something could not be written
 *     b ID SURE OF STAMPS FILE TARGET       it begins. SURE: without a commit nothing was changed; OF: so many commands, 0: not known; STAMPS: how the files beside it were; TARGET: what an export makes, or -
 *     c ID CMD OWN GEN SALT TXN AT INO CRC AGAIN      command CMD commits. OWN: 0: in another file, or in a way that cannot be looked up
 *     t FOLDER                              a file that comes in has this folder for a while
 *     e ID OPEN ROWS SAY                    it is over, with this answer
 *     v ID STATE K OF                       found at the next start: 0 not done, 2 done, 4 not known, 5 K of its OF commands are done */

#define WAP_NOTE_MOST (1u << 20)                                      /* then only its end is kept */
#define WAP_NOTE_TAIL (64u << 10)
#define WAP_NOTE_DAY 86400                                            /* seconds that such a file is kept */
typedef struct WapNote { pthread_mutex_t mu; int fd, refs, any; uint64_t at, head; char *path; } WapNote;

static void wap_hexed(WJBuf *o, const void *p, uint64_t n) { static const char d[] = "0123456789abcdef"; const uint8_t *b = (const uint8_t *)p; if (!n) { vu_s(o, "-"); return; } for (uint64_t k = 0; k < n; k++) { const char t[2] = {d[b[k] >> 4], d[b[k] & 15]}; wjb_put(o, t, 2); } }
static uint8_t *wap_unhexed(const char *s, uint64_t *n) {             /* with a 0 behind it; NULL: none */
    const size_t m = strlen(s); uint8_t *b; *n = 0; if (!m || m % 2 || strspn(s, "0123456789abcdef") != m) return NULL;
    b = (uint8_t *)edit_xmalloc(m / 2 + 1); for (size_t k = 0; k < m; k += 2) { unsigned v = 0; sscanf(s + k, "%2x", &v); b[k / 2] = (uint8_t)v; }
    *n = m / 2; b[*n] = 0; return b;
}
/* this start of the machine; 0: it cannot be told apart from others */
static uint64_t wap_boot(void) {
#ifdef _WIN32
    return (uint64_t)((vu_now_ms() - (int64_t)GetTickCount64()) / 1000);
#else
    return mark_boot();
#endif
}
static int wap_boot_is(uint64_t a) {
    const uint64_t b = wap_boot(); if (!a || !b) return 0;
#ifdef _WIN32
    return (a > b ? a - b : b - a) <= 10;                             /* the clock may have been set right a little */
#else
    return a == b;
#endif
}
#ifdef _WIN32
static unsigned long wap_pid(void) { return GetCurrentProcessId(); }
#else
static unsigned long wap_pid(void) { return (unsigned long)getpid(); }
#endif
static char *wap_notes_dir(int make) { char *d, *p, e[300]; if (vos_dir(VOS_STATE, make, &d, e, sizeof e)) return NULL; p = vu_path(d, "app-notes"); free(d); if (make && v9_mkdir_own(p) && errno != EEXIST) { free(p); return NULL; } return p; }
static char *wap_note_path(const uint8_t token[16], int make) { char *d = wap_notes_dir(make), n[40], *p; if (!d) return NULL; for (int k = 0; k < 16; k++) sprintf(n + 2 * k, "%02x", token[k]); strcpy(n + 32, ".txt"); p = vu_path(d, n); free(d); return p; }

static WapNote *wap_note_new(const uint8_t token[16], const char *who) {      /* NULL: there is no place for it */
    char *p = wap_note_path(token, 1); if (!p) return NULL;
    const int fd = v9_open(p, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); WJBuf o = {NULL, 0, 0};
    if (fd < 0) { free(p); return NULL; }
    vu_f(&o, "vcol-notes 1 1 %llu %lu %s\n", VU_U(wap_boot()), wap_pid(), who);
    if (!wap_boot() || wall(fd, o.p, o.n, 0)) { v9_close_fd(fd); v9_unlink(p); free(p); free(o.p); return NULL; }
    WapNote *n = (WapNote *)edit_xcalloc(sizeof *n); pthread_mutex_init(&n->mu, NULL); n->fd = fd; n->refs = 1; n->at = n->head = o.n; n->path = p; free(o.p); return n;
}
static WapNote *wap_note_more(WapNote *n) { if (n) { pthread_mutex_lock(&n->mu); n->refs++; pthread_mutex_unlock(&n->mu); } return n; }
static void wap_note_drop(WapNote *n) {
    if (!n) return;
    pthread_mutex_lock(&n->mu); const int left = --n->refs; pthread_mutex_unlock(&n->mu); if (left) return;
    if (n->fd >= 0) v9_close_fd(n->fd);
    if (!n->any) v9_unlink(n->path);                                  /* it has changed nothing */
    pthread_mutex_destroy(&n->mu); free(n->path); free(n);
}
static void wap_note_short(WapNote *n) {                              /* with n->mu: a new file with its head and its end */
    uint8_t *b = (uint8_t *)edit_xmalloc(n->head + WAP_NOTE_TAIL); char *t = tmp_name(n->path, "take"); int fd = -1; const uint64_t from = n->at - WAP_NOTE_TAIL;
    if (t && read_full(n->fd, b, (size_t)n->head, 0) == (int64_t)n->head && read_full(n->fd, b + n->head, WAP_NOTE_TAIL, from) == WAP_NOTE_TAIL && (fd = v9_open(t, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600)) >= 0) {
        const uint8_t *q = (const uint8_t *)memchr(b + n->head, '\n', WAP_NOTE_TAIL); const uint64_t skip = q ? (uint64_t)(q + 1 - (b + n->head)) : WAP_NOTE_TAIL, m = WAP_NOTE_TAIL - skip;
        memmove(b + n->head, b + n->head + skip, (size_t)m);
        const int bad = wall(fd, b, n->head + m, 0) != 0; v9_close_fd(fd);
        if (!bad) { v9_close_fd(n->fd); (void)v9_rename_replace(t, n->path); n->fd = v9_open(n->path, (O_RDWR | O_CLOEXEC) | O_BINARY); V9Stat st; n->at = n->fd >= 0 && !v9_fstat(n->fd, &st) ? (uint64_t)st.st_size : 0; }
        v9_unlink(t);
    }
    free(t); free(b);
}
static void wap_note_put(WapNote *n, const WJBuf *line) {
    pthread_mutex_lock(&n->mu);
    if (n->at > WAP_NOTE_MOST) wap_note_short(n);
    if (n->fd >= 0 && wall(n->fd, line->p, line->n, n->at)) (void)wall(n->fd, "0", 1, 13);      /* from here on it proves nothing: GOOD, for which no room is needed any more */
    n->at += line->n; n->any = 1;
    pthread_mutex_unlock(&n->mu);
}
/* how the files beside a database are: its programs, its views, what an export makes */
static void wap_stamps(WJBuf *o, const char *file, const char *target) {
    char *p[3] = {qv_path(file), vu_join(file, ".db"), target ? vu_dup(target, strlen(target)) : NULL};
    for (int k = 0; k < 3; k++) { V9Stat st; const int no = !p[k] || v9_stat(p[k], &st); vu_f(o, "%s%llx.%llx", k ? "," : "", no ? 0ull : VU_U(vu_mtime_ns(&st)), no ? 0ull : VU_U(st.st_size)); free(p[k]); }
}

/* ---- while it is being done, on the thread that does it */
typedef struct { WapNote *n; uint64_t id; uint32_t cmd; const char *file; } WapHeed;
static V9_THREAD_LOCAL WapHeed wap_heed;
static void wap_note_commit(void *ctx, const char *file, const V9Commit *c) {
    const WapHeed *h = (const WapHeed *)ctx; WJBuf o = {NULL, 0, 0}; V9Stat a, b;
    const int own = c && (!strcmp(file, h->file) || (!v9_stat(file, &a) && !v9_stat(h->file, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev));
    vu_f(&o, "c %llu %u %d", VU_U(h->id), h->cmd, own);
    if (own) vu_f(&o, " %llu %llu %llu %llu %llu %u %d", VU_U(c->gen), VU_U(c->salt), VU_U(c->txn), VU_U(c->at), VU_U(c->ino), c->crc, c->again);
    vu_s(&o, "\n"); wap_note_put(h->n, &o); free(o.p);
}
static void wap_note_begin(WapNote *n, uint64_t id, int sure, uint32_t of, const char *file, const char *target) {
    if (!n) return;
    WJBuf o = {NULL, 0, 0}; vu_f(&o, "b %llu %d %u ", VU_U(id), sure, of); wap_stamps(&o, file, target); vu_s(&o, " "); wap_hexed(&o, file, strlen(file)); vu_s(&o, " "); wap_hexed(&o, target, target ? strlen(target) : 0); vu_s(&o, "\n");
    wap_note_put(n, &o); free(o.p);
    wap_heed = (WapHeed){n, id, 0, file}; v9_heed.f = wap_note_commit; v9_heed.ctx = &wap_heed;
}
static void wap_note_end(WapNote *n, uint64_t id, int open, int rows, const uint8_t *say, uint64_t m) {
    const int shut = v9_heed.f && wap_heed.file && vfi_guarded(wap_heed.file);      /* a message about a protected database can name a value of it */
    v9_heed.f = NULL; v9_heed.ctx = NULL; if (!n) return;
    WJBuf o = {NULL, 0, 0}; vu_f(&o, "e %llu %d %d ", VU_U(id), open, rows); wap_hexed(&o, say, m < 8192 && !shut ? m : 0); vu_s(&o, "\n"); wap_note_put(n, &o); free(o.p);
}

/* ---- afterwards */
typedef struct { int good, same; unsigned long pid; uint64_t begun, ended, found; int sure, open, rows, state; uint32_t of, k; char *stamps, *file, *target; uint8_t *say; uint64_t nsay; uint32_t cmd, whole, other; V9Commit c, again; int moved; } WapWas;
static void wap_was_free(WapWas *w) { free(w->stamps); free(w->file); free(w->target); free(w->say); memset(w, 0, sizeof *w); }
static uint32_t wap_words(char *line, char **w, uint32_t most) { uint32_t n = 0; for (char *p = line; *p && n < most;) { w[n++] = p; p += strcspn(p, " "); if (*p) *p++ = 0; } return n; }
/* what stands there about question id. text is taken apart */
static void wap_was_read(char *text, uint64_t id, WapWas *w) {
    char *x[12], *next;
    for (char *p = text; p && *p; p = next) {
        if (!(next = strchr(p, '\n'))) break;                         /* half of a line: it was not finished */
        *next++ = 0; const uint32_t n = wap_words(p, x, 12); if (n < 3 || strlen(x[0]) != 1 || strtoull(x[1], NULL, 10) != id) continue;
        if (*x[0] == 'b' && n == 7) { uint64_t m; w->begun = 1; w->sure = atoi(x[2]); w->of = (uint32_t)strtoul(x[3], NULL, 10); free(w->stamps); w->stamps = vu_dup(x[4], strlen(x[4])); free(w->file); w->file = (char *)wap_unhexed(x[5], &m); free(w->target); w->target = (char *)wap_unhexed(x[6], &m); }
        else if (*x[0] == 'c' && n >= 4) {
            const uint32_t cmd = (uint32_t)strtoul(x[2], NULL, 10); if (cmd != w->cmd) { w->cmd = cmd; w->whole = w->other = 0; w->moved = 0; }
            V9Commit c; memset(&c, 0, sizeof c); if (n != 11) { w->other++; continue; }
            c.gen = strtoull(x[4], NULL, 10); c.salt = strtoull(x[5], NULL, 10); c.txn = strtoull(x[6], NULL, 10); c.at = strtoull(x[7], NULL, 10); c.ino = strtoull(x[8], NULL, 10); c.crc = (uint32_t)strtoul(x[9], NULL, 10); c.again = atoi(x[10]);
            if (c.again && w->whole) { w->again = c; w->moved = 1; } else { w->c = c; w->whole++; w->moved = 0; }
        } else if (*x[0] == 'e' && n == 5) { w->ended = 1; w->open = atoi(x[2]); w->rows = atoi(x[3]); free(w->say); w->say = wap_unhexed(x[4], &w->nsay); }
        else if (*x[0] == 'v' && n == 5) { w->found = 1; w->state = atoi(x[2]); w->k = (uint32_t)strtoul(x[3], NULL, 10); }
    }
}
/* -> 0 not done, 2 done, 3 it stood in a transaction that was not finished, 4 not known, 5 k of its commands are done */
static int wap_was_what(WapWas *w) {
    if (w->ended) return w->open ? 3 : 2;
    if (w->found) return w->state;
    if (!w->begun) return w->good && w->same ? 0 : 4;
    if (!w->file) return 4;
    if (!w->whole && !w->other) {                                     /* it had not come to a commit */
        WJBuf o = {NULL, 0, 0}; wap_stamps(&o, w->file, w->target); wjb_put(&o, "", 1); const int same = w->stamps && !strcmp((char *)o.p, w->stamps); free(o.p);
        return w->good && w->same && w->sure && same ? 0 : 4;
    }
    if (w->other || w->whole > 1 || !w->of || !w->good) return 4;     /* several steps: who knows whether there would have been one more */
    if (!w->same && w->of > 1) return 4;
    int is = vd_became(w->file, &w->c); if (is < 0 && w->moved && vd_became(w->file, &w->again) == 1) is = 1;
    if (is < 0) return 4;
    w->k = w->cmd + (uint32_t)is; return w->k >= w->of ? 2 : w->k ? 5 : 0;
}
static void wap_note_take(WapNote *n, const char *dir) { if (!n) return; WJBuf o = {NULL, 0, 0}; vu_s(&o, "t "); wap_hexed(&o, dir, strlen(dir)); vu_s(&o, "\n"); wap_note_put(n, &o); free(o.p); }
static void wap_sweep(const char *dir, int deep);
static char *wap_note_load(const char *path, const char *who, WapWas *w) {      /* its lines behind the head; NULL: none, or of somebody else. who NULL: whoever it was */
    uint8_t *b = NULL; uint64_t n = 0; char e[300], *x[6], *t, *nl; memset(w, 0, sizeof *w);
    if (vu_get_file(path, 64u << 20, &b, &n, e, sizeof e)) return NULL;
    t = vu_dup((const char *)b, (size_t)n); free(b);
    if ((nl = strchr(t, '\n'))) { *nl = 0; if (wap_words(t, x, 6) == 6 && !strcmp(x[0], "vcol-notes") && !strcmp(x[1], "1") && (!who || !strcmp(x[5], who))) { w->pid = strtoul(x[4], NULL, 10); w->good = *x[2] == '1'; w->same = wap_boot_is(strtoull(x[3], NULL, 10)); char *r = vu_dup(nl + 1, strlen(nl + 1)); free(t); return r; } }
    free(t); return NULL;
}
/* a server begins: what did the one before leave unfinished? */
static void wap_notes_settle(void) {
    char *dir = wap_notes_dir(0), **name = NULL; const int64_t n = dir ? sys_names(dir, &name) : 0;
    for (int64_t k = 0; k < n; k++) {
        char *p = vu_path(dir, name[k]); V9Stat st; WapWas w; char *text;
        if (sys_is_link(p) || v9_stat(p, &st) || !V9_ISREG(st.st_mode)) {}
        else if (vu_now_ms() / 1000 - (int64_t)st.st_mtime > WAP_NOTE_DAY) v9_unlink(p);
        else if (vso_ends(name[k], strlen(name[k]), ".txt") && (text = wap_note_load(p, NULL, &w))) {
            if (w.pid != wap_pid() && w.same && !v9_pid_gone((long)w.pid)) { free(text); free(p); free(name[k]); continue; }      /* another server, which is still there */
            const WapWas head = w; uint64_t *id = NULL; uint32_t m = 0, room = 0; WJBuf o = {NULL, 0, 0};
            for (char *q = text; q; q = (q = strchr(q, '\n')) ? q + 1 : NULL) {      /* those that began and did not end */
                if (*q == 't' && q[1] == ' ') {                       /* only what is called as such folders are */
                    char *h = vu_dup(q + 2, strcspn(q + 2, "\n")); uint64_t z; char *of = (char *)wap_unhexed(h, &z); V9Stat sd;
                    if (of && strstr(v9_base(of), ".take-") && !sys_is_link(of) && !v9_stat(of, &sd) && V9_ISDIR(sd.st_mode)) wap_sweep(of, 5);
                    free(of); free(h); continue;
                }
                if ((*q != 'b' && *q != 'e' && *q != 'v') || q[1] != ' ') continue;
                const uint64_t of = strtoull(q + 2, NULL, 10);
                if (*q == 'b') { if (m == room) id = (uint64_t *)conv_xrealloc(id, (size_t)(room = room ? 2 * room : 16) * sizeof *id); id[m++] = of; }
                else for (uint32_t z = 0; z < m; z++) if (id[z] == of) id[z--] = id[--m];
            }
            for (uint32_t z = 0; z < m; z++) {
                char *again = vu_dup(text, strlen(text)); w = head; wap_was_read(again, id[z], &w);
                const int is = wap_was_what(&w); vu_f(&o, "v %llu %d %u %u\n", VU_U(id[z]), is, w.k, w.of); wap_was_free(&w); free(again);
            }
            if (o.n) { const int fd = v9_open(p, (O_RDWR | O_CLOEXEC) | O_BINARY); if (fd >= 0) { (void)wall(fd, o.p, o.n, (uint64_t)st.st_size); v9_close_fd(fd); } }
            free(id); free(o.p); free(text);
        }
        free(p); free(name[k]);
    }
    free(name); free(dir);
}
